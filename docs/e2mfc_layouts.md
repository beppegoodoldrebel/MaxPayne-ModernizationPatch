# e2mfc class layouts for the render driver

Goal: exact sizes, vtables and field offsets of the e2mfc.dll classes a replacement render driver derives from or
reads, so a Direct3D 11 driver can be written against them. Output: `include/e2/e2mfc_draft.h` (generated).

**Status 2026-11-26:** the header compiles with MSVC x86 (VS Build Tools 2026, `tools/build_layout_check.bat`), and
`tools/check_compiled_layout.py` reports **31/31 classes matching the game**: the vtable MSVC builds from the header
has the same slot count as the real e2mfc vtable and every named method sits in the right slot; sizeof equals the
size from new sites where one is known; the runtime-verified P_Driver offsets pass `static_assert(offsetof(...))`.
6 slots are still unnamed (`slot_N`), field names are mostly `f_XX`.

## Pipeline (all rerunnable)

| Step | Tool | Output |
|---|---|---|
| RTTI classes and vtables, named slots | `tools/rtti_vtables.py` | `out/rtti/*.tsv`, `docs/driver_vtables.tsv` |
| `this`-relative accesses of every exported __thiscall method (asm, capstone) | `tools/class_fields.py` | `docs/class_fields_asm.tsv` (+ raw in `out/layout/`) |
| sizes from `push SIZE; call new; ... call ??0Class` and inlined-ctor vtable stores | `tools/class_sizes.py` | `docs/class_sizes.tsv` |
| Ghidra 12.2 analysis + full decompilation of e2mfc and the driver | `tools/ghidra_headless.bat`, `tools/ghidra_scripts/ExportDecompilation.java` | project `ghidra/MaxPayne`, C in `ghidra/export/{e2mfc,driver}/` |
| typed accesses in the decompiled C (`*(int *)(param_1 + 0x8c)` on `P_Map *param_1`) | `tools/decomp_fields.py` | `docs/class_fields_decomp.tsv` |
| verified names and types (take precedence) | hand-written | `docs/layout_overrides.tsv` |
| header | `tools/gen_headers.py out/layout out/rtti include/e2/e2mfc_draft.h` | `include/e2/e2mfc_draft.h` |
| live check on the running game | `tools/verify_layout.py "<game>" out/verify --kill -- -skipstartup` | `docs/verify_p_d3d.json` |
| compile check (x86 MSVC, static_asserts) | `tools/build_layout_check.bat` | `out/build/layout_check.exe` |
| compiled vs real vtables and sizes (`cl /d1reportAllClassLayout`) | `tools/check_compiled_layout.py` | `out/build/layout_report.txt` |

Generator rules learnt from the compiler: identical code folding gives several base slots the same exported body,
so such slots take the name a descendant class gives them; the scalar deleting destructor is the base's only slot
with a body and no exported name; MSVC lists overloads of one name in reverse declaration order, so adjacent
same-name slots are declared reversed; a derived class does not redeclare an inherited slot it cannot name; a base
class keeps only the fields its constructor writes (accesses beyond come from derived objects seen through a base
pointer, e.g. P_Buffer +0x7c).

Ghidra: run only through `tools/ghidra_headless.bat` (sets settings/cache dirs outside AppData, see the YodaRE notes);
scripts must be saved as UTF-8 **without BOM** or Java refuses them.

## Findings

- **Packing is not uniform.** Some classes are naturally aligned (P_Driver: bool at +0x24, then a dword at +0x28),
  others are packed to 1 byte (P_Buffer: pointer at +0x26 after bools at +0x24/+0x25; P_D3DVertexBuffer embeds a
  P_D3DDDVertexBuffer at +0x7d; sizes 0x27, 0x32, 0x46; the current P_DisplayMode lives at an odd address). The draft
  header is `pack(1)` with explicit `pad_XX` arrays, so every stated offset holds either way.
- Sizes found (new sites): P_D3D 0x124, P_Material 0xd4, P_Map 0xb8, P_D3DVertexBuffer 0xc4, P_D3DDDVertexBuffer 0x46,
  P_D3DDDIndexBuffer 0x32, P_D3DOutputPrimitive 0x27, P_D3DVirtualObject 0x34, P_D3DTriangleMesh/SkinMesh 0x2c,
  P_D3DParticleBuffer 0x78, P_D3DParticlePrimitive 0x4c, P_D3DMap 0x38, P_D3DCPUDriver 0x10 (30 classes in total).
- Base-class extents from what the constructors write: P_Driver up to +0xc9 (so P_D3D's own fields are +0xc9..+0x124),
  P_Buffer +0x2a, P_Primitive +0x11, P_TriangleMeshBase +0x28, P_OutputPrimitive +0x14, P_DriverCaps +0x148,
  P_DisplayMode +0xb7, P_DriverMap +0x25.
- P_Material is well covered: lighting/fog/alpha/diffuse/specular/normal sources (enums), ambient/diffuse/specular/
  emissive colours, fog colour, specular exponent, texture factor, alpha reference, culling and depth-buffer modes,
  vertex/pixel shader slots, sort priority, changed flag.
- Verified on the live game (frame 120, 1440x1080): P_Driver +0x04 width, +0x08 height, +0x0c bits per pixel,
  +0x10 bytes per pixel, +0x14 buffering (3), +0x1c current P_DisplayMode*, +0x30 render target (NULL = back buffer),
  +0xc8 in-scene flag; P_D3D +0x118 / +0x11c vertex / index buffer managers. **Correction found by the live check:**
  P_Driver +0x54 is the active `P_Driver::P_HWAccelerationLevel*`, not the `P_DriverCaps*` the getter heuristic said.

## Known weaknesses of the draft

- Getter/setter typing attaches a method's return type to the first field it reads, which is wrong when the method
  goes through a pointer (P_Material +0x04 = P_MaterialInfo*, but every getter that reads through it is listed there).
- Ghidra reuses local variables across types, so a decompiled cast is sometimes typed with an unrelated class
  (P_Material +0x0c shows `P_DirectionalLight*`; the getter says `P_Map*` = textures).
- Interfaces with no exported bodies (P_VertexBuffer, P_DDVertexBuffer, P_DDIndexBuffer) have vtables but no fields
  yet; their data lives in the derived driver classes.
- Template and nested types (`M_Matrix4x3Template<float>`, `std::rv<int>`, `P_Driver::ClearingMode`) are written as
  they demangle; they need real declarations before the header compiles.

## Next

1. DONE: compiler installed, header compiles, 31/31 classes match.
2. Name the fields the driver really uses (P_Map: size, format, levels, driver map; P_VertexFormat; P_MaterialInfo
   passes; P_Buffer counts) from the decompiled driver functions, and verify each with `verify_layout.py`-style dumps.
3. First DX11 driver skeleton: register, create device/swap chain, clear and present.
