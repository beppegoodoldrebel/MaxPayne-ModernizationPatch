# High frame rate: short jumps / shoot-dodges (study, 2026-11-29)

User report: sometimes Max's jump is short. Known community symptom at high fps (a 60 fps cap is the usual
workaround). The user's monitor runs at 180 Hz with VSync on and no FrameLimit, so the game ran at 180 fps.
Addresses below are MaxPayne.exe 1.05 (Steam, md5 a9d7de12...); they match the reference repo's map
(ref/maxpayne-re-main/rea/map: gameplay.md, look_move.md, bullettime.md). Decompilation: tools/ghidra_decompile_exe.bat
(out/ghidra_exe/<address>.c).

## Clock (not the cause)
- rlmfc R_Timer: age = (QPC - start) / freq in double, stored as float (+8); sample() returns float(age) - previous.
  Float age loses precision as the timer ages (after 1 h the step is ~0.24 ms, ~4% of a 180 fps frame).
- Main loop 0x40c1b4: dt = min(sample, 0.1), averaged over a ring buffer (+0xe5 values, +0xe9 index, +0xed count,
  +0xf1 size), total += avg; X_TimeUpdate 0x582df0 (+4 scaled dt, +8 total, +0xc scale, +0x10 real dt).
- The installed rlmfc.dll differs from rlmfc(old).dll by 3 bytes at RVA 0x256ed (`and eax,0xf` -> nops): the CPUID
  max-leaf fix for modern CPUs, unrelated to frame rate.

## Movement (frame-rate independent parts)
- Free fall X_FreeFall 0x72c440/0x72c3b0: disp = v dt + 0.5 a dt^2, v += a dt: exact for any dt.
- X_Character::update 0x687f20 sub-steps the frame at animation event times, at most 0.11 s (0x7d5920) per step.
- Jump C_Jump 0x699820: free-fall v -= speed * normalize(gravity); ground-snap lockout C+0x228 = 0.5 s (0x695840).
- Animation events 0x753490: fired for event times in [rate * t, rate * (t + dt)).

## Frame-rate sensitive candidates (not yet proven)
- updateLowerBody 0x68c960 decides "free" (no ground contact) with 0x6480a0: a ground contact in the contact list
  from the move, or a probe from 0.05 m above the feet down 0.1 m (0x3d4ccccd). Max counts as on the ground until he
  is > 0.05 m up. After a jump at 4.5 m/s that is 1 frame at 60 fps (0.072 m) but 3 at 180 fps; in bullet time
  (scale 0.2) 4 frames at 60 fps, ~11 at 180.
- While not free: the carried velocity C+0x41e is zeroed (0x68d49a). On the first free frame with the airborne flag
  still clear, C+0x41e = animation root-motion delta / dt of that step (0x68d4b6..0x68d5f8): the horizontal momentum
  of the whole flight comes from one step's animation delta. With very short steps that delta may be quantized
  (0 or a burst) depending on how root motion is sampled (0x74b1c0 -> C+0x39b of the motion object; not traced yet).
- Falling "stuck" rule (0x68c960 end): after 0.5 s of falling, less than 0.5 m of drop resets airborne / falling and
  zeroes the velocities.

## Runtime measurements ([Debug] MoveLog=1, movelog.h; tools/movelog_jumps.py)
- The 5 cm probe idea above was wrong: at 180 fps Max is free (airborne) from the first step after C_Jump.
- VSync=0 did not uncap: a flip-model swap chain in a window is held to the refresh rate unless tearing is allowed;
  the driver now asks for DXGI_FEATURE_PRESENT_ALLOW_TEARING with VSync=0 (borderless).
- 180 fps: every shoot-dodge normal (flight 0.45 s game, rise 0.506 m, 3.5-3.9 m, carried 4.4 m/s).
- ~1750 fps: EVERY shoot-dodge fails. C_Jump runs (lockout 0.5, free-fall v 4.5 m/s up), but in bullet time
  (scale ~0.25, step ~0.00014 s game) the first step lifts Max 0.6 mm; he still touches the floor, the step ends
  "not free" and 0x68d614 -> 0x72c5a0 sets the free-fall velocity to zero. 7-8 mm (180 fps) is enough, 0.6 mm is not.
  Normal jumps (7.5 m/s at scale 1: 5.5 mm) still work.

## Fix: [Fixes] HighFpsJump=1 (fixes.h)
- Dropped 1: 0x6480a0 answering "no contact" while rising: the floor stays in the contact list, gravity is projected
  on it, Max jitters by 0.5 mm.
- Dropped 2: merging updateLowerBody steps shorter than 2 ms: X_Character::update splits the frame at animation event
  times computed from the animation state, which then lagged: zero-length sub-steps, the game hung at a shoot-dodge.
- Kept: an inline hook at C_Jump 0x699820 (6-byte prologue -> trampoline); after the original, when the last frame
  was shorter than 5 ms, the character is lifted 1 cm against gravity (position C+0x72). Measured at ~1790 fps:
  20 lifts, 20 jumps airborne from the first step, shoot-dodges identical to 180 fps (0.45 s, 0.506 m, 3.0-3.9 m).
  Below 200 fps nothing changes.

## Second bug: sticking to walls (~1750 fps, fix off)
- After a jump next to a wall Max stayed at the same x / z for ~4000 frames (no carried velocity), y alternating
  +-0.44 mm every step (ground snap down, collision push up). Steps of ~0.5 ms move him 1-2 mm; the collision code's
  tolerances are 1-2 cm (constants 0.01 / 0.015 / 0.02 near 0x640000-0x650000): such moves are absorbed at a contact.
- Decision (user, 2026-11-29): the frame rate is never above 240 (FrameLimit 0 = 240, larger values = 240). The
  monitor shows 180 Hz; above 240 every collision tolerance would need its own fix. HighFpsJump stays (it acts above
  200 fps, so between 200 and 240).

## Frame limiter precision (2026-11-29)
- With VSync 0 + FrameLimit the mouse felt wrong (user, also the day before): the limiter's Sleep() has the system
  timer's resolution (~15.6 ms), so the 240 cap gave ~130 fps with 7.4-8.1 ms frames, unevenly.
- Now a high-resolution waitable timer (CREATE_WAITABLE_TIMER_HIGH_RESOLUTION; fallback timeBeginPeriod(1) + Sleep)
  waits until 0.5 ms before the time, then a spin. The present log line reports frame ms min / avg / max.
- Result at FrameLimit 0 (= 240), VSync 0: avg 4.17 ms, min 3.8-4.0, max 4.4-4.5 (one 8.7 ms); shoot-dodges normal
  (0.45 s, 0.506 m; 5 HighFpsJump lifts), no wall sticking, mouse fine (user).

## 1000 fps with the adaptive fix (2026-12-01)
- The adaptive HighFpsJump (minimum first-step rise 1.2 cm, fixes.h) replaced the fixed 1 cm lift above 200 fps after
  shoot-dodges still died sometimes at 180 fps. User test at FrameLimit 1000, VSync 0: frame avg 1.00 ms, 37 jumps,
  37 lifts, every jump airborne from its first step (shoot-dodges 0.45 s / 0.506 m as at 60 fps; normal jumps 1.4 m).
- Wall sticking: no stretch on the ground where Max should move and stays put. Standing still he jitters 0.02-0.35 mm
  per step (invisible). The ~1750 fps sticking above was measured with the fix off: the jump died against the wall.
- Decision (user): FrameLimit up to 1000 (0 still = 240); launcher slider 30..1000.
