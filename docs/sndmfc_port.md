# sndmfc.dll -> XAudio2: mapping (milestone 1, 2026-11-27)

Goal: a new `sndmfc.dll` with the same exports and object layouts, the original's logic ported from the decompiled
code, DirectSound replaced by XAudio2 (plus the DirectSound 3D model). Why: modern DirectSound refuses to play the
game's streams (docs/sound_diagnosis.md).

## Interface

- Only `maxpayne.exe` (and `testapp.exe`) import sndmfc: 70 of its 203 exports (`out/sndmfc_imports_by_exe.txt`):
  S_Sound 29, S_Listener 28, S_SoundOmni 11, S_Device 2, plus the static data `S_Sound::MUSIC` / `STREAM`.
- sndmfc imports e2mfc (P_BaseObject, M_LUTInverseSqrt, matrices), rlmfc (R_File / R_FileStream /
  R_UnbufferedFileStream, R_Timer, R_System::getAppAge, R_Exception, R_MemoryScope, R_DLList), MFC42
  (AfxBeginThread), MSVCRT / MSVCP60 (std::string `rs`, qsort, log), KERNEL32 (mutex, events), DSOUND
  (DirectSoundEnumerateA), ole32 (CoCreateInstance).
- Call graph (`tools/callgraph.py`, `out/sndmfc_callgraph.txt`): from the 70 entry points + the overridden virtuals,
  173 functions / ~30 KB of code are reachable (the whole DLL is ~60 KB).

## Classes (RTTI: docs/sndmfc_classes.tsv, vtables: docs/sndmfc_vtables.tsv)

- S_Sound, S_SoundOmni, S_SoundSpot, S_Listener: scene objects, `> P_BaseObject > P_ObjectContainer > P_UserData`,
  main vtable at +0 (25 slots; S_Listener 26) and a P_UserData vtable at +0x10 (3 slots). Inherited slots point to
  e2mfc exports (dump, duplicate, addTo(P_ObjectContainer*), remove, enable, setPosition, getPosition,
  accessPosition, bounding volumes, isInsideViewVolume, collision group / mask, executeVisible, linkToScene,
  visualization, vertexNormalVisualization). Overridden: dtor (0), slot 1 (sndmfc 0x10006a90), getObjectType (16),
  executeAlways (18), addTo(P_BaseObject*) (23), destroy (24, S_Sound); S_SoundOmni: setPosition (5, 6);
  S_Listener: setPosition(vec) (6), executeAlways (18), addTo (23), setMatrix (24), setRotation (25).
- Own fields: S_Sound from +0x110 (std::string file name at +0x110), S_Listener from +0x111; packing 1 (fields at odd
  offsets such as +0x151). P_BaseObject is ~0x110 bytes (its ctor is the e2mfc export). The exe allocates these
  objects itself, so sizes and offsets must stay exactly the original's.
- S_Device (0x88 bytes: GUID, name, DSCAPS at +0x28), S_Loader / S_WaveLoader (0x246: RIFF parsing, PCM and
  MS ADPCM decoding, "Only PCM and ADPCM formats are supported"), S_CHANNEL / S_SoundList lists (R_DLList).

## How it works (the parts the port keeps)

- Start-up (S_Listener::setProperties): DirectSoundEnumerateA -> S_Device list (+ a "Null Audio Device"), per
  device IDirectSound (DX3 interface, CoCreateInstance) Initialize + GetCaps; SetCooperativeLevel(EXCLUSIVE);
  a 3D primary buffer and its IDirectSound3DListener; a pool of channels (the count from setProperties /
  Advanced Settings "Sound Channels"; 12 stereo 3D buffers in the tests); mutex "Remedy sound mutex"; an
  update thread (AfxBeginThread, priority via setThreadPriority) or manual updates (setUpdateMechanism,
  setUpdateInterval, S_Listener::update).
- Update (0x10002d70, under the mutex): per sound with a channel: refill streams from the play position
  (0x1000a140: GetCurrentPosition, Lock / Unlock of the ring buffer, Restore on BUFFERLOST, the loader decodes into
  it), push 3D parameters when changed (0x1000ae20), drop sounds beyond max distance, end of repeats; then all
  active sounds sorted by priority (qsort) get the free channels (virtual voices); finally
  IDirectSound3DListener::CommitDeferredSettings.
- Per channel parameters (0x1000ae20): volume in 1/100 dB from linear (global effects / music volume x listener
  volume x sound volume; below 0.01 -> -10000), frequency clamped to 6000..100000 Hz (bullet time lowers it);
  3D: the game transforms the sound position / velocity / cone direction into the listener's space itself
  (listener matrix +0x111.., translation +0x135..), so the DS3D listener stays at the origin; SetPosition,
  SetConeOrientation, SetVelocity, SetMinDistance (+0x149), SetMaxDistance (+0x14d), SetConeAngles,
  SetConeOutsideVolume(0), all DS3D_DEFERRED. Buffers have DSBCAPS_MUTE3DATMAXDISTANCE.
- Buffer creation (0x10002c90): 3D (0x300f0) or 2D (0x100e0), half a second of nAvgBytesPerSec. The PCM
  nAvgBytesPerSec comes from the ADPCM header x 4: the field modern DirectSound rejects at Play.

## DirectSound operations the backend must provide

IDirectSoundBuffer: Lock, Unlock, Play (looping), Stop, SetCurrentPosition, GetCurrentPosition, SetVolume,
SetFrequency, Restore. IDirectSound3DBuffer: SetPosition, SetVelocity, SetConeOrientation, SetConeAngles,
SetConeOutsideVolume, SetMinDistance, SetMaxDistance (deferred). IDirectSound3DListener: CommitDeferredSettings
(+ the defaults: origin, +z front, +y up, distance / Doppler / rolloff factors 1 unless set).

## Port design

- New project `src/sndmfc/` -> `sndmfc.dll` with a .def exporting all 203 original names; methods written as
  `__fastcall(this, edx, ...)` functions (same stack layout as `__thiscall`), objects handled at the original
  offsets, vtables built at load time: inherited slots from the e2mfc exports (GetProcAddress), overridden slots
  ours.
- The original logic ported function by function from `ghidra/export/sndmfc` (update loop, channel assignment,
  priorities, streaming, loaders, ADPCM decoder), with the DirectSound calls replaced by a small backend:
  `Channel` = an XAudio2 source voice fed from a ring buffer (Lock / Unlock / play cursor emulated from
  SamplesPlayed), volume and frequency ratio per voice, and the DirectSound 3D model computed per update
  (distance attenuation with rolloff from min / max distance and mute beyond max, cone attenuation, stereo pan
  from the listener-space position, Doppler from the velocities), applied as output matrix + frequency ratio.
- The PCM format is built correctly (nAvgBytesPerSec = rate x block align): XAudio2 needs it anyway.

## Milestones

2 skeleton DLL (all exports, game starts, silent) - 3 2D playback - 4 3D model - 5 music / streams, bullet time -
6 tests in game (tutorial, then the user) and documentation. The original DLL is kept for rollback.

## Milestone 2 (done 2026-11-27): the DLL, silent

- `src/sndmfc/`: `sndmfc.cpp` (classes, update loop, channels, listener, statics), `loader.h` (wave loader: RIFF,
  PCM, MS ADPCM decoder, the original getData loop semantics), `backend.h` (the DirectSound buffer emulated: ring,
  Lock, play cursor, volume, frequency, deferred 3D values; play cursor from a clock for now), `imports.h`
  (e2mfc / rlmfc / msvcp60 entry points by name). Build: `tools\build_sndmfc.bat` -> `out\build\sndmfc\sndmfc.dll`
  (`tools/make_sndmfc_def.py` writes the .def: the 68 functions the exe imports under their mangled names ->
  `__fastcall` wrappers; STREAM / MUSIC / DESTROY are `__declspec(dllexport)` statics).
- Layouts: the exe allocates S_Sound 0x1f4 bytes (`new` at exe 0x58ee6e), S_Listener 0x199; the original offsets are
  kept for every field the ported code uses. Pointers to our own types where the original had its lists: +0x143
  channel, +0x1d2 loader, +0x195 listener group (`Ctx`: sounds, listeners, active listener, refcount).
- RTTI: the exe has type descriptors for S_Sound / S_SoundOmni (it dynamic_casts scene objects), so the hand-built
  vtables carry compiler-generated RTTI of stub classes with the original hierarchy (`tools/dump_rtti.py` dumps
  the original's: S_Sound > P_BaseObject > P_ObjectContainer at 0, P_UserData at 16). Inherited slots come from the
  e2mfc exports.
- File access as the original: R_FileStream (rlmfc), with the file data shared by name and reference counted
  (S_WaveLoader+0x1c4). Needed: a second open of a file from an archive fails later in the game ("File ...\data\
  menu\move.wav not found"); R_File::where / load are not how the original reads sounds.
- Deviations: nAvgBytesPerSec is the PCM one; missing files give a silent sound instead of an exception (logged);
  an empty sound or channels all held by priority-override sounds no longer crash (division by zero / null).
- Test: tutorial save via Resume Game, 90 s: 340 files loaded, sounds start, end and destroy themselves, 12 channels
  assigned, no exceptions (`sndmfc.log` next to the DLL: loads, failures, exceptions, stats every 10 s). The original
  DLL was put back afterwards (`sndmfc(old).dll` is the backup).

## Milestone 3 (2026-11-27): XAudio2 output, 2D sounds

- `backend.h`: XAudio2 device (mastering voice, stereo, the game's rate) created with the sound system; each
  emulated buffer owns a source voice that plays the ring memory itself (one XAUDIO2_BUFFER over the whole ring,
  LoopCount infinite), so the original's refill behind the play cursor works unchanged. Play cursor = frames at the
  last start + SamplesPlayed since (SamplesPlayed counts source frames, so frequency changes need no rebase).
  Volume: DirectSound 1/100 dB -> amplitude 10^(v/2000), -10000 = silence. Frequency: SetFrequencyRatio(freq / rate),
  max ratio 20 (the game clamps to 6..100 kHz). Mono 2D buffers go to both speakers at full level (DirectSound's
  centre pan).
- (3D buffers were muted in this milestone; milestone 4 below.)

## Milestone 4 (2026-11-27): the DirectSound 3D model

`Buffer::model3D` / `apply` (backend.h), applied when the original commits (end of FUN_1000ae20's port):
- The listener stays DirectSound's default (origin, +z front, +y up): the game already puts the sound into listener
  space. Rolloff factor = S_Listener::setScaleFactor (the original calls IDirectSound3DListener::SetRolloffFactor),
  distance and Doppler factors 1.
- Distance: silent beyond max distance (DSBCAPS_MUTE3DATMAXDISTANCE), full up to min distance, then
  min / (min + rolloff x (d - min)) (DirectSound's inverse distance law).
- Cone: inside angle full, outside coneOutsideVolume, linear in dB between (the game sets 360 / 360 and 0, so no
  effect in practice).
- Pan: equal-power stereo from the lateral component (x / d); a stereo 3D buffer is mixed to mono first.
- Doppler: c / (c + radial velocity away from the listener), c = 343.3, the velocity as the original computes it.
- Game units are metres: in the tutorial, footsteps at ~1.7 m below the listener (min 2, max 8), shots min 10 /
  max 40, a vending machine hum at 18 m -> gain 0.03 (stats lines of sndmfc.log show the 3D channels).
- The original's algorithm choice (DS3DALG default = no virtualization) means panning + volume: no HRTF.

## Milestone 5 (2026-11-27): music, streams, bullet time, pause

- Decoder: `tools/adpcm_check.cpp` (`tools\build_adpcm_check.bat`) decodes the files dumped by the game
  (`SNDMFC_DUMP=<n>` -> `<game>\sndmfc_dump`) with ours and with Windows' ACM codec: 60 / 60 bit-exact after a fix
  (the predictor and delta update use an arithmetic shift, not a division by 256; before, up to ~130 / 32768 off).
- Streams: the music is a looping sound of a few minutes (e.g. 5.1 M samples at 22 kHz) refilled into the half-second
  ring; its playing position advances at the real rate (220 941 samples in 10 s at 22 050 Hz). Each music track
  has its own listener; the game pauses / resumes listeners to switch tracks (ESC menu: max_theme starts, the level
  music stops and later continues from its position).
- Bullet time: the game ramps S_Listener::set3DSoundFrequency down (1.0 -> 0.92 in 30 ms steps of 0.0125 ...);
  the channels' frequency follows through the original's parameter code.
- Diagnostics in `sndmfc.log`: listener changes (frequencies, pause / resume / stop, focus), music positions and
  the output peak in the 10 s stats. Peaks reach ~2.0 with many sounds at once (the mix clips, as summed
  DirectSound buffers did).
- Listener pause / resume / stop now hold the sound mutex while walking the sound list (the update thread changes it).

## EXPERIMENTAL: surround output (2026-11-27, user request)

Not in the original (stereo DirectSound 3D). `sndmfc.ini` next to the DLL, `[Output] Speakers=stereo` (default:
the original's 2 channels); experimental: `auto` (the device's channels), `5.1`, `7.1`. The user tried it on a 7.1
device: it works but the game's mix was not made for it, so stereo stays the default. With more than 2 output
channels (`backend.h`):
- 3D sounds: `Buffer::surround` asks X3DAudio (listener at the origin, +z front, +y up, as DirectSound's) for the
  direction's speaker levels with a flat distance curve, scaled to the stereo centre's energy (2) and clamped to
  1 per speaker; our distance attenuation and Doppler are kept. LFE gets nothing.
- 2D sounds (music, interface): front left / right as before.
- `tools/surround_check.cpp` (`tools\build_surround_check.bat`) prints the levels: front -> centre, right -> side
  right (7.1) or front + back right (5.1), back -> both backs, directly below (footsteps) -> all speakers equally.
- The user's device reports 8 channels (mask 0x63f, 7.1) with `auto`: the surround path is the one in use there.
  Test in game (auto and forced 7.1): levels on, no exceptions. Not heard (no surround check possible here).

## Milestone 6 (2026-11-27): user test

The user played with the new DLL: "funziona alla grande" (music, effects, 3D, bullet time). The session's log has
no load failures and no exceptions. The new sndmfc.dll stays installed; `sndmfc(old).dll` is the original.
- Check without listening: a VolumeMeter effect on the mastering voice; the stats line logs the peak. Resume Game,
  90 s: music on a channel throughout, other 2D sounds, peaks 0.2-1.0, no exceptions. Sound quality to be judged
  by the user.

## OPTIONAL room reverb (2026-12-04, user: "simulated EAX")
- The original sndmfc.dll (v1.05, `sndmfc(old).dll`) has no EAX: no EAX 1.0 / 2.0 listener or buffer property-set
  GUIDs, no strings about EAX, reverb, environments or A3D, and no S_Listener / S_Sound method about rooms. So the
  game never tells the sound which room it is in; this is an addition, guessed from the picture.
- `sndmfc.ini [Reverb] Enable` (default 0), `Amount` 0..2 (default 1). A stereo submix voice carrying XAudio2's
  reverb (XAudio2CreateReverb) feeds the output; the 3D buffers are created with two sends (output, reverb) and send
  to the reverb with no pan at `Amount` / channels (their volume, distance included, applies to both); 2D buffers
  (music, menus, voices) stay dry.
- `sndmfc_room(size, open)` (extern "C", exported besides the .def's names): the room is a blend of I3DL2 presets by
  size (median distance seen, metres): 2 small room, 5 medium room, 10 large room, 20 medium hall, 40 hangar; then
  towards CITY and PLAIN by openness (share of sky, 0.15..0.6, then 0.5..0.9); WetDryMix 100 (the submix is all
  reverb); ReverbConvertI3DL2ToNative -> SetEffectParameters. A medium room until the first call.
- The DX11 driver (driver.cpp room_measure) measures the space every 6 frames on a 32 x 18 grid of the scene's depth
  (effects.h `space`: distance, sky where the depth is still 1), reads it back a few frames later without waiting,
  smooths it over ~0.7 s (size in the log domain) and calls sndmfc_room. Logged in both logs ("room reverb: ...").
  UNVERIFIED in game.
- User test (2026-12-04): rooms measured 2.4..8.7 m indoors, no sky (the first call, before a level camera, was
  all sky); "too weak" even at Amount 2. The reverb submix now plays at +6 dB (SetVolume 2) and Amount goes to 4.
- Taken back the same day (user: now too strong): no +6 dB base, Amount 0..2 again.

## OPTIONAL headphones: binaural 3D (2026-12-06, user: Steam Audio instead of / besides XAudio2)
- `sndmfc.ini [Output] Speakers=binaural`: stereo output; every 3D buffer's source voice gets an XAPO (binaural.h
  `BinauralXAPO`, CXAPOParametersBase, xapobase.lib) as its effect chain: 1 / 2 channels in, 2 out, not in place.
  It runs Steam Audio 4.8.1's binaural effect (default HRTF, bilinear interpolation, no normalization) on each
  XAudio2 quantum. Measured: effects run at the output rate after the voice's resampling (48000 Hz, 480-sample
  frames), so Doppler / frequency changes do not change the frame size.
- Buffer::apply() keeps the DirectSound model's gain (distance, cone) on SetVolume and its Doppler on the frequency
  ratio; the left / right pan is replaced by the HRTF: SetEffectParameters with the direction (DirectSound +z front
  -> Steam Audio -z ahead) and a spatial blend of min(1, distance) (a sound on the listener stays centred). The output
  matrix is then 2 -> 2 (ears to L / R); the reverb send uses 2 source channels.
- After 8 silent quanta the XAPO outputs silence without processing (the HRTF's tail is a few ms).
- phonon.dll (x86, 46 MB, ~16 MB in the zip) is loaded from sndmfc.dll's folder only in this mode (GetProcAddress,
  plain or `_name@bytes` names); missing or failing -> plain stereo, logged ("binaural: NOT available (...)"). The
  headers are vendored in third_party/steamaudio/include; make_release.bat takes phonon.dll and THIRDPARTY.md from
  the SDK (out\steamaudio\sdk or STEAMAUDIO_DIR) and adds third_party/steamaudio/NOTICE.txt and LICENSE.txt (Steam Audio's LICENSE.md, Apache 2.0).
- Offline check (silent, metered submix): noise at 5 units: front L/R 0.95, right 0.26, behind 1.02, left 3.71,
  above 0.81, on the listener 1.00; no failed effects, no odd frames. The log's 10 s stats add the voice count.
  UNVERIFIED in game.
- tools/hrtf_check.cpp (+ build_hrtf_check.bat): the earlier offline listening test (WAVs, cost ~2.4 us / voice /
  512 samples).