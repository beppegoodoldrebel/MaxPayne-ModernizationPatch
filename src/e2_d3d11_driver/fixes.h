// OPTIONAL game fixes applied in memory (MaxPayne.exe is not changed on disk). e2_d3d11.ini [Fixes].
//
// HighFpsJump (docs/high_fps_study.md): at very high frame rates, shoot-dodges die on the ground. C_Jump (0x699820)
// gives the free fall an upward velocity (4.5 m/s for a shoot-dodge); in the same step X_Character::updateLowerBody
// (0x68c960) moves the character by v * dt and checks the ground contacts. In bullet time (scale ~0.25) the first step
// lifts Max 7-8 mm at 180 fps (he leaves the floor: the jump goes on) but 0.6 mm at ~1750 fps: he still touches it,
// the step ends "not free" and the free-fall velocity is set to zero (0x68d614 -> 0x72c5a0). Measured with
// [Debug] MoveLog.
// Tried and dropped: answering "no ground contact" while rising (the floor stays in the contact list, Max jitters by
// 0.5 mm); merging short updateLowerBody steps (X_Character::update splits the frame at animation events computed
// from the animation state, which then lags: zero-length steps, endless loop).
// Fix: when the first step would rise less than 1.2 cm, C_Jump also lifts the character the difference against
// gravity, what the first step of a jump does by itself at normal frame rates, so he is off the floor before the
// contacts are checked (adaptive, see jump_hook; tested up to 1000 fps).
// The entry of 0x699820 (thiscall, one argument, ret 4; 6 bytes push ebp / mov ebp,esp / sub esp,0x14) jumps here.
#pragma once
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

namespace fixes {

// ---- the updateLowerBody call (0x6885e4) for the movement log ----
typedef void(__thiscall* lower_t)(void*, void*, float);
inline void(__fastcall* g_lowerNext)(uint8_t*, void*, void*, float) = nullptr;
inline void __fastcall lower_body(uint8_t* self, void*, void* tu, float rest)
{
    if (g_lowerNext) g_lowerNext(self, nullptr, tu, rest);
    else reinterpret_cast<lower_t>(0x68c960)(self, tu, rest);
}

inline bool redirect_call(uintptr_t at, uintptr_t expect, const void* to)
{
    uint8_t* p = reinterpret_cast<uint8_t*>(at);
    if (IsBadReadPtr(p, 5) || p[0] != 0xE8 || at + 5 + *reinterpret_cast<int32_t*>(p + 1) != expect) return false;
    DWORD old;
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old)) return false;
    *reinterpret_cast<int32_t*>(p + 1) = static_cast<int32_t>(reinterpret_cast<uintptr_t>(to) - (at + 5));
    VirtualProtect(p, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    return true;
}

inline bool install_lower_body(void (*log)(const char*, ...))
{
    static int done = 0;
    if (done) return done > 0;
    bool ok = redirect_call(0x6885e4, 0x68c960, reinterpret_cast<const void*>(&lower_body));
    done = ok ? 1 : -1;
    log("fixes: updateLowerBody call 0x6885e4 %s", ok ? "redirected" : "NOT redirected (code not as expected)");
    return ok;
}

// ---- 32-bit textures without the startup dialog ----
// The startup dialog copies "the chosen mode supports 32-bit textures" (P_DisplayMode::supports32BitTextures) into the
// exe byte 0x8a6307 (0x404592). The "Texture Color Depth" getter 0x4043c0 returns 16-bit when that byte is 0 and the
// setting is 32-bit (0x4043e4..0x4043f3). With -nodialog (the launcher) the dialog never runs, the byte stays 0 and the
// game would load its textures in 16-bit. Every mode of this driver supports 32-bit textures, so the byte is set at
// load (the dialog, when it runs, writes it again from the mode). Same finding: ref/maxpayne-re-main patches.py.
inline void set_32bit_textures(void (*log)(const char*, ...))
{
    static const uint8_t getter[] = {0x8a, 0x0d, 0x07, 0x63, 0x8a, 0x00, 0x84, 0xc9};  // mov cl,[0x8a6307]; test cl,cl
    const uint8_t* g = reinterpret_cast<const uint8_t*>(0x4043e4);
    if (IsBadReadPtr(g, sizeof getter) || memcmp(g, getter, sizeof getter)) {
        log("fixes: 32-bit textures flag not set (exe code not as expected)");
        return;
    }
    *reinterpret_cast<volatile uint8_t*>(0x8a6307) = 1;
    log("fixes: 32-bit texture flag set (startup dialog skipped or not)");
}

// ---- mods (.mpm) without the startup dialog ----
// The startup dialog lists the *.MPM files of the game folder (CMaxPayneStartupDialog::OnInitDialog 0x405f00) and its
// Play button (0x4073d0) calls R_File::enablePriorityArchive(File, "<name>.MPM") (0x4077b9, the only call site): that
// archive is then searched before every *.RAS (rlmfc 0x10012ee0). The choice is kept in the registry, "Customized
// Game" (read by 0x406740). With -nodialog (the launcher) nothing calls it and no mod can be played. So, only when
// -nodialog is on the command line, the driver makes the same call with the registry's choice, at the first DRV_init
// (when the game starts the renderer, before its data is loaded; not from the P_D3D11 constructor, which runs in
// DllMain: the call threw there and the driver was not registered). With the dialog, the dialog does it.
typedef void(__thiscall* enable_archive_t)(void*, const char*);
inline DWORD call_enable_archive(enable_archive_t en, void* file, const char* name)  // 0 = done, else the SEH code
{
    __try {
        en(file, name);
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return GetExceptionCode();
    }
}
inline void enable_mod(void (*log)(const char*, ...))
{
    char cl[1024];
    snprintf(cl, sizeof cl, "%s", GetCommandLineA());
    _strlwr(cl);
    if (!strstr(cl, "-nodialog")) return;
    char name[260] = {};
    HKEY k;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Remedy Entertainment\\Max Payne\\Customized Game", 0, KEY_READ, &k))
        return;
    DWORD t = 0, sz = sizeof name - 1;
    if (RegQueryValueExA(k, "Customized Game", nullptr, &t, (BYTE*)name, &sz) || t != REG_SZ) name[0] = 0;
    RegCloseKey(k);
    if (!name[0]) return log("mods: none chosen (unmodified game)");
    char file[300], path[MAX_PATH];
    snprintf(file, sizeof file, "%s.MPM", name);
    GetModuleFileNameA(nullptr, path, MAX_PATH);
    if (char* s = strrchr(path, '\\')) snprintf(s + 1, MAX_PATH - (s + 1 - path), "%s", file);
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) return log("mods: %s not found: unmodified game", path);
    HMODULE rl = GetModuleHandleA("rlmfc.dll");
    enable_archive_t en =
        rl ? (enable_archive_t)GetProcAddress(rl, "?enablePriorityArchive@R_File@@QAEXPBD@Z") : nullptr;
    void** filep = rl ? (void**)GetProcAddress(rl, "?File@@3PAVR_File@@A") : nullptr;
    if (!en || !filep || !*filep) return log("mods: rlmfc.dll R_File not found: %s NOT loaded", file);
    // relative, as the dialog passes it (R_File works in the exe's folder); a failure is logged, the game goes on
    if (DWORD code = call_enable_archive(en, *filep, file))
        return log("mods: enabling %s failed (exception %08lx): unmodified game", file, code);
    log("mods: %s enabled (priority archive, as the startup dialog would)", file);
}

// ---- HighFpsJump ----
inline float g_frameTime = 1.f / 60;  // real seconds of the last frame (set by the driver at each present)
inline unsigned g_lifts = 0;
typedef void(__thiscall* jump_t)(void*, void*);
inline uint8_t* g_jumpTramp = nullptr;  // the 6 original bytes, then jmp 0x699826

// The game mode object (photomode.h game_mode, set by the driver): its game speed f32[GM+0x63] (bullet time and
// shoot-dodges 0.2).
inline uint8_t* (*g_gameMode)() = nullptr;
inline float g_minRise = 0.012f;  // the first step of a jump must lift at least this (metres)

// Adaptive (user, 2026-12-01: shoot-dodges still died sometimes at 180 fps, where the lift was off): the rise of the
// first step is estimated as (upward jump speed) x (frame time x game speed); when it is below g_minRise the
// character is lifted the difference. At 60 fps a shoot-dodge's first step already rises ~1.5 cm (4.5 m/s x
// 0.2 / 60): nothing changes there; at 180 fps it rose 5 mm (sometimes not enough: measured 7-8 mm passed, 0.6 mm
// died), now 1.2 cm.
inline void __fastcall jump_hook(uint8_t* c, void*, void* msg)
{
    reinterpret_cast<jump_t>(g_jumpTramp)(c, msg);
    const float* g = reinterpret_cast<const float*>(c + 0x405);  // X_FreeFall (+0x404) gravity
    const float* v = reinterpret_cast<const float*>(c + 0x411);  // and velocity (C_Jump just set it)
    float len = sqrtf(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]);
    if (!(len > 0)) return;
    float up = -(v[0] * g[0] + v[1] * g[1] + v[2] * g[2]) / len;  // upward speed
    if (!(up > 0)) return;
    float speed = 1.f;
    if (uint8_t* gm = g_gameMode ? g_gameMode() : nullptr) {
        float s = *reinterpret_cast<const float*>(gm + 0x63);
        if (s > 0.001f && s <= 1.f) speed = s;
    }
    float frame = g_frameTime > 0.1f ? 0.1f : g_frameTime;
    float rise = up * frame * speed;
    if (rise >= g_minRise) return;  // the original
    float lift = g_minRise - rise;
    float* pos = reinterpret_cast<float*>(c + 0x72);  // level object (+0x1e) position (+0x54)
    for (int i = 0; i < 3; ++i) pos[i] -= g[i] / len * lift;
    ++g_lifts;
}

inline void install_high_fps_jump(void (*log)(const char*, ...))
{
    static bool done = false;
    if (done) return;
    done = true;
    uint8_t* f = reinterpret_cast<uint8_t*>(0x699820);
    static const uint8_t want[6] = {0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x14};
    if (IsBadReadPtr(f, 6) || memcmp(f, want, 6)) return log("fixes: HighFpsJump NOT installed (code not as expected)");
    g_jumpTramp = static_cast<uint8_t*>(VirtualAlloc(nullptr, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!g_jumpTramp) return;
    memcpy(g_jumpTramp, want, 6);
    g_jumpTramp[6] = 0xE9;
    *reinterpret_cast<int32_t*>(g_jumpTramp + 7) = static_cast<int32_t>(0x699826 - reinterpret_cast<uintptr_t>(g_jumpTramp + 11));
    DWORD old;
    VirtualProtect(f, 6, PAGE_EXECUTE_READWRITE, &old);
    f[0] = 0xE9;
    *reinterpret_cast<int32_t*>(f + 1) = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&jump_hook) - 0x699825);
    f[5] = 0x90;
    VirtualProtect(f, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), f, 6);
    log("fixes: HighFpsJump on (C_Jump 0x699820: the first step of a jump rises at least %.1f cm)", g_minRise * 100);
}

}  // namespace fixes
