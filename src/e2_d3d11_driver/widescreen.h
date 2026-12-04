// OPTIONAL widescreen (Hor+), not in the original game: e2_d3d11.ini [Display] Widescreen=1.
// The engine's view is 4:3 because P_Camera::validate (e2mfc 0x10014d60) derives the horizontal extent from the
// FOV (+0x200 = tan(fov / 2)) and the vertical one from the camera's rect in a virtual 640 x 480 screen
// (+0x204 = +0x200 x height / width). Projection (P_Camera::prepare) and view-volume culling (getViewPlaneRay)
// both use +0x200 / +0x204, so multiplying +0x200 by k widens the picture and the culling together while the
// vertical view stays (docs/widescreen_study.md). The function is redirected in memory to ours (e2mfc.dll on
// disk is unchanged); k is chosen per frame by the driver (1 in menus).
#pragma once
#include <windows.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

namespace ws {

inline float g_k = 1.f;            // horizontal factor applied by validate
inline unsigned g_validates = 0;   // diagnostics: calls this frame
// photo mode's free camera (1 otherwise): g_cull widens the view volume used for culling (engine and the exe's root
// portal frustum) in both directions; g_portal shrinks the tangents the exe maps portals with, so every portal maps
// to the whole screen (no sub-view cut to the opening as seen from the game's camera). The picture then uses the
// projection kept when photo mode started (Renderer::photoProj), not the camera's.
inline float g_cull = 1.f, g_portal = 1.f;
// OPTIONAL field of view ([Display] FOV, photo mode panel): both tangents of every camera but the overlay camera
// (HUD / text, FOV 75 degrees) times g_fov = tan(new / 2) / tan(70 degrees / 2); the driver keeps it at 1 outside
// levels and in cutscenes. Scaling (not replacing) the tangent keeps the sniper zoom's curve.
inline float g_fov = 1.f;

// The cameras validate has seen (and their vtable, to tell a camera still alive): a camera the game does not update
// (its menu over a paused level) keeps the tangents of its last validate, e.g. the photo mode's field of view.
// refresh() recomputes them when g_fov / g_k change.
struct Seen {
    uint8_t* cam;
    void* vt;
};
inline Seen g_seen[16];
inline int g_nSeen = 0;

// same as the original (0x10014d60), +0x200 times k
inline void __fastcall validate(uint8_t* cam, void*)
{
    if (!((cam[0xe0] >> 6) & 1)) return;
    g_validates++;
    {
        void* vt = *reinterpret_cast<void**>(cam);
        int i = 0;
        while (i < g_nSeen && g_seen[i].cam != cam) ++i;
        if (i < g_nSeen) g_seen[i].vt = vt;
        else g_seen[g_nSeen < 16 ? g_nSeen++ : (g_validates % 16)] = {cam, vt};
    }
    float fov = *reinterpret_cast<float*>(cam + 0x110);
    double t = tan((double)fov * 0.5);
    if (fabsf(fov - 1.3089969f) >= 0.002f) t *= g_fov;  // not the overlay camera
    float l = *reinterpret_cast<float*>(cam + 0x1c4), r = *reinterpret_cast<float*>(cam + 0x1c8);
    float tp = *reinterpret_cast<float*>(cam + 0x1cc), bt = *reinterpret_cast<float*>(cam + 0x1d0);
    *reinterpret_cast<float*>(cam + 0x200) = (float)(t * g_k * g_cull);
    *reinterpret_cast<float*>(cam + 0x204) = (float)(((double)bt - tp) * t / ((double)r - l) * g_cull);
}

// recompute the seen cameras that are still alive (same vtable, memory still writable)
inline void refresh()
{
    for (int i = 0; i < g_nSeen; ++i) {
        uint8_t* c = g_seen[i].cam;
        if (IsBadWritePtr(c, 0x208) || *reinterpret_cast<void**>(c) != g_seen[i].vt) continue;
        validate(c, nullptr);
    }
}

// The exe keeps its own 4:3 copy of that computation for the portals (rooms seen through doors and passages): from
// its camera object's FOV (+0x242) and rect (+0x2f6..+0x302) it builds the root portal frustum (0x67a102) and maps
// the portals to sub-viewports (0x67ae8f). With only the engine widened, rooms behind openings at the sides were
// culled (models vanishing behind corners). Both places get tanX x k, tanY unchanged, through small stubs; the exe
// file is unchanged (fixed base 0x400000, no relocations).
inline uint8_t* make_stub(const uint8_t* code, size_t n, uint8_t* back)
{
    uint8_t* s = (uint8_t*)VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!s) return nullptr;
    memcpy(s, code, n);
    s[n] = 0xe9;
    int32_t rel = (int32_t)(back - (s + n + 5));
    memcpy(s + n + 1, &rel, 4);
    return s;
}
inline bool hook(uint8_t* at, const uint8_t* expect, size_t len, uint8_t* stub)
{
    if (!stub || memcmp(at, expect, len)) return false;
    DWORD old;
    if (!VirtualProtect(at, len, PAGE_EXECUTE_READWRITE, &old)) return false;
    at[0] = 0xe9;
    int32_t rel = (int32_t)(stub - (at + 5));
    memcpy(at + 1, &rel, 4);
    for (size_t i = 5; i < len; ++i) at[i] = 0x90;
    VirtualProtect(at, len, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, len);
    return true;
}
inline bool install_exe(void (*log)(const char*, ...))
{
    uint8_t* exe = reinterpret_cast<uint8_t*>(GetModuleHandleA(nullptr));
    if (exe != reinterpret_cast<uint8_t*>(0x400000)) return log("widescreen: unexpected exe base"), false;
    uint32_t k = (uint32_t)(uintptr_t)&g_k, cu = (uint32_t)(uintptr_t)&g_cull, po = (uint32_t)(uintptr_t)&g_portal;
    uint32_t fv = (uint32_t)(uintptr_t)&g_fov;
    auto fmul = [](uint8_t* c, uint32_t addr) { c[0] = 0xd8, c[1] = 0x0d, memcpy(c + 2, &addr, 4); };  // fmul [addr]
    // A (0x67aec0, the portal -> sub-viewport mapping): fsub [esi+0x2f6]; fdivp st(1)   (then st0 tanY, st1 tanX)
    //   -> fmul [portal]; fmul [fov]; fxch; fmul [k]; fmul [portal]; fmul [fov]; fxch
    static const uint8_t expA[8] = {0xd8, 0xa6, 0xf6, 0x02, 0x00, 0x00, 0xde, 0xf9};
    uint8_t codeA[8 + 6 + 6 + 2 + 6 + 6 + 6 + 2] = {0xd8, 0xa6, 0xf6, 0x02, 0x00, 0x00, 0xde, 0xf9};
    fmul(codeA + 8, po);
    fmul(codeA + 14, fv);
    codeA[20] = 0xd9, codeA[21] = 0xc9;
    fmul(codeA + 22, k);
    fmul(codeA + 28, po);
    fmul(codeA + 34, fv);
    codeA[40] = 0xd9, codeA[41] = 0xc9;
    bool a = hook((uint8_t*)0x67aec0, expA, 8, make_stub(codeA, sizeof codeA, (uint8_t*)0x67aec8));
    // B (0x67a145, the root portal frustum; st0 = tanY): fst [ebp-0x14]; fld [ebp-0x10]
    //   -> fmul [cull]; fmul [fov]; fst [ebp-0x14]; fld [ebp-0x10]; fmul [k]; fmul [cull]; fmul [fov]; fst [ebp-0x10]
    static const uint8_t expB[6] = {0xd9, 0x55, 0xec, 0xd9, 0x45, 0xf0};
    uint8_t codeB[6 + 6 + 6 + 6 + 6 + 6 + 3] = {};
    fmul(codeB, cu);
    fmul(codeB + 6, fv);
    memcpy(codeB + 12, expB, 6);
    fmul(codeB + 18, k);
    fmul(codeB + 24, cu);
    fmul(codeB + 30, fv);
    codeB[36] = 0xd9, codeB[37] = 0x55, codeB[38] = 0xf0;
    bool b = hook((uint8_t*)0x67a145, expB, 6, make_stub(codeB, sizeof codeB, (uint8_t*)0x67a14b));
    log("widescreen: exe portal view %s, portal sub-views %s", b ? "redirected" : "NOT patched (unexpected code)",
        a ? "redirected" : "NOT patched (unexpected code)");
    return a && b;
}

// jump from the original's entry to ours, after checking its first bytes
inline bool install(void (*log)(const char*, ...))
{
    static const uint8_t expect[13] = {0x8a, 0x81, 0xe0, 0x00, 0x00, 0x00, 0xc0, 0xe8, 0x06, 0xa8, 0x01, 0x74, 0x3a};
    static bool done = false;  // DRV_init runs more than once
    if (done) return true;
    HMODULE e2 = GetModuleHandleA("e2mfc.dll");
    if (!e2) return log("widescreen: e2mfc.dll not loaded"), false;
    uint8_t* p = reinterpret_cast<uint8_t*>(e2) + 0x14d60;
    if (memcmp(p, expect, sizeof expect)) return log("widescreen: P_Camera::validate is not the expected code: off"), false;
    DWORD old;
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old)) return false;
    int32_t rel = (int32_t)(reinterpret_cast<uint8_t*>(&validate) - (p + 5));
    p[0] = 0xe9;
    memcpy(p + 1, &rel, 4);
    VirtualProtect(p, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    log("widescreen: P_Camera::validate redirected");
    install_exe(log);
    return done = true;
}

}  // namespace ws
