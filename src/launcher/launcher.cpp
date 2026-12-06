// MaxPayneLauncher.exe: settings for the modernization DLLs (e2driver\e2_d3d11.ini, sndmfc.ini) and the game's
// start. Placed in the game's folder (next to MaxPayne.exe). Writes only the two ini files, with
// WritePrivateProfileString (comments and unknown keys stay); the game's own settings in the registry are not touched.
// Play starts MaxPayne.exe from this folder (as a double click would), optionally with -skipstartup (no startup
// dialog). UI: Dear ImGui on DirectX 11, like the photo mode panel.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <d3d11.h>
#include <dxgi.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <algorithm>
#include <string>
#include <vector>
#include "imgui.h"
#include "backends/imgui_impl_dx11.h"
#include "backends/imgui_impl_win32.h"
#include "../e2_d3d11_driver/gamepad.h"
#include "../common/mp_style.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "shell32.lib")

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

static ID3D11Device* g_dev;
static ID3D11DeviceContext* g_ctx;
static IDXGISwapChain* g_swap;
static ID3D11RenderTargetView* g_rtv;

// ---------------------------------------------------------------------------------------------------------------
// settings

static std::string g_dir, g_ini, g_sndIni;

static int ini_int(const std::string& f, const char* s, const char* k, int d) { return GetPrivateProfileIntA(s, k, d, f.c_str()); }
static float ini_float(const std::string& f, const char* s, const char* k, float d)
{
    char b[64], def[32];
    snprintf(def, sizeof def, "%g", d);
    GetPrivateProfileStringA(s, k, def, b, sizeof b, f.c_str());
    return (float)atof(b);
}
static std::string ini_str(const std::string& f, const char* s, const char* k, const char* d)
{
    char b[128];
    GetPrivateProfileStringA(s, k, d, b, sizeof b, f.c_str());
    return b;
}
static void put(const std::string& f, const char* s, const char* k, int v)
{
    char b[32];
    snprintf(b, sizeof b, "%d", v);
    WritePrivateProfileStringA(s, k, b, f.c_str());
}
static void putf(const std::string& f, const char* s, const char* k, float v, const char* fmt = "%.2f")
{
    char b[32];
    snprintf(b, sizeof b, fmt, v);
    WritePrivateProfileStringA(s, k, b, f.c_str());
}

struct Config {
    // [Display]
    int widescreen = 0;  // 0 off, 1 wide (cutscenes 4:3), 2 wide everywhere
    float fov = 0;       // 0 = the game's 70
    int exclusive = 0;
    bool vsync = true;
    int frameLimit = 0;  // 0 = 240
    bool adaptiveSync = false;  // G-Sync / FreeSync friendly: cap 3 below the monitor's refresh rate
    float gamma = 1;            // [Display] Gamma: on top of the game's brightness (1 = none)
    bool hdr = false;           // [Display] HDR output (Windows HDR on), white HDRBrightness nits, HDRHighlights
    float hdrPaper = 200, hdrHighlights = 0.3f;
    // [Graphics]
    int anisotropy = 1;
    float renderScale = 1, sharpen = 0;
    bool perPixelLighting = false;  // [Graphics] PerPixelLighting
    // gameplay motion blur (EXTRA tab); the defaults are the user's tuned values (2026-12-01), the switch is off by
    // default (the original look)
    static constexpr float kMbStrength = 1.24f, kMbCenter = 0.08f, kMbMovement = 1.22f, kMbTurn = 0.3f,
                           kMbTurnCam = 0.7f, kMbCenterFade = 0.7f;  // the user's tuned values (2026-12-03)
    static constexpr bool kMbBT = true;
    bool motionBlurOn = false;
    float motionBlur = kMbStrength;
    bool motionBlurBT = kMbBT;
    float motionBlurCenter = kMbCenter, motionBlurMovement = kMbMovement, motionBlurTurn = kMbTurn;
    float motionBlurTurnCamera = kMbTurnCam;  // the turn's share when the camera turns on its own (mouse still)
    float motionBlurCenterFade = kMbCenterFade;  // the clear centre's fade to full blur (0 short .. 1 to the corners)
    int motionBlurStyle = 0;  // MotionBlurMovementStyle: 0 speed (uniform streak), 1 depth (near things streak more)
    void motion_blur_defaults()
    {
        motionBlur = kMbStrength, motionBlurBT = kMbBT, motionBlurCenter = kMbCenter, motionBlurCenterFade = kMbCenterFade;
        motionBlurStyle = 0;
        motionBlurMovement = kMbMovement, motionBlurTurn = kMbTurn, motionBlurTurnCamera = kMbTurnCam;
    }
    bool a2c = false, fxaa = false;
    // [PhotoMode]
    bool photo = false;
    int toggleKey = VK_HOME, captureKey = VK_END, panelKey = VK_INSERT;
    // [Gamepad]
    pad::Settings pad;
    // sndmfc.ini [Output]
    int speakers = 0;  // 0 stereo, 1 auto, 2 5.1, 3 7.1, 4 binaural (headphones)
    bool reverb = false;      // sndmfc.ini [Reverb] Enable: the room echo (not in the original)
    float reverbAmount = 1;   // [Reverb] Amount
    // launcher: -nodialog (the startup dialog; exe 0x40b470) and -skipstartup (the intro screens; exe 0x416786)
    bool skipStartup = true, skipIntro = false;
    char extraArgs[256] = "";  // more command-line options for the game, typed by the user (e.g. -developer)

    void load()
    {
        const std::string& f = g_ini;
        widescreen = ini_int(f, "Display", "Widescreen", 0);
        fov = ini_float(f, "Display", "FOV", 0);
        exclusive = _stricmp(ini_str(f, "Display", "FullscreenMode", "borderless").c_str(), "exclusive") == 0;
        vsync = ini_int(f, "Display", "VSync", 1) != 0;
        frameLimit = ini_int(f, "Display", "FrameLimit", 0);
        adaptiveSync = ini_int(f, "Display", "AdaptiveSync", 0) != 0;
        gamma = ini_float(f, "Display", "Gamma", 1);
        hdr = ini_int(f, "Display", "HDR", 0) != 0;
        hdrPaper = ini_float(f, "Display", "HDRBrightness", 200);
        hdrHighlights = ini_float(f, "Display", "HDRHighlights", 0.3f);
        anisotropy = ini_int(f, "Graphics", "Anisotropy", 1);
        renderScale = ini_float(f, "Graphics", "RenderScale", 1);
        a2c = ini_int(f, "Graphics", "AlphaToCoverage", 0) != 0;
        fxaa = ini_int(f, "Graphics", "FXAA", 0) != 0;
        sharpen = ini_float(f, "Graphics", "Sharpen", 0);
        perPixelLighting = ini_int(f, "Graphics", "PerPixelLighting", 0) != 0;
        motionBlur = ini_float(f, "Graphics", "MotionBlur", kMbStrength);
        int en = ini_int(f, "Graphics", "MotionBlurEnable", -1);  // older inis had no switch: MotionBlur 0 meant off
        motionBlurOn = en == -1 ? motionBlur > 0 : en != 0;
        if (motionBlur <= 0) motionBlur = kMbStrength;
        motionBlurBT = ini_int(f, "Graphics", "MotionBlurBulletTimeOnly", kMbBT) != 0;
        motionBlurCenter = ini_float(f, "Graphics", "MotionBlurCenter", kMbCenter);
        motionBlurCenterFade = ini_float(f, "Graphics", "MotionBlurCenterFade", kMbCenterFade);
        motionBlurStyle = _stricmp(ini_str(f, "Graphics", "MotionBlurMovementStyle", "speed").c_str(), "depth") == 0;
        motionBlurMovement = ini_float(f, "Graphics", "MotionBlurMovement", kMbMovement);
        motionBlurTurn = ini_float(f, "Graphics", "MotionBlurTurn", kMbTurn);
        motionBlurTurnCamera = ini_float(f, "Graphics", "MotionBlurTurnCamera", kMbTurnCam);
        photo = ini_int(f, "PhotoMode", "Enable", 0) != 0;
        toggleKey = ini_int(f, "PhotoMode", "ToggleKey", VK_HOME);
        captureKey = ini_int(f, "PhotoMode", "CaptureKey", VK_END);
        panelKey = ini_int(f, "PhotoMode", "PanelKey", VK_INSERT);
        pad.load(f.c_str());
        std::string sp = ini_str(g_sndIni, "Output", "Speakers", "stereo");
        speakers = !_stricmp(sp.c_str(), "auto") ? 1 : sp == "5.1" ? 2 : sp == "7.1" ? 3 : !_stricmp(sp.c_str(), "binaural") ? 4 : 0;
        reverb = ini_int(g_sndIni, "Reverb", "Enable", 0) != 0;
        reverbAmount = ini_float(g_sndIni, "Reverb", "Amount", 1);
        skipStartup = ini_int(f, "Launcher", "SkipStartupDialog", 1) != 0;
        skipIntro = ini_int(f, "Launcher", "SkipIntro", 0) != 0;
        snprintf(extraArgs, sizeof extraArgs, "%s", ini_str(f, "Launcher", "ExtraArgs", "").c_str());
    }
    void save() const
    {
        const std::string& f = g_ini;
        put(f, "Display", "Widescreen", widescreen);
        putf(f, "Display", "FOV", fov, "%.0f");
        WritePrivateProfileStringA("Display", "FullscreenMode", exclusive ? "exclusive" : "borderless", f.c_str());
        put(f, "Display", "VSync", vsync);
        put(f, "Display", "FrameLimit", frameLimit);
        put(f, "Display", "AdaptiveSync", adaptiveSync);
        putf(f, "Display", "Gamma", gamma);
        put(f, "Display", "HDR", hdr);
        putf(f, "Display", "HDRBrightness", hdrPaper, "%.0f");
        putf(f, "Display", "HDRHighlights", hdrHighlights);
        put(f, "Graphics", "Anisotropy", anisotropy);
        putf(f, "Graphics", "RenderScale", renderScale);
        put(f, "Graphics", "AlphaToCoverage", a2c);
        put(f, "Graphics", "FXAA", fxaa);
        putf(f, "Graphics", "Sharpen", sharpen);
        put(f, "Graphics", "PerPixelLighting", perPixelLighting);
        put(f, "Graphics", "MotionBlurEnable", motionBlurOn);
        putf(f, "Graphics", "MotionBlur", motionBlur);
        put(f, "Graphics", "MotionBlurBulletTimeOnly", motionBlurBT);
        putf(f, "Graphics", "MotionBlurCenter", motionBlurCenter);
        putf(f, "Graphics", "MotionBlurCenterFade", motionBlurCenterFade);
        WritePrivateProfileStringA("Graphics", "MotionBlurMovementStyle", motionBlurStyle ? "depth" : "speed", f.c_str());
        putf(f, "Graphics", "MotionBlurMovement", motionBlurMovement);
        putf(f, "Graphics", "MotionBlurTurn", motionBlurTurn);
        putf(f, "Graphics", "MotionBlurTurnCamera", motionBlurTurnCamera);
        put(f, "PhotoMode", "Enable", photo);
        put(f, "PhotoMode", "ToggleKey", toggleKey);
        put(f, "PhotoMode", "CaptureKey", captureKey);
        put(f, "PhotoMode", "PanelKey", panelKey);
        pad.save(f.c_str());
        static const char* sp[] = {"stereo", "auto", "5.1", "7.1", "binaural"};
        WritePrivateProfileStringA("Output", "Speakers", sp[speakers], g_sndIni.c_str());
        put(g_sndIni, "Reverb", "Enable", reverb);
        putf(g_sndIni, "Reverb", "Amount", reverbAmount);
        put(f, "Launcher", "SkipStartupDialog", skipStartup);
        put(f, "Launcher", "SkipIntro", skipIntro);
        put(f, "Launcher", "Configured", 1);
        // in quotes: the ini reader strips one enclosing pair, so quotes typed inside the options survive
        WritePrivateProfileStringA("Launcher", "ExtraArgs", ("\"" + std::string(extraArgs) + "\"").c_str(), f.c_str());
    }
};

static Config g_cfg, g_saved;

// ---------------------------------------------------------------------------------------------------------------
// the game's own startup settings (what its startup dialog writes): HKCU\Software\Remedy Entertainment\Max Payne
// \Video Settings and \Advanced Settings. Read at start; written (always the whole set, so the game never mixes saved
// values with its run-time defaults) only when changed or missing, after a one-time backup in
// e2driver\registry_backup.reg. Values (exe 0x403ce0 dialog -> registry, 0x404100.. getters, 0x406740 video load):
// the 13 detail sliders 0 low / 1 medium / 2 high (the game's default when missing: 1); Texture Color Depth 0 = 16 /
// 1 = 32 bit; Filtering Mode 0 bilinear / 1 trilinear / 2 anisotropic; Antialiasing = samples (0 off); Screen
// Buffers 0 double / 1 triple; Audio, Fogging, Task Switching 0 / 1. The dialog is skipped (-nodialog) only when
// Driver, Display Width / Height, CPU Driver and HW Acceleration Level are set (exe 0x407190).

static const char* kGameKey = "Software\\Remedy Entertainment\\Max Payne";
struct Slider {
    const char *key, *label, *tip;
};
static const Slider kSliders[] = {
    {"Level Texture Detail", "Level textures", "Resolution of the walls, floors and ceilings."},
    {"Other Texture Detail", "Other textures", "Resolution of characters, weapons and objects."},
    {"Detail Texture", "Detail textures", "The extra fine-grain texture laid over surfaces seen up close."},
    {"Tesselation", "Level geometry", "Smoothness of curved surfaces (the dialog's Level Geometry)."},
    {"Character Detail", "Object detail", "Detail of characters and objects at a distance (the dialog's Object Detail)."},
    {"Character Shadows", "Character shadows", "Shadows under characters."},
    {"Character Variations", "Character variations", "How many different looks the enemies have."},
    {"Material Variations", "Material variations", "How many different surface materials are used."},
    {"Decal Limits", "Decal limits", "How many bullet holes and blood stains stay on the walls."},
    {"Projectile Limits", "Projectile limits", "How many shells and debris stay on the floor."},
    {"Particle Detail", "Particle detail", "Smoke, sparks, snow and dust."},
    {"Sound Variations", "Sound variations", "How many different versions of each sound are loaded."},
    {"Sound Channels", "Sound channels", "How many sounds can play at once."},
};
static const int kSliderCount = sizeof kSliders / sizeof kSliders[0];

struct GameSettings {
    bool hadVideo = false, hadAdvanced = false;
    std::string driver;
    int width = 0, height = 0;
    int slider[kSliderCount];
    int colorDepth = 1, filtering = 2, antialiasing = 0, buffers = 1;
    bool audio = true, fog = true, taskSwitch = false;
    std::string mod;  // "Customized Game": a .mpm in the game folder, without the extension ("" = unmodified game)
    GameSettings()
    {
        for (int& s : slider) s = 1;
    }
    bool operator==(const GameSettings& o) const
    {
        for (int i = 0; i < kSliderCount; ++i)
            if (slider[i] != o.slider[i]) return false;
        return driver == o.driver && width == o.width && height == o.height && colorDepth == o.colorDepth &&
               filtering == o.filtering && antialiasing == o.antialiasing && buffers == o.buffers && audio == o.audio &&
               fog == o.fog && taskSwitch == o.taskSwitch && mod == o.mod;
    }
};
static GameSettings g_game, g_gameSaved;
static std::string g_dx11Driver;  // "(DX11) <adapter>", as the driver registers itself (driver.cpp P_D3D11 ctor)
struct Mode {
    int w, h;
};
static std::vector<Mode> g_modes;
static std::vector<std::string> g_mods;  // the *.mpm files of the game folder, without the extension

static bool reg_dword(HKEY k, const char* name, int& v)
{
    DWORD t, d, sz = sizeof d;
    if (RegQueryValueExA(k, name, nullptr, &t, (BYTE*)&d, &sz) || t != REG_DWORD) return false;
    v = (int)d;
    return true;
}
static void game_load()
{
    DISPLAY_DEVICEA dd = {sizeof dd};
    EnumDisplayDevicesA(nullptr, 0, &dd, 0);
    g_dx11Driver = std::string("(DX11) ") + (dd.DeviceString[0] ? dd.DeviceString : "Display");
    // the driver's modes: 32-bit desktop modes of the adapter, 640 x 480 and up (driver.cpp build_caps)
    DEVMODEA dm = {};
    dm.dmSize = sizeof dm;
    for (DWORD i = 0; EnumDisplaySettingsA(dd.DeviceName[0] ? dd.DeviceName : nullptr, i, &dm); ++i) {
        if (dm.dmBitsPerPel != 32 || dm.dmPelsWidth < 640 || dm.dmPelsHeight < 480) continue;
        bool seen = false;
        for (auto& m : g_modes) seen |= m.w == (int)dm.dmPelsWidth && m.h == (int)dm.dmPelsHeight;
        if (!seen) g_modes.push_back({(int)dm.dmPelsWidth, (int)dm.dmPelsHeight});
    }
    std::sort(g_modes.begin(), g_modes.end(), [](const Mode& a, const Mode& b) { return a.w != b.w ? a.w < b.w : a.h < b.h; });
    GameSettings& g = g_game;
    HKEY k;
    if (!RegOpenKeyExA(HKEY_CURRENT_USER, (std::string(kGameKey) + "\\Video Settings").c_str(), 0, KEY_READ, &k)) {
        char b[256] = {};
        DWORD t, sz = sizeof b - 1;
        if (!RegQueryValueExA(k, "Driver", nullptr, &t, (BYTE*)b, &sz) && t == REG_SZ) g.driver = b;
        reg_dword(k, "Display Width", g.width);
        reg_dword(k, "Display Height", g.height);
        g.hadVideo = !g.driver.empty() && g.width > 0 && g.height > 0;
        RegCloseKey(k);
    }
    if (g.driver.empty()) g.driver = g_dx11Driver;
    if (g.width <= 0 || g.height <= 0) {  // none yet: the desktop's resolution
        DEVMODEA cur = {};
        cur.dmSize = sizeof cur;
        EnumDisplaySettingsA(dd.DeviceName[0] ? dd.DeviceName : nullptr, ENUM_CURRENT_SETTINGS, &cur);
        g.width = (int)cur.dmPelsWidth, g.height = (int)cur.dmPelsHeight;
    }
    if (!RegOpenKeyExA(HKEY_CURRENT_USER, (std::string(kGameKey) + "\\Advanced Settings").c_str(), 0, KEY_READ, &k)) {
        int n = 0, v;
        for (int i = 0; i < kSliderCount; ++i) n += reg_dword(k, kSliders[i].key, g.slider[i]);
        n += reg_dword(k, "Texture Color Depth", g.colorDepth);
        n += reg_dword(k, "Filtering Mode", g.filtering);
        n += reg_dword(k, "Antialiasing", g.antialiasing);
        n += reg_dword(k, "Screen Buffers", g.buffers);
        if (reg_dword(k, "Audio", v)) g.audio = v != 0, ++n;
        if (reg_dword(k, "Fogging", v)) g.fog = v != 0, ++n;
        if (reg_dword(k, "Task Switching", v)) g.taskSwitch = v != 0, ++n;
        g.hadAdvanced = n == kSliderCount + 7;
        RegCloseKey(k);
    }
    // mods: the startup dialog lists *.MPM of the game folder (exe 0x405f00) and remembers the choice here; with
    // -nodialog the driver loads it (fixes.h enable_mod)
    g_mods.clear();
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((g_dir + "*.mpm").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::string n = fd.cFileName;
            size_t dot = n.rfind('.');
            g_mods.push_back(dot == std::string::npos ? n : n.substr(0, dot));
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    if (!RegOpenKeyExA(HKEY_CURRENT_USER, (std::string(kGameKey) + "\\Customized Game").c_str(), 0, KEY_READ, &k)) {
        char b[260] = {};
        DWORD t, sz = sizeof b - 1;
        if (!RegQueryValueExA(k, "Customized Game", nullptr, &t, (BYTE*)b, &sz) && t == REG_SZ) g.mod = b;
        RegCloseKey(k);
    }
    g_gameSaved = g;
}

// one-time copy of the two keys as they were (missing keys: lines that delete them again), double click to restore
static void game_backup()
{
    std::string path = g_dir + "e2driver\\registry_backup.reg";
    if (GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES) return;  // the first one is the original
    FILE* f = fopen(path.c_str(), "w");
    if (!f) return;
    fprintf(f, "Windows Registry Editor Version 5.00\n\n; Max Payne startup settings as they were before MaxPayneLauncher.exe first changed them.\n"
               "; Double click this file to put them back.\n\n");
    for (const char* sub : {"Video Settings", "Advanced Settings", "Customized Game"}) {
        std::string full = std::string("HKEY_CURRENT_USER\\") + kGameKey + "\\" + sub;
        HKEY k;
        if (RegOpenKeyExA(HKEY_CURRENT_USER, (std::string(kGameKey) + "\\" + sub).c_str(), 0, KEY_READ, &k)) {
            fprintf(f, "[-%s]\n\n", full.c_str());
            continue;
        }
        fprintf(f, "[-%s]\n[%s]\n", full.c_str(), full.c_str());
        char name[256];
        BYTE data[512];
        for (DWORD i = 0;; ++i) {
            DWORD nl = sizeof name, dl = sizeof data - 1, t;
            if (RegEnumValueA(k, i, name, &nl, nullptr, &t, data, &dl)) break;
            if (t == REG_DWORD) fprintf(f, "\"%s\"=dword:%08lx\n", name, *(DWORD*)data);
            else if (t == REG_SZ) {
                data[dl] = 0;
                std::string s;
                for (const char* c = (const char*)data; *c; ++c) s += (*c == '\\' || *c == '"') ? std::string("\\") + *c : std::string(1, *c);
                fprintf(f, "\"%s\"=\"%s\"\n", name, s.c_str());
            }
        }
        fprintf(f, "\n");
        RegCloseKey(k);
    }
    fclose(f);
}

static void game_save()
{
    GameSettings& g = g_game;
    if (g == g_gameSaved && g.hadVideo && g.hadAdvanced) return;  // nothing to write
    game_backup();
    HKEY k;
    if (!RegCreateKeyExA(HKEY_CURRENT_USER, (std::string(kGameKey) + "\\Video Settings").c_str(), 0, nullptr, 0,
                         KEY_WRITE, nullptr, &k, nullptr)) {
        RegSetValueExA(k, "Driver", 0, REG_SZ, (const BYTE*)g.driver.c_str(), (DWORD)g.driver.size() + 1);
        auto dw = [&](const char* n, int v) { DWORD d = (DWORD)v; RegSetValueExA(k, n, 0, REG_DWORD, (BYTE*)&d, sizeof d); };
        dw("Display Width", g.width);
        dw("Display Height", g.height);
        dw("Display Bits Per Pixel", 32);
        dw("CPU Driver", 1);              // the DX11 driver's CPU driver (CPUDriverID 1)
        dw("HW Acceleration Level", 4);   // HW T&L
        RegCloseKey(k);
        g.hadVideo = true;
    }
    if (!RegCreateKeyExA(HKEY_CURRENT_USER, (std::string(kGameKey) + "\\Advanced Settings").c_str(), 0, nullptr, 0,
                         KEY_WRITE, nullptr, &k, nullptr)) {
        auto dw = [&](const char* n, int v) { DWORD d = (DWORD)v; RegSetValueExA(k, n, 0, REG_DWORD, (BYTE*)&d, sizeof d); };
        for (int i = 0; i < kSliderCount; ++i) dw(kSliders[i].key, g.slider[i]);
        dw("Texture Color Depth", g.colorDepth);
        dw("Filtering Mode", g.filtering);
        dw("Antialiasing", g.antialiasing);
        dw("Screen Buffers", g.buffers);
        dw("Audio", g.audio);
        dw("Fogging", g.fog);
        dw("Task Switching", g.taskSwitch);
        RegCloseKey(k);
        g.hadAdvanced = true;
    }
    if (g.mod != g_gameSaved.mod &&
        !RegCreateKeyExA(HKEY_CURRENT_USER, (std::string(kGameKey) + "\\Customized Game").c_str(), 0, nullptr, 0,
                         KEY_WRITE, nullptr, &k, nullptr)) {
        RegSetValueExA(k, "Customized Game", 0, REG_SZ, (const BYTE*)g.mod.c_str(), (DWORD)g.mod.size() + 1);
        RegCloseKey(k);
    }
    g_gameSaved = g;
}
static bool same(const Config& a, const Config& b)  // nothing to save?
{
    if (a.widescreen != b.widescreen || a.fov != b.fov || a.exclusive != b.exclusive || a.vsync != b.vsync ||
        a.adaptiveSync != b.adaptiveSync || a.gamma != b.gamma || a.hdr != b.hdr || a.hdrPaper != b.hdrPaper ||
        a.hdrHighlights != b.hdrHighlights ||
        a.frameLimit != b.frameLimit || a.anisotropy != b.anisotropy || a.renderScale != b.renderScale ||
        a.sharpen != b.sharpen || a.perPixelLighting != b.perPixelLighting || a.motionBlurOn != b.motionBlurOn || a.motionBlur != b.motionBlur || a.motionBlurBT != b.motionBlurBT ||
        a.motionBlurCenter != b.motionBlurCenter || a.motionBlurCenterFade != b.motionBlurCenterFade ||
        a.motionBlurStyle != b.motionBlurStyle ||
        a.motionBlurMovement != b.motionBlurMovement || a.motionBlurTurn != b.motionBlurTurn ||
        a.motionBlurTurnCamera != b.motionBlurTurnCamera || a.a2c != b.a2c || a.fxaa != b.fxaa || a.photo != b.photo ||
        a.toggleKey != b.toggleKey || a.captureKey != b.captureKey || a.panelKey != b.panelKey ||
        a.speakers != b.speakers || a.reverb != b.reverb || a.reverbAmount != b.reverbAmount ||
        a.skipStartup != b.skipStartup || a.skipIntro != b.skipIntro || strcmp(a.extraArgs, b.extraArgs) != 0)
        return false;
    const pad::Settings &p = a.pad, &q = b.pad;
    if (p.enable != q.enable || p.sensitivity != q.sensitivity || p.deadzone != q.deadzone || p.invertY != q.invertY)
        return false;
    for (int i = 0; i < pad::kButtonCount; ++i)
        if (p.map[i] != q.map[i]) return false;
    for (int i = 0; i < pad::kStickCount; ++i)
        if (p.stick[i] != q.stick[i]) return false;
    return true;
}

// ---------------------------------------------------------------------------------------------------------------
// keys and the pad

static std::string key_name(int vk)
{
    UINT sc = MapVirtualKeyA((UINT)vk, MAPVK_VK_TO_VSC);
    bool ext = vk == VK_INSERT || vk == VK_DELETE || vk == VK_HOME || vk == VK_END || vk == VK_PRIOR || vk == VK_NEXT ||
               (vk >= VK_LEFT && vk <= VK_DOWN);
    char n[64] = {};
    if (!sc || !GetKeyNameTextA((LONG)((sc << 16) | (ext ? 1 << 24 : 0)), n, sizeof n)) snprintf(n, sizeof n, "key %d", vk);
    return n;
}
static int* g_capture = nullptr;  // a photo mode key waiting for the next key press

typedef DWORD(WINAPI* xget_t)(DWORD, pad::XState*);
static xget_t g_xget = nullptr;
static bool read_pad(pad::XState& s, int& index)
{
    if (!g_xget) {
        static bool tried = false;
        if (tried) return false;
        tried = true;
        for (const char* d : {"xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll"})
            if (HMODULE m = LoadLibraryA(d))
                if ((g_xget = (xget_t)GetProcAddress(m, "XInputGetState"))) break;
        if (!g_xget) return false;
    }
    for (int i = 0; i < 4; ++i)
        if (g_xget(i, &s) == 0) return index = i, true;
    return false;
}

// ---------------------------------------------------------------------------------------------------------------
// the game

static std::string g_status;
static DWORD g_waitGame = 0;  // GetTickCount() of Play: waiting for the game's window (wait_game)
static void game_save();
// A Steam install (<library>\steamapps\common\<installdir>\): its MaxPayne.exe is wrapped by Steam's DRM (a .bind
// section) and started directly it fails ("Application load error 5:0000065434"). Returns the app id of the
// steamapps\appmanifest_<id>.acf whose installdir is this folder, or 0 when the game is not a Steam install.
static int steam_app_id()
{
    std::string dir = g_dir.substr(0, g_dir.size() - 1);  // without the trailing backslash
    size_t s = dir.rfind('\\');
    if (s == std::string::npos) return 0;
    std::string folder = dir.substr(s + 1), common = dir.substr(0, s);
    size_t c = common.rfind('\\');
    if (c == std::string::npos || _stricmp(common.substr(c + 1).c_str(), "common")) return 0;
    std::string apps = common.substr(0, c + 1);  // the steamapps folder, with its backslash
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((apps + "appmanifest_*.acf").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int id = 0;
    do {
        FILE* f = fopen((apps + fd.cFileName).c_str(), "rb");
        if (!f) continue;
        char line[1024];
        while (!id && fgets(line, sizeof line, f)) {  // "installdir"		"Max Payne IT"
            char* k = strstr(line, "\"installdir\"");
            if (!k) continue;
            char* v = strchr(k + 12, '"');
            char* e = v ? strchr(v + 1, '"') : nullptr;
            if (e && !_stricmp(std::string(v + 1, e).c_str(), folder.c_str())) id = atoi(fd.cFileName + 12);
        }
        fclose(f);
    } while (!id && FindNextFileA(h, &fd));
    FindClose(h);
    return id;
}
static std::string steam_exe()
{
    char b[MAX_PATH] = {};
    DWORD sz = sizeof b - 1;
    if (RegGetValueA(HKEY_CURRENT_USER, "Software\\Valve\\Steam", "SteamExe", RRF_RT_REG_SZ, nullptr, b, &sz)) return "";
    for (char* p = b; *p; ++p)
        if (*p == '/') *p = '\\';
    return GetFileAttributesA(b) == INVALID_FILE_ATTRIBUTES ? "" : b;
}

static void play()
{
    g_cfg.save();
    g_saved = g_cfg;
    game_save();  // also makes the video settings complete, which -nodialog needs
    std::string args = std::string(g_cfg.skipStartup ? " -nodialog" : "") + (g_cfg.skipIntro ? " -skipstartup" : "");
    if (g_cfg.extraArgs[0]) args += std::string(" ") + g_cfg.extraArgs;  // the GAME tab's "Command line", as typed
    std::string exe = g_dir + "MaxPayne.exe", cmd = "\"" + exe + "\"" + args;
    // Steam's copy: Steam starts it, with the options (Steam adds the game's own Launch Options set in Steam)
    if (int app = steam_app_id()) {
        std::string steam = steam_exe();
        if (steam.empty()) {
            g_status = "Steam not found: start Steam, or the game from Steam";
            return;
        }
        exe = steam;
        cmd = "\"" + steam + "\" -applaunch " + std::to_string(app) + args;
    }
    STARTUPINFOA si = {sizeof si};
    PROCESS_INFORMATION pi = {};
    if (CreateProcessA(exe.c_str(), &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, g_dir.c_str(), &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        AllowSetForegroundWindow(ASFW_ANY);
        g_waitGame = GetTickCount();  // wait_game(): stay in front until the game's window appears
        g_status = "Starting Max Payne...";
    } else
        g_status = "Could not start MaxPayne.exe (error " + std::to_string(GetLastError()) + ")";
}

// After Play the launcher stays open (and in front) until a visible window of a MaxPayne.exe process appears, then
// hands it the foreground and quits: Windows lets only the foreground process do that, so a launcher that quit at
// once left the game behind other windows (user: the game needed a click). Steam may restart the game as a new
// process: windows are found by the process' file name. Gives up after 60 s.
static BOOL CALLBACK find_game(HWND h, LPARAM out)
{
    if (!IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return TRUE;
    char name[MAX_PATH];
    DWORD n = MAX_PATH;
    bool game = QueryFullProcessImageNameA(p, 0, name, &n) && _stricmp(strrchr(name, '\\') ? strrchr(name, '\\') + 1 : name,
                                                                         "MaxPayne.exe") == 0;
    CloseHandle(p);
    if (!game) return TRUE;
    *reinterpret_cast<HWND*>(out) = h;
    return FALSE;
}
static void wait_game()
{
    if (!g_waitGame) return;
    HWND game = nullptr;
    EnumWindows(find_game, reinterpret_cast<LPARAM>(&game));
    if (game) {
        DWORD pid = 0;
        GetWindowThreadProcessId(game, &pid);
        AllowSetForegroundWindow(pid);
        SetForegroundWindow(game);
        PostQuitMessage(0);
    } else if (GetTickCount() - g_waitGame > 60000)
        PostQuitMessage(0);
}

// ---------------------------------------------------------------------------------------------------------------
// UI

static void help(const char* text)
{
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}
static void key_button(const char* label, int* vk)
{
    ImGui::PushID(label);
    ImGui::Text("%s", label);
    ImGui::SameLine(ImGui::GetFontSize() * 12);
    std::string t = g_capture == vk ? "press a key... (Esc cancels)" : key_name(*vk);
    if (ImGui::Button(t.c_str(), ImVec2(ImGui::GetFontSize() * 14, 0))) g_capture = vk;
    ImGui::PopID();
}

static void tab_display(Config& c)
{
    static const char* ws[] = {"Off (4:3 with side bars)", "On, cutscenes 4:3 (recommended)", "On, cutscenes too"};
    ImGui::Combo("Widescreen", &c.widescreen, ws, 3);
    help("Off: the original 4:3 picture with black bars at the sides. On: the view is widened to the screen; menus, "
         "HUD and comics stay 4:3 in the centre.");
    // 0 in the ini = the game's own 70 degrees
    float fov = c.fov > 0 ? c.fov : 70.f;
    if (ImGui::SliderFloat("Field of view", &fov, 40, 120, fov == 70.f ? "70 deg (original)" : "%.0f deg"))
        c.fov = fabsf(fov - 70.f) < 0.5f ? 0.f : floorf(fov + 0.5f);
    help("The game's own field of view is 70 degrees (of the 4:3 view; widescreen widens it sideways). Menus, HUD and "
         "cutscenes keep the original. Ctrl + click to type a value.");
    ImGui::SameLine();
    if (ImGui::SmallButton("Original")) c.fov = 0;
    static const char* fm[] = {"Borderless window (recommended)", "Exclusive fullscreen"};
    ImGui::Combo("Fullscreen mode", &c.exclusive, fm, 2);
    ImGui::Checkbox("VSync", &c.vsync);
    help("On: the game waits for the monitor (no tearing). Off: as many frames as the limit below allows.");
    ImGui::Checkbox("G-Sync / FreeSync (variable refresh rate)", &c.adaptiveSync);
    help("For a G-Sync or FreeSync monitor: the frame rate is kept 3 below the monitor's refresh rate, so the monitor "
         "follows the game (no tearing, no VSync delay). Variable refresh must also be on in the monitor's menu and in "
         "the NVIDIA / AMD control panel (for G-Sync: \"Enable for windowed and full screen mode\" with the borderless "
         "window); keep VSync on.");
    int fl = c.frameLimit <= 0 ? 240 : c.frameLimit > 1000 ? 1000 : c.frameLimit;
    if (ImGui::SliderInt("Frame limit", &fl, 30, 1000, "%d fps")) c.frameLimit = fl == 240 ? 0 : fl;
    help("Maximum frames per second, 240 by default, up to 1000 (tested: jumps and shoot-dodges work at 1000).");
    ImGui::SliderFloat("Gamma", &c.gamma, 0.5f, 2.f, c.gamma == 1.f ? "1.00 (none)" : "%.2f");
    help("A correction on top of the game's own brightness setting: above 1 brighter shadows, below 1 darker. "
         "Ctrl + click to type a value.");
    ImGui::SameLine();
    if (ImGui::SmallButton("Reset")) c.gamma = 1;
    ImGui::Checkbox("HDR output", &c.hdr);
    help("For an HDR monitor with HDR turned on in Windows (Settings > Display > Use HDR); borderless window only. "
         "Without Windows HDR the game stays as it is.");
    ImGui::BeginDisabled(!c.hdr);
    ImGui::SliderFloat("HDR brightness", &c.hdrPaper, 80, 500, "%.0f nits");
    help("How bright white is (the game's picture). 200 is a common choice; raise it in a bright room.");
    ImGui::SliderFloat("HDR highlights", &c.hdrHighlights, 0, 1, "%.2f");
    help("How much the brightest parts (lamps, muzzle flashes, sky) are pushed towards the monitor's peak. 0 = "
         "none: the picture as in SDR, only brighter.");
    ImGui::EndDisabled();
}
static void tab_graphics(Config& c)
{
    static const int an[] = {1, 2, 4, 8, 16};
    int ai = 0;
    for (int i = 0; i < 5; ++i)
        if (c.anisotropy >= an[i]) ai = i;
    static const char* anl[] = {"Off (as the original)", "2x", "4x", "8x", "16x"};
    if (ImGui::Combo("Anisotropic filtering", &ai, anl, 5)) c.anisotropy = an[ai];
    help("Sharper floors and walls seen at an angle.");
    ImGui::SliderFloat("Render scale", &c.renderScale, 1, 4, "%.2fx");
    help("Supersampling: the picture is drawn larger and reduced. 2.0 = four times the pixels: much smoother, much "
         "heavier.");
    ImGui::Checkbox("Alpha to coverage", &c.a2c);
    help("Smooths the edges of see-through textures (fences, grates, branches). Needs the game's Antialiasing setting "
         "(its own startup dialog, Advanced Settings).");
    ImGui::Checkbox("FXAA", &c.fxaa);
    help("Smooths jagged edges at almost no cost (slightly softer picture).");
    ImGui::SliderFloat("Sharpen", &c.sharpen, 0, 1, "%.2f");
    ImGui::Checkbox("Per-pixel lighting", &c.perPixelLighting);
    help("The game's lights (lamps, muzzle flashes, explosions) computed for every pixel instead of every corner of "
         "the polygons: smoother light pools on walls and floors, sharper highlights. Off: as the original.");
}
// EXTRA (user, 2026-12-01): the gameplay motion blur, its switch, its settings and their defaults
static void tab_extra(Config& c)
{
    ImGui::TextColored(ImVec4(0.816f, 0.157f, 0.188f, 1), "MOTION BLUR");
    ImGui::Checkbox("Motion blur", &c.motionBlurOn);
    help("Blur from the camera's and Max's movement while playing (photo mode has its own, in its panel).");
    ImGui::BeginDisabled(!c.motionBlurOn);
    ImGui::SliderFloat("Strength", &c.motionBlur, 0.1f, 10, "%.2f");
    help("The same at any frame rate: 1 = a 1/60 s camera shutter (subtle), 4 = 1/15 s (strong), 10 = 1/6 s "
         "(extreme).");
    ImGui::Checkbox("Only in bullet time", &c.motionBlurBT);
    help("The blur fades in when the game slows down (bullet time, shoot-dodges) and out when it ends.");
    ImGui::SliderFloat("Movement blur", &c.motionBlurMovement, 0, 5, "%.2f");
    help("How much Max's own movement (that the camera follows) streaks, as at normal speed even in bullet time: "
         "1 = natural, 0 = only the camera's turn, up to 5 = exaggerated.");
    static const char* styles[] = {"Speed: the same everywhere", "Depth: near things more"};
    ImGui::Combo("Movement style", &c.motionBlurStyle, styles, 2);
    help("Speed: Max's movement streaks the whole picture alike (sideways, or a zoom from the centre running forward), "
         "near and far. Depth: as a real camera, near things streak a lot and far ones little.");
    ImGui::SliderFloat("Turn blur (mouse)", &c.motionBlurTurn, 0, 1, "%.2f");
    help("How much the camera's turn streaks while you move the mouse (or the pad's look stick): 1 = all of it, "
         "0 = none. Lower it if quick left / right mouse moves look jerky.");
    ImGui::SliderFloat("Turn blur (camera)", &c.motionBlurTurnCamera, 0, 1, "%.2f");
    help("How much the camera's turn streaks when it turns on its own, following Max (shoot-dodges, corners), with "
         "the mouse still: 1 = all of it, 0 = none.");
    ImGui::SliderFloat("Clear centre", &c.motionBlurCenter, 0, 1, c.motionBlurCenter > 0 ? "%.2f" : "Off");
    help("Little or no blur around the crosshair, more towards the sides: easier to aim, more sense of speed. "
         "0 = blur everywhere.");
    ImGui::BeginDisabled(c.motionBlurCenter <= 0);
    ImGui::SliderFloat("Clear centre fade", &c.motionBlurCenterFade, 0, 1, "%.2f");
    help("How gradually the blur grows from the clear centre's edge: 0 = full blur right past the edge (a sharp "
         "edge), 1 = growing all the way to the screen's corners.");
    ImGui::EndDisabled();
    ImGui::Spacing();
    if (ImGui::Button("Default values")) c.motion_blur_defaults();
    help("Puts the motion blur's settings back to their defaults (the switch stays as it is).");
    ImGui::EndDisabled();
}
static void tab_photo(Config& c)
{
    ImGui::Checkbox("Photo mode", &c.photo);
    help("Pauses the game, hides the HUD and frees the camera; a panel with effects (colour, LUT, bloom, depth of "
         "field...) and the field of view. Screenshots are saved in Max Payne\\screenshots.");
    if (!c.photo) ImGui::BeginDisabled();
    key_button("Photo mode on / off", &c.toggleKey);
    key_button("Take a screenshot", &c.captureKey);
    key_button("Show / hide the panel", &c.panelKey);
    if (!c.photo) ImGui::EndDisabled();
}
static void tab_gamepad(Config& c)
{
    pad::Settings& p = c.pad;
    ImGui::Checkbox("Play with a gamepad (Xbox / XInput)", &p.enable);
    help("The pad presses the keys and mouse buttons bound in the game's own Controls menu: rebinds there are "
         "followed. Every action is laid out below, the sticks included.");
    if (!p.enable) ImGui::BeginDisabled();
    pad::XState s = {};
    int index = -1;
    bool connected = read_pad(s, index);
    if (connected) ImGui::Text("Controller %d connected: an action's row lights up when you use its control", index + 1);
    else ImGui::TextColored(ImVec4(0.816f, 0.157f, 0.188f, 1), "No controller connected");
    ImGui::SliderFloat("Look speed", &p.sensitivity, 0.2f, 3, "%.2f");
    ImGui::SliderFloat("Stick dead zone", &p.deadzone, 0, 0.6f, "%.2f");
    ImGui::Checkbox("Invert look up / down", &p.invertY);
    ImGui::Separator();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("Assign, then use the control for that action: move a stick for Move and Look, press a button "
                       "for the others. A control does one thing; an action can have several.");
    ImGui::PopStyleColor();
    // a stick is "used" past half its travel (to assign it) or past the dead zone (to light its row)
    auto stick_out = [&](int i, float limit) {
        float x = (i == 0 ? s.lx : s.rx) / 32767.f, y = (i == 0 ? s.ly : s.ry) / 32767.f;
        return connected && sqrtf(x * x + y * y) > limit;
    };
    // assignment: wait until every control is at rest, then the first one used goes to the action (and leaves the
    // action it had). Move / Look take a stick, the other actions a button.
    static int capture = -1;  // the action waiting for its control
    static bool armed = false;
    bool anyUsed = stick_out(0, 0.3f) || stick_out(1, 0.3f);
    for (int i = 0; i < pad::kButtonCount && connected; ++i) anyUsed |= pad::button_down(s, i);
    if (capture >= 0) {
        if (!connected) capture = -1;
        else if (!armed) armed = !anyUsed;
        else if (pad::is_stick_action(capture)) {
            for (int i = 0; i < pad::kStickCount; ++i)
                if (stick_out(i, 0.6f)) {
                    p.stick[i] = capture;
                    capture = -1;
                    break;
                }
        } else
            for (int i = 0; i < pad::kButtonCount; ++i)
                if (pad::button_down(s, i)) {
                    p.map[i] = capture;
                    capture = -1;
                    break;
                }
    }
    if (ImGui::BeginTable("map", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV)) {
        float em = ImGui::GetFontSize();
        ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, em * 13);
        ImGui::TableSetupColumn("Control");
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, em * 8.5f);
        ImGui::TableHeadersRow();
        for (int a = 1; a < pad::kActionCount; ++a) {  // 0 = NONE; Move and Look come first
            bool stickAction = pad::is_stick_action(a);
            ImGui::TableNextRow();
            std::string names;
            bool used = false;
            if (stickAction) {
                for (int i = 0; i < pad::kStickCount; ++i)
                    if (p.stick[i] == a) {
                        names += (names.empty() ? "" : "  +  ") + std::string(pad::kSticks[i].label);
                        used |= stick_out(i, p.deadzone);
                    }
            } else
                for (int i = 0; i < pad::kButtonCount; ++i)
                    if (p.map[i] == a) {
                        names += (names.empty() ? "" : "  +  ") + std::string(pad::kButtons[i].label);
                        used |= connected && pad::button_down(s, i);
                    }
            if (used || capture == a) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, IM_COL32(208, 40, 48, capture == a ? 90 : 140));
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%s", pad::kActions[a].label);
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            if (capture == a) ImGui::Text(stickAction ? "move a stick on the pad..." : "press a button on the pad...");
            else if (names.empty()) ImGui::TextDisabled("-");
            else ImGui::Text("%s", names.c_str());
            ImGui::TableNextColumn();
            ImGui::PushID(a);
            if (!connected) ImGui::BeginDisabled();
            if (ImGui::Button(capture == a ? "Cancel" : "Assign", ImVec2(em * 4.6f, 0)))
                capture = capture == a ? -1 : a, armed = false;
            if (!connected) ImGui::EndDisabled();
            ImGui::SameLine();
            bool none = names.empty();
            if (none) ImGui::BeginDisabled();
            if (ImGui::Button("Clear", ImVec2(-1, 0))) {
                for (int i = 0; i < pad::kButtonCount; ++i)
                    if (p.map[i] == a) p.map[i] = 0;
                for (int i = 0; i < pad::kStickCount; ++i)
                    if (p.stick[i] == a) p.stick[i] = 0;
            }
            if (none) ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    std::string free;
    for (int i = 0; i < pad::kStickCount; ++i)
        if (p.stick[i] == 0) free += (free.empty() ? "" : ", ") + std::string(pad::kSticks[i].label);
    for (int i = 0; i < pad::kButtonCount; ++i)
        if (p.map[i] == 0) free += (free.empty() ? "" : ", ") + std::string(pad::kButtons[i].label);
    if (!free.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("Not used: %s", free.c_str());
        ImGui::PopStyleColor();
    }
    if (ImGui::Button("Default layout")) {
        pad::Settings d;
        memcpy(p.map, d.map, sizeof p.map);
        memcpy(p.stick, d.stick, sizeof p.stick);
    }
    if (!p.enable) ImGui::EndDisabled();
}
static void tab_game(Config& c)
{
    GameSettings& g = g_game;
    float em = ImGui::GetFontSize();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("The game's own startup settings (its startup dialog). A backup of the originals is kept in "
                       "e2driver\\registry_backup.reg.");
    ImGui::PopStyleColor();
    if (g.driver != g_dx11Driver) {
        ImGui::TextColored(ImVec4(0.816f, 0.157f, 0.188f, 1), "Renderer: %s (not this project's DirectX 11)", g.driver.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Use DirectX 11")) g.driver = g_dx11Driver;
    } else
        ImGui::Text("Renderer: %s", g.driver.c_str());
    char cur[32];
    snprintf(cur, sizeof cur, "%d x %d", g.width, g.height);
    if (ImGui::BeginCombo("Resolution", cur)) {
        for (auto& m : g_modes) {
            char t[32];
            snprintf(t, sizeof t, "%d x %d", m.w, m.h);
            if (ImGui::Selectable(t, m.w == g.width && m.h == g.height)) g.width = m.w, g.height = m.h;
        }
        ImGui::EndCombo();
    }
    // the startup dialog's "Play unmodified game" / mod list
    bool missing = !g.mod.empty() && std::find(g_mods.begin(), g_mods.end(), g.mod) == g_mods.end();
    std::string shown = g.mod.empty() ? "None (unmodified game)" : missing ? g.mod + " (file missing)" : g.mod;
    if (ImGui::BeginCombo("Mod", shown.c_str())) {
        if (ImGui::Selectable("None (unmodified game)", g.mod.empty())) g.mod.clear();
        for (auto& m : g_mods)
            if (ImGui::Selectable(m.c_str(), m == g.mod)) g.mod = m;
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(g_mods.empty() ? "No .mpm mod files in the game folder." :
                                           "A .mpm mod from the game folder, as in the game's own startup dialog.");
    ImGui::InputTextWithHint("Command line", "e.g. -developer -developerkeys", c.extraArgs, sizeof c.extraArgs);
    help("More options for the game, added after the launcher's own (-nodialog, -skipstartup) when you press PLAY.");
    ImGui::Spacing();
    ImGui::TextColored(ImVec4(0.816f, 0.157f, 0.188f, 1), "DETAIL");
    ImGui::SameLine(em * 8);
    ImGui::TextDisabled("all:");
    for (int lv = 2; lv >= 0; --lv) {
        static const char* n[] = {"Low", "Medium", "High"};
        ImGui::SameLine();
        if (ImGui::SmallButton(n[lv]))
            for (int& s : g.slider) s = lv;
    }
    static const char* lvl[] = {"Low", "Medium", "High"};
    if (ImGui::BeginTable("detail", 2, 0)) {
        for (int i = 0; i < kSliderCount; ++i) {
            ImGui::TableNextColumn();
            ImGui::PushID(i);
            ImGui::SetNextItemWidth(em * 5.5f);
            ImGui::SliderInt("##s", &g.slider[i], 0, 2, lvl[g.slider[i] < 0 ? 0 : g.slider[i] > 2 ? 2 : g.slider[i]]);
            ImGui::SameLine();
            ImGui::TextUnformatted(kSliders[i].label);
            help(kSliders[i].tip);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    ImGui::TextColored(ImVec4(0.816f, 0.157f, 0.188f, 1), "RENDERING");
    ImGui::SetNextItemWidth(em * 10);
    static const char* depth[] = {"16-bit", "32-bit"};
    ImGui::Combo("Texture colour depth", &g.colorDepth, depth, 2);
    ImGui::SetNextItemWidth(em * 10);
    static const char* filt[] = {"Bilinear", "Trilinear", "Anisotropic"};
    ImGui::Combo("Texture filtering", &g.filtering, filt, 3);
    help("Anisotropic: how strong is set in the GRAPHICS tab (Anisotropic filtering).");
    static const int aav[] = {0, 2, 4, 8};
    int ai = 0;
    for (int i = 0; i < 4; ++i)
        if (g.antialiasing >= aav[i]) ai = i;
    static const char* aan[] = {"Off", "2x", "4x", "8x"};
    ImGui::SetNextItemWidth(em * 10);
    if (ImGui::Combo("Antialiasing (MSAA)", &ai, aan, 4)) g.antialiasing = aav[ai];
    help("Smooth edges. Also needed for Alpha to coverage (GRAPHICS tab).");
    ImGui::SetNextItemWidth(em * 10);
    static const char* buf[] = {"Double", "Triple"};
    ImGui::Combo("Screen buffers", &g.buffers, buf, 2);
    ImGui::Checkbox("Fog", &g.fog);
    ImGui::SameLine(em * 8);
    ImGui::Checkbox("Sounds", &g.audio);
    ImGui::SameLine(em * 16);
    ImGui::Checkbox("Task switching", &g.taskSwitch);
    help("Keeps the game's resources when you Alt+Tab out (switching back is faster, more memory is used).");
}
static void tab_audio(Config& c)
{
    static const char* sp[] = {"Stereo (recommended, as the original)", "Auto: the Windows device's speakers (experimental)",
                               "5.1 (experimental)", "7.1 (experimental)", "Headphones: 3D (Steam Audio HRTF)"};
    ImGui::Combo("Speakers", &c.speakers, sp, 5);
    help("The game's sound was made for stereo. Surround places the sounds around you, but the mix was never meant "
         "for it. Headphones: 3D = stereo where the sounds in the world are heard from their direction, in front, "
         "behind, above or below (Steam Audio's HRTF, phonon.dll); for headphones only, on speakers it sounds odd.");
    ImGui::Checkbox("Room reverb", &c.reverb);
    help("Not in the original game (its sound has no EAX): an echo on the sounds in the world (shots, steps), guessed "
         "from the space you see: small rooms, halls, streets. Music and menus stay as they are. Needs the DirectX 11 "
         "driver.");
    ImGui::BeginDisabled(!c.reverb);
    ImGui::SliderFloat("Reverb amount", &c.reverbAmount, 0, 2, "%.2f");
    help("How much of the sounds goes into the room's echo. 1 = as the room presets.");
    ImGui::EndDisabled();
}

// the look (src/common/mp_style.h, shared with the photo mode panel)
using mpstyle::kRed;
using mpstyle::kRedHover;
using mpstyle::kRedDark;
using mpstyle::kGrey;
static ImFont *g_title = nullptr, *g_big = nullptr;
static ID3D11ShaderResourceView* g_logo = nullptr;  // the startup dialog's picture, from MaxPayne.exe
static int g_logoW = 0, g_logoH = 0;
static int g_shotTab = 0;  // the tab selected at start (--tab, for --screenshot)

static void ui()
{
    ImGuiIO& io = ImGui::GetIO();
    ImGuiStyle& st = ImGui::GetStyle();
    float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("launcher", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus);
    float bottom = em * 3.6f;
    // left: the game's own picture, as in its startup dialog
    float lw = 0;
    if (g_logo) {
        float h = io.DisplaySize.y - st.WindowPadding.y * 2 - bottom;
        float w = h * g_logoW / g_logoH;
        if (w > io.DisplaySize.x * 0.36f) w = io.DisplaySize.x * 0.36f, h = w * g_logoH / g_logoW;
        ImGui::Image((ImTextureID)g_logo, ImVec2(w, h));
        lw = w;
        ImGui::SameLine(0, em * 1.2f);
    }
    // right: title and the settings
    ImGui::BeginGroup();
    ImGui::PushFont(g_title);
    float titleH = ImGui::GetFontSize();
    ImGui::TextColored(kRed, "MAX PAYNE");
    ImGui::PopFont();
    ImGui::SameLine();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + titleH - em * 1.25f);
    ImGui::TextColored(kGrey, "MODERNIZATION SETTINGS");
    ImGui::PushStyleColor(ImGuiCol_Separator, kRed);
    ImGui::Separator();
    ImGui::PopStyleColor();
    ImGui::BeginChild("tabs", ImVec2(0, -bottom), false);
    if (ImGui::BeginTabBar("t")) {
        // "PHOTO": with seven tabs "PHOTO MODE" was cut ("PHOTO MO...")
        static const char* names[] = {"GAME", "DISPLAY", "GRAPHICS", "PHOTO", "GAMEPAD", "AUDIO", "EXTRA"};
        static void (*tabs[])(Config&) = {tab_game,    tab_display, tab_graphics, tab_photo,
                                          tab_gamepad, tab_audio,   tab_extra};
        for (int i = 0; i < 7; ++i) {
            ImGuiTabItemFlags fl = g_shotTab == i && ImGui::GetFrameCount() < 3 ? ImGuiTabItemFlags_SetSelected : 0;
            if (ImGui::BeginTabItem(names[i], nullptr, fl)) tabs[i](g_cfg), ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::EndChild();
    ImGui::EndGroup();
    (void)lw;
    // bottom bar: options left, the big red PLAY right
    ImGui::PushStyleColor(ImGuiCol_Separator, kRedDark);
    ImGui::Separator();
    ImGui::PopStyleColor();
    float bh = em * 2.2f, bw = em * 6.5f, pw = em * 9;
    float y = ImGui::GetCursorPosY();
    ImGui::SetCursorPosY(y + (bh - ImGui::GetFrameHeight()) * 0.5f);
    ImGui::Checkbox("Skip the startup dialog", &g_cfg.skipStartup);
    help("The game's own dialog (driver, resolution, Advanced Settings) is replaced by the GAME tab. Off: it opens as "
         "before.");
    ImGui::SameLine();
    ImGui::Checkbox("Skip the intro", &g_cfg.skipIntro);
    help("Starts at the main menu, without the opening screens.");
    if (!g_status.empty()) ImGui::SameLine(), ImGui::TextColored(kGrey, "%s", g_status.c_str());
    float x = ImGui::GetWindowWidth() - st.WindowPadding.x - pw - (bw + st.ItemSpacing.x) * 2;
    ImGui::SameLine(x);
    ImGui::SetCursorPosY(y);
    bool changed = !same(g_cfg, g_saved) || !(g_game == g_gameSaved);
    if (!changed) ImGui::BeginDisabled();
    if (ImGui::Button("SAVE", ImVec2(bw, bh))) g_cfg.save(), g_saved = g_cfg, game_save(), g_status = "Saved";
    if (!changed) ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::SetCursorPosY(y);
    if (ImGui::Button("CLOSE", ImVec2(bw, bh))) PostQuitMessage(0);
    ImGui::SameLine();
    ImGui::SetCursorPosY(y);
    ImGui::PushFont(g_big);
    ImGui::PushStyleColor(ImGuiCol_Button, kRed);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kRedHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, kRedDark);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
    bool starting = g_waitGame != 0;  // read once: play() below sets it (Begin / EndDisabled must pair)
    if (starting) ImGui::BeginDisabled();  // the game is starting: no second one
    if (ImGui::Button("PLAY", ImVec2(pw, bh))) play();
    if (starting) ImGui::EndDisabled();
    ImGui::PopStyleColor(4);
    ImGui::PopFont();
    ImGui::End();
}

// The startup dialog's bitmap (resource 136, 8-bit DIB) read from the player's own MaxPayne.exe into a texture
static void load_logo()
{
    HMODULE m = LoadLibraryExA((g_dir + "MaxPayne.exe").c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!m) return;
    HRSRC r = FindResourceA(m, MAKEINTRESOURCEA(136), (LPCSTR)RT_BITMAP);
    const BITMAPINFOHEADER* bi = r ? (const BITMAPINFOHEADER*)LockResource(LoadResource(m, r)) : nullptr;
    if (bi && bi->biBitCount == 8 && bi->biCompression == BI_RGB) {
        int w = bi->biWidth, h = abs(bi->biHeight);
        const RGBQUAD* pal = (const RGBQUAD*)((const uint8_t*)bi + bi->biSize);
        const uint8_t* px = (const uint8_t*)(pal + (bi->biClrUsed ? bi->biClrUsed : 256));
        int pitch = (w + 3) & ~3;
        std::vector<uint32_t> rgba((size_t)w * h);
        for (int yy = 0; yy < h; ++yy) {
            const uint8_t* row = px + (size_t)(bi->biHeight > 0 ? h - 1 - yy : yy) * pitch;
            for (int xx = 0; xx < w; ++xx) {
                const RGBQUAD& c = pal[row[xx]];
                rgba[(size_t)yy * w + xx] = 0xff000000u | ((uint32_t)c.rgbBlue << 16) | ((uint32_t)c.rgbGreen << 8) | c.rgbRed;
            }
        }
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = w, d.Height = h, d.MipLevels = 1, d.ArraySize = 1, d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = 1, d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA s = {rgba.data(), (UINT)w * 4, 0};
        ID3D11Texture2D* t = nullptr;
        if (SUCCEEDED(g_dev->CreateTexture2D(&d, &s, &t))) {
            g_dev->CreateShaderResourceView(t, nullptr, &g_logo);
            t->Release();
            g_logoW = w, g_logoH = h;
        }
    }
    FreeLibrary(m);
}


// ---------------------------------------------------------------------------------------------------------------
// window and DirectX 11

static void make_rtv()
{
    ID3D11Texture2D* bb = nullptr;
    g_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb);
    g_dev->CreateRenderTargetView(bb, nullptr, &g_rtv);
    bb->Release();
}
static LRESULT WINAPI wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (g_capture && m == WM_KEYDOWN) {  // a photo mode key
        if (w != VK_ESCAPE) *g_capture = (int)w;
        g_capture = nullptr;
        return 0;
    }
    if (ImGui_ImplWin32_WndProcHandler(h, m, w, l)) return 1;
    switch (m) {
    case WM_SIZE:
        if (g_swap && w != SIZE_MINIMIZED) {
            if (g_rtv) g_rtv->Release(), g_rtv = nullptr;
            g_swap->ResizeBuffers(0, LOWORD(l), HIWORD(l), DXGI_FORMAT_UNKNOWN, 0);
            make_rtv();
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

// debug: --screenshot <file.bmp> draws the UI in a hidden window, saves it and quits (to check the look)
static void save_bmp(const char* path)
{
    ID3D11Texture2D* bb = nullptr;
    g_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb);
    D3D11_TEXTURE2D_DESC d;
    bb->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING, d.BindFlags = 0, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ, d.MiscFlags = 0;
    ID3D11Texture2D* st = nullptr;
    if (SUCCEEDED(g_dev->CreateTexture2D(&d, nullptr, &st))) {
        g_ctx->CopyResource(st, bb);
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
            FILE* f = fopen(path, "wb");
            if (f) {
                BITMAPFILEHEADER fh = {0x4d42};
                BITMAPINFOHEADER ih = {sizeof ih, (LONG)d.Width, -(LONG)d.Height, 1, 32};
                fh.bfOffBits = sizeof fh + sizeof ih;
                fh.bfSize = fh.bfOffBits + d.Width * d.Height * 4;
                fwrite(&fh, sizeof fh, 1, f);
                fwrite(&ih, sizeof ih, 1, f);
                std::vector<uint8_t> row(d.Width * 4);
                for (UINT y = 0; y < d.Height; ++y) {
                    const uint8_t* s = (const uint8_t*)m.pData + y * m.RowPitch;
                    for (UINT x = 0; x < d.Width; ++x)  // RGBA -> BGRA
                        row[x * 4] = s[x * 4 + 2], row[x * 4 + 1] = s[x * 4 + 1], row[x * 4 + 2] = s[x * 4], row[x * 4 + 3] = 255;
                    fwrite(row.data(), 1, row.size(), f);
                }
                fclose(f);
            }
            g_ctx->Unmap(st, 0);
        }
        st->Release();
    }
    bb->Release();
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE, LPSTR cmdLine, int)
{
    const char* shot = strstr(cmdLine, "--screenshot ");
    std::string shotPath = shot ? shot + 13 : "";
    int shotTab = 0;  // --tab N with --screenshot: which tab to show
    if (const char* t = strstr(cmdLine, "--tab ")) shotTab = atoi(t + 6), shotPath = shotPath.substr(0, shotPath.find(" --tab"));
    SetProcessDPIAware();
    char path[MAX_PATH];
    GetModuleFileNameA(nullptr, path, MAX_PATH);
    *(strrchr(path, '\\') + 1) = 0;
    g_dir = path;
    g_ini = g_dir + "e2driver\\e2_d3d11.ini";
    g_sndIni = g_dir + "sndmfc.ini";
    if (GetFileAttributesA((g_dir + "MaxPayne.exe").c_str()) == INVALID_FILE_ATTRIBUTES ||
        GetFileAttributesA((g_dir + "e2driver").c_str()) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxA(nullptr, "Put MaxPayneLauncher.exe in the Max Payne folder (next to MaxPayne.exe, with the e2driver "
                             "folder).", "Max Payne Launcher", MB_ICONWARNING);
        return 1;
    }
    g_cfg.load();
    g_saved = g_cfg;
    game_load();
    // first run after copying the release into the game folder: the registry still names the original D3D8 driver;
    // preselect ours (written on SAVE / PLAY, which also mark the launcher as configured)
    if (!ini_int(g_ini, "Launcher", "Configured", 0)) g_game.driver = g_dx11Driver;

    float scale = GetDeviceCaps(GetDC(nullptr), LOGPIXELSY) / 96.f;
    WNDCLASSEXA wc = {sizeof wc, CS_CLASSDC, wndproc, 0, 0, inst};
    // the game's icon: embedded at build time from the player's MaxPayne.exe (tools/build_launcher.bat, resource 1),
    // in the right sizes for the title bar / taskbar; else read from MaxPayne.exe now
    wc.hIcon = (HICON)LoadImageA(inst, MAKEINTRESOURCEA(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                                 GetSystemMetrics(SM_CYICON), 0);
    wc.hIconSm = (HICON)LoadImageA(inst, MAKEINTRESOURCEA(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                   GetSystemMetrics(SM_CYSMICON), 0);
    if (!wc.hIcon) wc.hIcon = ExtractIconA(inst, (g_dir + "MaxPayne.exe").c_str(), 0);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = "MaxPayneLauncher";
    RegisterClassExA(&wc);
    RECT r = {0, 0, (LONG)(960 * scale), (LONG)(660 * scale)};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hw = CreateWindowA(wc.lpszClassName, "Max Payne Launcher", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                            r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);

    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hw;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                             &sd, &g_swap, &g_dev, nullptr, &g_ctx))) {
        MessageBoxA(hw, "DirectX 11 is not available.", "Max Payne Launcher", MB_ICONERROR);
        return 1;
    }
    make_rtv();
    if (shotPath.empty()) ShowWindow(hw, SW_SHOWDEFAULT);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    mpstyle::Fonts fonts = mpstyle::load_fonts(19 * scale);  // src/common/mp_style.h
    g_title = fonts.title;
    g_big = fonts.big;
    mpstyle::apply(scale);
    load_logo();
    ImGui_ImplWin32_Init(hw);
    ImGui_ImplDX11_Init(g_dev, g_ctx);

    g_shotTab = shotTab;
    for (int frame = 0, run = 1; run; ++frame) {
        MSG msg;
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
            if (msg.message == WM_QUIT) run = 0;
        }
        if (!run) break;
        wait_game();
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        ui();
        ImGui::Render();
        const float clear[4] = {0, 0, 0, 1};
        g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
        g_ctx->ClearRenderTargetView(g_rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        if (!shotPath.empty() && frame == 4) {
            save_bmp(shotPath.c_str());
            break;
        }
        g_swap->Present(1, 0);  // VSync: the launcher stays light
    }
    if (shotPath.empty() && (!same(g_cfg, g_saved) || !(g_game == g_gameSaved)) &&
        MessageBoxA(nullptr, "Save the changes?", "Max Payne Launcher", MB_YESNO | MB_ICONQUESTION) == IDYES)
        g_cfg.save(), game_save();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    return 0;
}
