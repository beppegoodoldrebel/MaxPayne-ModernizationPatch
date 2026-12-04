// OPTIONAL photo mode (not in the original game), e2_d3d11.ini [PhotoMode]:
//  - Toggle key (default Home): freezes the game and hides the HUD / text / menus (draws of other scenes than the
//    level's); again: back to the game. (F10 is taken: the game quits on it.)
//  - Capture key (default End, in photo mode): the picture at the game's resolution, saved as PNG in
//    <game>\screenshots.
// Freezing: every clock of the game (R_Timer, R_System::getAppAge, the frame delta) is rlmfc reading
// QueryPerformanceCounter; rlmfc's import of it is pointed at a clock that stands still while frozen and then
// continues without the paused time. The files on disk are unchanged.
#pragma once
#include <windows.h>
#include <wincodec.h>
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <vector>

namespace photo {

inline bool g_frozen = false;
inline LONGLONG g_frozenAt = 0, g_paused = 0;
inline BOOL(WINAPI* g_realQpc)(LARGE_INTEGER*) = nullptr;

inline BOOL WINAPI qpc(LARGE_INTEGER* c)
{
    if (g_frozen) {
        c->QuadPart = g_frozenAt;
        return TRUE;
    }
    BOOL r = g_realQpc(c);
    c->QuadPart -= g_paused;
    return r;
}
inline void freeze(bool on)
{
    if (!g_realQpc || on == g_frozen) return;
    LARGE_INTEGER n;
    g_realQpc(&n);
    if (on) {
        g_frozenAt = n.QuadPart - g_paused;
        g_frozen = true;
    } else {
        g_paused = n.QuadPart - g_frozenAt;
        g_frozen = false;
    }
}

// rlmfc's import of KERNEL32!QueryPerformanceCounter -> qpc
inline bool hook_clock(void (*log)(const char*, ...))
{
    if (g_realQpc) return true;
    uint8_t* m = reinterpret_cast<uint8_t*>(GetModuleHandleA("rlmfc.dll"));
    if (!m) return log("photo mode: rlmfc.dll not loaded"), false;
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(m);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS32*>(m + dos->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(m + dir.VirtualAddress); d->Name; ++d) {
        if (_stricmp(reinterpret_cast<char*>(m + d->Name), "KERNEL32.dll")) continue;
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA32*>(m + d->OriginalFirstThunk);
        auto* iat = reinterpret_cast<IMAGE_THUNK_DATA32*>(m + d->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++iat) {
            if (names->u1.Ordinal & IMAGE_ORDINAL_FLAG32) continue;
            auto* ibn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(m + names->u1.AddressOfData);
            if (strcmp(reinterpret_cast<char*>(ibn->Name), "QueryPerformanceCounter")) continue;
            DWORD old;
            VirtualProtect(&iat->u1.Function, 4, PAGE_READWRITE, &old);
            g_realQpc = reinterpret_cast<BOOL(WINAPI*)(LARGE_INTEGER*)>(iat->u1.Function);
            iat->u1.Function = reinterpret_cast<DWORD>(&qpc);
            VirtualProtect(&iat->u1.Function, 4, old, &old);
            log("photo mode: rlmfc's clock redirected");
            return true;
        }
    }
    log("photo mode: rlmfc's QueryPerformanceCounter import not found");
    return false;
}

// ---- free camera ----
// The mouse: the game holds it in exclusive DirectInput (the system cursor stays in the centre), so ours is a second,
// non-exclusive DirectInput device on it, read only in photo mode.
struct Mouse {
    IDirectInput8A* di = nullptr;
    IDirectInputDevice8A* dev = nullptr;
    bool init(HWND w)
    {
        if (dev) return true;
        if (FAILED(DirectInput8Create(GetModuleHandleA(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8A, (void**)&di, nullptr)))
            return false;
        if (FAILED(di->CreateDevice(GUID_SysMouse, &dev, nullptr)) || FAILED(dev->SetDataFormat(&c_dfDIMouse2)) ||
            FAILED(dev->SetCooperativeLevel(w, DISCL_NONEXCLUSIVE | DISCL_BACKGROUND))) {
            if (dev) dev->Release(), dev = nullptr;
            return false;
        }
        return true;
    }
    // movement since the last call (counts)
    void read(long& dx, long& dy)
    {
        long w;
        bool b[3];
        read_full(dx, dy, w, b);
    }
    // movement, wheel and the first three buttons
    void read_full(long& dx, long& dy, long& wheel, bool buttons[3])
    {
        dx = dy = wheel = 0;
        buttons[0] = buttons[1] = buttons[2] = false;
        if (!dev) return;
        DIMOUSESTATE2 s;
        if (FAILED(dev->GetDeviceState(sizeof s, &s))) {
            dev->Acquire();
            if (FAILED(dev->GetDeviceState(sizeof s, &s))) return;
        }
        dx = s.lX, dy = s.lY, wheel = s.lZ;
        for (int i = 0; i < 3; ++i) buttons[i] = (s.rgbButtons[i] & 0x80) != 0;
    }
};

// ---- the game's input, blocked while the photo mode panel is open ----
// The game reads keyboard and mouse through the old dinput.dll (DirectInputCreateA). Its device class's GetDeviceState
// (slot 9) and GetDeviceData (slot 10) are replaced, in every interface vtable of the class, by versions that return
// nothing (keys up, no movement, no events) while g_blockInput is set. The driver's own mouse is a DirectInput 8 device
// (dinput8.dll, other vtables) and is not affected.
// While the panel is open (user, 2026-11-29: the camera must still move): the keyboard reaches the game except the
// keys in g_blockKeys (Escape and the photo mode's own keys, DIK codes); the mouse reaches it only while
// g_passMouse is set (right button held: the mouse turns the camera, the panel's cursor stands still), without its
// buttons. A device whose type cannot be read gets nothing, as before.
inline bool g_blockInput = false;
inline bool g_passMouse = false;
inline bool g_blockKeys[256] = {};
// Keys the game never gets, photo mode on or off (review 2026-12-03): the photo mode's own keys (toggle, capture,
// panel). The toggle key also reached the game on the press that started photo mode, and the paused game queued
// the ones pressed during it and acted on them when it resumed. Keyboard only, through the same hooks.
inline bool g_alwaysKeys[256] = {};
inline bool g_anyAlwaysKey = false;
// The mouse movement the game reads while playing (counts, |x| + |y|; the pad's look stick arrives as mouse moves
// too): the gameplay motion blur splits the camera's turn between the mouse and the camera following Max by it
// (driver.cpp camera_blur, MotionBlurTurn / MotionBlurTurnCamera). Read and reset by the driver each frame.
inline long g_mouseMoved = 0;
typedef HRESULT(__stdcall* gds_t)(void*, DWORD, void*);
typedef HRESULT(__stdcall* gdd_t)(void*, DWORD, void*, DWORD*, DWORD);
inline void** g_inVt[4];
inline gds_t g_inGds[4];
inline gdd_t g_inGdd[4];
inline int g_inN = 0;
inline int in_index(void* self)
{
    void** vt = *static_cast<void***>(self);
    for (int i = 0; i < g_inN; ++i)
        if (g_inVt[i] == vt) return i;
    return 0;
}
// DIDEVTYPE of a device (2 mouse, 3 keyboard, 0 unknown) via GetCapabilities (slot 3), cached per device
inline int dev_type(void* self)
{
    static void* devs[16];
    static int types[16], n = 0;
    for (int i = 0; i < n; ++i)
        if (devs[i] == self) return types[i];
    struct Caps { DWORD size, flags, devType, axes, buttons, povs, ffRate, ffGain, ffDur, ffFirmware, ffDriver; } c = {};
    c.size = sizeof c;  // DIDEVCAPS (DirectX 5+)
    typedef HRESULT(__stdcall * caps_t)(void*, Caps*);
    int t = SUCCEEDED(reinterpret_cast<caps_t>((*static_cast<void***>(self))[3])(self, &c)) ? (int)(c.devType & 0xff) : 0;
    if (n < 16) devs[n] = self, types[n++] = t;
    return t;
}
inline void (*g_inLog)(const char*, ...) = nullptr;
// debug: how the game reads each device while the panel is open (first calls only)
inline void in_trace(const char* what, void* self, int t, DWORD cb, DWORD n)
{
    // each distinct (call, device, passMouse, count > 0) once, at most 24 lines
    static uintptr_t seen[24];
    static int ns = 0;
    if (!g_inLog || !g_blockInput || ns >= 24) return;
    uintptr_t key = reinterpret_cast<uintptr_t>(self) ^ (reinterpret_cast<uintptr_t>(what) << 4) ^
                    (g_passMouse ? 1u : 0u) ^ (n ? 2u : 0u);
    for (int i = 0; i < ns; ++i)
        if (seen[i] == key) return;
    seen[ns++] = key;
    g_inLog("photo input: %s device %p type %d size %lu count %lu passMouse %d", what, self, t, cb, n, (int)g_passMouse);
}
inline HRESULT __stdcall hk_get_state(void* self, DWORD cb, void* data)
{
    HRESULT r = g_inGds[in_index(self)](self, cb, data);
    if (FAILED(r) || !data) return r;
    if (!g_blockInput) {  // only the photo mode's own keys are hidden; the mouse's movement is counted
        int t = dev_type(self);
        if (g_anyAlwaysKey && cb == 256 && t == 3)
            for (int k = 0; k < 256; ++k)
                if (g_alwaysKeys[k]) static_cast<uint8_t*>(data)[k] = 0;
        if (t == 2 && cb >= 8) {
            const LONG* m = static_cast<const LONG*>(data);
            g_mouseMoved += labs(m[0]) + labs(m[1]);
        }
        return r;
    }
    int t = dev_type(self);
    in_trace("GetDeviceState", self, t, cb, 0);
    if (t == 3 && cb == 256) {  // keyboard: only our keys are hidden
        for (int k = 0; k < 256; ++k)
            if (g_blockKeys[k] || g_alwaysKeys[k]) static_cast<uint8_t*>(data)[k] = 0;
    } else if (t == 2 && g_passMouse && cb >= 16) {  // mouse turning the camera: movement only
        memset(static_cast<uint8_t*>(data) + 8, 0, cb - 8);  // wheel and buttons
    } else
        memset(data, 0, cb);
    return r;
}
inline HRESULT __stdcall hk_get_data(void* self, DWORD cb, void* od, DWORD* inout, DWORD flags)
{
    HRESULT r = g_inGdd[in_index(self)](self, cb, od, inout, flags);
    if (FAILED(r) || !inout) return r;
    if (!g_blockInput) {  // only the photo mode's own keys are taken out of the keyboard's events
        if (!od || cb < 8) return r;
        int t = dev_type(self);
        if (t == 2) {  // the mouse's X / Y events: their movement is counted
            const uint8_t* e = static_cast<const uint8_t*>(od);
            for (DWORD i = 0; i < *inout; ++i) {
                DWORD ofs = *reinterpret_cast<const DWORD*>(e + i * cb);
                if (ofs == 0 || ofs == 4) g_mouseMoved += labs(*reinterpret_cast<const LONG*>(e + i * cb + 4));
            }
            return r;
        }
        if (!g_anyAlwaysKey || t != 3) return r;
        uint8_t* e = static_cast<uint8_t*>(od);
        DWORD keep = 0;
        for (DWORD i = 0; i < *inout; ++i) {
            DWORD ofs = *reinterpret_cast<DWORD*>(e + i * cb);
            if (ofs < 256 && g_alwaysKeys[ofs]) continue;
            if (keep != i) memmove(e + keep * cb, e + i * cb, cb);
            ++keep;
        }
        *inout = keep;
        return r;
    }
    int t = dev_type(self);
    in_trace(od ? "GetDeviceData" : "GetDeviceData (count / flush)", self, t, cb, *inout);
    bool passes = t == 3 || (t == 2 && g_passMouse);
    if (!od) {  // a count query or a flush: the count of a passing device stays, its events are filtered when read
        if (!passes) *inout = 0;
        return r;
    }
    if (cb < 8 || (t != 2 && t != 3)) {
        *inout = 0;
        return r;
    }
    // DIDEVICEOBJECTDATA: dwOfs, dwData, ... (cb bytes each): keep the events the game may have
    uint8_t* e = static_cast<uint8_t*>(od);
    DWORD keep = 0;
    for (DWORD i = 0; i < *inout; ++i) {
        DWORD ofs = *reinterpret_cast<DWORD*>(e + i * cb);
        bool ok = t == 3 ? ofs < 256 && !g_blockKeys[ofs] && !g_alwaysKeys[ofs] : g_passMouse && ofs < 8;  // mouse: X / Y only
        if (ok) {
            if (keep != i) memmove(e + keep * cb, e + i * cb, cb);
            ++keep;
        }
    }
    *inout = keep;
    return r;
}
inline bool hook_game_input(void (*log)(const char*, ...))
{
    g_inLog = log;
    if (g_inN) return true;
    HMODULE m = GetModuleHandleA("dinput.dll");
    if (!m) return log("photo mode: dinput.dll not loaded, game input not blocked by the panel"), false;
    typedef HRESULT(WINAPI * create_t)(HINSTANCE, DWORD, void**, void*);
    create_t create = reinterpret_cast<create_t>(GetProcAddress(m, "DirectInputCreateA"));
    void* di = nullptr;
    if (!create || FAILED(create(GetModuleHandleA(nullptr), 0x0700, &di, nullptr)) || !di) return false;
    static const GUID sysMouse = {0x6F1D2B60, 0xD5A0, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
    static const GUID iids[3] = {{0x5944E680, 0xC92E, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}},
                                 {0x5944E682, 0xC92E, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}},
                                 {0x57D7C6BC, 0x2356, 0x11D3, {0x8E, 0x9D, 0x00, 0xC0, 0x4F, 0x68, 0x44, 0xAE}}};
    typedef HRESULT(__stdcall * createdev_t)(void*, REFGUID, void**, void*);
    typedef HRESULT(__stdcall * qi_t)(void*, REFIID, void**);
    typedef ULONG(__stdcall * rel_t)(void*);
    void** div = *static_cast<void***>(di);
    void* dev = nullptr;
    if (SUCCEEDED(reinterpret_cast<createdev_t>(div[3])(di, sysMouse, &dev, nullptr)) && dev) {
        for (const GUID& iid : iids) {
            void* itf = nullptr;
            if (FAILED(reinterpret_cast<qi_t>((*static_cast<void***>(dev))[0])(dev, iid, &itf)) || !itf) continue;
            void** vt = *static_cast<void***>(itf);
            bool seen = false;
            for (int i = 0; i < g_inN; ++i) seen |= g_inVt[i] == vt;
            if (!seen && g_inN < 4 && vt[9] != reinterpret_cast<void*>(&hk_get_state)) {
                DWORD old;
                if (VirtualProtect(&vt[9], 8, PAGE_READWRITE, &old)) {
                    g_inVt[g_inN] = vt;
                    g_inGds[g_inN] = reinterpret_cast<gds_t>(vt[9]);
                    g_inGdd[g_inN] = reinterpret_cast<gdd_t>(vt[10]);
                    ++g_inN;
                    vt[9] = reinterpret_cast<void*>(&hk_get_state);
                    vt[10] = reinterpret_cast<void*>(&hk_get_data);
                    VirtualProtect(&vt[9], 8, old, &old);
                }
            }
            reinterpret_cast<rel_t>(vt[2])(itf);
        }
        reinterpret_cast<rel_t>((*static_cast<void***>(dev))[2])(dev);
    }
    reinterpret_cast<rel_t>(div[2])(di);
    log("photo mode: game input hooks %d", g_inN);
    return g_inN > 0;
}

// The camera's pose relative to the game's camera when photo mode started: offset t (camera space, metres), yaw and
// pitch (radians). view' = view x M with M = [axes as columns | -t . axes]: points go from the game's camera space to
// the free camera's.
struct FreeCam {
    float t[3] = {0, 0, 0}, yaw = 0, pitch = 0;
    float maxDist = 3.f;  // metres from the game's camera ([PhotoMode] MaxDistance): its culling stays valid near it
    void reset() { t[0] = t[1] = t[2] = 0, yaw = pitch = 0; }
    void axes(float r[3], float u[3], float f[3]) const
    {
        float cy = cosf(yaw), sy = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch);
        f[0] = sy * cp, f[1] = sp, f[2] = cy * cp;  // forward (left-handed: +z ahead, +y up, +x right)
        r[0] = cy, r[1] = 0, r[2] = -sy;            // right = up0 x forward
        u[0] = f[1] * r[2] - f[2] * r[1];           // up = forward x right
        u[1] = f[2] * r[0] - f[0] * r[2];
        u[2] = f[0] * r[1] - f[1] * r[0];
    }
    // move: dx right, dy up, dz forward (free camera's axes); look: radians
    void update(float dx, float dy, float dz, float dyaw, float dpitch)
    {
        yaw += dyaw;
        pitch += dpitch;
        if (pitch > 1.5f) pitch = 1.5f;
        if (pitch < -1.5f) pitch = -1.5f;
        float r[3], u[3], f[3];
        axes(r, u, f);
        for (int i = 0; i < 3; ++i) t[i] += r[i] * dx + u[i] * dy + f[i] * dz;
        float d = sqrtf(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
        if (maxDist > 0 && d > maxDist)
            for (int i = 0; i < 3; ++i) t[i] *= maxDist / d;  // stop at the edge of the allowed sphere
    }
    // v (row-major 4x4, row vectors) = v x M
    void apply(float* v) const
    {
        float r[3], u[3], f[3];
        axes(r, u, f);
        float m[16] = {r[0], u[0], f[0], 0, r[1], u[1], f[1], 0, r[2], u[2], f[2], 0,
                       -(t[0] * r[0] + t[1] * r[1] + t[2] * r[2]), -(t[0] * u[0] + t[1] * u[1] + t[2] * u[2]),
                       -(t[0] * f[0] + t[1] * f[1] + t[2] * f[2]), 1};
        float o[16];
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
                o[i * 4 + j] = v[i * 4] * m[j] + v[i * 4 + 1] * m[4 + j] + v[i * 4 + 2] * m[8 + j] + v[i * 4 + 3] * m[12 + j];
        memcpy(v, o, sizeof o);
    }
};
inline FreeCam g_cam;
inline bool g_camActive = false;

// ---- the game's own fly camera (Remedy's developer camera) ----
// MaxPayne_GameMode holds the player camera (+0x2e9) and a MaxPayne_FlyCamera (+0xa1a); +0x1074 points to the active
// one. Its character handler (vtable 0x7ccec4 slot 18, 0x44c170) swaps them (0x453360) on 'C' when the game runs with
// -developerkeys. The real game camera moves, so the engine's culling and the portals follow it. The driver puts a
// stub in that vtable slot that notes the game mode object (any key typed in game) and goes on to the original; photo
// mode then calls the swap itself.
inline void* g_gameMode = nullptr;
inline void* g_origCharHandler = nullptr;
static __declspec(naked) void char_handler_hook()
{
    __asm {
        mov g_gameMode, ecx
        jmp dword ptr [g_origCharHandler]
    }
}
// The game mode's tick updates every character from 0x44d8b9 (call X_Character::update 0x687f20, ebx = game mode,
// list at +0x1098): that call goes through a stub that notes the game mode and counts the calls, so the driver
// knows when a level is running (FOV option) and finds the game mode without waiting for a typed key.
inline unsigned g_levelTicks = 0;
static __declspec(naked) void level_tick_stub()
{
    __asm {
        mov g_gameMode, ebx
        inc g_levelTicks
        mov eax, 0x687f20
        jmp eax
    }
}
inline bool hook_level_tick(void (*log)(const char*, ...))
{
    static int done = 0;
    if (done) return done > 0;
    uint8_t* p = reinterpret_cast<uint8_t*>(0x44d8b9);
    bool ok = !IsBadReadPtr(p, 5) && p[0] == 0xE8 && 0x44d8b9 + 5 + *reinterpret_cast<int32_t*>(p + 1) == 0x687f20;
    DWORD old;
    if (ok && VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old)) {
        *reinterpret_cast<int32_t*>(p + 1) = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&level_tick_stub) - (0x44d8b9 + 5));
        VirtualProtect(p, 5, old, &old);
        FlushInstructionCache(GetCurrentProcess(), p, 5);
    } else
        ok = false;
    done = ok ? 1 : -1;
    log("level tick (0x44d8b9) %s", ok ? "hooked: game mode and level frames known" : "NOT hooked (code not as expected)");
    return ok;
}
// Escape in photo mode is the photo mode's (hide the panel / leave), never the game's: the game also opened its menu
// on that same press, over a frame still drawn with the photo mode's field of view and effects (user). The game reads
// its keys through a low-level keyboard hook (exe 0x40a4c0: SetWindowsHookEx(WH_KEYBOARD_LL, 0x40a410)) besides
// DirectInput; a hook installed later is called first, so ours swallows Escape (down and up, including a release
// that comes after photo mode ended) while g_swallowEsc is set, and counts the presses for photo_keys.
inline HHOOK g_kbHook = nullptr;
inline volatile bool g_swallowEsc = false, g_escHeld = false;
inline volatile LONG g_escPresses = 0;
inline LRESULT CALLBACK kb_hook(int code, WPARAM w, LPARAM l)
{
    if (code == HC_ACTION) {
        const KBDLLHOOKSTRUCT* k = reinterpret_cast<const KBDLLHOOKSTRUCT*>(l);
        if (k->vkCode == VK_ESCAPE && !(k->flags & LLKHF_INJECTED)) {
            bool down = w == WM_KEYDOWN || w == WM_SYSKEYDOWN;
            if (down && g_swallowEsc) {
                if (!g_escHeld) InterlockedIncrement(&g_escPresses);
                g_escHeld = true;
                return 1;
            }
            if (!down && g_escHeld) {
                g_escHeld = false;
                return 1;
            }
        }
    }
    return CallNextHookEx(g_kbHook, code, w, l);
}
inline bool hook_escape(void (*log)(const char*, ...))
{
    if (g_kbHook) return true;
    g_kbHook = SetWindowsHookExA(WH_KEYBOARD_LL, kb_hook, GetModuleHandleA("e2_d3d11_driver_mfc.dll"), 0);
    log("photo mode: Escape hook %s", g_kbHook ? "installed" : "NOT installed (Escape also reaches the game)");
    return g_kbHook != nullptr;
}
inline bool hook_fly_camera(void (*log)(const char*, ...))
{
    if (g_origCharHandler) return true;
    uint32_t* slot = reinterpret_cast<uint32_t*>(0x7ccec4 + 18 * 4);
    if (GetModuleHandleA(nullptr) != reinterpret_cast<HMODULE>(0x400000) || *slot != 0x44c170)
        return log("photo mode: game mode vtable not as expected, no fly camera"), false;
    DWORD old;
    if (!VirtualProtect(slot, 4, PAGE_READWRITE, &old)) return false;
    g_origCharHandler = reinterpret_cast<void*>(*slot);
    *slot = reinterpret_cast<uint32_t>(&char_handler_hook);
    VirtualProtect(slot, 4, old, &old);
    log("photo mode: game's fly camera reachable");
    return true;
}
// true when the game mode object is known and alive (its vtable)
inline uint8_t* game_mode()
{
    uint8_t* gm = static_cast<uint8_t*>(g_gameMode);
    if (!gm || IsBadReadPtr(gm, 0x1080) || *reinterpret_cast<uint32_t*>(gm) != 0x7ccec4) return nullptr;
    return gm;
}
// switch the game's camera to the fly camera (on) or back to the player's (off); false if not possible now.
// The game's own toggle (0x453360) also unlinks the player's input (0x691750 with 0) and links it again on the way
// back, which restarts the player's control states: a shoot-dodge caught by photo mode lost its animation event that
// puts the game speed back to 1 (the game stayed at 0.2; user, 2026-12-01, measured: speed 0.2, bullet time off,
// meter still). So the swap is done here without the input part (photo mode pauses the game meanwhile):
//   active camera GM+0x1074 = the other camera; its vslot 0x7c (prepare); camera+0x644 = GM+0x2e1 (its input,
//   0x503b50); the new active camera's vslot 0x84 with the previous one.
inline bool fly_camera(bool on)
{
    uint8_t* gm = game_mode();
    if (!gm) return false;
    typedef bool(__fastcall * ok_t)(void*, void*);
    typedef void(__fastcall * call0_t)(void*, void*);
    typedef void(__fastcall * call1_t)(void*, void*, void*);
    uint8_t* active = *reinterpret_cast<uint8_t**>(gm + 0x1074);
    uint8_t *fly = gm + 0xa1a, *player = gm + 0x2e9;
    bool isFly = active == fly;
    if (on == isFly) return true;
    if (!reinterpret_cast<ok_t>(0x451930)(gm, nullptr)) return false;  // the handler's own check before swapping
    uint8_t* next = on ? fly : player;
    *reinterpret_cast<uint8_t**>(gm + 0x1074) = next;
    void** vt = *reinterpret_cast<void***>(next);
    reinterpret_cast<call0_t>(vt[0x7c / 4])(next, nullptr);
    *reinterpret_cast<uint8_t**>(next + 0x644) = gm + 0x2e1;
    if (!on) *reinterpret_cast<uint8_t**>(fly + 0x644) = nullptr;  // as the game's first "off" step leaves it
    reinterpret_cast<call1_t>(vt[0x84 / 4])(next, nullptr, active);
    return true;
}

// A message in the style of the game's console (fixed-width font, light text on a dark translucent box) as a
// BGRA texture with alpha, drawn by GDI. The console's own font is a game texture the driver does not use.
inline ID3D11ShaderResourceView* text_texture(ID3D11Device* dev, const wchar_t* text, int px, unsigned& w, unsigned& h)
{
    int len = (int)wcslen(text);
    HDC dc = CreateCompatibleDC(nullptr);
    HFONT f = CreateFontW(-px, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                          ANTIALIASED_QUALITY, FIXED_PITCH | FF_MODERN, L"Lucida Console");
    HGDIOBJ oldF = SelectObject(dc, f);
    SIZE sz = {};
    GetTextExtentPoint32W(dc, text, len, &sz);
    int pad = px / 2 + 2;
    w = (unsigned)(sz.cx + pad * 2);
    h = (unsigned)(sz.cy + pad * 2);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = (LONG)w;
    bi.bmiHeader.biHeight = -(LONG)h;  // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ID3D11ShaderResourceView* srv = nullptr;
    if (bm && bits) {
        HGDIOBJ oldB = SelectObject(dc, bm);
        memset(bits, 0, (size_t)w * h * 4);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        TextOutW(dc, pad, pad, text, len);
        GdiFlush();
        // coverage from the white text; light grey text, a 1-pixel shadow, a dark box at 55%
        const uint8_t* m = static_cast<const uint8_t*>(bits);
        std::vector<uint8_t> px4((size_t)w * h * 4);
        int sh = px / 12 + 1;
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x) {
                float cov = m[((size_t)y * w + x) * 4 + 1] / 255.f;
                float shc = (x >= (unsigned)sh && y >= (unsigned)sh) ? m[((size_t)(y - sh) * w + (x - sh)) * 4 + 1] / 255.f : 0;
                float a = 0.55f + 0.45f * (cov > shc ? cov : shc);
                float lum = cov * 225.f;  // text colour (dark where only shadow / box)
                uint8_t* o = &px4[((size_t)y * w + x) * 4];
                o[0] = o[1] = o[2] = (uint8_t)(lum / (a > 0 ? a : 1) > 255 ? 255 : lum / (a > 0 ? a : 1));
                o[3] = (uint8_t)(a * 255.f);
            }
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = w;
        d.Height = h;
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd = {px4.data(), w * 4, 0};
        ID3D11Texture2D* t = nullptr;
        if (SUCCEEDED(dev->CreateTexture2D(&d, &sd, &t))) {
            dev->CreateShaderResourceView(t, nullptr, &srv);
            t->Release();
        }
        SelectObject(dc, oldB);
        DeleteObject(bm);
    }
    SelectObject(dc, oldF);
    DeleteObject(f);
    DeleteDC(dc);
    return srv;
}

// a BGRA8 staging copy -> PNG (WIC)
inline bool save_png(const wchar_t* path, const uint8_t* px, unsigned w, unsigned h, unsigned pitch)
{
    HRESULT ci = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IWICImagingFactory* f = nullptr;
    IWICStream* st = nullptr;
    IWICBitmapEncoder* enc = nullptr;
    IWICBitmapFrameEncode* fr = nullptr;
    bool ok = false;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) &&
        SUCCEEDED(f->CreateStream(&st)) && SUCCEEDED(st->InitializeFromFilename(path, GENERIC_WRITE)) &&
        SUCCEEDED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
        SUCCEEDED(enc->Initialize(st, WICBitmapEncoderNoCache)) && SUCCEEDED(enc->CreateNewFrame(&fr, nullptr)) &&
        SUCCEEDED(fr->Initialize(nullptr)) && SUCCEEDED(fr->SetSize(w, h))) {
        // PNG has no 32-bit BGRX format: WIC would switch to 24-bit BGR and read our 4-byte pixels as 3-byte ones
        // (stripes, washed-out colours). The pixels go as 24-bit BGR, the frame's alpha dropped.
        WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
        unsigned stride = (w * 3 + 3) & ~3u;
        std::vector<uint8_t> rgb((size_t)stride * h);
        for (unsigned y = 0; y < h; ++y) {
            const uint8_t* s = px + (size_t)y * pitch;
            uint8_t* o = &rgb[(size_t)y * stride];
            for (unsigned x = 0; x < w; ++x) o[x * 3] = s[x * 4], o[x * 3 + 1] = s[x * 4 + 1], o[x * 3 + 2] = s[x * 4 + 2];
        }
        if (SUCCEEDED(fr->SetPixelFormat(&fmt)) && IsEqualGUID(fmt, GUID_WICPixelFormat24bppBGR) &&
            SUCCEEDED(fr->WritePixels(h, stride, stride * h, rgb.data())) && SUCCEEDED(fr->Commit()) &&
            SUCCEEDED(enc->Commit()))
            ok = true;
    }
    if (fr) fr->Release();
    if (enc) enc->Release();
    if (st) st->Release();
    if (f) f->Release();
    if (SUCCEEDED(ci)) CoUninitialize();
    return ok;
}

}  // namespace photo
