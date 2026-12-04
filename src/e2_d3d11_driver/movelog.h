// DEBUG (e2_d3d11.ini [Debug] MoveLog=1): Max's movement step by step into e2driver\movelog.csv, to study the short
// jumps / shoot-dodges at high frame rates (docs/high_fps_study.md).
// X_Character::update (0x687f20) calls X_Character::updateLowerBody (0x68c960, thiscall (X_TimeUpdate*, float),
// ret 8) once per sub-step, from 0x6885e4 only; that call is redirected to log() around the original.
// Player = [[GameMode+0x1080]+8] (game mode from photomode.h). Character fields (ref map + decompilation):
//   +0x72 position (object +0x1e, +0x54), +0x228 ground-snap lockout, +0x26d airborne, +0x26e falling,
//   +0x405 gravity / +0x411 free-fall velocity / +0x41d free (X_FreeFall at +0x404), +0x41e carried velocity,
//   +0x469 no ground contact, [+0x3a0]+0x39b animation root-motion delta of the step.
// X_TimeUpdate: +4 scaled dt, +0xc scale, +0x10 real dt.
#pragma once
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include "photomode.h"
#include "fixes.h"

namespace movelog {

inline FILE* g_file = nullptr;
inline unsigned g_frame = 0, g_lines = 0;
inline void* g_orig = reinterpret_cast<void*>(0x68c960);
typedef void(__thiscall* lower_t)(void*, void*, float);

inline uint8_t* player()
{
    uint8_t* gm = photo::game_mode();
    if (!gm) return nullptr;
    uint8_t* w = *reinterpret_cast<uint8_t**>(gm + 0x1080);
    if (!w || IsBadReadPtr(w, 12)) return nullptr;
    uint8_t* c = *reinterpret_cast<uint8_t**>(w + 8);
    return c && !IsBadReadPtr(c, 0x800) ? c : nullptr;
}

inline void __fastcall lower_body(uint8_t* self, void*, void* tu, float rest)
{
    bool me = g_file && g_lines < 600000 && self == player();
    uint8_t free0 = me ? self[0x469] : 0, air0 = me ? self[0x26d] : 0;
    float y0 = me ? *reinterpret_cast<float*>(self + 0x76) : 0;
    reinterpret_cast<lower_t>(g_orig)(self, tu, rest);
    if (!me) return;
    auto f = [&](unsigned off) { return *reinterpret_cast<float*>(self + off); };
    const float* t = reinterpret_cast<const float*>(static_cast<uint8_t*>(tu) + 4);
    const float* anim = nullptr;
    uint8_t* mo = *reinterpret_cast<uint8_t**>(self + 0x3a0);
    if (mo && !IsBadReadPtr(mo + 0x39b, 12)) anim = reinterpret_cast<const float*>(mo + 0x39b);
    fprintf(g_file,
            "%u,%.6f,%.3f,%.6f,%.4f,%.4f,%.4f,%.5f,%d,%d,%d,%d,%d,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.5f,%.5f,%.5f\n",
            g_frame, t[0], t[2], t[3], f(0x72), f(0x76), f(0x7a), f(0x76) - y0, free0, self[0x469], air0, self[0x26d],
            self[0x26e], f(0x228), f(0x41e), f(0x422), f(0x426), f(0x411), f(0x415), f(0x419), anim ? anim[0] : 0,
            anim ? anim[1] : 0, anim ? anim[2] : 0);
    if (++g_lines % 512 == 0) fflush(g_file);
}

// the call at 0x6885e4 goes through fixes::lower_body, which hands each (merged) step to lower_body here
inline bool install(const char* path, void (*log)(const char*, ...))
{
    if (g_file) return true;
    if (!fixes::install_lower_body(log)) return false;
    g_file = fopen(path, "w");
    if (!g_file) return false;
    setvbuf(g_file, nullptr, _IOFBF, 1 << 20);
    fprintf(g_file, "frame,dt,scale,realdt,x,y,z,dy,free_before,free,air_before,air,falling,snaplock,"
                    "carried_vx,carried_vy,carried_vz,fall_vx,fall_vy,fall_vz,anim_dx,anim_dy,anim_dz\n");
    fixes::g_lowerNext = &lower_body;
    log("movelog: updateLowerBody logged into %s", path);
    return true;
}

}  // namespace movelog
