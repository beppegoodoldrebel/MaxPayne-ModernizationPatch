// OPTIONAL gamepad (XInput) support, not in the original game: e2_d3d11.ini [Gamepad] Enable=1.
//
// The game reads keyboard and mouse only (DirectInput 7: key state + buffered key events for the pressed / released
// edges, mouse axes from the state and mouse buttons from buffered events; menus, Esc, F5 / F9 through window
// messages; its joystick code is never enabled: ref/maxpayne-re-main rea/map/input.md). So the driver reads the pad
// with XInput once per frame and produces real keyboard / mouse input with SendInput, which reaches DirectInput and
// the window messages alike (the photo mode's pause key works the same way).
// The keys come from the game's own bindings (HKCU\Software\Remedy Entertainment\Max Payne\Input Settings, read
// only; the defaults when absent), so the pad follows the player's rebinds. Action indices (input.md):
//   0 RUN / WALKBACK, 1 STRAFELEFT / RIGHT, 2 SHOOT, 3 RELOAD, 4 JUMP, 5 CROUCH, 13 USE, 25 BESTWEAPON,
//   26 NEXT / PREVIOUSWEAPON, 27 PAUSE, 28 PAINKILLER, 31 BULLETTIME.
// In a level (the character loop ran this frame) the pad plays; elsewhere (menus, comics, the Esc menu) it
// navigates: D-pad / left stick = arrows (with repeat), A = Enter, B = Esc.
#pragma once
#include <windows.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#pragma comment(lib, "advapi32.lib")  // the game's bindings in the registry (read only)

namespace pad {

struct XState {  // XINPUT_STATE
    DWORD packet;
    WORD buttons;
    BYTE lt, rt;
    SHORT lx, ly, rx, ry;
};
enum : WORD {
    UP = 0x0001, DOWN = 0x0002, LEFT = 0x0004, RIGHT = 0x0008, START = 0x0010, BACK = 0x0020, L3 = 0x0040, R3 = 0x0080,
    LB = 0x0100, RB = 0x0200, A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000
};

// one input the game knows: a key (DIK = scan code, 0x80 = extended) or a mouse button
struct Bind {
    int type = 0, value = 0;  // 1 keyboard, 2 mouse button (0 left, 1 right, 2 middle)
    bool operator==(const Bind& o) const { return type == o.type && value == o.value; }
};

// What a pad input can do (ini value = name). action = the game's action index (sign 0 = its "+" binding, 1 = its
// "-" one); -1 = nothing; -2 = a fixed key (dik) the game reads outside the bindings; -3 MOVE / -4 LOOK: the stick
// actions (a stick gets one of them; buttons get the others). User, 2026-12-01: every action is assigned the same way,
// the sticks included, so any pad can be laid out.
struct ActionDef {
    const char* name;
    const char* label;
    int action, sign, dik;
};
enum { kMove = -3, kLook = -4, kPhoto = -5 };  // kPhoto: the driver's photo mode on / off (photo_toggle())
inline const ActionDef kActions[] = {
    {"NONE", "(nothing)", -1, 0, 0},
    {"MOVE", "Move", kMove, 0, 0},
    {"LOOK", "Look / aim", kLook, 0, 0},
    {"PHOTOMODE", "Photo mode on / off", kPhoto, 0, 0},
    {"SHOOT", "Shoot", 2, 0, 0},
    {"BULLETTIME", "Bullet time / shoot-dodge", 31, 0, 0},
    {"JUMP", "Jump", 4, 0, 0},
    {"CROUCH", "Crouch", 5, 0, 0},
    {"RELOAD", "Reload", 3, 0, 0},
    {"USE", "Use", 13, 0, 0},
    {"NEXTWEAPON", "Next weapon", 26, 0, 0},
    {"PREVWEAPON", "Previous weapon", 26, 1, 0},
    {"BESTWEAPON", "Best weapon", 25, 0, 0},
    {"PAINKILLER", "Painkillers", 28, 0, 0},
    {"WEAPON1", "Weapon slot 1 (melee)", 14, 0, 0},
    {"WEAPON2", "Weapon slot 2 (handguns)", 15, 0, 0},
    {"WEAPON3", "Weapon slot 3 (shotguns)", 16, 0, 0},
    {"WEAPON4", "Weapon slot 4 (machine guns)", 17, 0, 0},
    {"WEAPON5", "Weapon slot 5 (throwables)", 18, 0, 0},
    {"WEAPON6", "Weapon slot 6 (sniper)", 19, 0, 0},
    {"RUN", "Move forward", 0, 0, 0},
    {"WALKBACK", "Move back", 0, 1, 0},
    {"STRAFELEFT", "Strafe left", 1, 0, 0},
    {"STRAFERIGHT", "Strafe right", 1, 1, 0},
    {"PAUSE", "Pause", 27, 0, 0},
    {"MENU", "Menu (Esc)", -2, 0, 0x01},
    {"QUICKSAVE", "Quicksave (F5)", -2, 0, 0x3F},
    {"QUICKLOAD", "Quickload (F9)", -2, 0, 0x43},
};
inline const int kActionCount = sizeof kActions / sizeof kActions[0];
inline int action_index(const char* name)
{
    for (int i = 0; i < kActionCount; ++i)
        if (!_stricmp(name, kActions[i].name)) return i;
    return 0;
}

// the pad's buttons (ini key = key); trigger 1 = LT, 2 = RT (analog, pressed past 100 of 255)
struct ButtonDef {
    const char* key;
    const char* label;
    WORD mask;
    int trigger;
    const char* def;  // default action
};
inline const ButtonDef kButtons[] = {
    {"A", "A", 0x1000, 0, "JUMP"},
    {"B", "B", 0x2000, 0, "CROUCH"},
    {"X", "X", 0x4000, 0, "RELOAD"},
    {"Y", "Y", 0x8000, 0, "USE"},
    {"LB", "LB (left bumper)", 0x0100, 0, "PREVWEAPON"},
    {"RB", "RB (right bumper)", 0x0200, 0, "NEXTWEAPON"},
    {"LT", "LT (left trigger)", 0, 1, "BULLETTIME"},
    {"RT", "RT (right trigger)", 0, 2, "SHOOT"},
    {"Back", "Back / View (Select)", 0x0020, 0, "PHOTOMODE"},  // user, 2026-12-01
    {"Start", "Start / Menu", 0x0010, 0, "MENU"},
    {"L3", "L3 (left stick click)", 0x0040, 0, "BESTWEAPON"},
    {"R3", "R3 (right stick click)", 0x0080, 0, "PAINKILLER"},  // user's choice (2026-11-30)
    // the D-pad is free by default (user, 2026-12-01): the sticks move and look on their own
    {"DpadUp", "D-pad up", 0x0001, 0, "NONE"},
    {"DpadDown", "D-pad down", 0x0002, 0, "NONE"},
    {"DpadLeft", "D-pad left", 0x0004, 0, "NONE"},
    {"DpadRight", "D-pad right", 0x0008, 0, "NONE"},
};
inline const int kButtonCount = sizeof kButtons / sizeof kButtons[0];
inline bool is_stick_action(int a) { return kActions[a].action == kMove || kActions[a].action == kLook; }

// the sticks (ini key = key): each does a stick action (MOVE / LOOK) or nothing
struct StickDef {
    const char *key, *label, *def;
};
inline const StickDef kSticks[] = {
    {"LeftStick", "Left stick", "MOVE"},
    {"RightStick", "Right stick", "LOOK"},
};
inline const int kStickCount = 2;

struct Settings {
    bool enable = false;
    float sensitivity = 1.f;  // look speed (1 = about 1600 mouse counts a second at full tilt)
    float deadzone = 0.2f;    // stick dead zone (0..0.9)
    bool invertY = false;
    int map[16];   // per kButtons entry: index into kActions (never a stick action)
    int stick[2];  // per kSticks entry: index into kActions (NONE, MOVE or LOOK)
    Settings()
    {
        for (int i = 0; i < kButtonCount; ++i) map[i] = action_index(kButtons[i].def);
        for (int i = 0; i < kStickCount; ++i) stick[i] = action_index(kSticks[i].def);
    }
    // [Gamepad] of an ini file
    void load(const char* ini)
    {
        char b[64];
        enable = GetPrivateProfileIntA("Gamepad", "Enable", 0, ini) != 0;
        GetPrivateProfileStringA("Gamepad", "Sensitivity", "1", b, sizeof b, ini);
        sensitivity = (float)atof(b);
        if (sensitivity <= 0) sensitivity = 1;
        GetPrivateProfileStringA("Gamepad", "Deadzone", "0.2", b, sizeof b, ini);
        deadzone = (float)atof(b);
        deadzone = deadzone < 0 ? 0 : deadzone > 0.9f ? 0.9f : deadzone;
        invertY = GetPrivateProfileIntA("Gamepad", "InvertY", 0, ini) != 0;
        for (int i = 0; i < kButtonCount; ++i) {
            GetPrivateProfileStringA("Gamepad", kButtons[i].key, kButtons[i].def, b, sizeof b, ini);
            map[i] = action_index(b);
            if (is_stick_action(map[i])) map[i] = 0;  // a button cannot move / look
        }
        for (int i = 0; i < kStickCount; ++i) {
            GetPrivateProfileStringA("Gamepad", kSticks[i].key, kSticks[i].def, b, sizeof b, ini);
            stick[i] = action_index(b);
            if (!is_stick_action(stick[i])) stick[i] = 0;
        }
    }
    void save(const char* ini) const
    {
        char b[32];
        WritePrivateProfileStringA("Gamepad", "Enable", enable ? "1" : "0", ini);
        snprintf(b, sizeof b, "%.2f", sensitivity);
        WritePrivateProfileStringA("Gamepad", "Sensitivity", b, ini);
        snprintf(b, sizeof b, "%.2f", deadzone);
        WritePrivateProfileStringA("Gamepad", "Deadzone", b, ini);
        WritePrivateProfileStringA("Gamepad", "InvertY", invertY ? "1" : "0", ini);
        for (int i = 0; i < kButtonCount; ++i) WritePrivateProfileStringA("Gamepad", kButtons[i].key, kActions[map[i]].name, ini);
        for (int i = 0; i < kStickCount; ++i) WritePrivateProfileStringA("Gamepad", kSticks[i].key, kActions[stick[i]].name, ini);
    }
    // the stick doing a stick action (kMove / kLook), -1 if none
    int stick_for(int what) const
    {
        for (int i = 0; i < kStickCount; ++i)
            if (kActions[stick[i]].action == what) return i;
        return -1;
    }
};
inline bool button_down(const XState& s, int i)
{
    const ButtonDef& b = kButtons[i];
    if (b.trigger == 1) return s.lt > 100;
    if (b.trigger == 2) return s.rt > 100;
    return (s.buttons & b.mask) != 0;
}

class Pad {
public:
    void init(const Settings& s, void (*log)(const char*, ...))
    {
        m_set = s;
        m_log = log;
        static const char* dlls[] = {"xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll"};
        for (const char* d : dlls)
            if (HMODULE m = LoadLibraryA(d)) {
                m_get = reinterpret_cast<get_t>(GetProcAddress(m, "XInputGetState"));
                if (m_get) {
                    log("gamepad: %s", d);
                    break;
                }
            }
        if (!m_get) log("gamepad: no XInput DLL, off");
        read_bindings();
        QueryPerformanceFrequency(&m_freq);
    }
    // Play: the game; Menu: menus, comics (navigation); Photo: photo mode (sticks move / turn the camera, the buttons
    // are the photo mode's: edges())
    enum Mode { Play, Menu, Photo };
    bool connected() const { return m_index >= 0; }
    WORD buttons() const { return m_prevButtons; }  // the buttons down now (0 when not in front)
    bool turning() const { return m_turning; }  // photo mode: the right stick is turning the camera
    bool photo_toggle()  // a button doing PHOTOMODE was pressed since the last call (photo mode on / off)
    {
        bool c = m_photoReq;
        m_photoReq = false;
        return c;
    }
    WORD edges()  // buttons pressed since the last call (photo mode reads them)
    {
        WORD e = m_edges;
        m_edges = 0;
        return e;
    }
    // once per frame; fg: the game window is in front
    void update(Mode mode, bool fg)
    {
        if (!m_get) return;
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        float dt = m_last.QuadPart ? (float)(now.QuadPart - m_last.QuadPart) / (float)m_freq.QuadPart : 0.f;
        m_last = now;
        if (dt > 0.1f) dt = 0.1f;
        XState st = {};
        bool ok = false;
        if (m_index >= 0) {  // the pad in use
            ok = m_get(m_index, &st) == 0;
            if (!ok) m_log("gamepad: controller %d disconnected", m_index), m_index = -1, m_scan = now;
        } else if (now.QuadPart - m_scan.QuadPart > m_freq.QuadPart) {  // none: look once a second (a miss is slow)
            m_scan = now;
            for (int i = 0; i < 4 && !ok; ++i)
                if (m_get(i, &st) == 0) ok = true, m_index = i, m_log("gamepad: controller %d connected", i);
        }
        Want want;
        m_turning = false;
        if (ok && fg) {
            m_edges |= st.buttons & ~m_prevButtons;
            m_prevButtons = st.buttons;
            // a button doing PHOTOMODE (the triggers included), pressed now: photo_toggle(), in every mode
            uint32_t down = 0;
            for (int i = 0; i < kButtonCount; ++i)
                if (button_down(st, i)) down |= 1u << i;
            for (int i = 0; i < kButtonCount; ++i)
                if ((down & ~m_prevDown & (1u << i)) && kActions[m_set.map[i]].action == kPhoto) m_photoReq = true;
            m_prevDown = down;
            if (mode == Play) play(st, dt, want);
            else if (mode == Photo) photo(st, dt, want);
            else navigate(st, dt, want);
        } else
            m_prevButtons = 0, m_prevDown = 0;
        apply(want);
    }
    void release() { apply(Want()); }

private:
    typedef DWORD(WINAPI* get_t)(DWORD, XState*);
    struct Want {
        Bind down[24];
        int n = 0;
        float mx = 0, my = 0;
        void add(const Bind& b)
        {
            if (!b.type || n >= 24) return;
            for (int i = 0; i < n; ++i)
                if (down[i] == b) return;
            down[n++] = b;
        }
    };
    float axis(SHORT v) const  // -1..1 with the dead zone removed
    {
        float f = v / 32767.f;
        if (f < -1) f = -1;
        float a = fabsf(f);
        if (a <= m_set.deadzone) return 0;
        return (f < 0 ? -1 : 1) * (a - m_set.deadzone) / (1 - m_set.deadzone);
    }
    // the axes of the sticks doing a stick action (MOVE / LOOK): summed when both sticks do it
    void stick_axes(const XState& s, int what, float& x, float& y) const
    {
        x = y = 0;
        for (int i = 0; i < kStickCount; ++i) {
            if (kActions[m_set.stick[i]].action != what) continue;
            x += axis(i == 0 ? s.lx : s.rx), y += axis(i == 0 ? s.ly : s.ry);
        }
    }
    // LOOK = mouse: a curve (x^2 keeps fine aim near the centre), counts a second x sensitivity
    bool look(const XState& s, float dt, Want& w) const
    {
        float x, y;
        stick_axes(s, kLook, x, y);
        auto curve = [](float v) { return v * fabsf(v); };
        float speed = 1600.f * m_set.sensitivity;
        w.mx = curve(x) * speed * dt;
        w.my = -curve(y) * speed * dt * (m_set.invertY ? -1.f : 1.f);
        return x != 0 || y != 0;
    }
    void play(const XState& s, float dt, Want& w)
    {
        float mx, my;
        stick_axes(s, kMove, mx, my);  // MOVE: the game's run / walk back / strafe keys
        if (my > 0.3f) w.add(m_act[0][0]);
        if (my < -0.3f) w.add(m_act[0][1]);
        if (mx < -0.3f) w.add(m_act[1][0]);
        if (mx > 0.3f) w.add(m_act[1][1]);
        // buttons: the [Gamepad] mapping (button -> action -> the game's binding; PHOTOMODE: photo_toggle())
        for (int i = 0; i < kButtonCount; ++i) {
            if (!button_down(s, i)) continue;
            const ActionDef& a = kActions[m_set.map[i]];  // (never a stick action: Settings::load)
            if (a.action >= 0) w.add(m_act[a.action][a.sign]);
            else if (a.action == -2) w.add(key(a.dik));
        }
        look(s, dt, w);
    }
    // photo mode: left stick = the arrow keys: the game's fly camera reads fixed keys, not the bindings (exe 0x5086e0
    // forward / back = Up / Down, 0x5087c0 strafe = Left / Right; 0x508930 speed: RShift fast, RCtrl slow), and the
    // driver's own camera reads the arrows too; RT = RShift (fast), LT = RCtrl (slow); right stick = mouse; LB / RB =
    // Page Down / Up (the driver's camera: down / up). A / X / B are left to the photo mode (edges()).
    void photo(const XState& s, float dt, Want& w)
    {
        float lx, ly;
        stick_axes(s, kMove, lx, ly);  // MOVE: the arrows here
        if (ly > 0.3f) w.add(key(0xC8));   // Up
        if (ly < -0.3f) w.add(key(0xD0));  // Down
        if (lx < -0.3f) w.add(key(0xCB));  // Left
        if (lx > 0.3f) w.add(key(0xCD));   // Right
        if (s.rt > 100) w.add(key(0x36));  // right Shift: fast
        if (s.lt > 100) w.add(key(0x9D));  // right Ctrl: slow
        if (s.buttons & LB) w.add(key(0xD1));  // Page Down
        if (s.buttons & RB) w.add(key(0xC9));  // Page Up
        m_turning = look(s, dt, w);  // LOOK turns the camera (the panel's cursor stands still meanwhile)
    }
    void navigate(const XState& s, float dt, Want& w)
    {
        float lx, ly;
        stick_axes(s, kMove, lx, ly);  // the MOVE stick and the D-pad move through the menus
        bool dir[4] = {(s.buttons & UP) || ly > 0.5f, (s.buttons & DOWN) || ly < -0.5f,
                       (s.buttons & LEFT) || lx < -0.5f, (s.buttons & RIGHT) || lx > 0.5f};
        static const int arrows[4] = {0xC8, 0xD0, 0xCB, 0xCD};
        // held direction: down for 0.4 s, then repeats: down / up every 0.06 s (each down a new press)
        for (int i = 0; i < 4; ++i) {
            if (!dir[i]) {
                m_hold[i] = 0;
                continue;
            }
            bool down = m_hold[i] < 0.4f || fmodf(m_hold[i] - 0.4f, 0.12f) < 0.06f;
            m_hold[i] += dt;
            if (down) w.add(key(arrows[i]));
        }
        if (s.buttons & A) w.add(key(0x1C));  // Enter
        if (s.buttons & (B | START)) w.add(key(0x01));  // Esc
    }
    static Bind key(int dik) { Bind b; b.type = 1, b.value = dik; return b; }

    // send what changed since the last frame
    void apply(const Want& w)
    {
        INPUT in[64];
        int n = 0;
        for (int i = 0; i < m_n; ++i) {
            bool still = false;
            for (int j = 0; j < w.n; ++j) still |= w.down[j] == m_down[i];
            if (!still && n < 64) make(in[n++], m_down[i], false);
        }
        for (int j = 0; j < w.n; ++j) {
            bool was = false;
            for (int i = 0; i < m_n; ++i) was |= w.down[j] == m_down[i];
            if (!was && n < 64) make(in[n++], w.down[j], true);
        }
        m_fx += w.mx, m_fy += w.my;
        LONG dx = (LONG)m_fx, dy = (LONG)m_fy;
        m_fx -= dx, m_fy -= dy;
        if ((dx || dy) && n < 64) {
            INPUT& m = in[n++];
            memset(&m, 0, sizeof m);
            m.type = INPUT_MOUSE;
            m.mi.dx = dx, m.mi.dy = dy;
            m.mi.dwFlags = MOUSEEVENTF_MOVE;
        }
        if (n) SendInput(n, in, sizeof(INPUT));
        m_n = w.n;
        for (int i = 0; i < w.n; ++i) m_down[i] = w.down[i];
    }
    static void make(INPUT& in, const Bind& b, bool down)
    {
        memset(&in, 0, sizeof in);
        if (b.type == 1) {
            in.type = INPUT_KEYBOARD;
            in.ki.wScan = (WORD)(b.value & 0x7f);
            in.ki.dwFlags = KEYEVENTF_SCANCODE | (b.value & 0x80 ? KEYEVENTF_EXTENDEDKEY : 0) | (down ? 0 : KEYEVENTF_KEYUP);
        } else {
            in.type = INPUT_MOUSE;
            static const DWORD dn[3] = {MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_RIGHTDOWN, MOUSEEVENTF_MIDDLEDOWN};
            static const DWORD up[3] = {MOUSEEVENTF_LEFTUP, MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_MIDDLEUP};
            int i = b.value >= 0 && b.value < 3 ? b.value : 0;
            in.mi.dwFlags = down ? dn[i] : up[i];
        }
    }
    // the game's bindings: for each action the first usable "+" binding (0, else the alternate 2) and "-" one (1 / 3)
    void read_bindings()
    {
        // defaults (input.md table)
        auto set = [&](int a, Bind p, Bind m = Bind()) { m_act[a][0] = p, m_act[a][1] = m; };
        auto k = [](int dik) { Bind b; b.type = 1, b.value = dik; return b; };
        auto mb = [](int i) { Bind b; b.type = 2, b.value = i; return b; };
        set(0, k(0x11), k(0x1F)), set(1, k(0x1E), k(0x20)), set(2, mb(0)), set(3, k(0x13)), set(4, k(0x39));
        set(5, k(0x2E)), set(13, k(0x12)), set(25, k(0x22)), set(26, k(0x1A), k(0x1B)), set(27, k(0x19));
        set(28, k(0x0F)), set(31, mb(1));
        for (int i = 0; i < 6; ++i) set(14 + i, k(0x02 + i));  // weapon slots: keys 1..6
        HKEY h;
        if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Remedy Entertainment\\Max Payne\\Input Settings", 0, KEY_READ, &h)) {
            m_log("gamepad: no Input Settings in the registry, default bindings");
            return;
        }
        auto get = [&](const char* name, DWORD& v) {
            DWORD t, sz = sizeof v;
            return !RegQueryValueExA(h, name, nullptr, &t, reinterpret_cast<BYTE*>(&v), &sz) && t == REG_DWORD;
        };
        DWORD ver = 0;
        if (get("Input Settings Version", ver) && ver >= 9) {
            for (int a = 0; a < 32; ++a) {
                Bind b[4];
                for (int i = 0; i < 4; ++i) {
                    char n1[64], n2[64];
                    snprintf(n1, sizeof n1, "%2d Button%d type", a, i);
                    snprintf(n2, sizeof n2, "%2d Button%d value", a, i);
                    DWORD t = 0, v = 0;
                    if (get(n1, t) && get(n2, v) && (t == 1 || t == 2)) b[i].type = (int)t, b[i].value = (int)v;
                }
                Bind plus = b[0].type ? b[0] : b[2], minus = b[1].type ? b[1] : b[3];
                if (plus.type || minus.type) m_act[a][0] = plus, m_act[a][1] = minus;
            }
            m_log("gamepad: bindings from the game's Input Settings");
        }
        RegCloseKey(h);
    }

    Settings m_set;
    void (*m_log)(const char*, ...) = nullptr;
    get_t m_get = nullptr;
    int m_index = -1;
    LARGE_INTEGER m_freq = {}, m_last = {}, m_scan = {};
    Bind m_act[32][2];
    Bind m_down[24];
    int m_n = 0;
    float m_fx = 0, m_fy = 0;
    float m_hold[4] = {};
    WORD m_prevButtons = 0, m_edges = 0;
    bool m_turning = false;
    bool m_photoReq = false;  // PHOTOMODE pressed (photo_toggle)
    uint32_t m_prevDown = 0;  // kButtons down at the last update
};

}  // namespace pad
