# e2_d3d11_driver_mfc.dll: Direct3D 11 render driver

Source: `src/e2_d3d11_driver/driver.cpp` (+ generated `caps_snapshot.h`). Build: `tools\build_driver.bat`
(needs `python tools/make_import_lib.py "<game dir>" e2mfc.dll` once). Output: `out/build/driver/e2_d3d11_driver_mfc.dll`.
Install: copy it into `<game>\e2driver\` next to the original; remove it to go back. Log: `<game>\e2driver\e2_d3d11.log`.

## How it plugs in

Same sequence as the original driver (DllMain 0x10025dc0, P_D3D ctor 0x100261f0):
`DllMain` -> `new P_D3D11(0)` -> P_Driver() base ctor (e2mfc) -> caps (`P_DriverCaps` + display modes via
`linkMode` / `linkWindowMode`, and per mode `linkZBufferFormat`, `addMultiSampleMode`, `linkTextureFormat`,
`setRenderTargetFormat`, `setBump/CubeMap/VolumeMapSupport`, `addRefreshRate`) -> `linkHWAccelerationLevel`
("D3D11 HAL HW T&L", level 4) -> `linkDriver("DX11 Direct3D", "(DX11) <GPU>", "d3d11.dll", ...)`. The prefix is
deliberate: the start-up dialog's list is narrow and cut a "(Direct3D 11)" suffix off (both entries looked the same).
`getAPI_ID` returns 3, so e2mfc does not pair it with the original's D3D8 CPU driver (API 1); it takes the reference
CPU driver (API 0).

Everything links against e2mfc.dll by the original mangled names (import library from its export table): the
generated header's signatures, access levels and class/struct keys match e2mfc exactly (28 imports resolved).

## Status (2026-11-26, milestone 1)

- Loads, registers 24 fullscreen modes + the window mode, appears as a second driver; the game keeps running with
  the original driver selected. e2mfc probes it at start-up: DRV_init -> D3D11CreateDevice OK (feature level 11_0)
  -> DRV_deinit.
- Implemented: device, swap chain on the game window (P_Driver +0xa0; fullscreen as a borderless window over the
  monitor), DRV_clearBuffer (G_Color = 3 bytes B,G,R; modes 1 z, 2 colour, 3 all), DRV_setViewport, present.
- Stubs (log once): textures (allocate/unconvert map), materials, output primitives (no drawing yet), readback,
  gamma, render targets, slots 0-8.

## Bridges (to be replaced by ports of the original code)

- ~~`caps_snapshot.h`~~ REPLACED 2026-11-27 by the port of the caps builder (caps.h, see "Driver caps"); the
  snapshot stays as the reference the port is checked against.
- Lesson: P_DriverCaps embeds the window P_DisplayMode at +0x7f..+0x135 and the mode vector at +0x13c; copying the
  captured bytes over them planted the original process's heap pointers and crashed e2mfc (0x10030a0e).

## Why it is not in the start-up dialog yet (2026-11-26)

Registered drivers on this machine (logged from DRV_init through P_Device::getFirstDriver/getNextDriver):
`(DX11) NVIDIA GeForce RTX 4070 Ti` (ours), `NVIDIA GeForce RTX 4070 Ti` DX8 Onboard (id 1) and the same DX8 External
(id 2): the original registers one driver per D3D8 adapter, i.e. per monitor (two monitors here), so the dialog shows
the original twice with the same name. The dialog's filter is MaxPayne.exe 0x406a80, per driver:
1. a HW acceleration level with id 3 or 4 whose caps have +0x69 and +0x6a set;
2. a CPU driver with the same API_ID as the driver (or API 0) **and a non-zero CPUDriverID** (P_CPUDriver +4)
   unless the developer flag at 0x8a648a is set; level 4 entries need CPUDriverID 1 (0x406b61..0x406bc4);
3. display modes of at least 640x480 that support 32-bit textures.
Correction after testing: step 1 needs a level with id **3** (flag [ebp-0x11], exe 0x406b20); level 4 only adds the
T&L entry. The driver now links level 3 "D3D11 HAL" and level 4 "D3D11 HAL HW T&L", each with its own caps object
(byte +4 hardware, +5 HW T&L, +6 pure). First version failed 1 (level 4 only) and 2: API 3 had no CPU driver, and the reference CPU driver (API 0) has id 0. The original passes with its
own P_D3DCPUDriver (API 1, id 1, registered by its DllMain via P_CPUDriver::linkCPUDriver).
The registry "Driver" value is compared with the driver description (P_Driver +0x70, exe 0x40dc92).

Verified 2026-11-26 with `tools/read_dialog.py` (reads the start-up dialog's controls, read-only): "Display Adapter"
combo = `(DX11) NVIDIA GeForce RTX 4070 Ti`, `NVIDIA GeForce RTX 4070 Ti`, `NVIDIA GeForce RTX 4070 Ti`; our levels show
as "D3D Software T&L" (level 3) and "D3D Hardware T&L" (level 4) in the "Acceleration" combo.
`tools/bp_trace.py` (registers at chosen exe addresses) confirmed each check of the filter 0x406a80 for our driver.

## First run with the DX11 driver selected (2026-11-26)

Probe of levels 0..2 (DRV_init/deinit), then DRV_init(2) + DRV_setFullscreen 2560x1440: swap chain created on the
game window. Then the intro video plays (not through the driver) and the game stops right after it; the log's last
engine calls are DRV_allocateMap, P_D3D11MaterialInfo::validate, convertToDeviceDependentFormat,
**P_OutputPrimitive::requestIndices -> nullptr**, DRV_unconvertMap, then DRV_freeMode + DRV_deinit (orderly
shutdown after the failure). No Present happened. The reference CPU driver's meshes ask the output primitive for an
index buffer and get none: the next piece of work is the output primitive's P_DDVertexBuffer / P_DDIndexBuffer
(CPU memory the engine fills) and P_OutputPrimitive::render drawing them.
Selecting the driver stores `Driver = (DX11) NVIDIA GeForce RTX 4070 Ti` in HKCU\Software\Remedy Entertainment\
Max Payne\Video Settings; choose an original entry in the dialog to play normally.

## Milestone 2: geometry on screen (2026-11-26)

`src/e2_d3d11_driver/buffers.h`: P_D3D11DDVertexBuffer / P_D3D11DDIndexBuffer / P_D3D11OutputPrimitive with the
original's field layout (static_asserts on +0x2e data, +0x36 stride, +0x3e texture sets, output primitive +0x14/+0x1c),
vertex layout ported from the original's allocate (0x1001cf40), buffer reuse by capacity + format like
requestVertices/requestIndices (0x100182d0 / 0x10018370), material -> vertex format from 0x10018140, draw like
0x100170e0 (indexed triangle list, triangles = indices / 3; clipper vertices as a plain list).
`render.h`: one D3D11 pipeline for pre-transformed XYZRHW vertices + diffuse colour, dynamic VB/IB, depth test.

P_Buffer's unnamed slots, from e2mfc's callers and the original's `ret N`: 2 allocate(count, &format),
3 reallocateKeep(new, old, &format), 4 deallocate(), 5 copyFrom(&source, count), 9 deallocDeviceDependent (protected).
~P_VertexBuffer / ~P_DDVertexBuffer / ~P_DDIndexBuffer are inline (not exported): the driver defines them.

Result: the game runs on the DX11 driver without crashing (16 draws a frame in the main menu, 60 s test). The
reference CPU driver hands over pre-transformed vertices (format 0x8000010: XYZRHW). Wireframe capture of the main
menu (`E2_D3D11_DEBUG=wire`, `E2_D3D11_SHOTS=2000` -> `e2driver\frame_2000.bmp`): 6 background tiles of 1016x762,
the column of menu text quads, the bottom text line, all in the right places. Without textures the surfaces with
no diffuse colour are white and the textured ones (diffuse 0) black.

Bug found on the way: a flip-model swap chain unbinds the back buffer at every Present; the render target must be
bound again before drawing (clears worked, draws went nowhere).

Debug switches (environment, read once): `E2_D3D11_SHOTS=n,m,...` saves those frames as BMP next to the driver;
`E2_D3D11_DEBUG=wire` draws edges, one colour per draw. The first 12 draws are dumped to the log.

## Milestone 3: textures (2026-11-27)

Result: the main menu renders correctly (logo, background art, menu items, help line, mouse cursor), 135
textures created; capture `out/frames/tex_frame_2000.png`.

- P_Map: +4 driver map, +0x70 mip levels, +0x74 width, +0x78 height, +0x8c kind (0/5 2D, 1/2 bump, 3 cube,
  4 volume), +0x90 state (2/3 render target), +0xb4 optional mip callback. G_Image: +5 pixels (A8R8G8B8),
  +0x11 DDS data, +0x19 width, +0x1d height.
- Driver map (P_D3D11Map, `buffers.h`): P_DriverMap with e2mfc's chosen P_TextureFormat at +4, our texture from
  +0x30 (the original's IDirect3DTexture8* slot; original P_D3DMap = 0x38 bytes, DRV_createDriverMap 0x10006c60).
- DRV_allocateMap (original 0x100019a1 -> 0x1002e200 -> 0x1002e7c0): texture of map size, image scaled to it
  (bilinear here, D3DXLoadSurfaceFromMemory filter there), mips by 2x2 box (D3DXFilterTexture BOX). All textures
  are B8G8R8A8 (the A8R8G8B8 byte order) whatever format e2mfc chose; the return value keeps the original's
  memory accounting (bytes per pixel of the chosen format x w x h, x4/3 with mips).
- DRV_unconvertMap (0x1002db00): e2mfc's P_Driver::convertTexture to A8R8G8B8, then UpdateSubresource.
- DRV_deallocateMap releases the texture. Not done: readback (DRV_convertMap), render-target, bump, cube, volume.
- Draw state BRIDGE (until the material passes are ported, setupPass 0x100175c0 + P_D3DMaterialInfo):
  stage 0 = material texture 0 (P_PrimitiveInstance +0xc = P_Material); texture only when the vertices have no
  colour or a black one, texture x diffuse otherwise; alpha blending when P_Material::isBlendingEnabled.
- XYZRHW positions get +0.5 px: D3D8 samples pixel centres at integer coordinates, D3D11 at halves.

## CPU driver (2026-11-26)

`P_D3D11CPUDriver` registers with `linkCPUDriver("D3D11", 1, 3)` + `initialize()` like the original's
P_D3DCPUDriver. BRIDGE: every factory forwards to e2mfc's reference CPU driver. CPU drivers seen at DRV_init:
Reference (id 0, api 0), D3D11 (id 1, api 3, ours), D3D8 (id 1, api 1). Note: linkCPUDriver with id 1 also sets
P_CPUDriver::m_D3D8CPUDriver; the original driver loads after ours and sets it back to its own.

## Milestone 4: materials, first level in game (2026-11-27)

Result: main menu and the first level render on DX11 (resume game -> the alley, Max, van, lightmapped walls, HUD,
subtitles), 60 s without crashes, ~330 textures. Captures `out/frames/stub_frame_2200.png` (menu) and
`stub_frame_5500.png` (in game). Not drawn yet: particles and lines (stubs below).

Material layer word (e2mfc normalises the material into up to N of these, then calls the driver material's
`validate(P_LayerArray*)`, layers at +4..+8; validate flow e2mfc 0x10029160, then convertToDeviceDependentFormat):
- bits 0-2 texture index, 3-5 UV set, 0x8000 texture layer;
- 0x60000 diffuse COPY / MUL / ADD, 0x180000 specular COPY / ADD;
- 0xe00000 blend: 0 COPY, 0x200000 ADD, 0x400000 MUL, 0x600000 VERTEX_ALPHA, 0x800000 TEXTURE_ALPHA,
  0xa00000 VERTEX_AND_TEXTURE_ALPHA; 0x7000000 filter.

P_MaterialInfo (driver material, base part filled by e2mfc): +0x20 pass count, +0x24 vertex flags (0x1000|0x4000
diffuse, 0x2000 specular, 0x8000 fog), +0x28 texture-coordinate source per UV set (3 bits each), +0x2c transform /
projection, +0x34 fogging, +0x35 alpha test, +0x36 opaque, +0x37 blending, +0x38 fog layer, +0x44 state.
Lesson: +0x28 / +0x2c are e2mfc's; zeroing them in validate flattened every UV set (black / smeared textures).

`P_D3D11MaterialInfo::validate` keeps up to 4 layers (log "material with more than 4 layers" when there are more),
one pass. The pixel shader (`render.h`) runs the layer chain like the fixed-function stages: samples t0..t3 up front
(outside branches, for valid gradients), first layer sets colour and alpha by its diffuse / specular mode, later
layers combine by COPY / ADD / MUL / lerp by vertex alpha / texture alpha / both, then the alpha test (discard).
Frame-buffer blend from layer 0's blend when info +0x37; depth mode and alpha reference from the material.

### e2mfc's "D3D CPU driver" role

`P_CPUDriver::m_D3D8CPUDriver` (protected static of e2mfc) names the CPU driver e2mfc uses for scene lights
(prepareProcessScene) and as owner of line objects and particle systems. The original driver loads after ours and
sets it to its own; with our driver rendering, its prepareScenePointLight (driver 0x1000bb06) crashes because its
D3D8 device does not exist. So DRV_init takes the role for our CPU driver and DRV_deinit gives it back.

e2mfc's reference CPU driver is NOT complete: createParticlePrimitive returns null and createLinePrimitive calls the
D3D CPU driver back. Forwarding those to the original CPU driver crashed too (driver 0x10014cf8: its objects need
its device). `particles.h`: our own P_D3D11LinePrimitive / P_D3D11ParticlePrimitive / P_D3D11LineBuffer /
P_D3D11ParticleBuffer, STUBS: buffers keep what the engine writes (lines fully, particle data not mapped yet),
process() emits nothing. P_ParticlePrimitive's methods touch fields up to +0x48 (reference matrix at +0x14), so the
subclass keeps that room. ~P_LineBuffer / ~P_ParticleBuffer are inline (defined by the driver).

## Milestone 5: particles (2026-11-27)

Result: the snow in the main menu and in the first level is drawn (`out/frames/part_frame_5500.png`), 60 s in game
without crashes.

Port of the original's P_D3DParticleBuffer / P_D3DParticlePrimitive (`particles.h`):
- particle record 0x2c bytes (P_D3DParticleBuffer +0x2c): position +0, rotation +0xc, width +0x10, height +0x14,
  D3DCOLOR +0x18, uv0 +0x1c, uv1 +0x24. setParticleData (0x10018ca0) maps the engine's ParticleData dwords
  [0..2] position, [3] width, [4] height, [5..8] uv0/uv1, [9] colour, [10] rotation.
- P_ParticlePrimitive (e2mfc): reference matrix (4x3) at +0x14, particle buffer at +0x44, size 0x48.
- process (0x10019400) + quad builder (0x10019a80): R = camera object-to-world rotation (P_BaseObject +0x5c) x
  object world-to-object rotation (+0x8c) x inverse(reference rotation); corner (+-w/2, +-h/2) rotated by the
  particle's angle, mapped by R, added to the particle position, then through the reference matrix. Corners
  (-w,+h) (+w,+h) (+w,-h) (-w,-h) with uv (u0,v0) (u1,v0) (u1,v1) (u0,v1); triangles 0,1,2 / 0,2,3 (index
  buffer 0x10018f30). Normal: towards the camera (the original uses its virtual object's object-space eye
  position, +0x14; here it is the camera's translation P_BaseObject +0x80 through the object's world-to-object
  matrix +0x8c / +0xb0).
- BRIDGE: the original handed the quads to D3D8 for transform / lighting / fog; here they fill a triangle mesh of
  e2mfc's reference CPU driver (vertex format position + normal + diffuse + one 2D set) whose process() does the
  same software pipeline as for every other mesh into our output primitive (P_TriangleMesh::allocate is
  (triangles, vertices), e2mfc 0x10044ea0).

Lines: STUBS still. Only P_Scene::drawLine uses them (e2mfc P_2DLineObject / P_3DLineObject), the exe imports
only the 3D drawLine overloads and none of the three runtime traces (320 s of play) called them: debug drawing.
The original draws them as a D3D line list of object-space vertices (process 0x10012c90, output primitive type 1).

## Milestone 6: the CPU driver's T&L side, on the GPU (2026-11-27)

Result: e2mfc's reference CPU driver is no longer used for anything. Menu and first level render through our own
virtual objects, meshes, skin meshes, particles and scene lights, transformed / skinned / lit / fogged on the GPU
by a vertex shader that implements D3D8's fixed-function pipeline (`render.h` vs_ffp). 70 s in game, no crash;
captures `out/frames/tnl_menu.png`, `tnl2_frame_4000.png`, `tnl2_frame_7000.png`. Usage counters in the log
(`ffp stats`) over that run: ~70% of draws lit, ~90% fogged, skinned characters, generated texture coordinates
(texture pipeline), depth-sorted transparent triangles and particle systems all exercised.

The original never used the reference CPU driver either: 0x10014ca0 only chooses between D3D8 hardware and D3D8
software vertex processing, the vertices always go through D3D8's pipeline. So the port follows the D3D path:

- `tnl.h`
  - P_D3D11VirtualObject = P_D3DVirtualObject (0x34 bytes): prepareProcess 0x100235e0 (camera position and view
    direction in object space at +0x14 / +8, used for sort keys and particle normals; gathers the object's lights
    through P_VirtualLight::prepareProcess(P_VirtualObject*), vtable +0x60, and sorts them by intensity),
    prepareDirectional/Point/SpotLight 0x10023cb0 / 0x10023ec0 / 0x10024270 (intensity = |colour| x attenuation at
    the object's distance x spot cone, / 255). createDeviceDependentBaseObject returns null like 0x1000b4e0.
  - scene lights (P_D3DCPUDriver::prepareScene*Light 0x1000b620 / 0x1000b990 / 0x1000bba0): D3DLIGHT8 by the
    light's scene index. P_VirtualLight +0x110 scene index, +0x118 diffuse, +0x128 specular (0..255), +0x13c
    direction (directional / spot, through the light's object-to-world) or range (point), +0x154 spot range,
    +0x158 / +0x15c spot theta / phi; attenuation from P_PointLight / P_SpotLight::getAttenuation.
  - P_D3D11VertexBuffer / P_D3D11TriangleBuffer = P_D3DVertexBuffer / P_D3DTriangleBuffer: same setter semantics
    (P_Buffer +0x14 change bits 0x10 position, 0x20 normal, 0x40 diffuse, 0x80 specular, 0xf texture, 0x700 blend;
    the weight dword keeps the matrix index in its low byte, 0x10009af0). Data kept as FFPVertex records and copied
    to a static GPU buffer when changed.
  - P_D3D11TriangleMesh / P_D3D11SkinMesh: process = 0x1001c9f0 / 0x1001b290 (`ffp_hand_over` in tnl_render.h);
    createDuplicate = new mesh of the same format + P_TriangleMeshBase::duplicate.
- `tnl_render.h`: P_D3D11OutputPrimitive::renderFFP = 0x10015ef0 + the T&L half of setupPass 0x100175c0:
  world = P_BaseObject +0x5c, view = DRV_setViewMatrix, projection = P_Camera +0x114 with
  P_Material::getDetailOffset taken off _43; skinning = bone (P_VirtualObject +0x128 vector) x world per blend matrix
  (indexed vertex blending, matrices per vertex = format bits 8-10); lights = the object's first
  min(count, P_VirtualLight::getMaximumLightsPerObject, 8); ambient = scene +0x54; material colours / 255 with the
  colour sources of P_Material::getLightingColorSource (bits 0-1 ambient, 2-3 diffuse, 4-5 specular, 6-7 emissive;
  0 material, 1 diffuse, 2 specular); vertex fog from P_Material::getFogSource (2 linear, 3 exp, 4 exp2) with
  scene +0x64 / +0x68 / +0x6c start / end / density; texture coordinates per slot from validate 0x10004750
  (source 3 camera-space position, 4 normal, 5 reflection; transform COUNT2 for source 1, COUNT3 for 2..5,
  projected flag; matrix P_PrimitiveInstance::getTextureMatrix of the slot's texture).
  The scene of a virtual object is its vtable slot 1, its camera scene +0x38.
- setD3DProcessing 0x10015c20 and its queries are ported literally (flag byte +0x22, skinning matrices +0x23).
- Sorted rendering: render(rv<int>*) gets the triangle numbers to draw in order (bit 31 = a clipper triangle);
  sort keys 0x10014a20 / particle keys in 0x10019a80 (P_SortBuffer::addEntry(key, object, instance, triangle)).
- Particles (particles.h) now take this path too, as in the original (object-space quads, world matrix, normals
  -(centre - eye) with the virtual object's eye).
- Fixed on the way: culling (P_OutputPrimitive +0xc: 0 none, 1 D3DCULL_CCW = D3D11 back, 2 D3DCULL_CW = front) and
  the fog blend (D3D's FOGENABLE: material fogging + runtime fog; black fog for additive, white for multiplicative
  passes, else the material's fog colour) apply to both paths. Lesson: a D3D11.0 constant buffer cannot be updated
  with a D3D11_BOX (the bone buffer stayed zero: every vertex at the origin, black frames).

Not ported (logged once when hit): user clip planes (objects with P_BaseObject +0xe2 bits, planes at camera
+0x338, D3DRS_CLIPPLANEENABLE), N-patch tessellation (P_Material::getTesselation > 1), material vertex / pixel
shaders (never used in the traces), lines (debug only).

## Bug: the original driver crashed with ours installed (fixed 2026-11-27)

With the original D3D8 driver selected the game stopped in engineInit ("Standard C++ exception in engineInit:
Access violation - no RTTI data!"). MaxPayne.exe chooses the CPU driver as the FIRST one whose CPUDriverID equals
the registry's "CPU Driver" (exe 0x40dbb8, no API check), and ours (id 1) links before the original's (id 1)
because e2driver DLLs load in name order. So the original D3D8 driver was running with our CPU driver's objects
(present since milestone 2, unnoticed because the original was not run again). Fix: when e2mfc's
P_Driver::m_initializedDriver is not ours, every P_D3D11CPUDriver call is forwarded to the original's CPU driver.
Verified: the original driver starts and plays again with ours installed.

Comparison tool: `tools/capture_screen.py` (desktop BitBlt at given times; only while nobody else uses the PC:
it captures whatever is on screen). Original-driver captures of the first level: `out/compare/orig_*s.png`.

## Bug: letterboxed scenes were black (fixed 2026-11-27)

Reported by the user on the tutorial intro (cinema bars). DRV_clearBuffer ignored its rectangle and cleared the
whole target; the engine clears the bars (mode 2, rects 0,0-2560,180 and 0,1260-2560,1440 at 2560x1440) AFTER
drawing the 3D view, and z-only rectangles (mode 1, e.g. 1205,546-1376,615) before 3D overlays, so the scene was
wiped. The original (0x100299c0) first sets the viewport to the rectangle through its own DRV_setViewport and then
calls D3D8 Clear with that one rectangle (mode 1 -> ZBUFFER, 2 -> TARGET, 3 -> both + stencil when the depth
format has one). Ported: Renderer::clearRect clears whole views directly and draws a depth-1 triangle into the
rectangle otherwise (colour and / or depth). Captures: `out/frames/lb_frame_1000.png`, `lb_frame_2000.png`.
(The black frames seen earlier around frame 2200 were this bug, not loading.)

## Driver caps: port of the original builder (2026-11-27)

`caps.h` ports driver 0x10026b30 (D3DCAPS8 -> P_DriverCaps: the whole D3DCAPS8 kept at +0x16c, then every flag /
limit byte e2mfc reads, bit by bit from the disassembly) and its per-mode helpers 0x1002aad0 (z formats D24S8,
D32, D24X8, D24X4S4, D16, D15S1, D16_LOCKABLE: CheckDeviceFormat DEPTHSTENCIL + CheckDepthStencilMatch),
0x1002acd0 (multisample types 2..16), 0x1002a680 (render target: first of R8G8B8..X4R4G4B4 + first matching
depth format), 0x1002aff0 (bump: V8U8 or V16U16 and caps +0x1a / +0x1b), 0x1002b110 / 0x1002b140 (cube / volume),
0x1002b280 (19 candidate texture formats; preferred indexes +0xa5..+0xaa via 0x1002b170 "bpp, closest alpha bits";
compressed +0xab..+0xad with flags 0x102 / 0x202 / 0x402; bump +0xae..+0xb6 and their fallbacks, flags 0x20 /
0x40 / 0x80 at +0xa1) and the original's format tables (getRed/Green/Blue/AlphaMask, getBitsPerPixel,
getZMask / getStencilMask).
The D3D8 questions go to a CapsSource:
- D3D11Source (default): the D3DCAPS8 a feature level 11 GPU reports through D3D8 (captured with the debug source,
  identical on FL11 hardware), texture size from the feature level, the texture / depth / render-target formats
  our renderer handles (every format convertTexture turns into A8R8G8B8), MSAA 2 / 4 / 8 (FL11 guarantees; the
  caps are built in DllMain, where no device can be created). Notes: 8 simultaneous textures (shader: 4 working
  layers, logged beyond), VS 1.1 / PS 1.4 (material shaders not implemented, never created by the game),
  MaxVertexBlendMatrixIndex 0 like the HAL; 8 user clip planes (vs_ffp now has 8).
- D3D8Source (E2_D3D11_CAPS=d3d8): Windows' d3d8.dll.
Verification (log "caps port vs original snapshot"): with either source the result equals the bytes captured from
the original driver except 4 padding bytes (+0x22/+0x23/+0x4a/+0x4b: 0xbaad heap filler in the original); window
mode and first fullscreen mode: same 13 texture formats, same preferred / compressed / bump indexes and flags.
The tutorial renders as before (`out/frames/caps_frame_3000.png`). The start-up dialog did not open in this test
(the game went straight in: a saved option?), so the dialog listing was not re-read; the caps bytes it filters on
are the original's.
Lesson: P_DriverCaps::linkMode grows the mode vector, so a pointer to an earlier mode goes stale.

## Texture filtering (2026-11-27)

Each texture layer carries its FILTER_MODE in bits 0x7000000 (e2mfc fills it from P_Material's default filter,
i.e. the Advanced Settings "Filtering Mode"). The original turns it into the stage's MAG / MIN / MIP filters
(0x10003350; D3D8 1 point, 2 linear, 3 anisotropic, MAXANISOTROPY never set = 1): 1 point / none, 2 point / point,
3 point / linear, 4 linear / none, 5 linear / point (bilinear), 6 linear / linear (trilinear), 7 anisotropic /
linear; and setupPass sets MIPMAPLODBIAS from P_Map +0xa8 when RasterCaps has MIPMAPLODBIAS. Ported: one D3D11
sampler per (mode, bias) (cache in Renderer::sampler; "no mips" = MaxLOD 0), one per texture slot (s0..s3 in the
material shader). Before, every texture was sampled trilinear. In the tutorial: modes 1 (2D screens / text),
4, 5 and 6; bias 0 everywhere. A layer without a mode keeps the trilinear default (logged; not seen).

## User play session (2026-11-27)

The user played later levels on the DX11 driver (~150 000 frames, "butter smooth"): no crash, none of the
not-ported paths logged (render targets, convertMap, bump / cube / volume textures, material shaders, clip planes,
lines, chains over 4 working layers); texture coordinate generation used much more than in the tutorial
(669 000 draws); getScreen once (a save thumbnail).
Bug reported: the shotgun's muzzle flash stayed on screen for a few seconds after it ended. Cause: e2mfc recycles
every output primitive after the frame (P_OutputPrimitive::recycle 0x10040f70 -> recycleIndices /
recycleVertices / recycleClipperVertices), which empties the original's; ours kept its T&L source, so an object
whose next process() handed nothing over (a particle system out of particles) was drawn again from the old
vertices. Fixed: recycleVertices also drops the T&L source. Confirmed by the user in game.

## Texture addressing (2026-11-27)

validate 0x10004750 gives each texture stage ADDRESS 1 (WRAP), or 3 (CLAMP) when the layer has bit 0x20000000 and
the caps allow clamping (+0x7e); the pass apply sets it on ADDRESSU, ADDRESSV and ADDRESSW. Ported in the sampler
key (Renderer::sampler: filter mode | clamp << 3, LOD bias). In the tutorial both are used (clamp with filter modes
4 and 5). Before, every texture wrapped.

## Multisampling (2026-11-27)

The original passes MultiSampleType = P_Driver +0x28 (2..16, anything else = none; 0x100255b0) in its
D3DPRESENT_PARAMETERS (setFullscreen 0x10029210, setWindow 0x10028d60). The game takes it from
HKCU\...\Max Payne\Advanced Settings "Antialiasing" (the start-up dialog's Antialiasing combo; the user has 4).
Ported: with 2..16 (and supported by CheckMultisampleQualityLevels, else off with a log line) the game draws into a
multisampled B8G8R8A8 colour target + multisampled D24S8 depth; DRV_swapBuffer and DRV_getBackBuffer resolve it
into the frame texture (ResolveSubresource) before gamma / KeepAspect / the front copy. Log: "multisampling x4".
Note: until now the driver ignored it, so earlier captures were without antialiasing.

## Present, gamma and readback (2026-11-27)

The game now always draws into its own frame texture at its resolution (`m_frameTex`, D3D8's back buffer); at
DRV_swapBuffer the driver copies it to `m_frontTex` (D3D8's front buffer) and composes it into the swap chain's
back buffer (`Renderer::compose`: 1:1 point copy, or the optional KeepAspect rectangle), through the gamma ramp.

- Gamma (original DRV_setGamma 0x10029890): when caps +8 is set, ramp[i] = round(pow(i / 255, 1 / gamma) x 255) << 8
  on R, G and B (constants 1/255, 1.0, 255.0), gamma = P_Driver +0x9c (P_Driver::setGamma). Here: the same curve
  in the compose shader, quantised to 8 bits, fullscreen only (D3D8 ignores SetGammaRamp in a window). The user's
  registry "Gamma" 2999 gives gamma 1.04 -> exponent 0.962.
- DRV_getScreen (0x10029d20, GetFrontBuffer into an A8R8G8B8 surface, rows copied from the rectangle's top-left
  into the G_Image: +5 pixels, +0x19 width, +0x1d height) reads `m_frontTex`; DRV_getBackBuffer (0x1002a100,
  back buffer through P_Driver::convertTexture) reads `m_frameTex`; alpha forced to 255. Both are the game's
  picture without the KeepAspect bars.
- Callers in the exe: P_Driver::saveScreenShot(name) (0x40e8e8, the screenshot command) and
  P_Driver::getScreenShot(G_Image*) into a fixed-size image (0x40e982, likely the save-game thumbnail).
  Verified with the debug switch `E2_D3D11_GAMESHOT=n` (the driver calls the game's saveScreenShot("gameshot.tga")
  after present n: e2mfc getScreenShot -> DRV_getScreen -> grphmfc G_Image::save; written to the game's data\
  folder): correct 2560x1440 picture. Save thumbnails not exercised (no save made in tests, to keep the user's
  saves untouched); getBackBuffer has no caller in the traces.

## Materials with more than 4 layers (2026-11-27)

The only chain over 4 layers in the tutorial: `05008000 05808012 05408009 00420000 00200000` (texture 0; texture 2
on UV set 2 blended by texture alpha; texture 1 on set 1 multiplied; diffuse multiplied; then 0x200000). The last
word is e2mfc's fog layer: validate 0x10029160 appends layer 0x200000 (ADD, no source) when P_MaterialInfo +0x38 is
set (P_Material::addFogLayer). The original driver uses it for multi-pass fog (earlier passes with black fog, this
additive pass adds the fog colour); in one shader pass the same result is the final fog blend, which state_for
already applies. validate now keeps only the layers that do something (texture, diffuse or specular source; the
first layer always) and cuts / logs only chains still longer than 4: none in the tutorial. The picture is the same as
before (the old truncation dropped exactly that layer); the warning is gone and the rule is explicit.

## OPTIONAL: KeepAspect, 4:3 with side bars (2026-11-27, user request)

2026-11-28: no longer an option. The user plays either widescreen or 4:3, never stretched, so the 4:3 picture
always gets the side bars (the KeepAspect key is ignored); `[Display] Widescreen=0` is the 4:3 mode.

Not in the original game (it projects for 4:3, camera projection x/y = 1.303 / 1.738, and stretches the picture
to the display mode). Off by default; `e2driver\e2_d3d11.ini`:

    [Display]
    KeepAspect=1

When on (fullscreen only): the swap chain takes the monitor's size, the game renders into its own texture at its
own resolution (`m_rtv`, so every coordinate the game uses is unchanged), and DRV_swapBuffer copies that texture
into the largest centred 4:3 rectangle of the back buffer, black elsewhere (`Renderer::compose`, linear filter).
Works for everything the game draws (3D, HUD, menus, videos). A real widescreen view would need the camera in the
exe (the engine culls with its 4:3 frustum), not the driver. Captures: `out/frames/aspect_frame_300.png` (menu),
`aspect_frame_4000.png` (tutorial). Readback (DRV_getScreen, still a stub) must read the game texture, not the
back buffer, when this is on.

## OPTIONAL: photo mode (2026-11-28, user request)

`e2_d3d11.ini [PhotoMode] Enable=1, ToggleKey=36 (Home), CaptureKey=35 (End)`; `src/e2_d3d11_driver/photomode.h`.
- Freeze: all the game's clocks are rlmfc reading QueryPerformanceCounter (R_Timer, R_System::getAppAge, the
  frame delta); rlmfc's import of it is pointed at a clock that stops while frozen and then continues without the
  paused time. The game keeps rendering the same moment.
- HUD hidden: draws of scenes whose camera has the overlay FOV (75 degrees, 1.3090 rad: HUD, texts, menus) are
  skipped; the scene with the most draws is never skipped. (A first rule, only the biggest scene, hid parts of the
  level drawn in a second scene.)
- Capture: the back buffer just before Present (exactly the picture shown), 4:3 bars cropped, PNG (WIC, 24-bit
  BGR) in `<game>\screenshots`. Earlier attempts redrew a larger frame; dropped (the user wants the screen as is).
  Bug found on the way: PNG has no 32-bit BGRX format, WIC switched to 24-bit and read 4-byte pixels as 3-byte
  ones (stripes, washed out); now converted first, checked with known pixels (257 x 3, 0 wrong).
- F10 is taken by the game (it quits), hence Home / End.
- Free camera (in photo mode): arrows forward / back / sideways, Page Up / Down up / down, Shift x4 (2 m/s per real
  second), the mouse turns (0.0025 rad per count, pitch within +-1.5). DRV_setViewMatrix multiplies the game's
  view by the free camera's pose relative to the game camera (photomode.h FreeCam). The mouse: the game owns it in
  exclusive DirectInput (the system cursor stays centred; the game's camera does not turn while frozen), so the
  driver opens a second, non-exclusive background DirectInput 8 mouse and reads it only in photo mode. Checked:
  mouse moves turn the view. User: the culling stays at Max's camera (option A chosen, 2026-11-28):
  while the free camera is on, ws::g_cull = 20 widens the view volume of the engine (P_Camera::validate) and of the
  exe's root portal frustum (stub B); ws::g_portal = 1e-4 makes the exe map every portal to the whole screen (stub
  A), so no sub-view cuts a room to its opening; the driver draws with the projection of the level's last
  full-screen view (Renderer::photoProj), a full-screen viewport, and skips rectangle clears. The camera
  redirections are installed for the photo mode even without widescreen (k = 1). Limits left: what is behind the
  game's camera (its view volume is still a frustum) and rooms the portal walk does not reach. User test: still
  noticeable; turning the culling off entirely would need the engine's isInsideViewVolume variants and the exe's
  portal walk patched, so instead the free camera stays within `[PhotoMode] MaxDistance` metres (default 3, 0 = no
  limit) of the game's camera, where the game's own culling still holds; rotation stays free. Since the game's fly
  camera (below) is used, this driver camera is only a fallback and MaxDistance does not limit the fly camera; the
  launcher's "Camera range" was removed (user, 2026-12-01: "it is not respected"), the ini key stays for the fallback.
- 2026-11-29: the game has Remedy's own developer fly camera. MaxPayne_GameMode (vtable 0x7ccec4, constructed at
  0x44b660, 0x130c bytes) holds the player camera (+0x2e9, MaxPayne_PlayerCamera) and a MaxPayne_FlyCamera (+0xa1a);
  +0x1074 is the active camera. Its character handler (slot 18, 0x44c170) calls the swap 0x453360 on 'C' (ASCII
  0x43) when byte 0x8a6489 is set by the command line `-developerkeys` (0x40ccb7). The user tried it with
  `-developer -developerkeys`: works, and the culling follows it (it is the real game camera). The driver now puts
  a stub in slot 18 that notes the game mode object (any key typed in game) and calls the swap itself when photo
  mode starts / ends (after the handler's own check 0x451930), so no command-line option is needed. The driver's
  free camera (view override, wide culling) stays only as a fallback when the object is not known yet.
  `[PhotoMode] Freeze=1` (default) stops the game's clock; 0 keeps it running.
  User test: with the clock stopped the fly camera cannot move (it moves with the game's time). Tried to find the
  game speed (GM_ChangeGlobalGameSpeed): its handlers only validate, the effect goes through the message system;
  dropped. The game's own pause (P) stops the world while the fly camera still moves (user test). So with the fly
  camera, photo mode presses the game's pause key itself (SendInput scan code, `[PhotoMode] PauseKeyScanCode`,
  default 0x19 = P, released 3 frames later) instead of stopping the clock; on leaving it presses it again and
  switches back to the player camera 6 frames later (the swap's check may refuse while paused). The clock stop
  stays for the driver's fallback camera. User: works.
  2026-12-02 (user): photo mode stayed on after its key (ToggleKey had just been set to Z, unrelated). The log showed
  an entry where the game was not paused (the held speed found ramping 0.75 -> 0.80: P was ignored as bullet time
  ended); leaving pressed P again, which paused the game, so the fly camera could not swap back. Now pause_follow
  presses the key only while the pause flag GM+0x12ce differs from what photo mode wants (paused while on, running
  after it), reading it again 20 frames after each press, 8 presses at most ("pause key pressed again" in the log);
  the bullets' speed hold acts only while the flag is set.
  Review of the on / off code (2026-12-03, user's request), three fixes: (1) a game the player had paused before
  photo mode stays paused after it (m_pauseOwned: only a pause photo mode made is undone); (2) the pause key is the
  game's own binding, action 27 PAUSE in Input Settings ("27 Button0", else "27 Button2", keyboard, DirectInput
  code), read at each photo mode start, PauseKeyScanCode only when there is none (the user's: P 0x19, Pause 0xC5);
  (3) the photo mode's own keys (toggle, capture, panel) never reach the game, on or off: g_alwaysKeys in the
  DirectInput hooks (device state and buffered events). Before, the toggle key reached the game when photo mode
  started, and the paused game queued the ones pressed during it and acted on them when it resumed. A key reserved
  this way no longer works for a game action bound to it (the user's Z is not bound).
  2026-12-02 (user): W / A / S / D move the photo mode camera too. The fly camera reads fixed arrow keys (exe
  0x5086e0 / 0x5087c0), not the bindings, so while photo mode is on and the game window has the focus the driver
  presses the matching arrow (DirectInput codes 0xC8 / 0xD0 / 0xCB / 0xCD, extended, SendInput) as long as the letter
  is held, and releases it when photo mode ends (photo_wasd); the game is paused, so the letters do nothing there.
  2026-12-02 (user): bullets in flight are not drawn in photo mode; P alone (the game's pause, no photo mode) hides
  them too, so it is the game's pause. `Freeze=2` (TEST): no pause key; the game speed f32[GM+0x63] (found since,
  0.2 in bullet time) is saved and held at 1e-4 every frame while photo mode is on, then put back. Logged: the speed
  found in the first 8 frames (does the game write it back?). Open: does the fly camera still move at that speed.
  Test (user, 2026-12-02): bullets drawn, the fly camera moves, but the game is no longer paused, so it takes input:
  the right button (bullet time) toggled bullet time and the mouse turned Max. Log: every frame the speed found was
  0.2 again: the game recomputes it each frame (ref bullettime.md section 2: min(Game GM+0x10e8, Controlled
  GM+0x1128) unless Global GM+0x1168 != 1.0, applied by 0x44ea00 to timer+0xc), so the world ran at 0.2, not
  stopped. A real stop would be the Global slot (as the sniper cam, 0.01), but the player's input stays live, and
  the aim compensation multiplies Max's turn by 1/speed. The user's ini went back to Freeze=1.
  Remedy's own D3D8 driver hides them under P too (user): the game's behaviour. The pause (0x453f50, from the
  game mode tick 0x44c1b0 on the pause action 0x4cec40) sets GM+0x12ce; the tick still runs the projectile update
  (0x421380 slot 4) while paused. User's idea: the driver could show them if the game still sends them. `[Debug]
  DrawLog=1`: per frame the T&L draws (main scene, skinned, sorted, vertices; other scenes), particle systems and
  their counts, line primitives (still not drawn by this driver), pre-transformed draws; when GM+0x12ce changes,
  the 10 frames before and the 15 after are logged ("draw log: ...", 6 times per session at most).
  Result (bullet time, P): the frame the pause starts the game speed goes 0.200 -> 1.000 and the main-scene T&L draws
  125 -> 113 (sorted 4 -> 2, 15982 -> 15542 vertices); particles unchanged (9 systems, 233). Bullets are T&L models
  (the trail a sorted one) and the game stops sending them: nothing for the driver to show. With the speed kept at
  0.2 (the Freeze=2 test) they were sent. Fix: photo mode keeps the game's pause and writes the speed it had before
  (only if below 1) back to GM+0x63 every frame while paused; panel CAMERA "Bullets in flight" (on by default, saved
  as [Effects] Bullets). Freeze=2 removed. Verified (user + log, 2026-12-02): the paused tick writes 1.0 every frame
  (found 1.000 each time), but the write back at present comes before the projectiles are decided: in photo mode the
  main scene keeps its 124 T&L draws (113 under a plain P) and the bullets show. Entered at normal speed nothing is
  held and, as in the game, no bullets are drawn. Tried (user's request): 0.99 held when entered at normal speed:
  123-126 main T&L draws before photo mode and 123-124 during it, so no bullet models exist at normal speed (not
  only hidden by the pause); removed. Keys typed during photo mode were acted on only when it
  ended (the paused game queues them); Escape now also leaves photo mode, so the game gets it at once; the switch
  back to the player camera is retried every 10 frames while the game refuses it (e.g. its menu is open).
- After a capture, "Screenshot saved: <file>" in the style of the game's console (Lucida Console bold, light
  text with a shadow on a 55% dark box; the console's own font is a game texture the driver does not use), drawn by
  GDI into a texture (photomode.h text_texture) and blended into the back buffer bottom left (Renderer::draw_overlay)
  for 2.5 s, fading over the last 0.5 s. It is drawn after the capture, so it is never in a screenshot.
- Only in a level (user, 2026-12-05: photo mode could be turned on in the menus): the toggle is refused unless the
  level's character update (the level tick stub, `photo::g_levelTicks`) ran in the last 0.5 s of real time, or the
  game's own pause flag GM+0x12ce is set (a pause by P stops the characters). Each press while off is logged ("photo
  mode key: level update ... s ago, game pause flag ..."). Not yet verified: that the Esc menu does not set the
  pause flag. F9 (the game's quick load, fixed key) leaves photo mode as Escape does; the game gets the key.

## OPTIONAL: effects and the photo mode's panel (2026-11-29, user request)

Post-processing on the 3D scene only (`effects.h`, settings in `e2_d3d11.ini [Effects]`):
- **Scene / HUD split**: the HUD, text and menus are drawn with the overlay camera (FOV 75Â°, see the widescreen
  notes). The first overlay-camera draw of a frame calls `Renderer::before_overlays()` (tnl_render.h renderFFP),
  which runs the effects on what is drawn so far; the overlays then go on top unchanged. A frame without overlays
  gets them at the present (`DRV_swapBuffer` calls it first; the flag is reset in `end_frame_scenes`).
- **Pass**: resolve (MSAA) â†’ frame texture â†’ effects into `m_fxTex` â†’ back: `CopyResource` into the frame texture,
  or with MSAA a full-screen copy pass into the multisampled target (every sample gets the colour). The renderer
  sets all its state per draw, so nothing has to be restored except the target and viewport.
- **Effects**: bloom (soft-knee bright pass, up to 6 half-size R16G16B16A16F levels down, tent filter up,
  additive), brightness / contrast / saturation / temperature / tint, black and white with "keep the reds", a
  `.cube` 3D LUT from `e2driver\luts` (Texture3D float, blended by an amount), vignette, film grain, chromatic
  aberration. One grade shader does all but bloom. `tools/make_luts.py` writes sample tables, all formulas of its
  own (sepia, teal_orange, noir_blue, bleach_bypass; 2026-12-04, user: graphic_novel, max_payne_2, sao_paulo,
  winter_night, film_warm, cross_process, night_vision, vhs, matrix, sunset; graphic_novel lifted before its contrast:
  the game's dark scenes went black); any .cube the player adds to e2driver\luts is listed too; `tools/effects_check.cpp` compiles the shaders on WARP and runs them.
- **Bokeh** (2026-12-04, user; panel DEPTH OF FIELD, `[Effects] Bokeh*`): the depth of field's gather now runs 80
  samples (was 48) over an aperture: `aperture(u, a)` maps the golden-angle spiral (u 0..1 to the shape's edge) onto
  a circle or a 5 / 6 / 8-blade polygon (edge along the angle cos(pi/n) / cos(m - pi/n), turned by BokehRotation),
  squeezed sideways by BokehAnamorphic (x 1 - 0.5a: tall ovals); a sample counts when its blur reaches u x the
  radius. BokehRing weighs the inner part down (and the centre sample where the pixel is blurred): a donut.
  BokehCatEye drops samples outside a second aperture shifted towards the screen's centre by 0.6 x the position
  (towards the edges). BokehHighlights weighs bright samples up to 13x (luma over 0.65), so lamps show the shape.
  The spiral is turned and its radii jittered per pixel and the samples read between pixels (bilinear), except
  within a pixel of the centre (else what is in focus softened: stripe contrast 1536 of 2040; now 2040). Offline
  (`effects_check bokeh <out.bmp> <shape> [anam] [ring] [cat]`, env BOKEH_DOT = the light's size): with a 6 px
  light the circle, pentagon, hexagon, octagon, oval and rings come out filled; a 2 px light stays grainy (the
  gather's limit on tiny points). Panel row kind RChoice (a ring of names) for the shape.
  User after trying them (2026-12-04): anamorphic, ring, cat's eye and highlights taken out again (shader, settings,
  panel, ini); only BokehShape and BokehRotation stay. Offline: the hexagon still shows on a 6 px light.
- **Motion blur** (2026-12-01, panel section MOTION BLUR, after the depth of field): a look, not measured movement
  (photo mode's frame is still, so a real velocity blur would show nothing; analysis in the conversation: camera
  reprojection would blur Max himself in third person, frame blending needs a running game). After the depth of field,
  40 jittered taps along a streak (Amount up to 8% of the screen height, Direction 0..180 deg) and / or towards the
  centre (Zoom, up to 25% scale). "Sharp subject" scales each pixel's blur by the depth of field's 0..1 blur factor
  (same focus: autofocus or manual, same in-focus range): a panning shot. The scene's depth is copied when the
  depth of field or the sharp subject needs it. effects_check: 0 deg kills vertical stripes, 90 deg keeps them, the
  sharp subject keeps the focused centre. ini keys MotionBlur, MotionBlurAngle, ZoomBlur, MotionBlurSharpSubject.
- **Gameplay camera blur** (`[Graphics] MotionBlur` 0..1, launcher GRAPHICS tab; 2026-12-01, step 1 of 2): the
  driver keeps the main scene's view (`note_view`, from the T&L draws, same conditions as `note_proj`) and projection
  each frame. At the first overlay draw the scene's depth, reprojected with inverse(view x proj) x last frame's
  view x proj (computed in double), gives each pixel's screen movement; `cblur` blurs along it (24 jittered taps),
  scaled to a 1/60 s shutter x MotionBlur over the real frame time (`fixes::g_frameTime`: the same look at any frame
  rate), at most 6% of the screen height. No blur on the first frame, after photo mode, on frames without a level
  camera, and on cuts (view axis turned > 30 degrees or camera moved > 3 units in a frame). Camera only: enemies
  moving on their own are not blurred. effects_check: still camera = no change, a sideways camera move blurs the
  stripes away. User, 2026-12-01: works in game.
  - `MotionBlurBulletTimeOnly` (default 1, user's choice): the blur fades in / out over 0.2 s (real time) while the
    game speed f32[GM+0x63] is at the bullet-time level (see below). The depth is copied only then.
  - Tried and removed (user, 2026-12-01: "the ground around his legs without blur looks bad"): Max (or every
    character) kept sharp in play. The driver's FFP draws of Max (the skinned model within 1.2 of the player's
    X_Character +0x72, 0.60 above it as measured; his weapon = models without bones under 1500 vertices within 1.5)
    wrote stencil bit 1 (depth-stencil states with stencil ALWAYS / REPLACE); `cblur` read the stencil copy
    (X24_TYPELESS_G8_UINT view), left marked pixels sharp and skipped taps on them. Recognition worked, but the
    unblurred patch around his feet stood out. Photo mode's depth-based "Sharp subject" stays.
  - Strength (user: 1 too subtle, then "up to 10"): MotionBlur 0..10 = shutter x 1/60 s (10 = 1/6 s); the longest
    streak 6% of the height x strength (1..5, so up to 30%), 24-96 taps (about one per 4 pixels); camera history
    400 frames (1000 fps x 1/6 s = 167).
  - Bullet time only = game speed below 0.35: the game has three slow-motion levels (1000 fps movelog plateaus 0.2,
    0.5, 0.8); with "below 0.99" the blur also showed in normal jumps (user). Only 0.2 is bullet time / shoot-dodges.
  - Shutter over a camera history (user: choppy at 2.5): a ring of the last 160 frames' view x projection with their
    times; the current frame is reprojected against the newest one at least a shutter time old (scale = shutter /
    age, ~1). Comparing with the previous frame only, the streak followed the uneven per-frame camera steps. Cuts
    (against the last frame) restart the history.
  - Measured with `[Debug] BlurLog=1` (`e2driver\blurlog.csv`, 2026-12-01, 177 fps, bullet time): the game's camera
    turns in 0 / 0.18 / 0.36 degree steps, 0 in 45% of the frames; whole-frame picking made the window 17 or 23 ms;
    the streak changed length 13% (median) to 50% (90th percentile) from frame to frame (user: still choppy). Now
    the window is max(shutter, 60 ms), its old camera interpolated between the two kept frames around it, and the
    streak scaled by shutter / window. Second log: window always 60 ms; the turn's streak changed 7% / 26% (median /
    90th) from frame to frame, Max's travel 1% / 9%.
  - `MotionBlurTurn` 0..1 (default 1; user: the mouse's sudden left / right changes still looked jerky): the old
    camera's rotation is current + MotionBlurTurn x (old - current) (component-wise, small angles), its position as
    above: the turn's share of the streak, Max's travel untouched. Launcher: "Turn blur".
  - Movement range (user, 2026-12-03: little sideways blur moving with the mouse still). BlurLog in bullet time,
    mouse still: camera travel ~0.10 m per 60 ms window, turn ~0.02 deg, gain k 7.5 (Movement 1.5 / 0.2), so ~90 px
    of streak for a point 5 m away (max 111): the method works, the amount falls with distance and the clear centre
    (0.2, fade 0.7) halves it halfway to the sides. MotionBlurMovement now 0..5; the longest streak is 6% of the
    height x max(strength, 2 x Movement), 1..6 (it was strength only, ~130 px at 1.49, which would have cut a
    stronger movement); up to 128 taps. User after a test: still little, "the method has to change".
  - `MotionBlurMovementStyle` speed (default) / depth (2026-12-03). "speed": the camera's travel is left out of the
    reprojection (only the turn stays there, with its mouse / camera shares) and drawn the same at any depth, as if
    everything were 4 m away: the travel in the shutter x k (Movement / game speed) / 4 m, in view space, its right /
    up part a uniform streak (x proj[0] / 2, -y proj[5] / 2 in uv) and its forward part a zoom from the centre (scale
    = forward / 4 m), added to the reprojected streak in `cblur` before the clear centre and the cap. "depth": the
    travel through the reprojection as before. Launcher EXTRA "Movement style". effects_check: a uniform 0.03 uv
    sideways streak with a still camera blurs centre and edge alike; a 0.1 zoom keeps the centre (1955 of 2040) and
    blurs the edge (148). Test: ~80 px everywhere at Movement 1.22 (blurlog, as at 4 m).
  - 2026-12-03 (user: a backward shoot-dodge against a wall gave no blur): the camera, held by the wall, did not
    move. The "speed" streak now comes from Max's own travel (X_Character +0x72 kept per frame in the camera
    history, interpolated like the cameras), the camera's only if his position is not known; and the camera within
    1.5 m of Max counts as framing him (a log showed "off" at 1.6 m, his chest point outside the view).
    Defaults are the user's tuned values: MotionBlur 1.24, bullet time only, Movement 1.22 (speed style), Turn 0.30,
    TurnCamera 0.70, Center 0.08, CenterFade 0.70.
  - Turn split (user, 2026-12-03): the game's DirectInput mouse reads are counted while playing (photomode.h
    g_mouseMoved: |x| + |y| from GetDeviceState and the X / Y buffered events; the pad's look stick arrives as mouse
    moves too), kept per frame in the camera history; over the window, 8 counts or more = the mouse is turning the
    camera. The turn's share is then MotionBlurTurn (launcher "Turn blur (mouse)", default 0.3), with the mouse still
    MotionBlurTurnCamera ("Turn blur (camera)", default 1: the camera turning on its own as it follows Max), blended
    in between.
  - Only behind Max (user, 2026-12-02): the blur runs only while the active camera GM+0x1074 is the player camera
    GM+0x2e9; any other switches it off at once (no fade) and restarts the camera history. Camera switches are
    logged ("motion blur: active camera ...", 20 at most). Test (user): the blur stayed when the view left Max, and
    the log showed only the player camera and the fly camera: the game moves the player camera itself for those
    shots. So "behind Max" is now measured: Max (X_Character +0x72, 0.9 up) projected with this frame's view x
    projection must be on screen (|x|, |y| < 1.1) and the camera within 6 m of him. Logged at each change ("motion
    blur: allowed / off", the distance, the farthest framed distance so far; 40 at most) to calibrate. UNVERIFIED.
  - Switch and defaults (user, 2026-12-01): `MotionBlurEnable` 0 / 1 (default 0, the original look; an older ini
    without it: MotionBlur > 0 = on); the settings default to the user's tuned values: MotionBlur 1.49,
    MotionBlurBulletTimeOnly 1, MotionBlurMovement 1.00, MotionBlurTurn 0.30, MotionBlurCenter 0.20. Launcher: its own
    EXTRA tab (switch, settings, "Default values" puts the settings back and leaves the switch); the PHOTO MODE tab is
    now called PHOTO (seven tabs cut its name).
  - `MotionBlurCenter` 0..1 (default 0.5; user: aiming through the blur was annoying): the streak is scaled by
    smoothstep(r0, r0 + 0.35, distance from the screen centre in height units), r0 = 0.04 + 0.22 x MotionBlurCenter:
    the crosshair area stays clear, the sides streak (a sense of speed). Launcher: "Clear centre".
    `MotionBlurCenterFade` 0..1 (user, 2026-12-03: the clear centre's edge looked sharp): the fade's width is
    0.05 + fade x (distance to the screen's corner - r0 - 0.05), so 0 = full blur right past the edge, 1 = full
    only at the corners; default 0.35 (close to the old fixed 0.35 on 16:9). Launcher: "Clear centre fade".
    effects_check: clear centre 0.5, the right edge's stripes gone at fade 0, partly kept (355 of 2040) at fade 1.
  - `MotionBlurMovement` 0..3 (default 1; user: the blur should follow Max's movement too): the camera follows Max,
    so its travel is his movement, slowed in bullet time like him. The history's old camera keeps its rotation, its
    position is put k = MotionBlurMovement / game speed times as far from the current one (in bullet time x5 at 1):
    the travel streaks as at normal speed, the turn is unchanged. 0 = the turn only. Launcher: "Movement blur".
    Risk to watch: sudden third-person camera corrections are amplified as well.
- **Panel**: Dear ImGui 1.93.0 (`third_party/imgui`, MIT; DX11 backend only, no Win32 backend: the game owns the
  window procedure). In photo mode `PanelKey` (default 45 = Insert) opens it; Insert or Escape closes it, and leaving
  photo mode closes it too. The driver's DirectInput 8 mouse moves ImGui's own cursor (`io.MouseDrawCursor`);
  while the panel is open the game gets no input: its DirectInput devices (dinput.dll, DI7 interfaces) have
  GetDeviceState / GetDeviceData patched per vtable (photomode.h `hook_game_input`) to return nothing while
  `g_blockInput` is set. Segoe UI at 2% of the screen height. Save writes `[Effects]`, Revert reloads it, Reset
  puts the defaults back. It is drawn after the capture and the message, so never in a screenshot.
- The panel opens by itself 8 frames after photo mode starts (user, 2026-11-29: the player sees he is in photo mode;
  the delay lets the game read the pause key first, an open panel blocks all keys). Title "Photo mode - effects",
  with the keys named on this keyboard layout (GetKeyNameText): panel key = show / hide (hidden: the camera moves),
  capture key, toggle key; Esc hides the panel, a second Esc leaves photo mode.
- The camera moves with the panel open (user, 2026-11-29): the input hooks (photomode.h) read each game device's
  type with GetCapabilities (slot 3, cached). Keyboard state / events reach the game except `g_blockKeys` (DIK
  Escape and the scan codes of the panel / capture / toggle keys, 0x80 | sc for the navigation block). The mouse
  reaches it only while the right button is held (`g_passMouse`): X / Y only (wheel and buttons zeroed, events with
  dwOfs >= 8 dropped); meanwhile the panel's cursor stands still and nothing is clicked. The driver's own free camera
  (when the fly camera is not reachable) gets the same rule. Devices of unknown type: blocked as before.
  The right button is read from the driver's own DirectInput 8 mouse: the game's mouse is exclusive, so Windows
  (GetAsyncKeyState) never sees its clicks (first attempt failed on that; log lines "photo input").
- Field of view (user, 2026-11-29): `[Display] FOV` (degrees of the 4:3 view, 0 = the game's 70, 40..120) and a
  "Field of view" slider in the photo mode panel (starts from the gameplay value, Reset). widescreen.h `ws::g_fov` =
  tan(FOV / 2) / tan(35 deg) multiplies both tangents in the validate detour for every camera but the overlay one
  (FOV 75 deg), and both tangents in the exe portal stubs A / B (the portals and culling follow). Scaling keeps the
  sniper zoom's curve. Applied only in levels: the character loop's call at 0x44d8b9 (X_Character::update, ebx = game
  mode) goes through `photo::level_tick_stub`, which counts level ticks and notes the game mode (so the fly camera is
  found without a typed key, too); and not in cutscenes (cinema bars, own 10-frame rule, also with Widescreen=0 / 2).
- The panel's look (user, 2026-11-30) is the launcher's: src/common/mp_style.h (colours, hard edges, fonts) is shared
  by both. No title bar; "PHOTO MODE" in Impact red, the keys (and the pad's, when one is connected) in grey, the
  field of view, then EFFECTS; SAVE in red. The window background is 88% opaque.
- The pad in photo mode (user, 2026-11-30): pad::Pad has a third mode, Photo (Play / Menu / Photo, chosen per frame:
  photo mode, else level ticks, else menus). Left stick = the arrow keys: the game's fly camera reads fixed keys,
  not the bindings (the first version sent the bound WASD and the camera did not move): 0x5086e0 forward / back =
  DIK Up / Down, 0x5087c0 strafe = Left / Right in its keyboard scheme (0x7482e0 == 2), 0x508930 speed x RShift
  (fast) / RCtrl (slow); the driver's camera reads the arrows too. RT = RShift, LT = RCtrl. Right stick = mouse
  moves, LB / RB = Page Down / Up; Y / X / B are not sent:
  photo_keys reads their presses (`Pad::edges`): Y panel, X screenshot, B = Escape (hides the panel, then leaves).
  While the right stick turns (`Pad::turning`), the panel behaves as with the right mouse button held: its cursor
  stands still and the movement reaches the camera (photo::g_passMouse / m_turnDx).
- The pad drives the panel (user, 2026-11-30): ImGui gamepad navigation (`ImGuiConfigFlags_NavEnableGamepad`,
  `HasGamepad`), fed from `Pad::buttons()`: D-pad = GamepadDpad* (move between items; on an activated slider, change
  it), A = GamepadFaceDown (activate), B = GamepadFaceRight only while a list is open (`m_panelPopup`, read with
  IsPopupOpen at the end of the window), otherwise photo_keys keeps B as Escape. The panel toggle moved from A to Y.
  User: the D-pad did nothing. ImGui navigates only the focused window and nothing ever clicked the panel: it now
  gets SetNextWindowFocus when it opens and whenever the D-pad / A is used while it is not focused; the log line
  "effects panel: pad buttons ... reach the panel" shows the pad's buttons arrive.
- Bloom ranges widened (user: subtle at 2): Amount 0..5, Radius 0.5..4.
- Panel redesign (user, 2026-12-01: too big and invasive, sliders with typed values, hard on the pad): the panel is drawn by the driver (driver.cpp panel_ui) with ImGui primitives instead of ImGui widgets and ImGui gamepad navigation (dropped). Text 1.55% of the height, 17 em wide, auto height. Rows: the effects switch, seven sections (Camera = field of view, Depth of field, Colour, Black and white, LUT, Bloom, Lens and film) as an accordion (only the section of the chosen row is open), then SAVE / REVERT / RESET. Values are bars with the number shown, never typed. Pad (Pad::buttons, own repeat: 0.35 s, then every 0.08 s, every 0.03 s after 1.5 s): D-pad up / down chooses, left / right changes by the row's step (log scale for the focus distance; the LUT cycles none + the .cube files; on the last row it picks the button), A switches / presses. Mouse: click chooses (and switches / presses), drag on a bar sets it, wheel over the panel changes the chosen row.
  (A first attempt hooked the game's MenuMode update for the game's menus; not needed, the pad already worked there:
  removed.)
- Photo mode on the pad (user, 2026-12-01): an action PHOTOMODE (kActions, action -5) any button can take, default Back / View (Select); Pad::photo_toggle() reports its presses in every mode (triggers included) and photo_keys treats them as the toggle key. It replaces the fixed L3 + R3 combo (removed with its 0.15 s wait on the stick clicks).
- Bloom did nothing (user, 2026-11-30; confirmed by effects_check: a white spot gave no glow at any amount): the last
  up-sample pass leaves bloom level 0 bound as the render target, and binding it as t1 for the grade pass is refused
  by the D3D11 hazard rule (the SRV becomes null). Fixed: render targets unbound before the grade inputs. Now a white
  8x8 spot on grey 16 gives 44 at 6 px / 20 at 20 px (amount 1) and 71 / 24 (amount 2).
- Field of view in the Esc menu (user, 2026-11-30): leaving photo mode with Escape opened the game's menu with the
  photo mode's field of view: a camera the game does not update (paused level behind the menu) keeps the tangents of
  its last validate. widescreen.h now remembers the cameras validate saw (pointer + vtable) and `ws::refresh()`
  recomputes the live ones whenever ws::g_fov or ws::g_k changes.
- Escape (user, 2026-11-30, again after the camera refresh): leaving photo mode with Escape still showed the game's
  menu "with the photo mode's settings". P_Camera::prepare rebuilds the projection from +0x200 / +0x204 every time
  (e2mfc 0x14db0), so the refresh does reach the cameras: the cause is that the game got the same Escape and opened
  its menu over the frame still drawn in photo mode. Now Escape belongs to photo mode while it is on: a WH_KEYBOARD_LL
  hook (photomode.h kb_hook, installed in DRV_init; called before the game's own LL hook from 0x40a4c0) swallows
  Escape while `g_swallowEsc` (= photo mode on) and also its release when that comes after photo mode ended, and
  counts the presses for photo_keys (GetAsyncKeyState does not see a swallowed key). A second Escape opens the
  game's menu normally. Injected keys (SendInput) are left alone.
- Slow motion stuck after photo mode (user, 2026-12-01): measured with the "bullet time" log lines (photomode on /
  off and 6 s after; GM+0x12f0 meter, +0x12f4 active, +0x63 speed): real bullet time continued and ended normally,
  but photo mode entered during a shoot-dodge (speed 0.2, active 0) left the game at 0.2 for good. The game's fly
  camera toggle 0x453360 unlinks the player's input (0x691750(0), which calls the input's vslot 0x9c) and links it
  again on the way back (vslot 0x98), restarting the player's control states: the dodge animation's event that sets
  the speed back to 1 never came. photo::fly_camera now swaps the cameras itself, as 0x453360 does minus the input:
  GM+0x1074 = the other camera, its vslot 0x7c, camera+0x644 = GM+0x2e1 (0x503b50), its vslot 0x84(previous); the
  game is paused by photo mode meanwhile. User: the shoot-dodge now goes on normally. The temporary log was removed.
- Camera roll: tried and removed (user, 2026-11-29). Rolling the view in DRV_setViewMatrix rotated every scene,
  the menus included. Doing it again would need the roll limited to the main 3D scene's camera.
- Photo mode only (user, 2026-11-29): the effects show only while photo mode is on and go away when it ends (the
  panel's choices stay); `Enable` defaults to 1. The earlier `PhotoModeOnly` key is gone.
- **Depth of field** (2026-11-29): the depth target is now `R24G8_TYPELESS` (DSV D24_UNORM_S8_UINT). Its content is
  copied (`snapshot_depth`, photo mode with DOF only) at a full-target depth clear when something was drawn since
  the last one (the HUD scene clears depth before its first draw) or, if no clear came, when the effects run; the
  copy has an R24 view (Texture2DMS with multisampling: sample 0, a second shader variant). Camera distance from the
  main scene's projection (`lastFullProj` entries 10, 11, 14, 15: z = (p14 - d p15) / (d p11 - p10)). One gather
  pass, 48 taps on a golden-angle spiral, radius up to 1.2% of the height; circle of confusion = relative distance
  from the focus beyond the in-focus band; a tap counts when its own blur reaches the pixel, taps behind the pixel
  are limited by its blur (sharp foreground edges kept). Autofocus: 5 points at the centre, every frame. Keys
  `DOF`, `DOFAutofocus`, `DOFFocus`, `DOFRange`. effects_check: a depth ramp blurs the far stripes (contrast 2040 â†’
  504) and keeps the focused centre (2040).
- Shutter speed (2026-12-05, user request; panel CAMERA "Shutter", "Shutter follows"; `[Effects] Shutter` in
  seconds of game time, 1/250 .. 1/2 s, 0 off; `ShutterFollow` 0 scene, 1 Max). A long exposure of the last
  instants before photo mode, from the driver's own history (render.h `Track`): while playing (photo mode and its
  effects on in the ini, not in photo mode), every main-scene T&L object's world matrix and bones are kept with the
  game time (real time x game speed, so bullet time stretches it), one pose per 2 ms at most, only on change; objects
  not drawn for 10 s of game time are forgotten. In photo mode (game paused) each frame draws the objects at one
  instant inside the exposure (golden-ratio spread) and a running mean of 64 pictures (R16G16B16A16 ping-pong, before
  the other effects) makes the picture; it starts again when the camera, the projection or a setting changes (the
  picture is sharp while the camera moves). The screenshot key saves what is on screen.
  - Histories are cut on jumps (a step > 5 units on a first move, else > 1 unit and much faster than before): the
    object is hidden before the cut. An unskinned object moving from its first frame (bullets, shells) is hidden
    before its history starts; anything else (a room or a character that only came into view) is drawn at its first
    pose. A P_VirtualObject drawn with two different matrices in one frame is never posed.
  - The engine moves the world's origin with the camera (all objects 33 units once the fly camera went through a
    portal; 46.4 at a level start), and Max's gun is placed again while paused: an object whose matrix differs from
    the last one recorded (beyond 1 cm / 1e-3) has its history carried over to where it is now (past x newest^-1 x
    now). Before: ghost walls cut at the portal edges, then no shutter at all past a portal.
  - Following Max is a panning shot: the camera stays put and each picture's view is turned about the camera (a
    rotation after the view, Rodrigues) so that Max's body (the mean of his bones' places) at that instant stands
    where it stands now; he stays sharp, the scene streaks. Max's object: the skinned main-scene object nearest to
    his character's place (X_Character +0x72), while playing (logged once when none is within 3 units). Measured:
    turns of about 1 degree at 1/2 s on a dive. (First version: the whole scene moved with him, a tracking shot;
    then the object's own place as the pivot left Max blurred on a dive.)
  - Tried and removed: re-exposing from the start at the capture key and showing it 1 s before saving (the picture
    on screen is already the finished exposure); `[PhotoMode] FlyCamera` (a test switch). effects_check: the mean
    of a gradient (weight 1) and white (weight 0.5).

## OPTIONAL: graphics settings (2026-11-27, user request)

Also not in the original; the defaults reproduce it. `e2driver\e2_d3d11.ini` (read once, logged as `options:`):

    [Display]
    FullscreenMode=borderless ; or exclusive
    VSync=1          ; 0 = Present without waiting for the refresh (tearing allowed: really uncapped)
    FrameLimit=0     ; fps cap after Present, 0 = 240; up to 1000 (docs/high_fps_study.md)
    [Fixes]
    HighFpsJump=1    ; jumps / shoot-dodges above 200 fps (fixes.h); 0 = original behaviour
    [Debug]
    MoveLog=0        ; 1 = the player's movement per step into e2driver\movelog.csv (movelog.h)
    [Graphics]
    Anisotropy=1     ; 1..16: ANISOTROPIC samplers for the linear mipmapped filter modes 0, 5, 6, 7 (point modes kept)
    RenderScale=1.0  ; 1..4: supersampling
    AlphaToCoverage=0; 1: alpha-tested opaque draws (BLEND_NONE) use alpha to coverage, needs the game's Antialiasing
    FXAA=0           ; 1: FXAA pass on the frame (after the MSAA resolve, before the reduction / bars)
    Sharpen=0.0      ; 0..1: sharpening in the final composition

- RenderScale: the frame, MSAA and depth textures are game size x scale; `Renderer::scaled` scales every viewport
  (XYZRHW draws, the camera viewport of the T&L path, rectangle clears); XYZRHW coordinates and everything the game
  sees stay at its resolution. The reduction is in compose (bilinear; above 2x a box of taps x taps samples over
  the output pixel's footprint). getScreen's front copy and getBackBuffer read reductions at the game's size.
- Display modes: the game's fullscreen = a borderless window over the monitor (default); `-window` on the command
  line = the engine's windowed mode (DRV_setWindow, swap chain at the client size; checked: it starts).
  FullscreenMode=exclusive: the window takes the game's size, the swap chain (ALLOW_MODE_SWITCH) gets
  ResizeTarget(game mode) + SetFullscreenState(TRUE) + ResizeBuffers; KeepAspect bars are drawn inside that mode;
  after a task switch it re-enters when the window is in front again (checked every 30 frames); left before the
  swap chain is released. Checked at 2560x1440 (the monitor's own mode): both calls succeed, the level runs. A real
  mode change (a lower game resolution) is not tested.
- Screen Buffers (the game's own option, Double / Triple): P_Driver +0x14 is 2 or 3 (the original's BackBufferCount
  = +0x14 - 1, FUN_10029210); the flip-model swap chain gets 2 or 3 buffers. Checked: Triple -> 3.
- FXAA (`Renderer::fxaa`, own shader after the FXAA 3.11 quality algorithm: luma edge test with thresholds
  0.0312 / 0.125, edge direction from the 3x3 neighbourhood, end search up to 12 steps, sub-pixel blend 0.75) into
  `m_postTex` (frame size); the front copy and the composition read that. Test 2026-11-27 (2560x1440, MSAA 4x on):
  3.6% of the pixels change (0.19% by more than 8 levels), the tutorial's text unchanged to the eye.
  Debug: with FXAA on, E2_D3D11_SHOTS also writes `frame_nofxaa_<n>.bmp` / `frame_fxaa_<n>.bmp`.
- Sharpen: in compose, an unsharp mask over the 4 neighbours at the output pixel's distance, amount x 2, clamped
  to the neighbours' min / max (no halos); checked at 0.5.
- AlphaToCoverage: the pixel shader turns the alpha test into a one-pixel ramp around the reference
  (alpha = saturate((a - ref) / fwidth(a) + 0.5)) and the blend state has AlphaToCoverageEnable.
- Test 2026-11-27 (2560x1440, KeepAspect, MSAA 4x from the game): Anisotropy 16 + RenderScale 2 (frame 5120x2880)
  + AlphaToCoverage: tutorial renders correctly (letterbox clears, tutorial text, side bars, snow), same frame
  cadence as without. VSync 0 + FrameLimit 144: ~150 presents/s.

### Frame rate: VSync, cap, pacing, fixes (2026-11-29; details in docs/high_fps_study.md)
- VSync=0 used to stay at the monitor's refresh: a flip-model swap chain in a window (borderless included) is held
  to it by the compositor unless tearing is allowed. Now, with VSync=0 and not exclusive, the driver checks
  `IDXGIFactory5::CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING)`, creates the swap chain with
  `DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING` and presents with `DXGI_PRESENT_ALLOW_TEARING` (log: "VSync off: tearing
  allowed"). Measured ~1750-1790 fps uncapped. Tearing then shows whenever the picture changes (e.g. the menu's
  fade-in after the intro video); a static picture hides it.
- Per-pixel lighting (user, 2026-12-04; `[Graphics] PerPixelLighting`, launcher GRAPHICS, default 0). The ffp stats
  showed 81% of the T&L draws lit by D3D lighting (2.40 M of 2.98 M, 0.34 lights a draw on average): levels too, not
  only characters. The light loop of vs_ffp became `light_sum(P, N, ...)`; with FFPConst flag 0x10000 (set by
  renderFFP for lit draws when the option is on) vs_ffp also hands the pixel shader the camera-space position, the
  normal (unit, with its length in lp.w: D3D8 does not normalise it) and the material's diffuse / ambient /
  emissive / specular colours as the vertex picked them, and `ps` computes ambient, diffuse and specular again with
  the same light_sum (the lights' constant buffer b1 now also bound to the pixel shader in drawFFP); fog stays per
  vertex. 15 of the 16 vs_4_0 output registers used. User test (2026-12-04): looks right; no cost (5.65 ms a frame,
  at the 180 Hz monitor's cap), 2.3 lights per lit draw in those levels.
- Gamma and HDR (user, 2026-12-03; launcher DISPLAY). The game's own brightness slider (DRV_setGamma, ramp exponent
  1 / gamma) already applies in the game's full screen, borderless included (m_fullscreen is the game's flag), as
  D3D8's SetGammaRamp did; only the game's window mode has none. `[Display] Gamma` (0.5..2, 1 = none) divides that
  exponent in the present's compose pass, in every mode.
  `[Display] HDR=1`: at swap chain creation the window's monitor is looked up among the adapter's outputs
  (IDXGIOutput6::GetDesc1); only if its colour space is ST.2084 / BT.2020 (Windows HDR on) and the mode is not
  exclusive fullscreen, the back buffer is R16G16B16A16_FLOAT with SetColorSpace1(G10_NONE_P709) (scRGB, 1.0 =
  80 nits). Everything that drew into the back buffer (compose, effects panel, messages) draws into an SDR texture
  of its size instead (screenshots read that: PNGs stay sRGB); just before Present, Renderer::hdr_out turns it
  into the back buffer: sRGB -> linear, x HDRBrightness / 80 (white, 80..500 nits, default 200), and pixels of SDR
  luminance 0.5..1 pushed towards the peak (HDRPeak, 0 = the monitor's MaxLuminance, else 1000) by
  HDRHighlights (0..1, default 0.3, smooth: t^2). Logged: the monitor's bpc / colour space / peak, why HDR is not
  used. User test (2026-12-03): Windows HDR on, 10 bpc, colour space 12 (G2084 P2020), the monitor reports 280 nits
  peak and full-frame (little headroom over a 200-nit white; the Windows HDR Calibration app may report more);
  scRGB swap chain on, the picture looks right.
- AdaptiveSync (user, 2026-12-01; `[Display] AdaptiveSync`, launcher DISPLAY "G-Sync / FreeSync"): a program cannot
  switch variable refresh on (the monitor and the NVIDIA / AMD panel do); it has to be VRR friendly. The swap chain is
  already flip model (VRR works in the borderless window); with AdaptiveSync the frame limiter caps at the window's
  monitor's current refresh rate - 3 (EnumDisplaySettings of its MONITORINFOEX device; the vendors' advice: stay
  inside the variable range, no VSync wait, no tearing), unless FrameLimit is lower; no cap of its own in exclusive
  mode (the mode switch may change the rate). Logged as "AdaptiveSync: monitor N Hz -> frames capped at N-3".
  User, 2026-12-01: works on their monitor (180 Hz). The NVIDIA G-SYNC indicator (control panel, Display menu)
  shows whether it engages.
- FrameLimit: 0 = 240 (default), 30..1000 (larger values = 1000). Without HighFpsJump the game breaks at high
  frame rates (shoot-dodges die on the floor); with the adaptive fix a 1000 fps test (2026-12-01) had all 37 jumps
  normal and no wall sticking (docs/high_fps_study.md). With VSync=1 the monitor's refresh is lower anyway.
- Limiter (`limit_frame`, after Present): a high-resolution waitable timer (`CREATE_WAITABLE_TIMER_HIGH_RESOLUTION`,
  Windows 10 1803+; fallback `timeBeginPeriod(1)` + Sleep) until 0.5 ms before the frame's time, then a spin. The
  previous Sleep()-based wait had the system timer's ~15.6 ms resolution: the 240 cap gave ~130 fps with uneven
  frames and the mouse felt wrong. Now: avg 4.17 ms, min ~3.9, max ~4.5 at 240.
- The present log line (every 600 frames) reports frame ms min / avg / max and the HighFpsJump lift count.
- HighFpsJump (fixes.h, `[Fixes]`): C_Jump 0x699820 is hooked (6-byte prologue -> trampoline); after it, the rise of
  the first step is estimated as upward speed x frame time x game speed; when below 1.2 cm the character is lifted
  the difference against gravity, what the first step of a jump does by itself at normal frame rates.
- HighFpsJump made adaptive (user, 2026-12-01: shoot-dodges still died now and then at 180 fps, below the old 200 fps switch): after C_Jump the first step's rise is estimated as upward jump speed (free-fall velocity against gravity) x frame time x game speed (GM+0x63, 0.2 in bullet time / a shoot-dodge); below 1.2 cm the character is lifted the difference. 60 fps: a shoot-dodge's first step already rises ~1.5 cm (no change); 180 fps: ~5 mm before, now 1.2 cm.
- MoveLog (movelog.h, `[Debug]`): the call to updateLowerBody at 0x6885e4 goes through `fixes::lower_body`, which
  hands it to the logger: per step the player's position, velocities, airborne / contact flags, snap lockout and
  dt; `tools/movelog_jumps.py` summarises the jumps.

## OPTIONAL: gamepad (2026-11-30, user request)

`[Gamepad] Enable / Sensitivity / Deadzone / InvertY` (gamepad.h). The game reads only keyboard and mouse
(DirectInput 7 key state + buffered key events for the pressed / released edges, mouse axes from the state, mouse
buttons from events; menus, Esc, F5 / F9 from window messages; its joystick code is never enabled), and the user's pad
was not seen natively. So the driver polls XInput (xinput1_4, else 1_3 / 9_1_0; first connected pad, rescan once a
second) every frame and produces real input with SendInput: key down / up for what changed since the last frame
(scan codes, 0x80 = extended), mouse buttons, relative mouse moves (fractions carried over). Only while the game window
is in front; all released otherwise.
- Keys come from the game's bindings in HKCU\Software\Remedy Entertainment\Max Payne\Input Settings (read only,
  version >= 9; "%2d ButtonN type / value": type 1 DIK, 2 mouse button; per action the "+" binding 0 else 2 and the
  "-" binding 1 else 3), the default table otherwise (ref/maxpayne-re-main rea/map/input.md).
- In a level (the character loop's hook at 0x44d8b9 ran this frame): left stick / D-pad = actions 0 / 1 (threshold
  0.3), right stick = mouse (x |x| curve, 1600 counts/s x Sensitivity), RT 2 shoot, LT 31 bullet time, A 4 jump, B 5
  crouch, X 3 reload, Y 13 use, RB / LB 26 +/-, R3 28 painkiller (user, 2026-11-30; Back unused), L3 25 best weapon, Start = Esc.
- Elsewhere (menus, comics, the Esc menu): D-pad / left stick = arrow keys (held: down 0.4 s, then a new press every
  0.12 s), A = Enter, B / Start = Esc.
- Button mapping (2026-11-30): `[Gamepad] A=JUMP` ... one key per button (`pad::kButtons`: A B X Y LB RB LT RT Back
- D-pad free by default (user, 2026-12-01): the sticks were already separate (left = move keys, right = mouse), but the defaults also put the D-pad on RUN / WALKBACK / STRAFE and the launcher showed only buttons. Defaults now NONE for the four D-pad buttons; the launcher shows two fixed stick rows that light up while the stick is out of the dead zone.
- Sticks as assignable controls (user, 2026-12-01: "always action and control", any pad): MOVE and LOOK are actions (kActions, action -3 / -4) and the sticks are controls (`[Gamepad] LeftStick` / `RightStick`, default MOVE / LOOK; a button cannot take them). Pad::play / photo / navigate read the stick(s) doing MOVE / LOOK (summed if both). The launcher shows one table: Move and Look first, whose Assign waits for a stick pushed past half its travel (the others for a button); a row lights up while its control is used; the separate stick table is gone.
  Start L3 R3 DpadUp/Down/Left/Right), values from `pad::kActions` (game actions with their +/- binding, or fixed
  keys: MENU = Esc, QUICKSAVE = F5, QUICKLOAD = F9; NONE). Sticks stay fixed (left = move, right = look).

## Launcher (2026-11-30, user request)

`src/launcher/launcher.cpp` -> `MaxPayneLauncher.exe` (tools\build_launcher.bat; Dear ImGui on DX11, Win32 backend),
placed in the game's folder. Tabs Display (the field of view slider always shown, 70 = original = FOV 0, an
"Original" button), Graphics, Photo mode (key capture by the next key press), Gamepad (one row per action with its
buttons; Assign waits until every pad button is up, then the first one pressed goes to that action and leaves the one
it had, since a button does one thing; Clear; the row lights up while its button is down; unused buttons listed;
look speed, dead zone, invert), Audio (sndmfc.ini Speakers). No Fixes tab (user, 2026-11-30): `[Fixes]` is edited
in the ini by hand and the launcher neither reads nor writes it. Writes only e2driver\e2_d3d11.ini and sndmfc.ini with WritePrivateProfileString (comments kept); asks to save
on close. Play saves and starts MaxPayne.exe from its own folder (CreateProcess, as a double click), with
`-skipstartup` unless "Skip the game's startup dialog" is off (stored as `[Launcher] SkipStartupDialog`). Not through
steam://run: the user's copy is not in the Steam library. The game's own settings (registry) are not edited.
- Look (user, 2026-11-30): black, white and the logo's red (#d02830, from its palette); hard edges. Left: the
  startup dialog's own picture, bitmap resource 136 (170 x 262, 8-bit DIB) loaded at run time from the player's
  MaxPayne.exe (LoadLibraryEx as data file) into a texture: nothing of the game is copied into the project. Icon
  (user, 2026-12-02): tools/build_launcher.bat extracts MaxPayne.exe's first icon group (tools/extract_exe_icon.py,
  4 images) into out\build\launcher\maxpayne.ico at build time and links it as resource 1 (the file's icon in
  Explorer, the window's icons); not in the sources, and no game at MAXPAYNE_EXE = no icon (the window then falls
  back to ExtractIcon from the game folder at run time). Fonts:
  the game's own are bitmaps in its data, so the closest Windows ones: title Impact (the logo's heavy condensed
  sans), text Liberation Sans Narrow / Arial Narrow, else Bahnschrift / Segoe UI. Big red PLAY.
- GAME tab (user, 2026-11-30): the game's own startup settings, what its startup dialog writes in
  HKCU\Software\Remedy Entertainment\Max Payne. Read at start; written only when changed or incomplete, always the
  whole set, after a one-time e2driver\registry_backup.reg (the keys as they were; a missing key becomes a delete
  line; the first backup is never overwritten). Found in the exe (Ghidra + capstone):
  - Video Settings (load 0x406740): Driver string (must equal a registered driver's description: the launcher
    builds "(DX11) " + the adapter 0 name, like the driver), Display Width / Height / Bits Per Pixel (32), CPU Driver
    (1), HW Acceleration Level (4). The dialog is skipped by -nodialog (0x40cb90 clears 0x867afc -> app+0xfe; 0x40b470)
    only when 0x407190 finds Driver, width, height, CPU driver and HW level valid; otherwise it opens anyway.
  - Advanced Settings (dialog -> registry 0x403ce0, getters 0x404100..0x4044f0): 13 trackbars 0 low / 1 medium / 2
    high (default 1, table 0x865f58; Tesselation = the dialog's "Level Geometry", Character Detail = "Object
    Detail"); Texture Color Depth 0 = 16 / 1 = 32; Filtering Mode 0 bilinear / 1 trilinear / 2 anisotropic;
    Antialiasing = the combo's item data (samples, 0 off); Screen Buffers 0 double / 1 triple; Audio, Fogging, Task
    Switching 0 / 1. Defaults of colour depth, antialiasing and task switching come from run-time values the dialog
    fills (0x8a630c, 0x8a6310, 0x8a6314): without the dialog they are 0, hence the whole set is always written.
  - -skipstartup (0x8a6488) is not the dialog: it skips the intro screens (0x416786: 0x40b440 / 0x40e540 / 0x6dfb30 /
    0x409ac0; ref boot_phases.md). PLAY now passes -nodialog ("Skip the startup dialog", default on) and -skipstartup
    only with "Skip the intro" (default off). The first launcher passed -skipstartup for the dialog: wrong.
  - "Command line" (GAME tab, user 2026-12-02, e.g. -developer -developerkeys): more options typed by the user,
    appended as typed after -nodialog / -skipstartup; kept in e2_d3d11.ini [Launcher] ExtraArgs, written in quotes
    (GetPrivateProfileString strips one enclosing pair, so quotes inside the options survive).
  - Without the dialog the exe byte 0x8a6307 (the chosen mode's supports32BitTextures, written by the dialog at
    0x404592) stays 0 and the colour depth getter (0x4043e4) turns 32-bit into 16-bit. The driver sets it to 1 when it
    registers (fixes.h set_32bit_textures; every DX11 mode supports 32-bit textures).
  - Mods (user, 2026-12-01: the original dialog has a mod list, the launcher did not). The dialog lists *.MPM of the
    game folder (OnInitDialog 0x405f00, "Play unmodified game" first) and its Play (0x4073d0) calls
    R_File::enablePriorityArchive(File, "<name>.MPM") (0x4077b9, the only call site in the exe): rlmfc 0x10012ee0
    puts that archive at the head of the search list, before every *.RAS. The choice is kept in HKCU\...\Max Payne\
    Customized Game, "Customized Game" (name without extension; read by 0x406740). With -nodialog nothing calls it:
    no mod (ref ras_overlay.md). Now the launcher's GAME tab has a "Mod" list (writes that value; the backup .reg
    covers the key) and the driver, only when -nodialog is on the command line, makes the dialog's call with the
    registry's choice (fixes.h enable_mod: rlmfc exports ?enablePriorityArchive@R_File@@QAEXPBD@Z and
    ?File@@3PAVR_File@@A) at the first DRV_init, inside __try (a failure is logged, the game goes on unmodified).
    Logged as "mods: ...". First try from the P_D3D11 constructor: it runs in DllMain, the call threw there, the
    driver was not registered and the game said "You have to select a platform from the Max Payne startup dialog";
    the game then also cleared Customized Game. UNVERIFIED in game yet: that DRV_init comes before the data loads.
- Focus (user, 2026-11-30: after Play the game needed a click): only the foreground process may hand the foreground
  on, and the launcher quit at once. Now Play calls AllowSetForegroundWindow(ASFW_ANY), keeps the launcher open
  ("Starting Max Payne...", PLAY disabled) until EnumWindows finds a visible unowned window of a process whose file
  is MaxPayne.exe (Steam may restart the game as a new process), then AllowSetForegroundWindow(pid) +
  SetForegroundWindow and quits; it gives up after 60 s. First version: PLAY's BeginDisabled / EndDisabled read
  g_waitGame before and after play() set it, so EndDisabled ran unpaired and ImGui's assert stopped the launcher
  (user screenshot); the state is now read once. Both builds now use /DNDEBUG: an ImGui assert must never stop the
  game (no project code relies on assert).
- Debug: `MaxPayneLauncher.exe --screenshot <file.bmp> [--tab N]` draws the UI in a hidden window, saves it and
  quits (checking the look without opening a window).

## Comparison with the original driver (2026-11-27)

Same save, Resume Game, desktop captures 45 s / 50 s after start (`out/compare/orig_*` vs `dx11_*`, compared at
1280x720 with `tools/compare_regions.py`): mean luminance of ten regions (walls, lit wall, floor, snowbank, van,
building, HUD) within 1-3% of the original; the differences follow the capture resolution (the original ran at
1920x1080 there, ours 2560x1440) and the falling snow. Lighting, materials and fog match.
Not covered by the captures: the gamma ramp (original DRV_setGamma 0x10029890: SetGammaRamp with
round(pow(i / 255, g) x 255) << 8 on all three channels when caps +8; ours is still a stub, and a hardware
ramp does not show in a desktop capture).

User clip planes: ported (render.h SV_ClipDistance, tnl_render.h): object flags P_BaseObject +0xe2 bits 10..15
select the camera's planes (0x1c-byte entries from camera +0x324: normal, point; camera +0x3c8 = 10 + count),
D3D plane (-n, dot(p, n)) in world space, moved to camera space. No scene tested so far enables one (the
"clipping" flag is set, the plane bits are not), so this path is still unverified.

## Next

1. Render targets (DRV_setRenderTarget) and DRV_convertMap (texture readback): stubs, never called in traces.
2. User clip planes (portals / mirrors?): ported, no scene found that uses one yet.
3. Gamma ramp (DRV_setGamma) checked against the original on a real display.
4. Caps from D3D11 instead of the snapshot (see Bridges); remove the reference CPU driver lookup.






## Performance review (2026-12-04, before release)
- Per frame / per draw paths read: ini and registry are read at start (options() cached) or at a photo mode start;
  the log writes rarely (every 600 frames, every 20000 draws, every 150 reverb measures); the pad is polled each
  frame only when connected, else looked for once a second (a missed XInputGetState is slow).
- Fixed: drawFFP uploaded all 256 bone matrices (16 KB) on every T&L draw, the draws without bones (most) too: ~5 MB
  a frame at ~300 draws (~850 MB/s at 177 fps, ~5 GB/s at 1000 fps). Those now upload their one matrix into a
  64-byte buffer bound at b2 in place of the 256-matrix one (vs_ffp reads only wv[0] there; D3D11 reads past a
  bound buffer's end as 0). Fixed: Renderer::draw scanned every vertex of each pre-transformed draw for a debug
  statistic: now only with E2_D3D11_FRAMESTATS=1. Fixed: getenv("E2_D3D11_PHOTODEBUG") every photo mode frame.
- Kept: the effects (depth copy, passes) run only when on (photo mode, motion blur in bullet time, the room reverb
  every 6 frames with a non-blocking readback).

## OPTIONAL room reverb's measure (2026-12-04)
- For sndmfc's room reverb (docs/sndmfc_port.md): when sndmfc.ini [Reverb] Enable=1 and sndmfc.dll exports
  sndmfc_room, every 6 frames (not in photo mode) the scene's depth is copied (the clear-time snapshot included) and
  measured into a 32 x 18 R32G32_FLOAT target (effects.h `space`), copied into one of 3 staging textures and read
  with D3D11_MAP_FLAG_DO_NOT_WAIT on later frames: median distance of the cells that are not sky, share of sky,
  smoothed (~0.7 s) and sent. effects_check: on the depth ramp 0.5..40.5 m, 576 cells, no sky, median 21.1 m.
