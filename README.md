# Max Payne Modern

A modern renderer, sound and launcher for **Max Payne (PC, v1.05)**, built by reverse engineering the game's own
plug-in interfaces. `MaxPayne.exe` is never changed: the game loads its graphics driver and sound library from
DLLs, and this project provides new ones.

- **`e2driver\e2_d3d11_driver_mfc.dll`**: a Direct3D 11 graphics driver in place of the original Direct3D 8 one.
- **`sndmfc.dll`**: the sound library on XAudio2 in place of DirectSound 3D.
- **`MaxPayneLauncher.exe`**: one window for the game's own settings and all the new ones.

Every new feature is optional. With the default settings the game looks and sounds as the original.

## Features

- **Display**
  - Borderless or exclusive full screen, any resolution, VSync, a frame limit up to 1000 fps and G-Sync / FreeSync.
  - Optional widescreen (Hor+) and FOV.
  - Gamma correction and HDR output (scRGB) on HDR monitors.
- **Graphics**
  - Anisotropic filtering, supersampling (render scale), alpha-to-coverage, FXAA and sharpening.
  - Per-pixel lighting.
- **Motion blur** while playing: camera and movement blur, only in bullet time if wanted, with a clear centre.
  Many settings are in the launcher's EXTRA tab.
- **Photo mode**: free camera on the game's own fly camera, with the game paused and the HUD hidden; it can keep the
  bullets in flight. An effects panel adds:
  - depth of field with bokeh shapes;
  - colour grading and 14 LUTs;
  - vignette, grain, chromatic aberration, bloom, and motion / zoom blur;
  - PNG capture.
- **Gamepad**: XInput pads mapped onto the game's own controls, with remappable buttons.
- **Fixes** applied in memory: shoot-dodges and jumps at high frame rates.
- **Mods**: the `.mpm` mods can be picked in the launcher.
- **Sound**
  - XAudio2 output, stereo by default, with experimental 5.1 / 7.1.
  - Optional simulated room reverb, guessed from the space on screen.

## Install

Build the package with `tools\make_release.bat` (see Build), then follow `MaxPayneModern_INSTALL.txt` in it. In
short:

1. Back up the game's `sndmfc.dll`.
2. Copy the archive's contents into the game folder (next to `MaxPayne.exe`).
3. Run `MaxPayneLauncher.exe`.

**Requirements:**

- your own copy of the game, v1.05;
- Windows 10 or 11;
- a DirectX 11 GPU.

## Build

**Requirements:**

- Visual Studio 2022 with the C++ x86 tools;
- Python 3 with `pefile` (plus `capstone` for some analysis scripts);
- the game installed: the build reads `e2mfc.dll` to make an import library. Set `MAXPAYNE_DIR` to the game folder;
  by default it is the Steam folder.

| Command | What it builds |
|---|---|
| `tools\make_release.bat` | everything, into `out\release\` and `out\MaxPayneModern.zip` |
| `tools\build_driver.bat` | the DX11 driver |
| `tools\build_sndmfc.bat` | the sound library |
| `tools\build_launcher.bat` | the launcher |
| `tools\build_effects_check.bat` | an offline test of the post effects |

## Documentation

| File | Contents |
|---|---|
| `docs/driver_interface.md` | how the game talks to its graphics driver (the e2mfc plug-in interface) |
| `docs/dx11_driver.md` | the DX11 driver: design, every feature and its settings, the performance notes |
| `docs/sndmfc_port.md` | the XAudio2 sound port |
| `docs/sound_diagnosis.md` | the XAudio2 sound diagnosis |
| `docs/high_fps_study.md` | the high frame rate study |
| `docs/widescreen_study.md` | the widescreen study |
| `docs/*.tsv`, `include/e2/e2mfc_draft.h` | class layouts and vtables recovered from the binaries |

`tools/` also holds the reverse-engineering scripts (PE / RTTI / vtable surveys, Ghidra headless decompilation).

## Legal

An unofficial fan project, not made or endorsed by Remedy Entertainment or Rockstar Games. Max Payne is their
trademark.

- **Not included:** no game file, code or asset. You need your own copy of the game.
- **Original code:** the DLLs are written from scratch against the interfaces the game exposes.
- **Third-party code:** Dear ImGui (`third_party/imgui`) is under the MIT licence.
- **This project:** MIT licence (`LICENSE`).
