// Compile-time checks of the draft e2mfc layouts (include/e2/e2mfc_draft.h).
// Built for x86 with MSVC: tools/build_layout_check.bat. Nothing runs; the build succeeding is the test.
#include <cstddef>
#include "e2/e2mfc_draft.h"

#pragma warning(disable : 4200)

// Offsets verified on the running game (docs/layout_overrides.tsv, tools/verify_layout.py).
// offsetof on classes with virtual functions is conditionally supported; MSVC gives the real offset.
#define CHECK_OFFSET(T, m, off) static_assert(offsetof(T, m) == off, #T "::" #m " offset")

CHECK_OFFSET(P_Driver, width, 0x04);
CHECK_OFFSET(P_Driver, height, 0x08);
CHECK_OFFSET(P_Driver, bitsPerPixel, 0x0c);
CHECK_OFFSET(P_Driver, bytesPerPixel, 0x10);
CHECK_OFFSET(P_Driver, buffering, 0x14);
CHECK_OFFSET(P_Driver, currentDisplayMode, 0x1c);
CHECK_OFFSET(P_Driver, renderTarget, 0x30);
CHECK_OFFSET(P_Driver, activeHWAccelerationLevel, 0x54);
CHECK_OFFSET(P_Driver, inScene, 0xc8);

static_assert(sizeof(void*) == 4, "the driver must be built for x86");

int main() { return 0; }
