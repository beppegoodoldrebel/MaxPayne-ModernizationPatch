# Sound on modern Windows: diagnosis (2026-11-27)

Symptoms reported by the user: no music, some sounds cut. Diagnosis only (no fix applied yet).

## The sound library

`sndmfc.dll` (98 KB, decompiled with Ghidra into `ghidra/export/sndmfc`): DirectSound through COM
(CoCreateInstance CLSID_DirectSound / IID_IDirectSound, the DirectX 3 interface), DirectSoundEnumerateA for the
devices, SetCooperativeLevel(EXCLUSIVE), its own ADPCM decoder (almost every sound and all the music in the .ras
archives are MS ADPCM: format 2, 11..44 kHz), its own streaming thread. A 3D primary buffer, a pool of 12 stereo
3D "channel" buffers (flags 0x300f0, 44100 Hz, 88200 bytes), and per sound / stream a buffer made by
FUN_10002c90: flags 0x300f0 (3D) or 0x100e0 (2D: CTRLVOLUME | CTRLPAN | CTRLFREQUENCY | GETCURRENTPOSITION2),
buffer bytes = nAvgBytesPerSec / 2 rounded up to 4 (half a second).

## Cause (proved)

For the decoded PCM, sndmfc fills `WAVEFORMATEX.nAvgBytesPerSec` with the ADPCM file's nAvgBytesPerSec x 4 instead
of nSamplesPerSec x nBlockAlign: 177436 instead of 176400 (44100 stereo), 89244 instead of 88200, 44620 instead
of 44100, 88716 instead of 88200 (the ADPCM rate includes the block headers, so it comes out a bit high).
DirectSound of 2001 ignored the field. Today's (emulated over WASAPI, resampling with ResampleDmo) creates the
buffer but its `Play` fails with 0x88880007, so the sound never starts: the music streams (44100 stereo) and other
2D streams; 3D buffers with the same mistake fail the same way.

Proof: `tools/dsound_repro.cpp` (built into out/build/repro) reproduces the game's sequence outside the game:
same buffer and calls (SetVolume -10000, SetFrequency, Lock/Unlock of the whole buffer, Play LOOPING): with the
game's nAvgBytesPerSec Play returns 0x88880007, with rate x align it plays. Ruled out on the way: thread / COM
apartment, x87 control word, the 3D channel pool, DSBUFFERDESC size (the game passes 36), guid3DAlgorithm,
Windows compatibility layers (none in the registry; AcSpecfc.dll is loaded but a correct buffer on the game's own
device plays).

In game (Resume Game, 85 s with the recorder): 130 buffers created, 4 Play failures, all 2D streams
(44100 stereo, 22050 stereo, 22050 mono, 11025 mono): each one a whole stream that stays silent.

Not established: the "cut" sounds. The failures above explain missing streams; sounds stopping early may also be
the 12-channel pool being reused (Advanced Settings "Sound Channels" = 2), which would be the original behaviour.
Not verified.

## Tools

- Recorder: `E2_D3D11_SNDTRACE=1` makes our driver DLL (loaded by the game whatever graphics driver is selected)
  patch the vtables of DirectSound's buffer / device classes and log sndmfc's calls to `e2driver\snddiag.log`
  (`src/e2_d3d11_driver/snddiag.h`; off by default, diagnostics only).
- `tools/dsound_repro.cpp`: the minimal reproduction and its variants.

## Community "Sound Patch" (silentgameplays/Max-Payne-Fix-Windows-11)

Contains sox.exe, RASMaker.exe, MaxBatch.bat, rl.dll, SHORTCUT.EXE, no description of what it fixes: it re-encodes
the audio inside the .ras archives and replaces a DLL. Not downloaded or run. Converting the data to PCM would
avoid the faulty field, which fits the cause above, but that is not verified.

## Fix options (not applied)

1. Correct nAvgBytesPerSec (nSamplesPerSec x nBlockAlign) where sndmfc builds the PCM format: a small patch of
   sndmfc.dll, or part of a rebuilt sndmfc.
2. A port of sndmfc.dll to a current API (XAudio2), like the D3D11 driver.
