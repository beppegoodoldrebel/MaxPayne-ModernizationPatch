# MAX-FX render driver interface (Max Payne v1.05, Steam build)

Goal: replace `e2driver/e2_d3d8_driver_mfc.dll` with a Direct3D 11 driver that plugs into the original `e2mfc.dll`.
All facts below come from a Steam v1.05 install of the game with the tools in `tools/`.
Addresses are at the images' own preferred bases (all DLLs 0x10000000, exe 0x00400000).

## Binaries of this install vs the reference repo (github.com/Caliko06/maxpayne-re)

| Image | SHA-256 matches reference? |
|---|---|
| rlmfc.dll, grphmfc.dll, sndmfc.dll | yes |
| maxpayne.exe, e2mfc.dll, e2_d3d8_driver_mfc.dll | **no** (Steam build; class layout and vtable slot counts still match the reference notes) |

`maxpayne.exe` (dated 2002-01-21, 4.98 MB) sits next to `maxpayne.exe.bak` (6.3 MB, the Steam original). The reference
repo's addresses for exe, e2mfc and the driver therefore do not apply 1:1 here; its names and notes do as pointers.

### Known original bug: CPUID crash on modern CPUs (rlmfc.dll)

The game crashed repeatedly on this machine (Intel i7-14700KF) until the community "rlmfc for ryzen" DLL was installed
(2026-11-26; original kept as `rlmfc(old).dll`, SHA-256 7dc5b6db..., the reference repo's hash). The fix is 3 bytes:
0x100256ed `and eax, 0xf` (83 e0 0f) -> `nop nop nop`, right after Remedy's CPUID query, so the max-leaf/count value is
no longer cut to 4 bits. Any CPU reporting a value >= 0x10 there is affected, not only Ryzen. A decompiled rlmfc must
carry the same fix. Traces from 2026-11-26 onward run with the patched DLL.

## Who talks to Direct3D

- No image imports `d3d8.dll` statically (`tools/pe_survey.py`).
- `e2_d3d8_driver_mfc.dll` is the only user: its `DllMain` (0x10025dc0) does `LoadLibraryA("D3D8.DLL")`,
  `GetProcAddress("Direct3DCreate8")`, enumerates the adapters and runs `new P_D3D(adapter)` (0x124 bytes) per adapter.
- `maxpayne.exe` only checks that DirectX 8 is installed: 0x40b930 does `LoadLibraryA("D3D8.DLL")` + `FreeLibrary`
  and returns a bool. d3d8.dll still ships with Windows 10/11, so this needs no change.
- Input (`DINPUT.dll` in the exe) and sound (`DSOUND.dll` in sndmfc) are separate and out of scope here.

## How the driver is found and registered

1. `e2mfc.dll` `P_Device` constructor reads `E2DRIVERPATH` (default `e2driver`), `FindFirstFileA("*_driver_mfc.dll")`
   and `LoadLibraryA`s every match (also `*_cpu_mfc.dll` for CPU-optimised drivers; none ships). No `GetProcAddress`:
   registration happens in the plugin's `DllMain`.
2. The `P_D3D` constructor (0x100261f0) calls `P_Driver::P_Driver()`, sets its vtable 0x10063a7c, reads caps and
   calls `P_Driver::linkHWAccelerationLevel` (5 sites) and `P_Driver::linkDriver` (0x10026646). Display modes are added
   with `P_DriverCaps::linkMode` / `linkWindowMode`.
3. `P_D3DCPUDriver` registers with `P_CPUDriver::linkCPUDriver(name, CPUDriverID, API_ID)` (0x1000b3cc).

Consequence: a new `e2_d3d11_driver_mfc.dll` dropped into `e2driver/` is picked up next to the original, and the game's
start-up dialog lists both. That gives A/B testing against the original driver for free.

## The interface (RTTI; full tables in `driver_vtables.tsv`, `driver_classes.tsv`)

48 vtables in the driver. Every `P_D3D*` class derives from an e2mfc base class; the driver imports 218 e2mfc symbols
(base ctors/dtors, `P_Material` 27, `P_Statistics` 30, `P_DisplayMode` 17, `P_Buffer` 14, `P_VertexBuffer` 10, ...).
It also reads e2mfc objects' fields directly, so their **memory layouts** are part of the interface.
Across the `P_D3D*` classes the driver implements 259 distinct virtual methods; 125 slots reuse e2mfc's bodies.

| Driver class | Base (e2mfc) | Slots | Role |
|---|---|---|---|
| P_D3D | P_Driver | 43 | device, modes, scene, clear, present, viewport, gamma, textures (maps), render targets, shaders |
| P_D3DCPUDriver | P_CPUDriver | 15 | factory for meshes/buffers/primitives, scene lights |
| P_D3DOutputPrimitive | P_OutputPrimitive | 23 | the draw: `render(std::rv<int> const*)`, VB/IB requests, which D3D pipeline stages are used |
| P_D3DVertexBuffer / P_D3DDDVertexBuffer | P_VertexBuffer / P_DDVertexBuffer | 47 / 57 | vertex data access by element (position, normal, colours, uv 2D/3D/4D, weights, matrix indices) |
| P_D3DDDIndexBuffer | P_DDIndexBuffer | 13 | 16-bit indices |
| P_D3DTriangleMesh / P_D3DSkinMesh | P_TriangleMesh / P_SkinMesh | 12 / 13 | static and skinned meshes (`process`, `preload`) |
| P_D3DTriangleBuffer, P_D3DLineBuffer, P_D3DParticleBuffer | P_*Buffer | 13 / 26 / 11 | CPU-side buffers |
| P_D3DLinePrimitive, P_D3DParticlePrimitive | P_*Primitive | 12 / 12 | lines, particles |
| P_D3DMaterialInfo | P_DeviceMaterialInfo | 8 | material -> per-pass texture stage setup (`D3DPassInfo`, `setTexture`, `validate`) |
| P_D3DVirtualObject | P_DeviceDependentVirtualObject | 7 | per-object lights (`prepare*Light`) |
| P_D3DMap, P_D3DDriverCaps, P_D3DVertexShader, P_D3DPixelShader | P_DriverMap, P_DriverCaps, P_DeviceDependent*Shader | 1 each | textures, caps, shaders |

### P_D3D slots and what e2mfc calls

`P_Driver`'s public non-virtual methods are thin wrappers over the `DRV_*` slots (`tools/driver_wrappers.py`,
disassembly of every `P_Driver::*` export):

| e2mfc wrapper | driver slot |
|---|---|
| beginScene / endScene | 12 DRV_beginScene / 13 DRV_endScene |
| init / deinit | 14 DRV_init / 15 DRV_deinit |
| setFullscreenMode / setWindowMode / restoreDisplayMode | 16 DRV_setFullscreen, 17 DRV_setWindow, 18 DRV_freeMode, 25 DRV_setGamma |
| clearScreen | 19 DRV_clearBuffer |
| getScreenShot / getBackBuffer | 20 DRV_getScreen / 21 DRV_getBackBuffer |
| swapScreen | 22 DRV_swapBuffer |
| setViewport | 23 DRV_setViewport |
| clearTextureMemory, setRenderTarget | 30, 31 |
| validateDriverObjects | 33 DRV_allocateMap, 34 DRV_deallocateMap |

Slots 0-10 are D3D-shaped (`setRenderState(D3DRENDERSTATETYPE, value)`, `setTextureStageState`, `setTransform`,
`validateDevice`, `setVertexShader/PixelShader(handle)`, `apply/resetD3DStateInfo`, `createOutputPrimitive`) and pure
in `P_Driver`. No `P_Driver` wrapper reaches them, and the runtime trace below confirms that only the driver itself
calls slots 1-8: they are its internal API, not part of the contract with e2mfc. A DX11 driver is free to replace them.

## Runtime trace (2026-11-26, `tools/trace_driver.py`, report `tools/trace_report.py`)

Original driver, 70 s session (start-up, menu, start of a new game), breakpoint on every driver-owned virtual method
(259), capped at 300 hits (20,000 for the state setters). Raw data: `out/trace/driver_trace.json`.

- 110 of 259 methods ran; 149 did not (skinned meshes, lines, DRV_getScreen/getBackBuffer, DRV_convertMap,
  DRV_setRenderTarget, DRV_setWindow, resetDriver were among them: no character, save or windowed mode was reached).
- **setRenderState / setTextureStageState / setTransform / setVertexShader / setPixelShader / applyD3DStateInfo /
  resetD3DStateInfo / validateDevice: 100% of the calls come from inside the driver** (20,000 / 20,000 / 20,000 / 300 /
  300 / 300 / 5 / 107). Distinct (state, value) pairs seen: 862 render states, 86 stage states, 4 transforms.
- Called from **e2mfc.dll**: the `DRV_*` slots (scene, clear, present, viewport, fill mode, gamma, init/deinit,
  fullscreen, texture memory and maps), `createOutputPrimitive`, `getAPI_ID`, every `P_D3DCPUDriver` factory,
  `P_D3DOutputPrimitive::render/containsData/recycle*`, `P_D3DMaterialInfo::validate/convertToDeviceDependentFormat/
  deleteDeviceDependentData`, `P_D3DVirtualObject::prepareProcess`, `P_D3DTriangleMesh::process`, buffer accessors.
- Called from **maxpayne.exe** directly (not only through e2mfc): `P_D3DVertexBuffer::setPosition / setVertexNormal /
  setTextureCoordinate2D`, `P_D3DTriangleBuffer::setVertexIndices`, `P_D3D::getAPI_ID`. The game fills dynamic geometry
  itself through the abstract buffer interface, so those classes must keep their exact vtable layout too.
- The driver DLL is loaded twice at start-up (start-up dialog enumeration, then the game), `DRV_init`/`DRV_deinit` x4.
- Texture upload goes through `DRV_createDriverMap` -> `DRV_allocateMap` -> `DRV_unconvertMap` (143 each);
  `DRV_convertMap` (readback) did not run.

Contract for a replacement driver, in short: the 26 `DRV_*` + `createOutputPrimitive` + `getAPI_ID` slots of `P_D3D`,
the `P_D3DCPUDriver` factory, and the virtual interfaces of the objects it creates (buffers, meshes, primitives,
material info, virtual objects, maps). Slots 0-8 of `P_D3D` must exist (vtable layout) but their meaning is ours.

### Second trace: in-level session (147 s, `out/trace2/driver_trace.json`)

Gameplay with enemies, bullet time, F5 save and reload. 127 of 259 methods ran (all of trace 1 plus 17 new);
132 never ran in either session.

- New: skinned meshes (`createSkinMesh`, `P_D3DSkinMesh::process/preload`), particles (`setParticleData`,
  `P_D3DParticlePrimitive::process`), point lights (`prepareScenePointLight`, `P_D3DVirtualObject::preparePointLight`),
  `DRV_getScreen` x2 (F5 save thumbnail), `P_D3DTriangleMesh::preload` (also from the exe).
- maxpayne.exe additionally writes `setWeight`, `setMatrixIndex`, `setAlpha` into vertex buffers (skinning data).
- Slots 1-8 of `P_D3D` again: every call from inside the driver (cap reached; callers after the cap are not seen).
- Never ran in either session, so lowest priority (stub loudly first): vertex/pixel shaders (`DRV_createVertexShader`,
  `DRV_createPixelShader`, the shader classes), lines (`P_D3DLineBuffer`, `P_D3DLinePrimitive`, `createLine*`),
  directional and spot lights, `DRV_getBackBuffer`, `DRV_convertMap`, `DRV_setRenderTarget`, `DRV_setWindow`,
  `resetDriver`, `createDuplicate` of every primitive, the `P_D3DDDVertexBuffer` element accessors, the 3D/4D texture
  coordinate, fog, specular and vertex-shader-vector accessors of `P_D3DVertexBuffer`.
- Not covered by either session: windowed mode, level change, Parts II and III, the end credits.

### Third trace: long session with the CPUID fix (320 s, `out/trace3/driver_trace.json`)

Patched rlmfc.dll, tracer with the stale-int3 fix: 0 crashes, 0 unhandled exceptions. 133 methods ran; all three
traces together cover **135 of 259**.

- New: spot lights (`prepareSceneSpotLight`, `P_D3DVirtualObject::prepareSpotLight`); maxpayne.exe also *reads* vertex
  buffers (`getVertexNormal`, `P_D3DTriangleBuffer::getVertexIndex`); two more buffer slots (3, 5) of
  `P_D3DVertexBuffer` / `P_D3DTriangleBuffer`.
- `P_D3D` slots 1-8: again only called from inside the driver. `DRV_getScreen` x3 (saves), skinned meshes x7.
- Still never seen in any trace: shaders, lines, directional lights, `DRV_getBackBuffer`, `DRV_convertMap`,
  `DRV_setRenderTarget`, `DRV_setWindow`, `resetDriver`.

### What this means for the DX11 driver

Minimum to run the game as traced: 135 methods. Implement those first; give the other 124 a body that logs and
returns a safe value, so a path we have not seen shows up at once instead of crashing.

## What a D3D11 driver has to provide

1. **ABI compatibility with MSVC 6 binaries.** 32-bit, `__thiscall`, MSVC vtable layout, MSVC name mangling for the
   imported e2mfc symbols, allocation via the same `MSVCRT.dll` `operator new/delete` (e2mfc may delete objects the
   driver created), MSVC6 STL types in signatures (`std::rv<int>`, from MSVCP60) reproduced by layout. Modern MSVC or
   clang-cl targeting x86 can do this with hand-written headers and an import library made from e2mfc's exports.
2. **Headers for the e2mfc base classes** with exact sizes and field offsets: P_Driver, P_DriverCaps, P_DisplayMode,
   P_CPUDriver, P_Buffer, P_VertexBuffer, P_DDVertexBuffer, P_DDIndexBuffer, P_Primitive, P_TriangleMeshBase,
   P_TriangleMesh, P_SkinMesh, P_OutputPrimitive, P_Material, P_MaterialInfo, P_Map, P_VertexFormat, P_TextureFormat,
   lights, P_Statistics. This is the main RE job, and it is needed for the e2mfc decompilation anyway.
3. **Fixed-function emulation in HLSL.** The game uses only D3D8 fixed function (reference trace: FVFs 0x12, 0x112,
   0x142, 0x152, 0x212; DrawIndexedPrimitive TRIANGLELIST; texture stage ops DISABLE/SELECTARG1/MODULATE/ADDSMOOTH(7)/
   BLENDTEXTUREALPHA(13); alpha test; vertex fog; D3D lights and materials; texture transforms incl. PROJECTED; 2 stages).
   D3D11 has no fixed function: we need shader permutations keyed by state, plus blend/depth/raster/sampler state objects.
   The reference repo's `host/ffp.c` + `host/sm1.c` is a good spec of that subset (read, don't copy: no licence).
4. **Textures:** A8R8G8B8 / X8R8G8B8 (-> DXGI B8G8R8A8 / B8G8R8X8), mip chains built by D3DX box filter in the
   original (`DRV_convertMap`), lockable readback for `DRV_getScreen` / `DRV_getBackBuffer` (save thumbnails, screenshots).
5. **Device and present:** windowed and fullscreen modes enumerated through DXGI and reported with `linkMode`; gamma ramp
   (`DRV_setGamma`, set once at boot with a non-identity ramp) as a final pass or DXGI gamma; vsync interval 1.
6. **Dynamic VB/IB:** the original uses DEFAULT pool WRITEONLY/DYNAMIC buffers with DISCARD locks, 16-bit indices,
   ~130 draws / ~8,400 triangles per frame: trivial for D3D11 (`MAP_WRITE_DISCARD` or a ring buffer).
7. Paths present in the driver but not seen at runtime in the reference trace (vertex shaders through static D3DX,
   skinning via INDEXEDVERTEXBLEND, N-patches, DXT, cube/volume textures, render to texture): stub loudly first,
   implement only if a level hits them.

## Recommended order

1. Runtime check: DONE (two traces above: menu/start and in-level with save).
2. Reconstruct the e2mfc base-class headers listed in step 2 (Ghidra, starting from the reference repo's names).
3. Minimal DX11 driver: registers itself, opens a window/swap chain, clears and presents (menu background colour).
4. Textures + 2D (menus, comics), then 3D meshes with the FFP shaders, then lights/fog/alpha, then readback and gamma.
5. Compare frame by frame against the original driver (both appear in the start-up dialog).

## Tools

- `tools/pe_survey.py <game dir>`: imports, exports, hint strings -> `out/survey/`.
- `tools/rtti_vtables.py <image> <out.tsv> --hier <classes.tsv>`: RTTI classes, vtables, named slots.
- `tools/xrefs.py <image> <addr> [--dis N]`: direct call/jmp and dword references, with context.
- `tools/driver_calls.py`: first try at finding P_Driver slot calls through `m_initializedDriver` (found none:
  e2mfc calls go through `this` in the wrappers instead).
