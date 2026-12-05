// e2_d3d11_driver_mfc.dll: a Direct3D 11 render driver plug-in for Max Payne's MAX-FX engine (e2mfc.dll).
//
// e2mfc loads every e2driver\*_driver_mfc.dll; the DLL registers itself from DllMain by constructing a P_Driver
// subclass that calls P_Driver::linkHWAccelerationLevel / linkDriver (same sequence as the original
// e2_d3d8_driver_mfc.dll: DllMain 0x10025dc0, P_D3D ctor 0x100261f0). docs/driver_interface.md has the contract.
//
// MILESTONE 1 (this file): register, appear in the start-up dialog, create a D3D11 device + swap chain on the game
// window, clear and present. Everything else logs once and returns a safe value; the log is e2driver\e2_d3d11.log.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <cstddef>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <deque>
#include <set>
#include <map>
#include <vector>

#include "e2/e2mfc_draft.h"
#include "caps_snapshot.h"
#include "caps.h"
#include "snddiag.h"  // diagnostics only (E2_D3D11_SNDTRACE=1)
#include "widescreen.h"
#include "photomode.h"
#include "effects.h"
#include "movelog.h"
#include "fixes.h"
#include "gamepad.h"
#include "../../third_party/imgui/imgui.h"
#include "../../third_party/imgui/backends/imgui_impl_dx11.h"
#include "../common/mp_style.h"
#include "render.h"

class P_LayerArray;

// Not exported by e2mfc (each module has its own inline copy, as the original driver did).
P_MaterialDefinitions::~P_MaterialDefinitions() {}
P_VertexBuffer::~P_VertexBuffer() {}       // chain to the exported ~P_Buffer
P_DDVertexBuffer::~P_DDVertexBuffer() {}
P_DDIndexBuffer::~P_DDIndexBuffer() {}
P_LineBuffer::~P_LineBuffer() {}
P_TriangleBuffer::~P_TriangleBuffer() {}
P_ParticleBuffer::~P_ParticleBuffer() {}

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

// ---------------------------------------------------------------------------------------------------------------
// log

static FILE* g_log;
static CRITICAL_SECTION g_logLock;

void logf(const char* fmt, ...) {
    if (!g_log) return;
    EnterCriticalSection(&g_logLock);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
    LeaveCriticalSection(&g_logLock);
}


static void open_log(HMODULE self) {
    InitializeCriticalSection(&g_logLock);
    char path[MAX_PATH];
    GetModuleFileNameA(self, path, MAX_PATH);
    char* slash = strrchr(path, '\\');
    if (slash) strcpy(slash + 1, "e2_d3d11.log");
    // keep the previous run's log as e2_d3d11.prev.log (a crash or a restart must not wipe it)
    char prev[MAX_PATH];
    strcpy(prev, path);
    char* dot = strrchr(prev, '.');
    if (dot) strcpy(dot, ".prev.log");
    MoveFileExA(path, prev, MOVEFILE_REPLACE_EXISTING);
    g_log = fopen(path, "w");
    logf("e2_d3d11_driver_mfc: loaded");
}

// ---------------------------------------------------------------------------------------------------------------
// raw field access for the parts of e2mfc objects the draft header still names f_XX

static P_CPUDriver* find_reference_cpu_driver();
// e2mfc's "D3D CPU driver" (P_CPUDriver::m_D3D8CPUDriver, the last linkCPUDriver(..., 1, ...)) prepares the scene
// lights and owns line objects / particle systems (e2mfc prepareProcessScene 0x100110e0/0x10011570/0x10012500,
// P_3DLineObject 0x10006680, P_ParticleSystemBase 0x10009a30). The original driver loads after ours and takes it;
// while our driver is the initialised one the role must be ours, else the original's code runs without a device.
static void cpu_take_d3d_role();
static void cpu_restore_d3d_role();

template <class T> static T& at(void* obj, size_t off) { return *reinterpret_cast<T*>(static_cast<uint8_t*>(obj) + off); }

// ---------------------------------------------------------------------------------------------------------------
// objects the engine asks the driver for



#include "buffers.h"
#include "tnl_render.h"
#include "particles.h"

Renderer g_render;

// field offsets of the original's DD buffers / output primitive (driver 0x1001dd70, 0x1000db80, 0x10018370)
static_assert(offsetof(P_D3D11DDVertexBuffer, m_data) == 0x2e, "vb data");
static_assert(offsetof(P_D3D11DDVertexBuffer, m_stride) == 0x36, "vb stride");
static_assert(offsetof(P_D3D11DDVertexBuffer, m_offTex) == 0x3e, "vb texcoords");
static_assert(offsetof(P_D3D11DDIndexBuffer, m_data) == 0x2e, "ib data");
static_assert(offsetof(P_D3D11OutputPrimitive, m_vertices) == 0x14, "op vertices");
static_assert(offsetof(P_D3D11OutputPrimitive, m_indices) == 0x1c, "op indices");

// P_DriverCaps plus the room the original's P_D3DDriverCaps had (0x248 bytes); e2mfc only reads up to +0x147.
class P_D3D11DriverCaps : public P_DriverCaps {
public:
    P_D3D11DriverCaps() { memset(m_extra, 0, sizeof(m_extra)); }
    ~P_D3D11DriverCaps() override {}
    using P_DriverCaps::linkMode;
    using P_DriverCaps::linkWindowMode;
private:
    uint8_t m_extra[0x248 - sizeof(P_DriverCaps)];
};

// ---------------------------------------------------------------------------------------------------------------
// the driver

static const unsigned API_ID_D3D11 = 3;  // original: 1 (D3D8). Not 1, so e2mfc does not pair us with the D3D8
                                         // CPU driver; P_Device::initMatchingCPUDriver then takes API 0 (reference).

// (caps: caps.h, the port of the original caps builder)

class P_D3D11 : public P_Driver {
public:
    explicit P_D3D11(unsigned adapter) : m_adapter(adapter) {
        logf("P_D3D11: constructing for adapter %u", adapter);
        DISPLAY_DEVICEA dd = {sizeof(dd)};
        EnumDisplayDevicesA(nullptr, adapter, &dd, 0);
        // prefix, not suffix: the start-up dialog's list is narrow and cut the suffix off, so both drivers looked alike
        snprintf(m_description, sizeof(m_description), "(DX11) %s", dd.DeviceString[0] ? dd.DeviceString : "Display");

        // MaxPayne.exe lists a driver only if it has a level-3 (HAL) entry; level 4 (HW T&L) is offered on top of it
        // (exe 0x406b0f..0x406b4c). The original links 0 reference, 2 software, 3 HAL, 4 HW T&L, 5 pure HW T&L,
        // each with its own caps object (P_DriverCaps byte +4 = hardware, +5 = HW T&L, +6 = pure).
        linkHWAccelerationLevel("D3D11 HAL", (enum P_Driver::HWAccelerationID)3, build_caps(dd, false, adapter));
        linkHWAccelerationLevel("D3D11 HAL HW T&L", (enum P_Driver::HWAccelerationID)4, build_caps(dd, true, adapter));
        linkDriver("DX11 Direct3D", m_description, "d3d11.dll", "11.0.0.0", (enum P_Driver::DriverID)(adapter == 0 ? 1 : 2));
        logf("P_D3D11: registered as '%s'", m_description);
        fixes::set_32bit_textures(logf);  // before the game reads its settings (fixes.h)
        // NOT the mod here: this constructor runs in DllMain, and enablePriorityArchive threw there (user, 2026-12-01:
        // the driver was not registered, "You have to select a platform"); it is done in DRV_init
    }
    ~P_D3D11() override { release_device(); }

    // ---- slots 0-10: the original's internal D3D8 API (only the driver called them in every trace) ----
    void resetDriver() override { STUB_ONCE("resetDriver"); }
    long setRenderState(unsigned long, unsigned long) override { STUB_ONCE("setRenderState"); return 0; }
    long setTextureStageState(unsigned long, unsigned long, unsigned long) override { STUB_ONCE("setTextureStageState"); return 0; }
    long setTransform(unsigned long, unsigned long const*) override { STUB_ONCE("setTransform"); return 0; }
    long validateDevice(unsigned long* passes) override { if (passes) *passes = 1; return 0; }
    void applyD3DStateInfo() override {}
    void resetD3DStateInfo() override {}
    long setVertexShader(unsigned long) override { STUB_ONCE("setVertexShader"); return 0; }
    long setPixelShader(unsigned long) override { STUB_ONCE("setPixelShader"); return 0; }
    enum P_Device::API_ID getAPI_ID() const override { return (enum P_Device::API_ID)API_ID_D3D11; }
    P_OutputPrimitive* createOutputPrimitive() override { return new P_D3D11OutputPrimitive(); }

    // ---- DRV_*: what e2mfc's P_Driver wrappers call ----
    void DRV_beginScene() override {}
    void DRV_endScene() override {}
    void DRV_init(int arg, P_Driver::P_HWAccelerationLevel const*) override {
        logf("DRV_init(%d)", arg);
        static bool modDone = false;  // -nodialog (the launcher): the registry's mod, as the dialog would (fixes.h)
        if (!modDone) modDone = true, fixes::enable_mod(logf);
        // e2mfc's "D3D CPU driver" (scene lights, line and particle objects) must be ours while we render: the
        // original's needs its own D3D8 device (crash in its prepareScenePointLight, driver 0x1000bb06)
        cpu_take_d3d_role();
        // the camera redirections serve the widescreen and the photo mode's free camera
        // OPTIONAL gamepad (gamepad.h): [Gamepad] Enable, Sensitivity, Deadzone, InvertY
        if (!m_padReady) {
            pad::Settings ps;
            ps.load(ini_path().c_str());  // [Gamepad], button mapping included
            if (ps.enable) m_pad.init(ps, logf), m_padReady = true;
        }
        if (options().widescreen || options().photo || options().fov > 0 || m_padReady) {
            bool hooks = ws::install(logf);
            m_wsInstalled = hooks && options().widescreen;
            m_fovReady = hooks && photo::hook_level_tick(logf);
        }        if (options().photo) {
            m_photoReady = photo::hook_clock(logf);
            photo::hook_fly_camera(logf);
            photo::hook_game_input(logf);  // the effects panel keeps the game's mouse and keys
            photo::hook_escape(logf);      // Escape in photo mode never reaches the game
            // the photo mode's own keys never reach the game (photomode.h g_alwaysKeys)
            const Options& po = options();
            for (int vk : {po.photoToggle, po.photoCapture, po.photoPanel}) {
                UINT sc = MapVirtualKeyA((UINT)vk, MAPVK_VK_TO_VSC);
                if (sc && sc < 0x80)
                    photo::g_alwaysKeys[sc | (is_extended_key(vk) ? 0x80 : 0)] = photo::g_anyAlwaysKey = true;
            }
            logf("photo mode: its keys (%s, %s, %s) are kept from the game", key_name(po.photoToggle).c_str(),
                 key_name(po.photoCapture).c_str(), key_name(po.photoPanel).c_str());
        }
        // OPTIONAL fixes of the game's own code, in memory (fixes.h); on unless the ini says 0
        if (GetPrivateProfileIntA("Fixes", "HighFpsJump", 1, ini_path().c_str())) {
            fixes::g_gameMode = &photo::game_mode;  // the game speed, for the jump's first step
            fixes::install_high_fps_jump(logf);
        }
        // DEBUG: Max's movement per step (high frame rate study, movelog.h)
        if (GetPrivateProfileIntA("Debug", "MoveLog", 0, ini_path().c_str())) {
            photo::hook_fly_camera(logf);  // notes the game mode, where the player is found
            movelog::install((driver_dir() + "movelog.csv").c_str(), logf);
        }
        m_fxSet.load(ini_path().c_str());
        logf("effects (photo mode): %s", m_fxSet.enable ? "on" : "off");
        log_driver_list();
        find_reference_cpu_driver();  // logs the CPU driver list
        create_device();
    }
    void DRV_deinit() override {
        logf("DRV_deinit");
        cpu_restore_d3d_role();
        release_device();
    }
    void DRV_setFullscreen(int n) override { logf("DRV_setFullscreen(%d) %ux%u", n, width, height); create_swapchain(true); }
    void DRV_setWindow(int n) override { logf("DRV_setWindow(%d) %ux%u", n, width, height); create_swapchain(false); }
    void DRV_freeMode() override { logf("DRV_freeMode"); release_swapchain(); }
    void DRV_clearBuffer(G_Color const& color, tagRECT const& rect, enum P_Driver::ClearingMode mode) override {
        if (!m_ctx) return;
        // original 0x100299c0: SetViewport(rect, 0, 1) through its own DRV_setViewport, then D3D8 Clear of that one
        // rectangle. G_Color is 3 bytes B, G, R (passed as the D3DCOLOR's low 24 bits, alpha 0).
        // Modes: 1 z only, 2 colour only, 3 all. Letterboxed scenes clear the bars after the 3D view: clearing the
        // whole target there wiped the scene (black screen in the tutorial intro).
        int m = (int)mode;
        if (!m) return;
        DRV_setViewport(rect, 0.f, 1.f);
        static unsigned partial = 0;  // debug: the first clears that do not cover the whole target
        if (partial < 8 && (rect.left > 0 || rect.top > 0 || rect.right < (LONG)g_render.width || rect.bottom < (LONG)g_render.height)) {
            ++partial;
            logf("clear mode %d rect %ld,%ld-%ld,%ld", m, rect.left, rect.top, rect.right, rect.bottom);
        }
        // depth of field: the scene's depth, kept before the next scene (the HUD's) clears it
        bool full = rect.left <= 0 && rect.top <= 0 && rect.right >= (LONG)g_render.width && rect.bottom >= (LONG)g_render.height;
        if ((m == 1 || m == 3) && full) {
            if (dof_wanted() && g_render.draws != m_drawsAtClear) snapshot_depth();
            m_drawsAtClear = g_render.draws;
        }
        const uint8_t* c = reinterpret_cast<const uint8_t*>(&color);
        float rgba[4] = {c[2] / 255.f, c[1] / 255.f, c[0] / 255.f, 0.f};
        g_render.clearRect(rect, rgba, m == 2 || m == 3, m == 1 || m == 3);
    }
    // Readback into an A8R8G8B8 G_Image the caller allocated (+5 pixels, +0x19 width, +0x1d height).
    // getScreen (0x10029d20): the front buffer = the frame on screen (GetFrontBuffer, image rows from the rectangle's
    // top-left); here the copy kept at the last present. getBackBuffer (0x1002a100): the frame being drawn, converted
    // with P_Driver::convertTexture; here the game's frame texture (same byte order, alpha forced to 255 like X8).
    void DRV_getScreen(G_Image* img, tagRECT const& r) override { read_frame(m_frontTex, img, r, "getScreen"); }
    void DRV_getBackBuffer(G_Image* img, tagRECT const& r) override {
        resolve();  // the multisampled frame as it is now
        if (m_backRtv) {  // RenderScale: reduce to the game's size first
            g_render.compose(m_frameSrv, m_backRtv, width, height, false, 1.f, true);
            read_frame(m_backTex, img, r, "getBackBuffer");
            m_ctx->OMSetRenderTargets(1, &m_rtv, m_dsv);
        } else
            read_frame(m_frameTex, img, r, "getBackBuffer");
    }
    void resolve() {
        if (m_msaaTex && m_frameTex) m_ctx->ResolveSubresource(m_frameTex, 0, m_msaaTex, 0, DXGI_FORMAT_B8G8R8A8_UNORM);
    }
    void read_frame(ID3D11Texture2D* src, G_Image* img, tagRECT const& r, const char* what) {
        if (!src || !img || !m_dev) return;
        uint8_t* gi = reinterpret_cast<uint8_t*>(img);
        uint8_t* px = *reinterpret_cast<uint8_t**>(gi + 5);
        int iw = *reinterpret_cast<int*>(gi + 0x19), ih = *reinterpret_cast<int*>(gi + 0x1d);
        int x0 = r.left < 0 ? 0 : r.left, y0 = r.top < 0 ? 0 : r.top;
        int w = iw, h = ih;
        if (x0 + w > (int)width) w = (int)width - x0;
        if (y0 + h > (int)height) h = (int)height - y0;
        logf("%s: rect %ld,%ld-%ld,%ld into image %dx%d", what, r.left, r.top, r.right, r.bottom, iw, ih);
        if (!px || w <= 0 || h <= 0) return;
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = (UINT)w;
        d.Height = (UINT)h;
        d.MipLevels = 1;
        d.ArraySize = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Texture2D* st = nullptr;
        if (FAILED(m_dev->CreateTexture2D(&d, nullptr, &st))) return;
        D3D11_BOX box = {(UINT)x0, (UINT)y0, 0, (UINT)(x0 + w), (UINT)(y0 + h), 1};
        m_ctx->CopySubresourceRegion(st, 0, 0, 0, 0, src, 0, &box);
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(m_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
            for (int y = 0; y < h; ++y) {
                const uint8_t* s = static_cast<const uint8_t*>(m.pData) + (size_t)y * m.RowPitch;
                uint8_t* o = px + (size_t)y * iw * 4;
                memcpy(o, s, (size_t)w * 4);
                for (int x = 0; x < w; ++x) o[x * 4 + 3] = 0xff;
            }
            m_ctx->Unmap(st, 0);
        }
        st->Release();
    }
    void DRV_swapBuffer(tagRECT const&) override {
        // debug: e2driver\frame_<n>.bmp of a few chosen frames (E2_D3D11_SHOTS="300,1200"), to check without a screen
        if (m_shots.empty() && !m_shotsRead) {
            m_shotsRead = true;
            char buf[256] = {};
            if (GetEnvironmentVariableA("E2_D3D11_SHOTS", buf, sizeof(buf)))
                for (char* t = strtok(buf, ","); t; t = strtok(nullptr, ",")) m_shots.insert((unsigned)atoi(t));
        }
        g_render.before_overlays();  // effects, when no overlay came this frame
        resolve();
        // OPTIONAL FXAA on the frame at its own size
        ID3D11ShaderResourceView* src = m_frameSrv;
        ID3D11Texture2D* srcTex = m_frameTex;
        if (m_postRtv && m_frameSrv) {
            g_render.fxaa(m_frameSrv, m_postRtv, m_rw, m_rh);
            src = m_postSrv;
            srcTex = m_postTex;
        }
        // what getScreen reads: the frame as it is (or reduced to the game's size with RenderScale)
        if (m_frontRtv) g_render.compose(src, m_frontRtv, width, height, false, 1.f, true);
        else if (m_frontTex && srcTex) m_ctx->CopyResource(m_frontTex, srcTex);
        // gamma (D3D8 applies the ramp in fullscreen only; OPTIONAL [Display] Gamma on top, any mode) and the optional
        // KeepAspect bars / RenderScale reduction
        float gammaExp = (m_fullscreen ? m_gammaExponent : 1.f) / options().gamma;
        if (fabsf(gammaExp - 1.f) < 1e-4f) gammaExp = 1.f;
        if (src) g_render.compose(src, m_bbRtv, m_bbWidth, m_bbHeight, m_keepAspect && ws::g_k == 1.f, gammaExp,
                                  m_rw != m_bbWidth || m_rh != m_bbHeight);
        if (m_shots.count(m_frames + 1)) save_backbuffer(m_frames + 1);
        if (m_capture) capture_png();  // photo mode: the picture on screen, just before it is shown
        draw_message();                // after the capture: never in a screenshot
        draw_panel();                  // the same
        if (m_hdr) {  // OPTIONAL HDR: the finished SDR picture into the scRGB back buffer (1.0 = 80 nits)
            const Options& ho = options();
            float peak = ho.hdrPeak > 0 ? ho.hdrPeak : m_hdrPeakFound > 0 ? m_hdrPeakFound : 1000.f;
            g_render.hdr_out(m_sdrSrv, m_hdrRtv, m_bbWidth, m_bbHeight, ho.hdrPaper / 80.f, peak / 80.f, ho.hdrHighlights);
        }
        if (m_swap) m_swap->Present(options().vsync ? 1 : 0, m_tearing ? DXGI_PRESENT_ALLOW_TEARING : 0);
        log_frame_stats();
        draw_log_frame();
        shutter_log_frame();
        shutter_frame();
        if (m_roomFn && ++m_roomTick % 6 == 0) m_roomDue = true;  // the room reverb's next measure (next frame)
        limit_frame();
        keep_exclusive();
        g_render.end_frame_scenes();
        photo_keys();
        if (m_padReady) {  // the pad: photo mode, else it plays in levels (the character loop ran), else menus
            static unsigned lastTicks = 0;
            bool level = photo::g_levelTicks != lastTicks;
            lastTicks = photo::g_levelTicks;
            m_pad.update(m_photo ? pad::Pad::Photo : level ? pad::Pad::Play : pad::Pad::Menu, GetForegroundWindow() == hwnd());
        }
        ++movelog::g_frame;
        {  // the real frame time, for the HighFpsJump fix
            static double last = 0;
            double now = seconds();
            if (last > 0) fixes::g_frameTime = (float)(now - last);
            last = now;
            // frame pacing over the last 600 frames (logged with the present line)
            float ft = fixes::g_frameTime * 1000;
            if (ft < m_ftMin) m_ftMin = ft;
            if (ft > m_ftMax) m_ftMax = ft;
            m_ftSum += ft;
            ++m_ftN;
        }
        // debug: E2_D3D11_GAMESHOT=n makes the game save a screenshot after present n through its own
        // P_Driver::saveScreenShot (-> getScreenShot -> DRV_getScreen -> G_Image::save), next to the driver
        static int gameShot = -1;
        if (gameShot < 0) {
            char b[32] = {};
            gameShot = GetEnvironmentVariableA("E2_D3D11_GAMESHOT", b, sizeof b) ? atoi(b) : 0;
        }
        if (gameShot > 0 && m_frames + 1 == (unsigned)gameShot) {
            typedef void(__thiscall * ss_t)(void*, const char*);
            ss_t ss = (ss_t)GetProcAddress(GetModuleHandleA("e2mfc.dll"), "?saveScreenShot@P_Driver@@QAEXPBD@Z");
            const char* path = "gameshot.tga";  // relative: the game's file system writes into its own directory
            logf("debug: saveScreenShot(%s) %s", path, ss ? "" : "(export missing)");
            if (ss) ss(this, path);
        }
        if (++m_frames == 1 || m_frames % 600 == 0) {
            logf("present #%u (%u draws so far, %u textures, HighFpsJump lifts %u; frame ms min %.2f avg %.2f max %.2f)",
                 m_frames, g_render.draws, m_textures, fixes::g_lifts, m_ftMin, m_ftN ? m_ftSum / m_ftN : 0.f, m_ftMax);
            m_ftMin = 1e9f, m_ftMax = 0, m_ftSum = 0, m_ftN = 0;
        }
    }
    void DRV_setViewport(tagRECT const& r, float zmin, float zmax) override {
        if (!m_ctx) return;
        D3D11_VIEWPORT vp = {(float)r.left, (float)r.top, (float)(r.right - r.left), (float)(r.bottom - r.top), zmin, zmax};
        m_ctx->RSSetViewports(1, &vp);
        g_render.viewport = vp;  // the T&L path draws into it (D3D8 SetViewport)
    }
    void DRV_setFillMode(bool) override {}
    // 0x10029890: when the caps allow it (+8), SetGammaRamp with pow(i / 255, 1 / gamma) (gamma = P_Driver +0x9c)
    void DRV_setGamma() override {
        const uint8_t* caps = reinterpret_cast<const uint8_t*>(getDriverCaps());
        float g = *reinterpret_cast<const float*>(reinterpret_cast<const uint8_t*>(this) + 0x9c);
        if (!caps || !caps[8] || !(g > 0)) return;
        m_gammaExponent = 1.f / g;
        logf("DRV_setGamma: gamma %.3f -> ramp exponent %.3f", g, m_gammaExponent);
    }
    unsigned int DRV_getAvailableTextureMemory() override { return 512u << 20; }
    unsigned int DRV_getTotalTextureMemory() override { return 512u << 20; }
    unsigned int DRV_getAvailableVideoMemory() override { return 512u << 20; }
    unsigned int DRV_getTotalVideoMemory() override { return 512u << 20; }
    void DRV_clearTextureMemory() override {}
    void DRV_setRenderTarget(P_Map*) override { STUB_ONCE("DRV_setRenderTarget"); }
    void DRV_setViewMatrix(M_Matrix4x3Template<float> const& m) override {  // 0x10029850: D3DTS_VIEW
        tnl::m43(reinterpret_cast<const float*>(&m), tnl::view_matrix());
        if (photo::g_camActive) photo::g_cam.apply(tnl::view_matrix());  // photo mode: free camera
    }
    // P_Map: +4 driver map, +0x70 mip levels, +0x74 width, +0x78 height, +0x8c kind (0/5 2D, 1/2 bump, 3 cube,
    // 4 volume), +0x90 state (2/3 render target). G_Image: +5 pixels (A8R8G8B8), +0x11 DDS data, +0x19 width,
    // +0x1d height. Original: DRV_allocateMap 0x100019a1 -> 0x1002e200 / 0x1002e7c0 (D3DXLoadSurfaceFromMemory +
    // D3DXFilterTexture BOX); returns the bytes the texture takes.
    int DRV_allocateMap(P_Map* map, G_Image const* image) override {
        P_D3D11Map* dm = at<P_D3D11Map*>(map, 4);
        if (!dm) return 0;
        unsigned w = at<unsigned>(map, 0x74), h = at<unsigned>(map, 0x78), levels = at<unsigned>(map, 0x70);
        int kind = at<int>(map, 0x8c), state = at<int>(map, 0x90);
        if (state == 2 || state == 3) STUB_ONCE("DRV_allocateMap: render target textures");
        if (kind != 0 && kind != 5) STUB_ONCE("DRV_allocateMap: bump / cube / volume textures");
        if (!dm->tex.create(w, h, levels)) {
            logf("DRV_allocateMap: texture %ux%u (%u levels) failed", w, h, levels);
            return 0;
        }
        const uint8_t* img = reinterpret_cast<const uint8_t*>(image);
        const uint8_t* pixels = img ? at<const uint8_t*>(const_cast<uint8_t*>(img), 5) : nullptr;
        if (pixels && (kind == 0 || kind == 5)) {
            unsigned sw = at<unsigned>(const_cast<uint8_t*>(img), 0x19), sh = at<unsigned>(const_cast<uint8_t*>(img), 0x1d);
            dm->tex.fill(pixels, sw, sh, sw * 4);
        }
        ++m_textures;
        unsigned bpp = at<uint8_t>(dm, 0x26);  // chosen P_TextureFormat +0x22: bytes per pixel
        return (int)(bpp * w * h * (levels < 2 ? 1.0 : 4.0 / 3.0));
    }
    void DRV_deallocateMap(P_Map* map) override {
        P_D3D11Map* dm = at<P_D3D11Map*>(map, 4);
        if (dm) dm->tex.release();
    }
    void DRV_convertMap(P_Map*, int, P_TextureFormat const*, void*, int, int, int) override { STUB_ONCE("DRV_convertMap (texture readback)"); }
    // A level from engine memory in any P_TextureFormat: e2mfc's own converter to A8R8G8B8, then upload
    // (original 0x1002db00: LockRect + P_Driver::convertTexture + UnlockRect).
    void DRV_unconvertMap(P_Map* map, int level, P_TextureFormat const* srcFmt, void* src, int srcPitch, int w, int h) override {
        P_D3D11Map* dm = at<P_D3D11Map*>(map, 4);
        if (!dm || w <= 0 || h <= 0) return;
        if (!dm->tex.tex && !dm->tex.create(at<unsigned>(map, 0x74), at<unsigned>(map, 0x78), at<unsigned>(map, 0x70))) return;
        static P_TextureFormat argb(32, 0xff000000, 0xff0000, 0xff00, 0xff, (enum P_TextureFormat::CompressionType)0, 21,
                                    (enum P_TextureFormat::BumpType)0);
        std::vector<uint8_t> buf((size_t)w * h * 4);
        convertTexture(srcFmt, src, srcPitch, &argb, buf.data(), w * 4, (unsigned)w, (unsigned)h);
        dm->tex.upload((unsigned)level, buf.data(), (unsigned)w * 4);
    }
    void DRV_addToTextureMemory(P_Map*) override {}
    void DRV_removeFromTextureMemory(P_Map*) override {}
    P_DriverMap* DRV_createDriverMap() override { return new P_D3D11Map(); }
    P_DeviceMaterialInfo* DRV_createDeviceMaterialInfo(P_MaterialInfo* info) override { return new P_D3D11MaterialInfo(info); }

private:
    HWND hwnd() { return at<HWND>(this, 0xa0); }  // P_Driver +0xa0, set by setFullscreenMode/setWindowMode

    // Port of the original's caps builder (caps.h, driver 0x10026b30). The answers come from a CapsSource: D3D11
    // (normal) or, with E2_D3D11_CAPS=d3d8, Windows' d3d8.dll, whose result must equal the snapshot taken from the
    // original driver (compare_with_snapshot logs any difference).
    static P_D3D11DriverCaps* build_caps(const DISPLAY_DEVICEA& dd, bool hwTnL, unsigned adapter) {
        char mode[16] = {};
        bool useD3D8 = GetEnvironmentVariableA("E2_D3D11_CAPS", mode, sizeof mode) && !_stricmp(mode, "d3d8");
        CapsSource* src = useD3D8 ? static_cast<CapsSource*>(new D3D8Source(adapter)) : new D3D11Source(nullptr);
        P_D3D11DriverCaps* caps = new P_D3D11DriverCaps();
        uint8_t* p = reinterpret_cast<uint8_t*>(caps);
        uint32_t c[d3dcaps::Count] = {};
        bool ok = src->caps(c) && capsport::translate(caps, c);
        if (!ok) logf("P_D3D11: caps source refused (no DRAWPRIMTLVERTEX or no device)");
        if (useD3D8 && hwTnL) {  // debug: the raw D3DCAPS8 of Windows' D3D8 next to what the D3D11 source says
            uint32_t mine[d3dcaps::Count] = {};
            D3D11Source(nullptr).caps(mine);
            for (unsigned i = 0; i < d3dcaps::Count; ++i)
                if (mine[i] != c[i]) logf("  D3DCAPS8[%u] (+0x%x): d3d8 %08x, d3d11 source %08x", i, 0x16c + i * 4, c[i], mine[i]);
        }
        p[4] = 1;      // hardware (P_D3D ctor 0x100261f0)
        p[5] = hwTnL;  // HW T&L
        p[6] = 0;      // pure device

        // fullscreen modes: 32-bit X8R8G8B8 desktop modes of this adapter, refresh rates per size (the original:
        // EnumAdapterModes, one P_DisplayMode per size and format, the rates added to it)
        std::map<std::pair<unsigned, unsigned>, std::set<unsigned>> modes;
        DEVMODEA dm = {};
        dm.dmSize = sizeof(dm);
        for (DWORD i = 0; EnumDisplaySettingsA(dd.DeviceName[0] ? dd.DeviceName : nullptr, i, &dm); ++i)
            if (dm.dmBitsPerPel == 32 && dm.dmPelsWidth >= 640 && dm.dmPelsHeight >= 480)
                modes[{dm.dmPelsWidth, dm.dmPelsHeight}].insert(dm.dmDisplayFrequency);
        P_DisplayMode* first = nullptr;
        for (auto& kv : modes) {
            P_DisplayMode* m = caps->linkMode(kv.first.first, kv.first.second, 32, 0xff0000, 0xff00, 0xff, 22 /* X8R8G8B8 */,
                                              true, true);
            capsport::setup_mode(m, *src, p, 22, false);
            m->addRefreshRate(P_DisplayMode::REFRESHRATE_DEFAULT);
            for (unsigned r : kv.second) m->addRefreshRate(r);
            if (!first) first = m;
        }
        p[7] = 1;  // window mode available (CheckDeviceType on the desktop format)
        P_DisplayMode* w = caps->linkWindowMode(32, 0xff0000, 0xff00, 0xff, 22, true, true);
        w->addRefreshRate(P_DisplayMode::REFRESHRATE_DEFAULT);
        capsport::setup_mode(w, *src, p, 22, true);
        logf("P_D3D11: caps (HW T&L %d, %s source): %u fullscreen modes + window mode", (int)hwTnL, useD3D8 ? "D3D8" : "D3D11",
             (unsigned)modes.size());
        // the first fullscreen mode from the final vector (linkMode grows it: earlier pointers go stale)
        first = *reinterpret_cast<P_DisplayMode**>(p + 0x13c);
        if (hwTnL) compare_with_snapshot(p, first, w);
        delete src;
        return caps;
    }
    // the port against the bytes captured from the original driver (level 4) on this machine
    static void compare_with_snapshot(const uint8_t* p, P_DisplayMode* first, P_DisplayMode* w) {
        unsigned diffs = 0;
        for (unsigned o = 4; o < 0x7f; ++o)
            if (p[o] != kCapsBytes[o - 4]) {
                if (diffs < 40) logf("  caps +0x%02x: port %02x, original %02x", o, p[o], kCapsBytes[o - 4]);
                ++diffs;
            }
        const P_DisplayMode* ms[2] = {first, w};
        for (int k = 0; k < 2; ++k) {
            if (!ms[k]) continue;
            const uint8_t* mb = reinterpret_cast<const uint8_t*>(ms[k]);
            for (unsigned o = 0; o < sizeof(kModeTail); ++o)
                if (mb[0xa1 + o] != kModeTail[o]) {
                    if (diffs < 40) logf("  %s mode +0x%02x: port %02x, original %02x", k ? "window" : "first", 0xa1 + o, mb[0xa1 + o], kModeTail[o]);
                    ++diffs;
                }
            const uint8_t* tb = *reinterpret_cast<uint8_t* const*>(mb + 0x38);
            const uint8_t* te = *reinterpret_cast<uint8_t* const*>(mb + 0x3c);
            unsigned n = tb ? (unsigned)((te - tb) / 0x2b) : 0;
            unsigned want = sizeof(kTextureFormats) / sizeof(kTextureFormats[0]);
            if (n != want) { logf("  %s mode: %u texture formats, original %u", k ? "window" : "first", n, want); ++diffs; }
            for (unsigned i = 0; i < n && i < want; ++i)
                if (*reinterpret_cast<const uint32_t*>(tb + i * 0x2b + 4) != kTextureFormats[i].fmt) {
                    logf("  %s mode texture %u: port %08x, original %08x", k ? "window" : "first", i,
                         *reinterpret_cast<const uint32_t*>(tb + i * 0x2b + 4), kTextureFormats[i].fmt);
                    ++diffs;
                }
        }
        logf("P_D3D11: caps port vs original snapshot: %u differences", diffs);
    }

    // Every driver e2mfc knows, with the description the start-up dialog and the registry "Driver" value use
    // (P_Driver +0x6c std::string, text pointer at +0x70: MaxPayne.exe 0x40dc92 compares it with the registry).
    static void log_driver_list() {
        HMODULE e2 = GetModuleHandleA("e2mfc.dll");
        typedef P_Driver*(__thiscall * first_t)(void*);
        typedef P_Driver*(__thiscall * next_t)(void*, P_Driver*);
        auto first = (first_t)GetProcAddress(e2, "?getFirstDriver@P_Device@@QBEPAVP_Driver@@XZ");
        auto next = (next_t)GetProcAddress(e2, "?getNextDriver@P_Device@@QBEPAVP_Driver@@PAV2@@Z");
        void* dev = P_Driver::getDevice();
        if (!first || !next || !dev) return;
        for (P_Driver* d = first(dev); d; d = next(dev, d)) {
            const char* name = at<const char*>(d, 0x60);
            const char* desc = at<const char*>(d, 0x70);
            logf("  driver %p: '%s' / '%s' (id %d)", (void*)d, name ? name : "", desc ? desc : "", at<int>(d, 0x58));
        }
    }

    void create_device() {
        if (m_dev) return;
        D3D_FEATURE_LEVEL fl;
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                       &m_dev, &fl, &m_ctx);
        logf("D3D11CreateDevice: hr=0x%08lx feature level 0x%x", hr, (unsigned)fl);
        g_render.dev = m_dev;
        g_render.ctx = m_ctx;
    }
    void create_swapchain(bool fullscreen) {
        if (!m_dev) create_device();
        release_swapchain();
        HWND w = hwnd();
        unsigned bbw = width, bbh = height;
        bool keep = false;
        m_fullscreen = fullscreen;
        m_exclusive = fullscreen && options().exclusive;
        if (fullscreen) {
            HMONITOR mon = MonitorFromWindow(w, MONITOR_DEFAULTTOPRIMARY);
            MONITORINFO mi = {sizeof(mi)};
            GetMonitorInfoA(mon, &mi);
            SetWindowLongA(w, GWL_STYLE, WS_POPUP | WS_VISIBLE);
            keep = keep_aspect();
            if (m_exclusive) {
                // OPTIONAL exclusive fullscreen: the monitor switches to the game's mode (DXGI, after creation);
                // KeepAspect then puts the 4:3 picture inside that mode
                SetWindowPos(w, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, (int)width, (int)height,
                             SWP_FRAMECHANGED | SWP_SHOWWINDOW);
            } else {
                // borderless window over the monitor; the game's resolution is the frame's size
                SetWindowPos(w, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                             mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
                // OPTIONAL KeepAspect: the back buffer is the monitor's size
                if (keep) {
                    bbw = (unsigned)(mi.rcMonitor.right - mi.rcMonitor.left);
                    bbh = (unsigned)(mi.rcMonitor.bottom - mi.rcMonitor.top);
                }
            }
        }
        IDXGIDevice* dxdev = nullptr;
        IDXGIAdapter* ad = nullptr;
        IDXGIFactory* fac = nullptr;
        m_dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxdev);
        dxdev->GetAdapter(&ad);
        ad->GetParent(__uuidof(IDXGIFactory), (void**)&fac);
        DXGI_SWAP_CHAIN_DESC sd = {};
        sd.BufferDesc.Width = bbw;
        sd.BufferDesc.Height = bbh;
        sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        // Screen Buffers (Double / Triple in the game's options): P_Driver +0x14, the original's
        // BackBufferCount = +0x14 - 1 (0x10029210); a flip-model swap chain counts all its buffers
        unsigned buffers = at<unsigned>(this, 0x14);
        sd.BufferCount = buffers >= 3 ? 3 : 2;
        logf("screen buffers %u -> swap chain buffers %u", buffers, sd.BufferCount);
        sd.OutputWindow = w;
        sd.Windowed = TRUE;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        if (m_exclusive) sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
        // VSync=0 in a window (borderless included): a flip-model swap chain is still held to the refresh rate by the
        // compositor unless tearing is allowed (DXGI 1.5, Windows 10+)
        m_tearing = false;
        if (!m_exclusive && !options().vsync) {
            IDXGIFactory5* f5 = nullptr;
            BOOL allow = FALSE;
            if (SUCCEEDED(fac->QueryInterface(__uuidof(IDXGIFactory5), (void**)&f5))) {
                f5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow, sizeof allow);
                f5->Release();
            }
            m_tearing = allow != FALSE;
            if (m_tearing) sd.Flags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
            logf("VSync off: tearing %s", m_tearing ? "allowed (no frame rate cap)" : "not supported (capped by the compositor)");
        }
        // OPTIONAL AdaptiveSync (G-Sync / FreeSync): the monitor and its driver panel turn variable refresh on; the game
        // only has to keep a flip-model swap chain (borderless included, as above) and stay inside the variable range:
        // frames capped 3 below the monitor's refresh rate (the vendors' advice), so neither VSync's wait nor tearing
        // happens. The refresh rate is the window's monitor's current mode.
        m_vrrCap = 0;
        if (options().adaptiveSync) {
            HMONITOR mon = MonitorFromWindow(w, MONITOR_DEFAULTTOPRIMARY);
            MONITORINFOEXA mi = {};
            mi.cbSize = sizeof mi;
            DEVMODEA dm = {};
            dm.dmSize = sizeof dm;
            unsigned hz = GetMonitorInfoA(mon, &mi) && EnumDisplaySettingsA(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)
                              ? dm.dmDisplayFrequency : 0;
            if (m_exclusive) hz = 0;  // the mode switch may change it: no cap of our own
            if (hz > 30) m_vrrCap = hz - 3;
            logf("AdaptiveSync: monitor %u Hz -> frames capped at %u%s", hz, m_vrrCap,
                 m_vrrCap ? "" : " (none: refresh rate unknown or exclusive mode)");
        }
        // OPTIONAL HDR output (user, 2026-12-03): only when Windows HDR is on for the window's monitor (its output's
        // colour space is ST.2084 / BT.2020) and not in exclusive fullscreen; else SDR as always, logged
        m_hdr = false, m_hdrPeakFound = 0;
        if (options().hdr) {
            HMONITOR mon = MonitorFromWindow(w, MONITOR_DEFAULTTOPRIMARY);
            bool winHdr = false;
            IDXGIOutput* out = nullptr;
            for (UINT i = 0; ad->EnumOutputs(i, &out) != DXGI_ERROR_NOT_FOUND; ++i) {
                DXGI_OUTPUT_DESC od;
                IDXGIOutput6* o6 = nullptr;
                if (SUCCEEDED(out->GetDesc(&od)) && od.Monitor == mon &&
                    SUCCEEDED(out->QueryInterface(__uuidof(IDXGIOutput6), (void**)&o6))) {
                    DXGI_OUTPUT_DESC1 d1;
                    if (SUCCEEDED(o6->GetDesc1(&d1))) {
                        winHdr = d1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
                        m_hdrPeakFound = d1.MaxLuminance;
                        logf("HDR: monitor %u bpc, colour space %d, peak %.0f nits, full-frame %.0f nits", d1.BitsPerColor,
                             (int)d1.ColorSpace, d1.MaxLuminance, d1.MaxFullFrameLuminance);
                    }
                    o6->Release();
                }
                out->Release();
            }
            m_hdr = winHdr && !m_exclusive;
            if (!m_hdr)
                logf("HDR: not used (%s)", m_exclusive ? "exclusive fullscreen: SDR only" :
                                                         "Windows HDR is off for this monitor (Settings > Display > Use HDR)");
            if (m_hdr) sd.BufferDesc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        }
        m_swapBuffers = sd.BufferCount;
        HRESULT hr = fac->CreateSwapChain(m_dev, &sd, &m_swap);
        if (SUCCEEDED(hr) && m_hdr) {  // scRGB: linear, BT.709 primaries, 1.0 = 80 nits
            IDXGISwapChain3* s3 = nullptr;
            UINT support = 0;
            bool ok = SUCCEEDED(m_swap->QueryInterface(__uuidof(IDXGISwapChain3), (void**)&s3)) &&
                      SUCCEEDED(s3->CheckColorSpaceSupport(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709, &support)) &&
                      (support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) &&
                      SUCCEEDED(s3->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709));
            if (s3) s3->Release();
            logf("HDR: scRGB swap chain %s", ok ? "on" : "colour space refused (left as created)");
        }
        fac->MakeWindowAssociation(w, DXGI_MWA_NO_ALT_ENTER);
        if (SUCCEEDED(hr) && m_exclusive) enter_exclusive();
        fac->Release();
        ad->Release();
        dxdev->Release();
        logf("CreateSwapChain %ux%u (game %ux%u%s) hwnd=%p: hr=0x%08lx", bbw, bbh, width, height,
             keep ? ", KeepAspect 4:3" : "", (void*)w, hr);
        g_render.width = width;
        g_render.height = height;
        if (FAILED(hr)) return;
        ID3D11Texture2D* bb = nullptr;
        m_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb);
        // the game draws into its own frame texture (game resolution); the present composes it into the back buffer
        // (gamma, optional KeepAspect) and keeps a copy of it for getScreen
        m_keepAspect = keep;
        if (m_hdr) {  // the picture is drawn into an SDR texture, then hdr_out writes the back buffer
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = bbw, td.Height = bbh, td.MipLevels = 1, td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            if (SUCCEEDED(m_dev->CreateTexture2D(&td, nullptr, &m_sdrTex))) {
                m_dev->CreateRenderTargetView(m_sdrTex, nullptr, &m_bbRtv);
                m_dev->CreateShaderResourceView(m_sdrTex, nullptr, &m_sdrSrv);
            }
            m_dev->CreateRenderTargetView(bb, nullptr, &m_hdrRtv);
            if (!m_bbRtv || !m_sdrSrv || !m_hdrRtv) logf("HDR: targets FAILED");
        } else
            m_dev->CreateRenderTargetView(bb, nullptr, &m_bbRtv);
        m_bbWidth = bbw;
        m_bbHeight = bbh;
        bb->Release();
        create_frame_targets(options().renderScale);
    }
    // the textures the game draws into (frame, MSAA, depth, FXAA, front / back copies), at game size x scale;
    // recreated on their own for the photo mode's high-resolution shot
    void release_frame_targets() {
        if (m_ctx) m_ctx->OMSetRenderTargets(0, nullptr, nullptr);
        ID3D11DeviceChild** all[] = {(ID3D11DeviceChild**)&m_fxTex,    (ID3D11DeviceChild**)&m_fxRtv,
                                     (ID3D11DeviceChild**)&m_fxSrv,    (ID3D11DeviceChild**)&m_depthTex,
                                     (ID3D11DeviceChild**)&m_depthCopy, (ID3D11DeviceChild**)&m_depthSrv,                                     (ID3D11DeviceChild**)&m_dsv,      (ID3D11DeviceChild**)&m_rtv,
                                     (ID3D11DeviceChild**)&m_frameSrv, (ID3D11DeviceChild**)&m_frameTex,
                                     (ID3D11DeviceChild**)&m_msaaTex,  (ID3D11DeviceChild**)&m_frontRtv,
                                     (ID3D11DeviceChild**)&m_frontTex, (ID3D11DeviceChild**)&m_backRtv,
                                     (ID3D11DeviceChild**)&m_backTex,  (ID3D11DeviceChild**)&m_postRtv,
                                     (ID3D11DeviceChild**)&m_postSrv,  (ID3D11DeviceChild**)&m_postTex};
        for (auto p : all)
            if (*p) { (*p)->Release(); *p = nullptr; }
        g_render.rtv = nullptr;
        g_render.dsv = nullptr;
    }
    bool create_frame_targets(float scale) {
        const Options& opt = options();
        g_render.scale = scale;
        g_render.anisotropy = opt.anisotropy;
        m_rw = (unsigned)(width * scale + 0.5f);
        m_rh = (unsigned)(height * scale + 0.5f);
        if (m_rw > 16384 || m_rh > 16384) m_rw = width, m_rh = height, g_render.scale = 1;
        D3D11_TEXTURE2D_DESC fd = {};
        fd.Width = m_rw;
        fd.Height = m_rh;
        fd.MipLevels = 1;
        fd.ArraySize = 1;
        fd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        fd.SampleDesc.Count = 1;
        fd.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        // multisampling (original 0x10029210 / 0x10028d60: MultiSampleType = P_Driver +0x28 when 2..16, else none):
        // the game then draws into a multisampled colour + depth target, resolved into the frame texture at present
        unsigned samples = at<unsigned>(this, 0x28);
        if (samples < 2 || samples > 16) samples = 1;
        UINT quality = 0;
        if (samples > 1 && (FAILED(m_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_B8G8R8A8_UNORM, samples, &quality)) || !quality)) {
            logf("multisampling x%u not available on this device: off", samples);
            samples = 1;
        }
        m_samples = samples;
        if (SUCCEEDED(m_dev->CreateTexture2D(&fd, nullptr, &m_frameTex))) {
            if (samples == 1) m_dev->CreateRenderTargetView(m_frameTex, nullptr, &m_rtv);
            m_dev->CreateShaderResourceView(m_frameTex, nullptr, &m_frameSrv);
        }
        if (samples > 1) {
            D3D11_TEXTURE2D_DESC md = fd;
            md.SampleDesc.Count = samples;
            md.BindFlags = D3D11_BIND_RENDER_TARGET;
            if (SUCCEEDED(m_dev->CreateTexture2D(&md, nullptr, &m_msaaTex))) m_dev->CreateRenderTargetView(m_msaaTex, nullptr, &m_rtv);
            logf("multisampling x%u", samples);
        }
        g_render.a2c = opt.a2c && samples > 1;
        g_render.sharpenAmount = opt.sharpen;
        g_render.perPixelLighting = opt.perPixelLighting;
        // OPTIONAL effects: their output at the frame's size
        if (SUCCEEDED(m_dev->CreateTexture2D(&fd, nullptr, &m_fxTex))) {
            m_dev->CreateRenderTargetView(m_fxTex, nullptr, &m_fxRtv);
            m_dev->CreateShaderResourceView(m_fxTex, nullptr, &m_fxSrv);
        }
        g_render.beforeOverlays = [](void* self) { static_cast<P_D3D11*>(self)->apply_effects(); };
        g_render.beforeOverlaysCtx = this;
        if (opt.fxaa && SUCCEEDED(m_dev->CreateTexture2D(&fd, nullptr, &m_postTex))) {  // fd: frame size, RT + SRV
            m_dev->CreateRenderTargetView(m_postTex, nullptr, &m_postRtv);
            m_dev->CreateShaderResourceView(m_postTex, nullptr, &m_postSrv);
        }
        // the front copy (getScreen) and getBackBuffer's copy are at the game's size: with RenderScale they are
        // reductions of the frame, drawn by compose
        bool scaled = m_rw != width || m_rh != height;
        fd.Width = width;
        fd.Height = height;
        fd.BindFlags = scaled ? D3D11_BIND_RENDER_TARGET : 0;
        m_dev->CreateTexture2D(&fd, nullptr, &m_frontTex);
        if (scaled && m_frontTex) {
            m_dev->CreateRenderTargetView(m_frontTex, nullptr, &m_frontRtv);
            if (SUCCEEDED(m_dev->CreateTexture2D(&fd, nullptr, &m_backTex))) m_dev->CreateRenderTargetView(m_backTex, nullptr, &m_backRtv);
            logf("RenderScale %.2f: frame %ux%u", g_render.scale, m_rw, m_rh);
        }
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = m_rw;
        td.Height = m_rh;
        td.MipLevels = 1;
        td.ArraySize = 1;
        // typeless, so the depth of field can read a copy of it (R24 view)
        td.Format = DXGI_FORMAT_R24G8_TYPELESS;
        td.SampleDesc.Count = samples;
        td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        m_dev->CreateTexture2D(&td, nullptr, &m_depthTex);
        if (m_depthTex) {
            D3D11_DEPTH_STENCIL_VIEW_DESC dv = {};
            dv.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
            dv.ViewDimension = samples > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
            m_dev->CreateDepthStencilView(m_depthTex, &dv, &m_dsv);
        }
        m_ctx->OMSetRenderTargets(1, &m_rtv, m_dsv);
        g_render.rtv = m_rtv;
        g_render.dsv = m_dsv;
        return m_frameTex && m_rtv && m_dsv;
    }
    void save_backbuffer(unsigned n) {
        if (!m_swap || !m_dev) return;
        ID3D11Texture2D* bb = shown_buffer();
        if (!bb) return;
        save_texture(bb, "frame", n);
        if (m_postTex) save_texture(m_frameTex, "frame_nofxaa", n), save_texture(m_postTex, "frame_fxaa", n);  // before / after FXAA
        bb->Release();
    }
    void save_texture(ID3D11Texture2D* bb, const char* prefix, unsigned n) {
        bb->AddRef();
        D3D11_TEXTURE2D_DESC d;
        bb->GetDesc(&d);
        d.Usage = D3D11_USAGE_STAGING;
        d.BindFlags = 0;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        d.MiscFlags = 0;
        ID3D11Texture2D* st = nullptr;
        if (SUCCEEDED(m_dev->CreateTexture2D(&d, nullptr, &st))) {
            m_ctx->CopyResource(st, bb);
            D3D11_MAPPED_SUBRESOURCE m;
            if (SUCCEEDED(m_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
                char path[MAX_PATH];
                GetModuleFileNameA(GetModuleHandleA("e2_d3d11_driver_mfc.dll"), path, MAX_PATH);
                char* slash = strrchr(path, '\\');
                snprintf(slash + 1, MAX_PATH - (slash + 1 - path), "%s_%u.bmp", prefix, n);
                FILE* f = fopen(path, "wb");
                if (f) {
                    BITMAPFILEHEADER fh = {};
                    BITMAPINFOHEADER ih = {};
                    ih.biSize = sizeof(ih);
                    ih.biWidth = (LONG)d.Width;
                    ih.biHeight = -(LONG)d.Height;  // top-down
                    ih.biPlanes = 1;
                    ih.biBitCount = 32;
                    fh.bfType = 0x4d42;
                    fh.bfOffBits = sizeof(fh) + sizeof(ih);
                    fh.bfSize = fh.bfOffBits + d.Width * d.Height * 4;
                    fwrite(&fh, sizeof(fh), 1, f);
                    fwrite(&ih, sizeof(ih), 1, f);
                    for (UINT y = 0; y < d.Height; ++y) fwrite((uint8_t*)m.pData + y * m.RowPitch, 4, d.Width, f);
                    fclose(f);
                    logf("saved %s", path);
                }
                m_ctx->Unmap(st, 0);
            }
            st->Release();
        }
        bb->Release();
    }
    std::set<unsigned> m_shots;
    bool m_shotsRead = false;

    void release_swapchain() {
        if (m_ctx) m_ctx->OMSetRenderTargets(0, nullptr, nullptr);
        release_frame_targets();
        if (m_bbRtv) { m_bbRtv->Release(); m_bbRtv = nullptr; }
        if (m_hdrRtv) { m_hdrRtv->Release(); m_hdrRtv = nullptr; }
        if (m_sdrSrv) { m_sdrSrv->Release(); m_sdrSrv = nullptr; }
        if (m_sdrTex) { m_sdrTex->Release(); m_sdrTex = nullptr; }
        m_hdr = false;
        if (m_swap) {
            BOOL fs = FALSE;
            if (SUCCEEDED(m_swap->GetFullscreenState(&fs, nullptr)) && fs) m_swap->SetFullscreenState(FALSE, nullptr);
            m_swap->Release();
            m_swap = nullptr;
        }
    }
    void release_device() {
        panel_shutdown();
        room_release();
        m_fx.release();
        release_swapchain();
        g_render.release();
        g_render.dev = nullptr;
        g_render.ctx = nullptr;
        if (m_ctx) { m_ctx->Release(); m_ctx = nullptr; }
        if (m_dev) { m_dev->Release(); m_dev = nullptr; }
    }

    // own fields start after the 0xc9 bytes of P_Driver (the original P_D3D kept its adapter at +0xcc)
    uint8_t m_reserved[0xcc - sizeof(P_Driver)];
    unsigned m_adapter;
    char m_description[128];
    ID3D11Device* m_dev = nullptr;
    ID3D11DeviceContext* m_ctx = nullptr;
    IDXGISwapChain* m_swap = nullptr;
    ID3D11RenderTargetView* m_rtv = nullptr;
    ID3D11DepthStencilView* m_dsv = nullptr;
    ID3D11RenderTargetView* m_bbRtv = nullptr;       // the swap chain's back buffer (m_rtv is the game's frame)
    // OPTIONAL HDR output: m_bbRtv then is an SDR texture of the back buffer's size (the picture, effects panel and
    // messages drawn as always, screenshots read from it) that hdr_out turns into the scRGB back buffer (m_hdrRtv)
    bool m_hdr = false;
    float m_hdrPeakFound = 0;  // the monitor's peak luminance (nits, DXGI_OUTPUT_DESC1)
    ID3D11Texture2D* m_sdrTex = nullptr;
    ID3D11ShaderResourceView* m_sdrSrv = nullptr;
    ID3D11RenderTargetView* m_hdrRtv = nullptr;
    // the picture as shown (before HDR): the back buffer, or the SDR texture in HDR mode (AddRef'd)
    ID3D11Texture2D* shown_buffer() {
        if (m_hdr && m_sdrTex) return m_sdrTex->AddRef(), m_sdrTex;
        ID3D11Texture2D* bb = nullptr;
        if (m_swap) m_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb);
        return bb;
    }
    ID3D11ShaderResourceView* m_frameSrv = nullptr;  // the game's frame, composed into the back buffer at present
    unsigned m_bbWidth = 0, m_bbHeight = 0;
    ID3D11Texture2D* m_frameTex = nullptr;  // the game's frame (what D3D8 called the back buffer)
    ID3D11Texture2D* m_msaaTex = nullptr;   // multisampled colour target the game draws into (resolved into m_frameTex)
    unsigned m_samples = 1;
    ID3D11Texture2D* m_frontTex = nullptr;  // copy of the last presented frame (D3D8's front buffer)
    bool m_keepAspect = false, m_fullscreen = false;
    float m_gammaExponent = 1.f;
    unsigned m_frames = 0;
    float m_ftMin = 1e9f, m_ftMax = 0, m_ftSum = 0;  // frame pacing (ms) since the last present log line
    unsigned m_ftN = 0;

    // e2driver\e2_d3d11.ini: OPTIONAL settings, none of them in the original game; the defaults give its look.
    // [Display] Widescreen=0/1/2 (4:3 with side bars / wide), VSync=1/0, FrameLimit=0 (fps, 0 = 240, up to 1000)
    // [Graphics] Anisotropy=1..16, RenderScale=1.0..4.0 (supersampling), AlphaToCoverage=0/1 (needs the game's
    // Antialiasing setting)
    struct Options {
        bool adaptiveSync = false;  // [Display] AdaptiveSync: G-Sync / FreeSync friendly (cap 3 under the refresh)
        // gamma (user, 2026-12-03): a correction of our own on top of the game's brightness slider (which works in the
        // game's full screen, borderless included, as D3D8's ramp): 1 = none, higher = brighter
        float gamma = 1;  // [Display] Gamma 0.5 .. 2
        // OPTIONAL HDR output ([Display] HDR, user 2026-12-03): the SDR picture shown on an HDR monitor at HDRBrightness
        // nits for white, the bright parts stretched up to the monitor's peak by HDRHighlights (0 none .. 1)
        bool hdr = false;
        float hdrPaper = 200, hdrHighlights = 0.3f, hdrPeak = 0;  // nits; HDRPeak 0 = the monitor's own
        bool keepAspect = false, vsync = true, a2c = false, exclusive = false, fxaa = false, widescreen = false, widescreenAlways = false, photo = false;
        int photoToggle = VK_HOME, photoCapture = VK_END, photoPanel = VK_INSERT;
        float fov = 0;  // [Display] FOV: degrees of the 4:3 view in levels, 0 = the game's own (70)
        float photoMaxDist = 3;
        bool photoFreeze = true;  // [PhotoMode] Freeze: 1 the game's pause, 0 the game runs
        int photoPauseKey = 0x19;  // the game's pause key (scan code; P)
        unsigned frameLimit = 0, anisotropy = 1;
        float renderScale = 1, sharpen = 0;
        bool perPixelLighting = false;  // [Graphics] PerPixelLighting: the D3D8 lights computed per pixel (render.h)
        float motionBlur = 0;  // gameplay camera blur, 0 = off (MotionBlurEnable 0) .. 10 (x a 1/60 s shutter)
        bool motionBlurBulletTime = true;  // MotionBlurBulletTimeOnly: only while the game is slowed (user's choice)
        // defaults: the user's tuned values (2026-12-03, again)
        float motionBlurCenter = 0.08f;    // MotionBlurCenter: clear area around the crosshair, 0 none .. 1 large
        float motionBlurCenterFade = 0.7f;  // MotionBlurCenterFade: its fade to full blur, 0 short .. 1 to the corners
        float motionBlurMovement = 1.22f;  // MotionBlurMovement: Max's travel x this / game speed, 0 (turn only) .. 5
        bool motionBlurMovementUniform = true;  // MotionBlurMovementStyle: speed (uniform, default) / depth (as before)
        float motionBlurTurn = 0.3f;       // MotionBlurTurn: share of the camera's turn that streaks while the mouse moves
        float motionBlurTurnCamera = 0.7f;  // MotionBlurTurnCamera: the same while it does not (the camera following Max)
    };
    static const Options& options() {
        static Options o;
        static bool read = false;
        if (read) return o;
        read = true;
        char path[MAX_PATH], buf[32];
        GetModuleFileNameA(GetModuleHandleA("e2_d3d11_driver_mfc.dll"), path, MAX_PATH);
        char* slash = strrchr(path, '\\');
        if (!slash) return o;
        strcpy(slash + 1, "e2_d3d11.ini");
        // The 4:3 picture is always shown with side bars, never stretched (the user's choice, 2026-11-28): widescreen
        // or 4:3. The old KeepAspect key is ignored.
        o.keepAspect = true;
        o.vsync = GetPrivateProfileIntA("Display", "VSync", 1, path) != 0;
        GetPrivateProfileStringA("Display", "FullscreenMode", "borderless", buf, sizeof buf, path);
        o.exclusive = _stricmp(buf, "exclusive") == 0;
        // 0 = 240 fps (user's choice 2026-11-29: above it the game's movement and collisions broke: shoot-dodges died
        // on the floor, Max stuck to walls, docs/high_fps_study.md). Explicit values up to 1000: with the adaptive
        // HighFpsJump a 1000 fps test had every jump normal and no wall sticking (user's choice, 2026-12-01).
        int fl = GetPrivateProfileIntA("Display", "FrameLimit", 0, path);
        o.frameLimit = fl <= 0 ? 240 : fl > 1000 ? 1000 : (unsigned)fl;
        o.adaptiveSync = GetPrivateProfileIntA("Display", "AdaptiveSync", 0, path) != 0;
        auto fnum = [&](const char* key, const char* def, float lo, float hi) {
            GetPrivateProfileStringA("Display", key, def, buf, sizeof buf, path);
            float v = (float)atof(buf);
            return v < lo ? lo : v > hi ? hi : v;
        };
        o.gamma = fnum("Gamma", "1", 0.5f, 2.f);
        o.hdr = GetPrivateProfileIntA("Display", "HDR", 0, path) != 0;
        o.hdrPaper = fnum("HDRBrightness", "200", 80, 500);
        o.hdrHighlights = fnum("HDRHighlights", "0.3", 0, 1);
        o.hdrPeak = fnum("HDRPeak", "0", 0, 10000);
        logf("options: Gamma %.2f, HDR %d (white %.0f nits, highlights %.2f, peak %.0f)", o.gamma, o.hdr, o.hdrPaper,
             o.hdrHighlights, o.hdrPeak);
        int an = GetPrivateProfileIntA("Graphics", "Anisotropy", 1, path);
        o.anisotropy = an < 1 ? 1 : an > 16 ? 16 : (unsigned)an;
        o.a2c = GetPrivateProfileIntA("Graphics", "AlphaToCoverage", 0, path) != 0;
        GetPrivateProfileStringA("Graphics", "RenderScale", "1", buf, sizeof buf, path);
        float rs = (float)atof(buf);
        o.renderScale = rs < 1 ? 1 : rs > 4 ? 4 : rs;
        o.fxaa = GetPrivateProfileIntA("Graphics", "FXAA", 0, path) != 0;
        o.photo = GetPrivateProfileIntA("PhotoMode", "Enable", 0, path) != 0;
        o.photoToggle = GetPrivateProfileIntA("PhotoMode", "ToggleKey", VK_HOME, path);
        o.photoCapture = GetPrivateProfileIntA("PhotoMode", "CaptureKey", VK_END, path);
        o.photoPanel = GetPrivateProfileIntA("PhotoMode", "PanelKey", VK_INSERT, path);
        GetPrivateProfileStringA("PhotoMode", "MaxDistance", "3", buf, sizeof buf, path);
        o.photoMaxDist = (float)atof(buf);  // 0 = no limit
        o.photoFreeze = GetPrivateProfileIntA("PhotoMode", "Freeze", 1, path) != 0;
        o.photoPauseKey = GetPrivateProfileIntA("PhotoMode", "PauseKeyScanCode", 0x19, path);
        GetPrivateProfileStringA("Display", "FOV", "0", buf, sizeof buf, path);
        float fv = (float)atof(buf);
        o.fov = fv <= 0 ? 0 : fv < 40 ? 40 : fv > 120 ? 120 : fv;
        int wsv = GetPrivateProfileIntA("Display", "Widescreen", 0, path);
        o.widescreen = wsv != 0;
        g_render.overlayLog = GetPrivateProfileIntA("Debug", "OverlayLog", 0, path) != 0;
        o.widescreenAlways = wsv == 2;  // 2: cutscenes wide too; 1: cutscenes 4:3
        GetPrivateProfileStringA("Graphics", "Sharpen", "0", buf, sizeof buf, path);
        float sh = (float)atof(buf);
        o.sharpen = sh < 0 ? 0 : sh > 1 ? 1 : sh;
        o.perPixelLighting = GetPrivateProfileIntA("Graphics", "PerPixelLighting", 0, path) != 0;
        logf("options: PerPixelLighting %d", o.perPixelLighting);
        // the motion blur: MotionBlurEnable switches it (off by default: the original look); the other values default
        // to the user's tuned ones (2026-12-01; MaxPayneLauncher.exe EXTRA tab, "Default values"). Older inis had no
        // switch: there MotionBlur > 0 meant on
        GetPrivateProfileStringA("Graphics", "MotionBlur", "1.24", buf, sizeof buf, path);
        float mb = (float)atof(buf);
        int mbOn = GetPrivateProfileIntA("Graphics", "MotionBlurEnable", -1, path);
        if (mbOn == -1 ? mb <= 0 : mbOn == 0) mb = 0;
        o.motionBlur = mb < 0 ? 0 : mb > 10 ? 10 : mb;  // up to a 1/6 s shutter (user: 1 too subtle, then up to 10)
        o.motionBlurBulletTime = GetPrivateProfileIntA("Graphics", "MotionBlurBulletTimeOnly", 1, path) != 0;
        GetPrivateProfileStringA("Graphics", "MotionBlurCenter", "0.08", buf, sizeof buf, path);
        float mc = (float)atof(buf);
        o.motionBlurCenter = mc < 0 ? 0 : mc > 1 ? 1 : mc;
        GetPrivateProfileStringA("Graphics", "MotionBlurMovement", "1.22", buf, sizeof buf, path);
        float mm = (float)atof(buf);
        o.motionBlurMovement = mm < 0 ? 0 : mm > 5 ? 5 : mm;  // up to 5 (user 2026-12-03: 3 gave little sideways blur)
        GetPrivateProfileStringA("Graphics", "MotionBlurTurn", "0.3", buf, sizeof buf, path);
        float mt = (float)atof(buf);
        o.motionBlurTurn = mt < 0 ? 0 : mt > 1 ? 1 : mt;
        GetPrivateProfileStringA("Graphics", "MotionBlurMovementStyle", "speed", buf, sizeof buf, path);
        o.motionBlurMovementUniform = _stricmp(buf, "depth") != 0;
        GetPrivateProfileStringA("Graphics", "MotionBlurCenterFade", "0.7", buf, sizeof buf, path);
        float mcf = (float)atof(buf);
        o.motionBlurCenterFade = mcf < 0 ? 0 : mcf > 1 ? 1 : mcf;
        GetPrivateProfileStringA("Graphics", "MotionBlurTurnCamera", "0.7", buf, sizeof buf, path);
        float mtc = (float)atof(buf);
        o.motionBlurTurnCamera = mtc < 0 ? 0 : mtc > 1 ? 1 : mtc;
        logf("options: FullscreenMode %s, KeepAspect %d, VSync %d, FrameLimit %u, Anisotropy %u, RenderScale %.2f, "
             "AlphaToCoverage %d, FXAA %d, Sharpen %.2f, MotionBlur %.2f, Widescreen %d, FOV %.0f, AdaptiveSync %d",
             o.exclusive ? "exclusive" : "borderless", o.keepAspect, o.vsync, o.frameLimit, o.anisotropy,
             o.renderScale, o.a2c, o.fxaa, o.sharpen, o.motionBlur, o.widescreen, o.fov, o.adaptiveSync);
        return o;
    }
    static bool keep_aspect() { return options().keepAspect; }

    // ---- OPTIONAL photo mode (photomode.h) ----
    bool m_photoFly = false;     // photo mode is using the game's fly camera
    bool m_photoPaused = false;  // photo mode paused the game with its pause key
    float m_holdSpeed = 0;  // photo mode: the game speed before its pause (bullets in flight), 0 = nothing to hold
    int m_holdLog = 0;      // frames whose found speed is logged
    int m_pauseKeyUp = 0;        // frames until the pause key is released
    // The pause key toggles, and the game sometimes ignores it (user, 2026-12-02: entering photo mode as bullet time
    // ended, the log showed the speed still ramping 0.75 -> 0.80: not paused; leaving pressed it again, which PAUSED
    // the game, the fly camera could not swap back and photo mode seemed stuck). So the key is pressed only while the
    // game's pause flag (GM+0x12ce, set by 0x453f50) differs from what photo mode wants, checked again 20 frames
    // after each press, 8 presses at most: m_pauseWant 1 = paused (photo mode on), 2 = running (until it runs), 0 = none
    int m_pauseWant = 0, m_pauseTries = 0, m_pauseWait = 0;
    bool m_pauseOwned = false;  // the game was running when photo mode started: its pause is photo mode's to undo
    // The pause key as the player bound it (review 2026-12-03: [PhotoMode] PauseKeyScanCode stayed P whatever the
    // controls said): action 27 PAUSE of HKCU\...\Max Payne\Input Settings, "27 Button0" (else the alternate
    // "27 Button2"), keyboard only (type 1, value = DirectInput code, 0x80 = extended), as gamepad.h reads the
    // bindings; read at each photo mode start (the controls may change in game). Else the ini's key.
    int m_pauseDik = 0x19;
    static int pause_dik(int fallback) {
        HKEY h;
        if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Remedy Entertainment\\Max Payne\\Input Settings", 0, KEY_READ, &h))
            return fallback;
        auto get = [&](const char* name, DWORD& v) {
            DWORD t, sz = sizeof v;
            return !RegQueryValueExA(h, name, nullptr, &t, reinterpret_cast<BYTE*>(&v), &sz) && t == REG_DWORD;
        };
        int dik = fallback;
        DWORD ver = 0, t, v;
        if (get("Input Settings Version", ver) && ver >= 9)
            for (const char* slot : {"27 Button0", "27 Button2"}) {
                char n1[32], n2[32];
                snprintf(n1, sizeof n1, "%s type", slot), snprintf(n2, sizeof n2, "%s value", slot);
                if (get(n1, t) && get(n2, v) && t == 1 && v > 0 && v < 256) { dik = (int)v; break; }
            }
        RegCloseKey(h);
        return dik;
    }
    void pause_follow() {
        if (m_pauseWait > 0) --m_pauseWait;
        if (!m_pauseWant || m_pauseKeyUp > 0 || m_pauseWait > 0) return;
        uint8_t* gm = photo::game_mode();
        if (!gm) { m_pauseWant = 0; return; }
        bool paused = gm[0x12ce] != 0;
        if (paused == (m_pauseWant == 1)) {  // as wanted
            if (m_pauseWant == 2) m_pauseWant = 0;  // running again: done (while on, it keeps being checked)
            return;
        }
        if (m_pauseTries >= 8) {
            logf("photo mode: the game's pause does not follow (%s after 8 presses): given up", paused ? "paused" : "running");
            m_pauseWant = 0;
            return;
        }
        if (m_pauseTries++) logf("photo mode: game %s, pause key pressed again (%d)", paused ? "still paused" : "not paused", m_pauseTries);
        game_dik(m_pauseDik, true);
        m_pauseKeyUp = 3;   // released a few frames later (DirectInput must see it down)
        m_pauseWait = 20;   // then the flag is read again
    }
    int m_flyBackIn = 0;         // frames until the player camera comes back (after the pause ends)
    // photo mode: W / A / S / D as the arrows (user, 2026-12-02). The game's fly camera reads fixed arrow keys (exe
    // 0x5086e0 forward / back, 0x5087c0 strafe), not the bindings, so the driver presses the arrows (DirectInput
    // codes, extended) while the letters are held, as the pad's left stick does (gamepad.h photo); the game is paused
    // meanwhile, so the letters themselves do nothing there. Released when photo mode ends.
    bool m_wasd[4] = {};
    static void game_dik(int dik, bool down) {  // a DirectInput code (0x80 = the E0 extended block)
        INPUT in = {};
        in.type = INPUT_KEYBOARD;
        in.ki.wScan = (WORD)(dik & 0x7f);
        in.ki.dwFlags = KEYEVENTF_SCANCODE | (dik & 0x80 ? KEYEVENTF_EXTENDEDKEY : 0) | (down ? 0 : KEYEVENTF_KEYUP);
        SendInput(1, &in, sizeof in);
    }
    void photo_wasd(bool on) {
        static const int letters[4] = {'W', 'S', 'A', 'D'};
        static const int arrows[4] = {0xC8, 0xD0, 0xCB, 0xCD};  // Up, Down, Left, Right
        for (int i = 0; i < 4; ++i) {
            bool down = on && (GetAsyncKeyState(letters[i]) & 0x8000);
            if (down != m_wasd[i]) m_wasd[i] = down, game_dik(arrows[i], down);
        }
    }
    bool m_kEscape = false;
    bool m_photoReady = false, m_photo = false, m_kToggle = false, m_kCapture = false;
    bool m_capture = false;
    photo::Mouse m_mouse;
    LARGE_INTEGER m_camTime = {};
    // photo mode camera: arrows forward / back / sideways, Page Up / Down up and down, Shift x4, the mouse turns;
    // speeds per real second (the game's clock is frozen)
    // ownMouse false: the effects panel reads the mouse; its right-button movement comes in m_turnDx / m_turnDy
    void free_camera(bool fg, bool ownMouse = true) {
        LARGE_INTEGER now, f;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&f);
        float dt = (float)(now.QuadPart - m_camTime.QuadPart) / (float)f.QuadPart;
        m_camTime = now;
        if (dt > 0.1f) dt = 0.1f;
        long mx = 0, my = 0;
        if (ownMouse) m_mouse.read(mx, my);
        else mx = m_turnDx, my = m_turnDy;
        m_turnDx = m_turnDy = 0;
        if (!fg) return;
        auto down = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
        float speed = 2.0f * dt * (down(VK_SHIFT) ? 4.f : 1.f);  // metres
        float fwd = (down(VK_UP) ? 1.f : 0.f) - (down(VK_DOWN) ? 1.f : 0.f);
        float side = (down(VK_RIGHT) ? 1.f : 0.f) - (down(VK_LEFT) ? 1.f : 0.f);
        float up = (down(VK_PRIOR) ? 1.f : 0.f) - (down(VK_NEXT) ? 1.f : 0.f);
        photo::g_cam.update(side * speed, up * speed, fwd * speed, mx * 0.0025f, -my * 0.0025f);
    }
    void photo_keys() {
        if (!m_photoReady) return;
        const Options& opt = options();
        bool fg = GetForegroundWindow() == hwnd();
        auto pressed = [&](int vk, bool& last) {
            bool down = fg && (GetAsyncKeyState(vk) & 0x8000);
            bool edge = down && !last;
            last = down;
            return edge;
        };
        // Home toggles; Escape also leaves photo mode, so the game (paused, it queues keys) gets it at once
        // Escape: counted by the keyboard hook, which keeps it from the game while photo mode is on (it would open the
        // game's menu over the photo mode's frame); GetAsyncKeyState only when the hook is missing
        bool esc;
        if (photo::g_kbHook) {
            static LONG seen = 0;
            LONG n = photo::g_escPresses;
            esc = n != seen;
            seen = n;
        } else
            esc = pressed(VK_ESCAPE, m_kEscape);
        // the pad in photo mode: Y panel, X screenshot, B back (the panel first, then photo mode), like Escape; with the
        // panel open, the D-pad and A drive the panel (draw_panel), and B closes an open list there
        WORD padKeys = m_padReady && fg ? m_pad.edges() : 0;
        if (!m_photo) padKeys = 0;  // what was pressed while playing is not for photo mode
        if ((padKeys & pad::B) && !(m_panel && m_panelPopup)) esc = true;
        if (padKeys & pad::X) m_capture = true;
        if ((padKeys & pad::Y) && m_photo) set_panel(!m_panel), m_panelOpenIn = 0;
        if (m_panel && esc) set_panel(false), esc = false;  // Escape closes the effects panel first
        bool padToggle = m_padReady && fg && m_pad.photo_toggle();  // the pad's PHOTOMODE button: like the toggle key
        if (pressed(opt.photoToggle, m_kToggle) || (m_photo && esc) || padToggle) {
            m_photo = !m_photo;
            // the game's own fly camera when reachable (culling follows it); otherwise the driver's free camera
            if (m_photo) m_photoFly = photo::fly_camera(true);
            else if (m_photoFly) m_flyBackIn = 6;  // back to the player camera once the game runs again
            // bullets in flight: the game speed before the pause (below 1 only: bullet time, shoot-dodges), held while
            // photo mode pauses the game (photo_keys, below). At normal speed the game draws no bullets at all (2026-12-02
            // test, 0.99 held: 123-126 T&L draws before and during the pause alike), so there is nothing to hold
            m_holdSpeed = 0;
            if (m_photo)
                if (uint8_t* gm = photo::game_mode()) {
                    float sp = *reinterpret_cast<const float*>(gm + 0x63);
                    if (sp > 0.001f && sp < 0.99f) m_holdSpeed = sp, m_holdLog = 6;
                }
            // the game's own pause (its key, as if pressed): the world stops, the fly camera still moves (user test).
            // Driven by the game's pause flag below (pause_follow), not toggled blindly
            // A game the player had already paused stays paused when photo mode ends (review 2026-12-03: it was
            // resumed): only a pause photo mode made is undone.
            if (m_photo && m_photoFly && opt.photoFreeze) {
                uint8_t* gm = photo::game_mode();
                m_pauseOwned = !(gm && gm[0x12ce]);
                int dik = pause_dik(opt.photoPauseKey);
                if (dik != m_pauseDik) logf("photo mode: pause key %02x (the game's binding)", dik);
                m_pauseDik = dik;
                m_photoPaused = true, m_pauseWant = 1, m_pauseTries = 0, m_pauseWait = 0;
            } else if (!m_photo && m_photoPaused) {
                m_photoPaused = false, m_pauseWant = m_pauseOwned ? 2 : 0, m_pauseTries = 0, m_pauseWait = 0;
            }
            if (!m_photo) m_photoFly = false;
            if (opt.photoFreeze && !m_photoFly && !m_photoPaused) photo::freeze(m_photo);  // driver's camera: stop the clock
            else photo::freeze(false);
            g_render.hideOverlays = m_photo;
            bool ownCam = m_photo && !m_photoFly;
            logf("photo mode %s", !m_photo ? "off" : m_photoFly ? "on (game's fly camera)" : "on (driver's free camera)");
            // the effects panel opens with photo mode (the player sees he is in it), after the pause key's frames:
            // an open panel keeps all keys from the game
            m_panelOpenIn = m_photo ? 8 : 0;
            m_photoFov = m_photo ? gameplay_fov() : 0;  // photo mode starts from the gameplay field of view
            photo::g_cam.reset();
            photo::g_cam.maxDist = options().photoMaxDist;
            photo::g_camActive = ownCam;
            // driver's free camera: wide culling (engine + exe portals), every portal whole, the projection kept
            g_render.set_free_view(ownCam);
            ws::g_cull = ownCam ? 20.f : 1.f;
            ws::g_portal = ownCam ? 1e-4f : 1.f;
            if (ownCam && !m_mouse.init(hwnd())) logf("photo mode: no mouse (DirectInput)");
            long dx, dy;
            m_mouse.read(dx, dy);  // drop what moved before
            QueryPerformanceCounter(&m_camTime);
        }
        if (m_pauseKeyUp > 0 && --m_pauseKeyUp == 0) game_dik(m_pauseDik, false);
        pause_follow();
        photo_wasd(m_photo && fg);  // W / A / S / D move the camera like the arrows (released outside photo mode)
        // Bullets in flight under the pause (user, 2026-12-02): the game's pause (P, GM+0x12ce) sets the game speed to
        // 1.0 and, the same frame, stops sending the bullets ([Debug] DrawLog: main-scene T&L draws 125 -> 113, sorted
        // 4 -> 2, speed 0.2 -> 1.0; Remedy's D3D8 driver hides them as well); a test that kept 0.2 (no pause) showed
        // them. So while photo mode keeps the game paused, the speed it had before (bullet time 0.2) is written back
        // every frame: paused, nothing moves with it. Photo panel: CAMERA, "Bullets in flight" (EffectSettings Bullets).
        if (m_photo && m_photoPaused && m_holdSpeed > 0 && m_fxSet.bullets)
            if (uint8_t* gm = photo::game_mode(); gm && gm[0x12ce]) {  // only while really paused
                float* s = reinterpret_cast<float*>(gm + 0x63);
                if (m_holdLog > 0 && m_holdLog--) logf("photo mode: game speed found %.3f, held at %.3f", *s, m_holdSpeed);
                *s = m_holdSpeed;
            }
        // back to the player camera; retried while the game refuses (e.g. its menu opened by Escape)
        if (m_flyBackIn > 0 && --m_flyBackIn == 0 && !m_photo && !photo::fly_camera(false)) m_flyBackIn = 10;
        // the effects panel (photo mode only): its own key; it closes with photo mode
        if (m_panelOpenIn > 0 && --m_panelOpenIn == 0 && m_photo) set_panel(true);
        if (pressed(opt.photoPanel, m_kPanel) && m_photo) set_panel(!m_panel), m_panelOpenIn = 0;
        if (!m_photo && m_panel) set_panel(false);
        // with the panel open the right mouse button turns the camera (draw_panel reads the mouse and keeps the
        // movement in m_turnDx / m_turnDy for the driver's free camera)
        if (!m_panel) m_turning = false, photo::g_passMouse = false;
        if (m_photo && !m_photoFly) free_camera(fg, !m_panel);
        if (m_photo && pressed(opt.photoCapture, m_kCapture)) m_capture = true;  // saved at the next present
        photo::g_swallowEsc = m_photo;  // the keyboard hook keeps Escape from the game while photo mode is on
        static const bool photoDebug = getenv("E2_D3D11_PHOTODEBUG") != nullptr;  // read once (was every frame)
        if (m_photo && photoDebug && m_frames % 30 == 0) {  // debug: the system cursor in photo mode
            POINT c;
            GetCursorPos(&c);
            logf("photo debug: cursor %ld,%ld", c.x, c.y);
        }
    }
    // ---- OPTIONAL effects (effects.h) on the 3D scene, before the first overlay draw of the frame ----
    Effects m_fx;
    EffectSettings m_fxSet;
    bool m_fxFailed = false;
    ID3D11Texture2D* m_fxTex = nullptr;  // the effects' output (frame size), copied back into the frame
    ID3D11RenderTargetView* m_fxRtv = nullptr;
    ID3D11ShaderResourceView* m_fxSrv = nullptr;
    static std::string driver_dir() {
        char path[MAX_PATH];
        GetModuleFileNameA(GetModuleHandleA("e2_d3d11_driver_mfc.dll"), path, MAX_PATH);
        char* slash = strrchr(path, '\\');
        if (slash) slash[1] = 0;
        return path;
    }
    static std::string ini_path() { return driver_dir() + "e2_d3d11.ini"; }
    // depth of field: a copy of the game's depth (the depth target is the frame's, the HUD scene clears it)
    ID3D11Texture2D* m_depthTex = nullptr;
    ID3D11Texture2D* m_depthCopy = nullptr;
    ID3D11ShaderResourceView* m_depthSrv = nullptr;
    unsigned m_drawsAtClear = 0;
    // the scene's depth: for the depth of field and the motion blur's sharp subject (photo mode), for the camera blur
    // (gameplay)
    bool dof_wanted() const {
        if (!g_render.haveFullProj) return false;
        return m_photo ? m_fxSet.enable && m_fxSet.needs_depth() : m_cbWant || m_roomDue;
    }
    void snapshot_depth() {
        if (!m_depthTex) return;
        if (!m_depthCopy) {
            D3D11_TEXTURE2D_DESC d;
            m_depthTex->GetDesc(&d);
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(m_dev->CreateTexture2D(&d, nullptr, &m_depthCopy))) return;
            D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
            sv.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
            sv.ViewDimension = d.SampleDesc.Count > 1 ? D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D;
            sv.Texture2D.MipLevels = 1;
            if (FAILED(m_dev->CreateShaderResourceView(m_depthCopy, &sv, &m_depthSrv))) logf("effects: no depth view");
        }
        m_ctx->CopyResource(m_depthCopy, m_depthTex);
    }
    // Effects show in photo mode only (user's choice): leaving it takes them off; the panel's choices stay
    // ---- debug: [Debug] DrawLog=1 (2026-12-02: bullets in flight vanish under the game's pause, P, also with Remedy's
    // own D3D8 driver). Each frame's draws by kind are kept; when the game's pause flag (GM+0x12ce, set by 0x453f50,
    // tested by the game mode tick 0x44c1b0) changes, the 10 frames before and the 15 after go to the log (6 times at
    // most). Does the game stop sending the bullets, or send them empty? ----
    std::deque<std::string> m_dlRing;
    int m_dlAfter = 0, m_dlPaused = -1, m_dlEvents = 0;
    void draw_log_frame() {
        static int on = -1;
        if (on < 0) on = GetPrivateProfileIntA("Debug", "DrawLog", 0, ini_path().c_str()) != 0;
        g_render.drawLog = on != 0;
        if (!on) return;
        auto& s = g_render.dstats;
        uint8_t* gm = photo::game_mode();
        int paused = gm ? gm[0x12ce] : -1;
        float speed = gm ? *reinterpret_cast<const float*>(gm + 0x63) : 0;
        char line[600];
        snprintf(line, sizeof line,
                 "frame %u paused %d speed %.3f photo %d | T&L main %u (skinned %u, sorted %u, %u vertices), other "
                 "scenes %u | particles: %u systems, %u particles | lines %u | pre-transformed %u | %s",
                 m_frames, paused, speed, (int)m_photo, s.ffpMain, s.ffpSkinned, s.ffpSorted, s.ffpVerts, s.ffpOther,
                 s.particleCalls, s.particles, s.lineCalls, s.xformDraws, s.particleList);
        if (paused != m_dlPaused && m_dlPaused != -1 && m_dlEvents < 6) {
            ++m_dlEvents;
            logf("draw log: pause flag %d -> %d (event %d of 6); the frames before:", m_dlPaused, paused, m_dlEvents);
            for (auto& l : m_dlRing) logf("  %s", l.c_str());
            logf("draw log: the frames after:");
            m_dlAfter = 15;
        }
        m_dlPaused = paused;
        if (m_dlAfter > 0) --m_dlAfter, logf("  %s", line);
        m_dlRing.push_back(line);
        if (m_dlRing.size() > 10) m_dlRing.pop_front();
        s = Renderer::DrawStats();
    }

    // ---- photo mode shutter speed (2026-12-05, user; panel CAMERA "Shutter", [Effects] Shutter) ----
    // A long exposure of the paused scene: the game draws the same frame again and again; at each one the driver puts
    // the moving objects (render.h Track) at another instant of the last shutter time (game time: in bullet time it
    // covers more real time, as a slow-motion camera) and keeps the running mean of the pictures, before the other
    // effects. kShutN pictures; then the mean stays as it is until the camera or the shutter changes (which restarts
    // it). The world must be stopped (photo mode's Freeze). Objects that did not exist at an instant are left out
    // of that picture: a bullet fired during the exposure is a streak from where it started.
    static constexpr unsigned kShutN = 64;
    unsigned m_shutN = 0, m_shutSeq = 0;
    int m_shutIdx = -1;
    bool m_shutMoved = true;
    float m_shutView[16] = {}, m_shutProj[16] = {}, m_shutPProj[16] = {};
    double m_gameClock = 0;  // real time of the last present (game time)
    unsigned m_shutLogs = 0;
    bool shutter_on() const {
        return m_photo && options().photoFreeze && m_fxSet.enable && m_fxSet.shutter > 0 && !m_fxFailed;
    }
    // at each present: the game time, the recording, and the instant the next frame draws the objects at
    void shutter_frame() {
        double now = seconds(), dt = m_gameClock > 0 ? now - m_gameClock : 0;
        m_gameClock = now;
        if (dt > 0.1) dt = 0.1;  // a hitch (loading): not a tenth of a second of movement
        uint8_t* gm = photo::game_mode();
        if (!m_photo && gm && !gm[0x12ce]) {
            float sp = *reinterpret_cast<const float*>(gm + 0x63);
            g_render.gameTime += dt * (sp > 0 && sp < 4 ? sp : 1);
        }
        g_render.recordPoses = options().photo && m_fxSet.enable && !m_photo;
        if (g_render.recordPoses) {
            if (g_render.frameNo % 600 == 0) g_render.forget_old_tracks();
            // Max's position (X_Character +0x72) in game time, for the shutter following him: the last 1 s
            if (uint8_t* c = movelog::player()) {
                MaxAt m;
                m.t = g_render.gameTime;
                memcpy(m.p, c + 0x72, 12);
                if (!m_maxHist.empty()) {  // a jump (level start, a load): his history starts again
                    const float* b = m_maxHist.back().p;
                    float d[3] = {m.p[0] - b[0], m.p[1] - b[1], m.p[2] - b[2]};
                    if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 25) m_maxHist.clear();
                }
                if (m_maxHist.empty() || memcmp(m_maxHist.back().p, m.p, 12) || m.t - m_maxHist.back().t > 0.05)
                    m_maxHist.push_back(m);
                while (m_maxHist.size() > 2 && m_maxHist.front().t < m.t - 1.0) m_maxHist.pop_front();
            }
        }
        g_render.shutterShiftOn = false;
        if (!shutter_on()) {
            g_render.shutterAt = -1;
            m_shutN = 0, m_shutMoved = true, m_shutIdx = -1;
            return;
        }
        float sec = EffectSettings::shutter_seconds(m_fxSet.shutter);
        if (m_shutMoved || m_shutN >= kShutN) g_render.shutterAt = -1;  // moving / done: the objects as they are
        else {
            double f = fmod(++m_shutSeq * 0.6180339887, 1.0);  // spread over the exposure in any number of pictures
            g_render.shutterAt = g_render.gameTime - sec * f;
            float then[3];
            if (m_fxSet.shutterFollow && max_at(g_render.shutterAt, then)) {
                const float* now = m_maxHist.back().p;
                for (int i = 0; i < 3; ++i) g_render.shutterShift[i] = now[i] - then[i];
                g_render.shutterShiftOn = true;
            }
        }
    }
    struct MaxAt {
        double t;
        float p[3];
    };
    std::deque<MaxAt> m_maxHist;
    bool max_at(double t, float* p) const {  // Max's position at game time t (held at the ends of the history)
        if (m_maxHist.empty()) return false;
        if (t <= m_maxHist.front().t) return memcpy(p, m_maxHist.front().p, 12), true;
        for (size_t i = 1; i < m_maxHist.size(); ++i)
            if (m_maxHist[i].t >= t) {
                const MaxAt &a = m_maxHist[i - 1], &b = m_maxHist[i];
                float f = b.t > a.t ? (float)((t - a.t) / (b.t - a.t)) : 1.f;
                for (int k = 0; k < 3; ++k) p[k] = a.p[k] + (b.p[k] - a.p[k]) * f;
                return true;
            }
        return memcpy(p, m_maxHist.back().p, 12), true;
    }
    // in apply_effects (photo mode): the picture into the running mean; returns what the effects work on
    ID3D11ShaderResourceView* shutter_mean(ID3D11ShaderResourceView* src) {
        if (!shutter_on()) return src;
        const float* pp = g_render.photoProj;
        int key = m_fxSet.shutter * 2 + (m_fxSet.shutterFollow ? 1 : 0);
        bool moved = key != m_shutIdx || memcmp(m_shutView, g_render.shotView, 64) ||
                     memcmp(m_shutProj, g_render.lastFullProj, 64) || memcmp(m_shutPProj, pp, 64);
        if (moved) {
            memcpy(m_shutView, g_render.shotView, 64), memcpy(m_shutProj, g_render.lastFullProj, 64);
            memcpy(m_shutPProj, pp, 64);
            if (key != m_shutIdx && m_shutLogs++ < 40)
                logf("photo mode shutter: %s following %s, %u objects tracked, %u history cuts so far, Max's history "
                     "%u positions over %.2f s",
                     EffectSettings::shutter_names()[m_fxSet.shutter], m_fxSet.shutterFollow ? "Max" : "the scene",
                     (unsigned)g_render.tracks.size(), g_render.poseCuts, (unsigned)m_maxHist.size(),
                     m_maxHist.empty() ? 0.0 : m_maxHist.back().t - m_maxHist.front().t);
            m_shutIdx = key;
            m_shutN = 0;
        }
        m_shutMoved = moved;
        if (m_shutN >= kShutN) return m_fx.accumulated();
        ++m_shutN;
        return m_fx.accumulate(src, m_rw, m_rh, 1.f / m_shutN);
    }

    // ---- debug: [Debug] ShutterLog=1 (2026-12-05: a photo mode shutter speed would redraw the moving objects in
    // their poses of the last instants; how many move, how many bones, how much memory a history takes). Every 2 s
    // of real time one line: per frame averages and maxima, the game speed, the real frame time. ----
    struct ShutterAcc {
        unsigned frames = 0;
        double sum[10] = {};
        unsigned mx[10] = {};
        float maxStep = 0, speedSum = 0;
        double t0 = 0;
    } m_sa;
    void shutter_log_frame() {
        static int on = -1;
        if (on < 0) on = GetPrivateProfileIntA("Debug", "ShutterLog", 0, ini_path().c_str()) != 0;
        g_render.shutterLog = on != 0;
        if (!on) return;
        auto& f = g_render.sframe;
        unsigned v[10] = {f.draws, f.objects, f.skinned, f.bones, f.moved, f.posed, f.posedBones, f.fresh,
                          f.particleSystems, f.particles};
        LARGE_INTEGER now, freq;
        QueryPerformanceCounter(&now), QueryPerformanceFrequency(&freq);
        double t = (double)now.QuadPart / freq.QuadPart;
        if (!m_sa.frames) m_sa.t0 = t;
        ++m_sa.frames;
        for (int i = 0; i < 10; ++i) m_sa.sum[i] += v[i], m_sa.mx[i] = (std::max)(m_sa.mx[i], v[i]);
        m_sa.maxStep = (std::max)(m_sa.maxStep, f.maxStep);
        uint8_t* gm = photo::game_mode();
        m_sa.speedSum += gm ? *reinterpret_cast<const float*>(gm + 0x63) : 0;
        f = Renderer::ShutterFrame();
        if (t - m_sa.t0 < 2) return;
        auto& a = m_sa;
        double n = a.frames;
        // a history of the moving objects: world matrix (48 bytes) + the bones of the posed ones (48 bytes each)
        double kbFrame = (a.sum[4] * 48 + a.sum[6] * 48) / n / 1024;
        logf("shutter log: %u frames, %.2f ms, speed %.2f, photo %d | per frame avg/max: draws %.0f/%u, objects %.0f/%u, "
             "skinned %.0f/%u (bones %.0f/%u), moved %.1f/%u, posed %.1f/%u (bones %.0f/%u), new %.1f/%u, particle "
             "systems %.1f/%u (particles %.0f/%u) | longest step %.3f | history %.1f KB/frame, objects tracked %zu",
             a.frames, (t - a.t0) * 1000 / n, a.speedSum / n, (int)m_photo, a.sum[0] / n, a.mx[0], a.sum[1] / n, a.mx[1],
             a.sum[2] / n, a.mx[2], a.sum[3] / n, a.mx[3], a.sum[4] / n, a.mx[4], a.sum[5] / n, a.mx[5], a.sum[6] / n,
             a.mx[6], a.sum[7] / n, a.mx[7], a.sum[8] / n, a.mx[8], a.sum[9] / n, a.mx[9], a.maxStep, kbFrame,
             g_render.objs.size());
        a = ShutterAcc();
        // objects not drawn for ~10 s are forgotten (levels change, bullets end)
        for (auto it = g_render.objs.begin(); it != g_render.objs.end();)
            it = g_render.frameNo - it->second.seen > 2400 ? g_render.objs.erase(it) : std::next(it);
    }

    // ---- OPTIONAL gameplay camera blur ([Graphics] MotionBlur, 2026-12-01) ----
    // Each frame the main scene's view x projection is kept; this frame's depth, reprojected into the last frame's
    // camera, gives every pixel its screen movement. Blurred along it for a 1/60 s shutter x MotionBlur (so the same at
    // any frame rate), at most 6% of the screen height. Camera movement only (objects moving on their own are not
    // blurred). A camera cut (turn > 30 degrees or move > 3 units in one frame) is not blurred.
    // The camera history (user, 2026-12-01: the blur looked choppy): comparing each frame with the previous one made
    // the streak follow the uneven per-frame camera steps (mouse input arrives in bursts). Now, as a real shutter, the
    // camera is compared with the one of a shutter time ago (MotionBlur x 1/60 s) from a ring of the last frames.
    // mouse: the counts the game read that frame; max / maxOk: the player's position (X_Character +0x72) that frame
    struct CamRec { float vp[16], view[16]; double t; float mouse; float max[3]; bool maxOk; };
    static constexpr int kCamHist = 400;  // 1000 fps x the longest shutter (10/60 s) = 167 frames, with margin
    CamRec m_camHist[kCamHist];
    int m_camHead = 0, m_camCount = 0;
    bool m_cbPrevOk = false;  // false: the history starts again (photo mode, cuts, frames without a level camera)
    // out = inverse(view x proj) x prevVP, all in double (at 1000 fps the movement is scaled ~17x: float rounding
    // would show as blur on a still camera)
    static bool reprojection(const float* view, const float* proj, const float* prevVP, float* out) {
        double m[16], a[4][8];
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j) {
                double s = 0;
                for (int k = 0; k < 4; ++k) s += (double)view[i * 4 + k] * proj[k * 4 + j];
                m[i * 4 + j] = s;
            }
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 8; ++j) a[i][j] = j < 4 ? m[i * 4 + j] : (j - 4 == i);
        for (int c = 0; c < 4; ++c) {
            int piv = c;
            for (int r = c + 1; r < 4; ++r)
                if (fabs(a[r][c]) > fabs(a[piv][c])) piv = r;
            if (fabs(a[piv][c]) < 1e-12) return false;
            if (piv != c)
                for (int j = 0; j < 8; ++j) std::swap(a[c][j], a[piv][j]);
            double d = a[c][c];
            for (int j = 0; j < 8; ++j) a[c][j] /= d;
            for (int r = 0; r < 4; ++r)
                if (r != c) {
                    double f = a[r][c];
                    for (int j = 0; j < 8; ++j) a[r][j] -= f * a[c][j];
                }
        }
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j) {
                double s = 0;
                for (int k = 0; k < 4; ++k) s += a[i][k + 4] * prevVP[k * 4 + j];
                out[i * 4 + j] = (float)s;
            }
        return true;
    }
    static void cam_pos(const float* v, float* p) {  // view (row vectors) -> the camera's world position
        for (int i = 0; i < 3; ++i) p[i] = -(v[12] * v[i * 4] + v[13] * v[i * 4 + 1] + v[14] * v[i * 4 + 2]);
    }
    // bullet time only (MotionBlurBulletTimeOnly, user's choice 2026-12-01): the blur fades in / out over 0.2 s while
    // the game speed (GM+0x63) is at the bullet-time level. The game has three slow-motion levels (the 1000 fps
    // movelog: plateaus 0.2, 0.5, 0.8); only 0.2 is bullet time / shoot-dodges, 0.5 and 0.8 come with dodges and jumps
    // (user: the blur showed in normal jumps with the old "below 0.99"). Threshold 0.35.
    float m_cbFade = 0;
    bool m_cbWant = false;  // the blur shows or is fading: the depth is kept
    uint8_t* m_cbLastCam = nullptr;  // the active camera last frame (logged when it changes)
    int m_cbCamLogs = 0;
    bool m_cbOnMax = true;
    float m_cbDistMax = 0;  // the farthest the camera was from a framed Max (log, to calibrate kMaxCamDist)
    static constexpr float kMaxCamDist = 6.f;  // metres: the player camera following Max stays closer (to check)
    // Max kept sharp (a stencil mask of his draws) was tried and removed (user, 2026-12-01: the unblurred ground around
    // his legs looked wrong in play; photo mode's depth-based "Sharp subject" stays)
    long m_mouseFrame = 0;  // the mouse counts the game read this frame (photomode.h g_mouseMoved)
    static constexpr float kRefDist = 4.f;  // MotionBlurMovementStyle speed: Max's travel drawn as if all were 4 m away
    void camera_blur() {
        const Options& o = options();
        m_mouseFrame = photo::g_mouseMoved, photo::g_mouseMoved = 0;
        float target = 1, speed = 1;
        uint8_t* gm = photo::game_mode();
        if (gm) speed = *reinterpret_cast<const float*>(gm + 0x63);
        if (!(speed > 0.001f && speed <= 1)) speed = 1;
        if (o.motionBlurBulletTime) target = speed < 0.35f ? 1.f : 0.f;
        // Only while the camera frames Max (user, 2026-12-02). The active camera GM+0x1074 must be the player camera
        // GM+0x2e9 (not the fly camera), but that is not enough: a test log showed only those two cameras even when
        // the view left Max, so the game moves the player camera itself for those shots. So also: Max (X_Character
        // +0x72, 0.9 up: his chest) projected with this frame's camera must be on screen, and the camera within
        // kMaxCamDist of him. Otherwise the blur stops at once (no fade) and the camera history restarts.
        uint8_t* cam = gm ? *reinterpret_cast<uint8_t**>(gm + 0x1074) : nullptr;
        bool playerCam = !gm || cam == gm + 0x2e9, framed = true;
        float dist = -1;
        if (playerCam && g_render.haveFullProj && g_render.fullViewFrame == g_render.frameNo)
            if (uint8_t* c = movelog::player()) {
                const float* p = reinterpret_cast<const float*>(c + 0x72);
                float m[3] = {p[0], p[1] + 0.9f, p[2]}, cp[3], vp[16];
                cam_pos(g_render.lastFullView, cp);
                dist = sqrtf((m[0] - cp[0]) * (m[0] - cp[0]) + (m[1] - cp[1]) * (m[1] - cp[1]) + (m[2] - cp[2]) * (m[2] - cp[2]));
                tnl::mul(g_render.lastFullView, g_render.lastFullProj, vp);
                float x = m[0] * vp[0] + m[1] * vp[4] + m[2] * vp[8] + vp[12];
                float y = m[0] * vp[1] + m[1] * vp[5] + m[2] * vp[9] + vp[13];
                float w = m[0] * vp[3] + m[1] * vp[7] + m[2] * vp[11] + vp[15];
                // within 1.5 m (the camera pressed against Max, e.g. by a wall behind him) he fills the view even when
                // his chest point falls outside it: framed (user, 2026-12-03: a log showed "off" at 1.6 m)
                framed = dist < 1.5f ||
                         (w > 0.1f && fabsf(x / w) < 1.1f && fabsf(y / w) < 1.1f && dist < kMaxCamDist);
            }
        bool onMax = playerCam && framed;
        if (dist >= 0 && onMax && dist > m_cbDistMax) m_cbDistMax = dist;
        if ((onMax != m_cbOnMax || cam != m_cbLastCam) && m_cbCamLogs < 40) {  // which shots are caught (calibration)
            ++m_cbCamLogs;
            logf("motion blur: %s (camera %p %s, Max at %.1f m %s; farthest framed so far %.1f m)",
                 onMax ? "allowed" : "off", cam, playerCam ? "player's" : "not the player's", dist,
                 framed ? "framed" : "not framed", m_cbDistMax);
        }
        m_cbOnMax = onMax;
        m_cbLastCam = cam;
        if (!onMax) target = 0, m_cbFade = 0, m_cbPrevOk = false;
        float step = (fixes::g_frameTime > 0.1f ? 0.1f : fixes::g_frameTime) / 0.2f;
        m_cbFade = target > m_cbFade ? (std::min)(target, m_cbFade + step) : (std::max)(target, m_cbFade - step);
        m_cbWant = o.motionBlur > 0 && (target > 0 || m_cbFade > 0);
        if (!onMax) return;
        if (o.motionBlur <= 0 || !m_fxRtv || !m_frameSrv || !m_rtv || m_fxFailed || !g_render.haveFullProj) return;
        if (g_render.fullViewFrame != g_render.frameNo) { m_cbPrevOk = false; return; }  // no level camera this frame
        if (!m_fx.ok) {
            m_fxFailed = !m_fx.init(m_dev, m_ctx);
            logf("effects: shaders %s", m_fxFailed ? "FAILED" : "ready");
            if (m_fxFailed) return;
        }
        const float* v = g_render.lastFullView;
        double now = seconds();
        if (!m_cbPrevOk) m_camCount = 0;
        float frameTurn = 0, frameMove = 0;  // against the last frame (the measurement log)
        if (m_camCount) {  // a cut against the last frame: the history starts again
            const float* pv = m_camHist[(m_camHead + kCamHist - 1) % kCamHist].view;
            float fwd = v[2] * pv[2] + v[6] * pv[6] + v[10] * pv[10];  // view z axes
            float a[3], b[3];
            cam_pos(v, a), cam_pos(pv, b);
            float moved = sqrtf((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
            frameTurn = acosf(fwd > 1 ? 1 : fwd < -1 ? -1 : fwd) * 57.29578f, frameMove = moved;
            if (fwd < 0.866f || moved > 3) m_camCount = 0;
        }
        CamRec& rec = m_camHist[m_camHead];
        tnl::mul(v, g_render.lastFullProj, rec.vp);
        memcpy(rec.view, v, sizeof rec.view);
        rec.t = now;
        rec.mouse = (float)m_mouseFrame;
        rec.maxOk = false;
        if (uint8_t* c = movelog::player()) memcpy(rec.max, c + 0x72, 12), rec.maxOk = true;
        m_camHead = (m_camHead + 1) % kCamHist;
        if (m_camCount < kCamHist) ++m_camCount;
        m_cbPrevOk = true;
        if (m_cbFade <= 0 || m_camCount < 2) return;
        // The movement is measured over a window of at least 60 ms and scaled to the shutter. Measured (blurlog,
        // 2026-12-01, 177 fps, bullet time): the game's camera turned in 0 / 0.18 / 0.36 degree steps, 0 in 45% of
        // the frames, and whole-frame picking made the window jump 17 / 23 ms: the streak changed length 13% (median)
        // to 50% (90th percentile) from frame to frame. Now the camera exactly a window ago is interpolated between
        // the two kept frames around it, and the window spans ~10 frames of those uneven steps.
        double shutter = o.motionBlur / 60.0, window = shutter > 0.06 ? shutter : 0.06, tOld = now - window;
        CamRec interp;
        const CamRec* old = &m_camHist[(m_camHead - m_camCount + 2 * kCamHist) % kCamHist];  // the oldest kept
        for (int i = 2; i <= m_camCount; ++i) {
            const CamRec& a = m_camHist[(m_camHead - i + 2 * kCamHist) % kCamHist];  // older
            if (a.t > tOld) continue;
            const CamRec& b = m_camHist[(m_camHead - i + 1 + 2 * kCamHist) % kCamHist];  // newer
            float f = b.t > a.t ? (float)((tOld - a.t) / (b.t - a.t)) : 0;
            for (int k = 0; k < 16; ++k)
                interp.vp[k] = a.vp[k] + (b.vp[k] - a.vp[k]) * f, interp.view[k] = a.view[k] + (b.view[k] - a.view[k]) * f;
            interp.t = tOld;
            interp.maxOk = a.maxOk && b.maxOk;
            for (int k = 0; k < 3; ++k) interp.max[k] = a.max[k] + (b.max[k] - a.max[k]) * f;
            old = &interp;
            break;
        }
        double age = now - old->t;
        if (age < 1e-4) return;
        // MotionBlurMovement (user, 2026-12-01: the blur should also follow Max's movement): the camera follows Max, so
        // its travel is his movement; in bullet time it is slowed like him and barely streaks. The old camera keeps
        // its rotation but its position is taken k times as far from the current one, k = MotionBlurMovement / game
        // speed (1 = travel drawn as at normal speed; 0 = the turn only).
        // MotionBlurTurn (user, 2026-12-01: the mouse's sudden left / right changes still looked jerky; blurlog: the
        // turn's streak changed 7% / 26% (median / 90th) from frame to frame, Max's travel 1% / 9%): the old camera's
        // rotation is taken that share of the way from the current one (1 = the whole turn, 0 = none).
        // MotionBlurTurn / MotionBlurTurnCamera (user, 2026-12-03: split the turn between the mouse and Max's
        // movement): the share of the turn is MotionBlurTurn while the mouse moves (the game read mouse movement in
        // the window: counts summed over the kept frames newer than tOld, 8 counts = fully "mouse"; the pad's look
        // stick arrives as mouse moves too), MotionBlurTurnCamera while it stands still (the camera turning on its own
        // as it follows Max: shoot-dodges, corners)
        float mouseSum = 0;
        for (int i = 1; i <= m_camCount; ++i) {
            const CamRec& r = m_camHist[(m_camHead - i + 2 * kCamHist) % kCamHist];
            if (r.t < tOld) break;
            mouseSum += r.mouse;
        }
        float mouseShare = mouseSum >= 8 ? 1.f : mouseSum / 8;
        float turn = o.motionBlurTurnCamera + (o.motionBlurTurn - o.motionBlurTurnCamera) * mouseShare;
        float oldVP[16];
        const float* prevVP = old->vp;
        float k = o.motionBlurMovement / (speed < 0.1f ? 0.1f : speed > 1 ? 1 : speed);
        // [Debug] BlurLog=1: per frame while the blur shows, e2driver\blurlog.csv (the choppiness study; since
        // 2026-12-03 also the turn's mouse share, the travel's gain k, and the streak in pixels that the camera's
        // travel gives a point 5 m away: travel x k x scale / 5 x proj[5] x height / 2, before the cap and the clear
        // centre; user: little sideways blur when moving without the mouse)
        static FILE* blurLog = nullptr;
        static int blurLogState = 0;  // 0 not opened, 1 open, -1 off
        static unsigned blurLines = 0;
        if (blurLogState == 0) {
            blurLogState = GetPrivateProfileIntA("Debug", "BlurLog", 0, ini_path().c_str()) ? 1 : -1;
            if (blurLogState == 1 && (blurLog = fopen((driver_dir() + "blurlog.csv").c_str(), "w")))
                fprintf(blurLog, "t,frame_ms,speed,fade,turn_deg,move,hist_age_ms,hist_turn_deg,hist_move,scale,"
                                 "mouse_share,turn_share,move_k,px_at_5m\n");
        }
        if (blurLog && blurLines < 300000) {
            const float* ov = old->view;
            float f2 = v[2] * ov[2] + v[6] * ov[6] + v[10] * ov[10], a[3], b[3];
            cam_pos(v, a), cam_pos(ov, b);
            float hm = sqrtf((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
            float sc = (float)(shutter / age) * m_cbFade;
            float px5 = hm * k * sc / 5.f * g_render.lastFullProj[5] * m_rh * 0.5f;
            fprintf(blurLog, "%.5f,%.3f,%.3f,%.3f,%.4f,%.5f,%.2f,%.4f,%.5f,%.3f,%.2f,%.2f,%.2f,%.1f\n", now,
                    fixes::g_frameTime * 1000, speed, m_cbFade, frameTurn, frameMove, age * 1000,
                    acosf(f2 > 1 ? 1 : f2 < -1 ? -1 : f2) * 57.29578f, hm, shutter / age, mouseShare, turn, k, px5);
            if (++blurLines % 2000 == 0) fflush(blurLog);
        }
        // MotionBlurMovementStyle (user, 2026-12-03: "the method has to change": the depth reprojection made Max's
        // travel streak only near things, ~90 px at 5 m and far less beyond, blurlog). "speed" (default): the travel is
        // left out of the reprojection (only the turn stays there) and drawn as a streak the same at any depth, as if
        // everything were kRefDist away: its sideways / vertical part a uniform streak, its forward part a zoom from the
        // centre. "depth": the travel through the reprojection, as before.
        bool uniform = o.motionBlurMovementUniform;
        float kTravel = uniform ? 0.f : k;
        float uni[2] = {0, 0}, zoom = 0;
        if (uniform) {
            // Max's own travel (user, 2026-12-03: a backward shoot-dodge against a wall gave no blur: the camera, held
            // by the wall, did not move while Max did); the camera's travel only if his position is not known
            const CamRec& cur = m_camHist[(m_camHead - 1 + kCamHist) % kCamHist];
            float pc[3], po[3];
            if (cur.maxOk && old->maxOk)
                memcpy(pc, cur.max, sizeof pc), memcpy(po, old->max, sizeof po);
            else
                cam_pos(v, pc), cam_pos(old->view, po);
            float sc = (float)(shutter / age) * m_cbFade * k / kRefDist;  // travel in the shutter / distance
            float d[3] = {(pc[0] - po[0]) * sc, (pc[1] - po[1]) * sc, (pc[2] - po[2]) * sc};
            float tx = d[0] * v[0] + d[1] * v[4] + d[2] * v[8];   // view space: right
            float ty = d[0] * v[1] + d[1] * v[5] + d[2] * v[9];   // up
            float tz = d[0] * v[2] + d[1] * v[6] + d[2] * v[10];  // forward
            const float* pj = g_render.lastFullProj;
            uni[0] = tx * pj[0] * 0.5f, uni[1] = -ty * pj[5] * 0.5f;  // NDC -> uv
            zoom = tz;
        }
        if (uniform || o.motionBlurMovement != 1 || speed < 0.99f || turn != 1) {
            const float* ov = old->view;
            float pc[3], po[3], p[3], nv[16];
            cam_pos(v, pc), cam_pos(ov, po);
            for (int i = 0; i < 3; ++i) p[i] = pc[i] + kTravel * (po[i] - pc[i]);
            memcpy(nv, ov, sizeof nv);
            for (int i = 0; i < 3; ++i)  // rotation: current + share x (old - current); small angles, no re-orthonormalising
                for (int j = 0; j < 3; ++j) nv[i * 4 + j] = v[i * 4 + j] + turn * (ov[i * 4 + j] - v[i * 4 + j]);
            for (int j = 0; j < 3; ++j) nv[12 + j] = -(p[0] * nv[j] + p[1] * nv[4 + j] + p[2] * nv[8 + j]);
            tnl::mul(nv, g_render.lastFullProj, oldVP);
            prevVP = oldVP;
        }
        float reproj[16];
        if (!reprojection(v, g_render.lastFullProj, prevVP, reproj)) return;
        float scale = (float)(shutter / age) * m_cbFade;  // shutter / window once the history is long enough
        resolve();
        if (g_render.draws != m_drawsAtClear) snapshot_depth();
        if (!m_depthSrv) return;
        // the longest streak: 6% of the height x the larger of the strength and 2 x Movement blur, 1 .. 6 (36%). The
        // movement's share grows it too (user 2026-12-03, blurlog: Max's travel gave ~90 px at 5 m in bullet time,
        // against a cap of ~130 px at strength 1.49: a stronger Movement blur would have been cut)
        float capK = o.motionBlur > o.motionBlurMovement * 2 ? o.motionBlur : o.motionBlurMovement * 2;
        float cap = m_rh * 0.06f * (capK < 1 ? 1 : capK > 6 ? 6 : capK);
        m_fx.camera_blur(m_frameSrv, m_fxRtv, m_rw, m_rh, m_depthSrv, m_samples > 1, reproj, scale, cap,
                         o.motionBlurCenter, o.motionBlurCenterFade, uni, zoom);
        m_ctx->OMSetRenderTargets(0, nullptr, nullptr);
        if (m_msaaTex) m_fx.copy(m_fxSrv, m_rtv, m_rw, m_rh);
        else m_ctx->CopyResource(m_frameTex, m_fxTex);
        m_ctx->OMSetRenderTargets(1, &m_rtv, m_dsv);
        m_ctx->RSSetViewports(1, &g_render.viewport);
    }

    // ---- OPTIONAL room reverb (user, 2026-12-04; sndmfc.ini [Reverb] Enable). The original sndmfc has no EAX (no
    // property-set GUIDs, no strings): the room is guessed from what is seen. Every 6 frames the scene's depth is
    // measured on a 32 x 18 grid on the GPU (effects.h space), read back a few frames later without waiting (3
    // staging copies), and sndmfc.dll's sndmfc_room gets the smoothed size (the median distance of what is not sky,
    // metres) and openness (the share of sky). Not in photo mode. ----
    typedef void(__cdecl* room_t)(float, float);
    room_t m_roomFn = nullptr;
    int m_roomLook = 0;  // < 0: off (sndmfc.ini [Reverb] Enable=0, or not our sndmfc)
    static constexpr unsigned kRoomW = 32, kRoomH = 18;
    ID3D11Texture2D* m_roomTex = nullptr;
    ID3D11RenderTargetView* m_roomRtv = nullptr;
    ID3D11Texture2D* m_roomStage[3] = {};
    int m_roomHead = 0, m_roomPending = 0;
    unsigned m_roomTick = 0, m_roomLogs = 0;
    bool m_roomDue = false;
    float m_roomSize = 5, m_roomOpen = 0;
    double m_roomTime = 0;
    bool room_on() {
        if (m_roomLook < 0) return false;
        if (m_roomFn) return true;
        if (m_roomLook++ % 600) return false;  // looked for again every 600 frames (sndmfc may load later)
        char path[MAX_PATH];
        GetModuleFileNameA(nullptr, path, MAX_PATH);
        if (char* s = strrchr(path, '\\')) strcpy(s + 1, "sndmfc.ini");
        if (!GetPrivateProfileIntA("Reverb", "Enable", 0, path)) return m_roomLook = -1, false;
        HMODULE snd = GetModuleHandleA("sndmfc.dll");
        m_roomFn = snd ? (room_t)GetProcAddress(snd, "sndmfc_room") : nullptr;
        if (m_roomFn) logf("room reverb: on (sndmfc_room), the space measured every 6 frames");
        return m_roomFn != nullptr;
    }
    void room_read() {  // the finished measures, oldest first
        while (m_roomPending > 0) {
            D3D11_MAPPED_SUBRESOURCE mp;
            if (FAILED(m_ctx->Map(m_roomStage[m_roomHead], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mp))) break;
            float dist[kRoomW * kRoomH];
            unsigned n = 0, sky = 0;
            for (unsigned y = 0; y < kRoomH; ++y) {
                const float* row = reinterpret_cast<const float*>(static_cast<const uint8_t*>(mp.pData) + y * mp.RowPitch);
                for (unsigned x = 0; x < kRoomW; ++x)
                    if (row[x * 2 + 1] > 0.5f) ++sky;
                    else dist[n++] = row[x * 2];
            }
            m_ctx->Unmap(m_roomStage[m_roomHead], 0);
            m_roomHead = (m_roomHead + 1) % 3, --m_roomPending;
            float size = 40;  // all sky: a wide open place
            if (n) {
                std::nth_element(dist, dist + n / 2, dist + n);
                size = dist[n / 2];
            }
            float open = (float)sky / (kRoomW * kRoomH);
            // smoothed over ~0.7 s of real time (the size in the log domain: 2 -> 4 m weighs as 20 -> 40 m)
            double now = seconds();
            double dt = m_roomTime > 0 ? now - m_roomTime : 1;
            m_roomTime = now;
            float k = (float)(1 - exp(-(dt > 1 ? 1 : dt) / 0.7));
            m_roomSize = expf(logf(m_roomSize) + (logf(size < 0.5f ? 0.5f : size) - logf(m_roomSize)) * k);
            m_roomOpen += (open - m_roomOpen) * k;
            m_roomFn(m_roomSize, m_roomOpen);
            if (m_roomLogs++ % 150 == 0)
                logf("room reverb: measured median %.1f m, sky %.2f -> size %.1f m, open %.2f", size, open, m_roomSize,
                     m_roomOpen);
        }
    }
    void room_measure() {
        if (!room_on()) return;
        room_read();
        if (!m_roomDue) return;
        m_roomDue = false;
        if (!g_render.haveFullProj || g_render.fullViewFrame != g_render.frameNo || m_roomPending >= 3) return;
        if (!m_fx.ok) {
            m_fxFailed = !m_fx.init(m_dev, m_ctx);
            if (m_fxFailed) return;
        }
        if (!m_roomTex) {
            D3D11_TEXTURE2D_DESC d = {};
            d.Width = kRoomW, d.Height = kRoomH, d.MipLevels = 1, d.ArraySize = 1;
            d.Format = DXGI_FORMAT_R32G32_FLOAT, d.SampleDesc.Count = 1;
            d.BindFlags = D3D11_BIND_RENDER_TARGET;
            if (FAILED(m_dev->CreateTexture2D(&d, nullptr, &m_roomTex))) return;
            m_dev->CreateRenderTargetView(m_roomTex, nullptr, &m_roomRtv);
            d.BindFlags = 0, d.Usage = D3D11_USAGE_STAGING, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            for (auto& s : m_roomStage) m_dev->CreateTexture2D(&d, nullptr, &s);
        }
        if (g_render.draws != m_drawsAtClear) snapshot_depth();
        if (!m_depthSrv || !m_roomRtv) return;
        const float* pj = g_render.lastFullProj;
        float zp[4] = {pj[10], pj[11], pj[14], pj[15]};
        m_fx.measure_space(m_depthSrv, m_samples > 1, zp, m_rw, m_rh, m_roomRtv, kRoomW, kRoomH);
        m_ctx->CopyResource(m_roomStage[(m_roomHead + m_roomPending) % 3], m_roomTex);
        ++m_roomPending;
        m_ctx->OMSetRenderTargets(1, &m_rtv, m_dsv);
        m_ctx->RSSetViewports(1, &g_render.viewport);
    }
    void room_release() {
        for (auto& s : m_roomStage)
            if (s) s->Release(), s = nullptr;
        if (m_roomRtv) m_roomRtv->Release(), m_roomRtv = nullptr;
        if (m_roomTex) m_roomTex->Release(), m_roomTex = nullptr;
        m_roomPending = 0, m_roomHead = 0;
    }

    void apply_effects() {
        if (!m_photo) {
            room_measure();
            return camera_blur();
        }
        m_cbPrevOk = false;  // photo mode: the camera blur starts again after it
        if (!m_fxSet.enable || !m_fxRtv || !m_frameSrv || !m_rtv || m_fxFailed) return;
        if (!m_fx.ok) {
            m_fxFailed = !m_fx.init(m_dev, m_ctx);
            logf("effects: shaders %s", m_fxFailed ? "FAILED" : "ready");
            if (m_fxFailed) return;
        }
        m_fx.lut((driver_dir() + "luts").c_str(), m_fxSet.lut);
        resolve();  // the scene so far (multisampled: resolved into the frame texture)
        // the depth of the scene just drawn (unless a clear already kept it and nothing was drawn since)
        bool dof = dof_wanted();
        if (dof && g_render.draws != m_drawsAtClear) snapshot_depth();
        const float* pj = g_render.lastFullProj;
        float zp[4] = {pj[10], pj[11], pj[14], pj[15]};
        m_fx.apply(m_fxSet, shutter_mean(m_frameSrv), m_fxRtv, m_rw, m_rh, (float)fmod(seconds(), 1000.0), dof ? m_depthSrv : nullptr,
                   m_samples > 1, zp);
        m_ctx->OMSetRenderTargets(0, nullptr, nullptr);
        // back into what the game draws on: every sample of the multisampled target, or the frame texture itself
        if (m_msaaTex) m_fx.copy(m_fxSrv, m_rtv, m_rw, m_rh);
        else m_ctx->CopyResource(m_frameTex, m_fxTex);
        m_ctx->OMSetRenderTargets(1, &m_rtv, m_dsv);
        m_ctx->RSSetViewports(1, &g_render.viewport);
    }

    // ---- the effects panel (Dear ImGui), photo mode only: Insert opens / closes it, the mouse drives its own cursor
    // and the game gets no input meanwhile. Never in a screenshot (drawn after the capture). ----
    bool m_panel = false, m_kPanel = false, m_imgui = false;
    int m_panelOpenIn = 0;  // frames until the panel opens after photo mode starts
    ImFont* m_panelTitle = nullptr;  // Impact
    ImFont* m_panelBig = nullptr;    // the bold text font: the panel's heading
    bool m_panelPopup = false;       // a list (combo) of the panel is open: the pad's B closes it
    bool m_panelFocus = true;        // give the panel the focus at its next frame (it opens focused; the pad)
    bool m_panelFocused = false;
    bool m_turning = false;  // panel open, right button held: the mouse turns the camera
    long m_turnDx = 0, m_turnDy = 0;
    float m_curX = 0, m_curY = 0;
    double m_panelTime = 0;
    std::vector<std::string> m_luts;
    void set_panel(bool on) {
        if (on == m_panel) return;
        m_panel = on;
        m_panelFocus = on;  // focused when it opens (the pad navigates the focused window)
        photo::g_blockInput = on;
        photo::g_passMouse = false;
        if (on) {  // keys the game must not get while the panel is open: Escape and the photo mode's own keys
            memset(photo::g_blockKeys, 0, sizeof photo::g_blockKeys);
            photo::g_blockKeys[0x01] = true;  // DIK_ESCAPE
            const Options& o = options();
            for (int vk : {o.photoPanel, o.photoCapture, o.photoToggle}) {
                UINT sc = MapVirtualKeyA((UINT)vk, MAPVK_VK_TO_VSC);
                if (sc && sc < 0x80) photo::g_blockKeys[sc | (is_extended_key(vk) ? 0x80 : 0)] = true;
            }
        }
        if (on) {
            if (!m_mouse.init(hwnd())) logf("effects panel: no mouse (DirectInput)");
            long dx, dy;
            m_mouse.read(dx, dy);
            if (!m_curX && !m_curY) m_curX = m_bbWidth * 0.5f, m_curY = m_bbHeight * 0.5f;
            m_luts.clear();
            WIN32_FIND_DATAA fd;
            HANDLE h = FindFirstFileA((driver_dir() + "luts\\*.cube").c_str(), &fd);
            if (h != INVALID_HANDLE_VALUE) {
                do m_luts.push_back(fd.cFileName);
                while (FindNextFileA(h, &fd));
                FindClose(h);
            }
            m_panelTime = seconds();
        }
        logf("effects panel %s", on ? "open" : "closed");
    }
    bool panel_init() {
        if (m_imgui) return true;
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;  // the settings live in e2_d3d11.ini
        io.LogFilename = nullptr;
        io.MouseDrawCursor = true;
        // the launcher's look (src/common/mp_style.h): text 2% of the screen height, Impact titles, the logo's red;
        // the window lets a little of the picture through
        float px = m_bbHeight * 0.0155f;  // small: the panel stays out of the picture (user, 2026-12-01)
        if (px < 13) px = 13;
        mpstyle::Fonts f = mpstyle::load_fonts(px);
        m_panelTitle = f.title;
        m_panelBig = f.big;
        mpstyle::apply(px / 19.f, 0.85f);
        m_imgui = ImGui_ImplDX11_Init(m_dev, m_ctx);
        logf("effects panel: ImGui %s (font %.0f px)", m_imgui ? "ready" : "FAILED", px);
        if (!m_imgui) ImGui::DestroyContext();
        return m_imgui;
    }
    // a virtual key's name on this keyboard layout ("Home", "Ins", ...)
    static bool is_extended_key(int vk) {  // the navigation block: scan code with the E0 prefix (DIK 0x80 | sc)
        return vk == VK_INSERT || vk == VK_DELETE || vk == VK_HOME || vk == VK_END || vk == VK_PRIOR || vk == VK_NEXT ||
               (vk >= VK_LEFT && vk <= VK_DOWN);
    }
    static std::string key_name(int vk) {
        UINT sc = MapVirtualKeyA((UINT)vk, MAPVK_VK_TO_VSC);
        bool ext = is_extended_key(vk);
        char name[64] = {};
        if (!sc || !GetKeyNameTextA((LONG)((sc << 16) | (ext ? 1 << 24 : 0)), name, sizeof name)) snprintf(name, sizeof name, "key %d", vk);
        return name;
    }
    void panel_shutdown() {
        if (!m_imgui) return;
        ImGui_ImplDX11_Shutdown();
        ImGui::DestroyContext();
        m_imgui = false;
    }
    // ---- the panel's content: a compact accordion (user, 2026-12-01: smaller, values only shown, easy on the pad) ----
    // Rows: the effects switch, the sections (a header, then its settings; only the section of the chosen row is
    // open), and SAVE / REVERT / RESET. Pad: D-pad up / down chooses a row, left / right changes it (held: repeats,
    // faster after 1.5 s), A switches / presses. Mouse: a click chooses, a drag on a bar sets it, the wheel changes
    // the chosen row. No typed values.
    enum RowKind { RHeader, RFloat, RLog, RBool, RLut, RButtons, RChoice };
    struct Row {
        int sec;  // section, -1 = always shown
        RowKind kind;
        const char* label;
        float* f;
        bool* b;
        float mn, mx, step;
        const char* fmt;
        int* ip = nullptr;                     // RChoice: the chosen index, 0 .. count - 1, in a ring
        const char* const* names = nullptr;    // RChoice: the choices' names
        int count = 0;
    };
    int m_psel = 0, m_pbtn = 0;    // the chosen row; the chosen button of the last row
    double m_pnext[4] = {}, m_pstart[4] = {};  // D-pad repeat: up, down, left, right
    bool m_pprevA = false;
    bool pad_repeat(int k, bool down, double now) {
        if (!down) return m_pnext[k] = 0, false;
        if (m_pnext[k] == 0) return m_pstart[k] = now, m_pnext[k] = now + 0.35, true;
        if (now < m_pnext[k]) return false;
        m_pnext[k] = now + (now - m_pstart[k] > 1.5 ? 0.03 : 0.08);
        return true;
    }
    void row_change(const Row& r, int dir) {
        EffectSettings& s = m_fxSet;
        switch (r.kind) {
        case RFloat: *r.f = (std::min)(r.mx, (std::max)(r.mn, *r.f + r.step * dir)); break;
        case RLog: *r.f = (std::min)(r.mx, (std::max)(r.mn, *r.f * powf(1.08f, (float)dir))); break;
        case RBool: *r.b = !*r.b; break;
        case RLut: {  // "(none)" and the .cube files, in a ring
            int n = (int)m_luts.size() + 1, cur = 0;
            for (int i = 0; i < (int)m_luts.size(); ++i)
                if (m_luts[i] == s.lut) cur = i + 1;
            cur = ((cur + dir) % n + n) % n;
            if (cur == 0) s.lut[0] = 0;
            else snprintf(s.lut, sizeof s.lut, "%s", m_luts[cur - 1].c_str());
            break;
        }
        case RButtons: m_pbtn = (m_pbtn + dir + 3) % 3; break;
        case RChoice:
            if (r.ip && r.count > 0) *r.ip = ((*r.ip + dir) % r.count + r.count) % r.count;
            break;
        default: break;
        }
    }
    void row_press(const Row& r) {
        EffectSettings& s = m_fxSet;
        if (r.kind == RBool || r.kind == RLut || r.kind == RChoice) return row_change(r, 1);
        if (r.kind != RButtons) return;
        if (m_pbtn == 0) s.save(ini_path().c_str()), show_message(L"Effects saved");
        else if (m_pbtn == 1) s.load(ini_path().c_str());
        else {
            bool on = s.enable;
            s = EffectSettings();
            s.enable = on;
        }
    }
    void panel_ui(WORD pb, double now) {
        EffectSettings& s = m_fxSet;
        std::vector<Row> R;
        R.push_back({-1, RBool, "Effects", nullptr, &s.enable});
        static const char* secs[] = {"CAMERA", "DEPTH OF FIELD", "COLOUR", "BLACK AND WHITE", "LUT", "BLOOM", "LENS AND FILM",
                                     "MOTION BLUR"};
        auto H = [&](int sec) { R.push_back({sec, RHeader, secs[sec]}); };
        auto F = [&](int sec, const char* l, float* f, float mn, float mx, float st, const char* fmt = "%.2f") {
            R.push_back({sec, RFloat, l, f, nullptr, mn, mx, st, fmt});
        };
        H(0);
        if (m_fovReady) F(0, "Field of view", &m_photoFov, 20, 120, 1, "%.0f deg");
        R.push_back({0, RBool, "Bullets in flight", nullptr, &s.bullets});
        {  // photo mode shutter speed (2026-12-05): moving objects streak over that much game time
            Row r = {0, RChoice, "Shutter"};
            r.ip = &s.shutter, r.names = EffectSettings::shutter_names(), r.count = EffectSettings::kShutterCount;
            R.push_back(r);
            if (s.shutter > 0) {  // what the camera holds still: the scene, or Max (a panning shot)
                Row f = {0, RChoice, "Shutter follows"};
                f.ip = &s.shutterFollow, f.names = EffectSettings::follow_names(), f.count = 2;
                R.push_back(f);
            }
        }
        H(1);
        F(1, "Blur", &s.dof, 0, 1, 0.05f);
        R.push_back({1, RBool, "Autofocus", nullptr, &s.dofAuto});
        if (!s.dofAuto) R.push_back({1, RLog, "Focus distance", &s.dofFocus, nullptr, 0.2f, 200, 0, "%.1f"});
        F(1, "In-focus range", &s.dofRange, 0, 1, 0.05f);
        {  // the bokeh (user, 2026-12-04): the aperture's shape and its look
            static const char* shapes[] = {"Circle", "Pentagon", "Hexagon", "Octagon"};
            Row r = {1, RChoice, "Bokeh shape"};
            r.ip = &s.bokehShape, r.names = shapes, r.count = 4;
            R.push_back(r);
        }
        if (s.bokehShape > 0) F(1, "Bokeh rotation", &s.bokehRotation, 0, 180, 5, "%.0f deg");
        H(7);  // after the depth of field: its sharp subject uses the same focus
        F(7, "Amount", &s.mblur, 0, 1, 0.05f);
        F(7, "Direction", &s.mblurAngle, 0, 180, 5, "%.0f deg");
        F(7, "Zoom", &s.mblurZoom, 0, 1, 0.05f);
        R.push_back({7, RBool, "Sharp subject", nullptr, &s.mblurSubject});
        H(2);
        F(2, "Brightness", &s.brightness, -1, 1, 0.05f);
        F(2, "Contrast", &s.contrast, 0.5f, 2, 0.05f);
        F(2, "Saturation", &s.saturation, 0, 2, 0.05f);
        F(2, "Temperature", &s.temperature, -1, 1, 0.05f);
        F(2, "Tint", &s.tint, -1, 1, 0.05f);
        H(3);
        F(3, "Amount", &s.bw, 0, 1, 0.05f);
        R.push_back({3, RBool, "Keep the reds", nullptr, &s.keepRed});
        H(4);
        R.push_back({4, RLut, "File"});
        F(4, "Amount", &s.lutAmount, 0, 1, 0.05f);
        H(5);
        F(5, "Amount", &s.bloom, 0, 5, 0.1f);
        F(5, "Threshold", &s.bloomThreshold, 0, 1, 0.05f);
        F(5, "Radius", &s.bloomRadius, 0.5f, 4, 0.1f);
        H(6);
        F(6, "Vignette", &s.vignette, 0, 1, 0.05f);
        F(6, "Vignette size", &s.vignetteSize, 0.2f, 1, 0.05f);
        F(6, "Film grain", &s.grain, 0, 1, 0.05f);
        F(6, "Chromatic aberration", &s.chroma, 0, 1, 0.05f);
        R.push_back({-1, RButtons, ""});
        int n = (int)R.size();
        m_psel = m_psel < 0 ? 0 : m_psel >= n ? n - 1 : m_psel;

        // the pad: D-pad choose / change, A press
        if (pad_repeat(0, (pb & pad::UP) != 0, now) && m_psel > 0) --m_psel;
        if (pad_repeat(1, (pb & pad::DOWN) != 0, now) && m_psel < n - 1) ++m_psel;
        if (pad_repeat(2, (pb & pad::LEFT) != 0, now)) row_change(R[m_psel], -1);
        if (pad_repeat(3, (pb & pad::RIGHT) != 0, now)) row_change(R[m_psel], +1);
        bool a = (pb & pad::A) != 0;
        if (a && !m_pprevA) row_press(R[m_psel]);
        m_pprevA = a;
        int open = R[m_psel].sec;  // the open section

        ImGuiIO& io = ImGui::GetIO();
        float em = ImGui::GetFontSize(), W = em * 17, rowH = em * 1.35f, barX = W * 0.5f;
        ImGui::SetNextWindowPos(ImVec2(em, em), ImGuiCond_FirstUseEver);
        ImGui::Begin("Photo mode", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoScrollbar |
                         ImGuiWindowFlags_NoScrollWithMouse);
        if (m_panelBig) ImGui::PushFont(m_panelBig);
        ImGui::TextColored(mpstyle::kRed, "PHOTO MODE");
        if (m_panelBig) ImGui::PopFont();
        ImGui::PushStyleColor(ImGuiCol_Separator, mpstyle::kRed);
        ImGui::Separator();
        ImGui::PopStyleColor();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImU32 red = ImGui::GetColorU32(mpstyle::kRed), redDark = ImGui::GetColorU32(mpstyle::kRedDark),
                    white = ImGui::GetColorU32(mpstyle::kWhite), grey = ImGui::GetColorU32(mpstyle::kGrey),
                    frame = IM_COL32(40, 40, 40, 255);
        for (int i = 0; i < n; ++i) {
            const Row& r = R[i];
            if (r.sec >= 0 && r.kind != RHeader && r.sec != open) continue;
            ImGui::PushID(i);
            ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::InvisibleButton("row", ImVec2(W, rowH));
            bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
            if (ImGui::IsItemClicked()) m_psel = i;
            bool sel = i == m_psel;
            float ty = p.y + (rowH - em) * 0.5f;
            if (sel) dl->AddRectFilled(p, ImVec2(p.x + W, p.y + rowH), redDark);
            else if (hovered) dl->AddRectFilled(p, ImVec2(p.x + W, p.y + rowH), IM_COL32(255, 255, 255, 18));
            if (r.kind == RHeader) {
                dl->AddText(ImVec2(p.x + em * 0.3f, ty), r.sec == open ? red : grey, r.sec == open ? "-" : "+");
                dl->AddText(ImVec2(p.x + em * 1.1f, ty), r.sec == open ? red : white, r.label);
            } else if (r.kind == RButtons) {
                static const char* names[] = {"SAVE", "REVERT", "RESET"};
                float bw = W / 3 - em * 0.2f;
                for (int k = 0; k < 3; ++k) {
                    ImVec2 a0(p.x + k * (bw + em * 0.3f), p.y + rowH * 0.1f), a1(a0.x + bw, p.y + rowH * 0.9f);
                    bool chosen = sel && m_pbtn == k;
                    dl->AddRectFilled(a0, a1, chosen ? red : frame);
                    ImVec2 ts = ImGui::CalcTextSize(names[k]);
                    dl->AddText(ImVec2((a0.x + a1.x - ts.x) * 0.5f, ty), white, names[k]);
                    if (ImGui::IsItemClicked() && io.MousePos.x >= a0.x && io.MousePos.x < a1.x) m_pbtn = k, row_press(r);
                }
            } else {
                dl->AddText(ImVec2(p.x + em * 0.5f + (r.sec >= 0 ? em * 0.6f : 0), ty), white, r.label);
                ImVec2 b0(p.x + barX, p.y + rowH * 0.18f), b1(p.x + W - em * 0.3f, p.y + rowH * 0.82f);
                char v[64] = {};
                if (r.kind == RFloat || r.kind == RLog) {
                    if (active && io.MouseDown[0] && io.MousePos.x >= b0.x - em) {  // drag on the bar: set it
                        float t = (std::min)(1.f, (std::max)(0.f, (io.MousePos.x - b0.x) / (b1.x - b0.x)));
                        *r.f = r.kind == RLog ? r.mn * powf(r.mx / r.mn, t) : r.mn + (r.mx - r.mn) * t;
                        if (r.kind == RFloat && r.step > 0) *r.f = r.mn + floorf((*r.f - r.mn) / r.step + 0.5f) * r.step;
                    }
                    float t = r.kind == RLog ? logf(*r.f / r.mn) / logf(r.mx / r.mn) : (*r.f - r.mn) / (r.mx - r.mn);
                    t = (std::min)(1.f, (std::max)(0.f, t));
                    dl->AddRectFilled(b0, b1, frame);
                    dl->AddRectFilled(b0, ImVec2(b0.x + (b1.x - b0.x) * t, b1.y), sel ? red : IM_COL32(150, 30, 36, 255));
                    snprintf(v, sizeof v, r.fmt, *r.f);
                } else if (r.kind == RBool) {
                    if (ImGui::IsItemClicked()) row_press(r);
                    dl->AddRectFilled(b0, b1, *r.b ? (sel ? red : IM_COL32(150, 30, 36, 255)) : frame);
                    snprintf(v, sizeof v, "%s", *r.b ? "ON" : "OFF");
                } else if (r.kind == RLut) {
                    if (ImGui::IsItemClicked() && io.MousePos.x >= b0.x) row_change(r, io.MousePos.x < (b0.x + b1.x) / 2 ? -1 : 1);
                    dl->AddRectFilled(b0, b1, frame);
                    snprintf(v, sizeof v, "< %.18s >", s.lut[0] ? s.lut : "none");
                } else if (r.kind == RChoice && r.ip && r.names) {  // as the LUT row: the halves step back / on
                    if (ImGui::IsItemClicked() && io.MousePos.x >= b0.x) row_change(r, io.MousePos.x < (b0.x + b1.x) / 2 ? -1 : 1);
                    dl->AddRectFilled(b0, b1, frame);
                    int ix = *r.ip < 0 || *r.ip >= r.count ? 0 : *r.ip;
                    snprintf(v, sizeof v, "< %s >", r.names[ix]);
                }
                ImVec2 ts = ImGui::CalcTextSize(v);
                dl->AddText(ImVec2((b0.x + b1.x - ts.x) * 0.5f, ty), white, v);
            }
            ImGui::PopID();
        }
        // the wheel changes the chosen row (over the panel)
        if (io.MouseWheel != 0 && ImGui::IsWindowHovered()) row_change(R[m_psel], io.MouseWheel > 0 ? 1 : -1);
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, mpstyle::kGrey);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + W);
        const Options& o = options();
        if (m_padReady && m_pad.connected())
            ImGui::TextWrapped("D-pad: choose / change  A: switch  Y: hide  X: photo  B: back");
        else
            ImGui::TextWrapped("WASD / arrows: move  %s: hide  %s: photo  %s: leave  right mouse: turn", key_name(o.photoPanel).c_str(),
                               key_name(o.photoCapture).c_str(), key_name(o.photoToggle).c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
        m_panelPopup = false;
        ImGui::End();
    }
    void draw_panel() {
        if (!m_panel || !m_bbRtv || !panel_init()) return;
        ImGuiIO& io = ImGui::GetIO();
        double now = seconds();
        io.DeltaTime = (float)(now - m_panelTime);
        if (io.DeltaTime <= 0) io.DeltaTime = 1e-4f;
        m_panelTime = now;
        io.DisplaySize = ImVec2((float)m_bbWidth, (float)m_bbHeight);
        long dx = 0, dy = 0, wheel = 0;
        bool b[3] = {};
        bool fg = GetForegroundWindow() == hwnd();
        m_mouse.read_full(dx, dy, wheel, b);
        if (!fg) dx = dy = wheel = 0, b[0] = b[1] = b[2] = false;
        // right button held (read here: the game's exclusive DirectInput mouse hides clicks from GetAsyncKeyState):
        // the mouse turns the camera, the cursor stands still and nothing is clicked. The game's fly camera reads
        // its own device (photo::g_passMouse lets the movement through); the driver's free camera gets it from here
        m_turning = b[1] || (m_padReady && m_pad.turning());  // right mouse button or the pad's right stick
        photo::g_passMouse = m_turning && m_photoFly;
        if (m_turning) {
            m_turnDx += dx, m_turnDy += dy;
            dx = dy = wheel = 0, b[0] = b[1] = b[2] = false;
        }
        m_curX = m_curX + dx < 0 ? 0 : m_curX + dx > m_bbWidth - 1 ? m_bbWidth - 1 : m_curX + dx;
        m_curY = m_curY + dy < 0 ? 0 : m_curY + dy > m_bbHeight - 1 ? m_bbHeight - 1 : m_curY + dy;
        io.AddMousePosEvent(m_curX, m_curY);
        for (int i = 0; i < 3; ++i) io.AddMouseButtonEvent(i, b[i]);
        if (wheel) io.AddMouseWheelEvent(0, wheel / 120.f);
        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();
        panel_ui(fg ? (m_padReady && m_pad.connected() ? m_pad.buttons() : 0) : 0, now);
        ImGui::Render();
        m_ctx->OMSetRenderTargets(1, &m_bbRtv, nullptr);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    }

    // ---- photo mode messages (console style, bottom left, 2.5 s with a fade over the last 0.5 s) ----
    ID3D11ShaderResourceView* m_msgSrv = nullptr;
    unsigned m_msgW = 0, m_msgH = 0;
    double m_msgUntil = 0;
    static double seconds() {
        LARGE_INTEGER c, f;
        QueryPerformanceCounter(&c);
        QueryPerformanceFrequency(&f);
        return (double)c.QuadPart / (double)f.QuadPart;
    }
    void show_message(const wchar_t* text) {
        if (m_msgSrv) m_msgSrv->Release(), m_msgSrv = nullptr;
        int px = (int)(m_bbHeight * 0.022f);
        if (px < 12) px = 12;
        m_msgSrv = photo::text_texture(m_dev, text, px, m_msgW, m_msgH);
        m_msgUntil = seconds() + 2.5;
    }
    void draw_message() {
        if (!m_msgSrv) return;
        double left = m_msgUntil - seconds();
        if (left <= 0) {
            m_msgSrv->Release();
            m_msgSrv = nullptr;
            return;
        }
        float margin = m_bbHeight * 0.03f;
        float alpha = left < 0.5 ? (float)(left / 0.5) : 1.f;
        g_render.draw_overlay(m_msgSrv, m_bbRtv, margin, m_bbHeight - margin - m_msgH, (float)m_msgW, (float)m_msgH, alpha);
    }
    // the back buffer (exactly the picture shown: gamma, FXAA, widescreen applied) as a PNG in <game>\screenshots;
    // with the 4:3 side bars only the picture between them
    void capture_png() {
        m_capture = false;
        if (!m_swap) return;
        ID3D11Texture2D* bb = shown_buffer();  // in HDR mode the SDR picture (the PNG stays 8-bit sRGB)
        if (!bb) return;
        D3D11_TEXTURE2D_DESC d;
        bb->GetDesc(&d);
        unsigned x0 = 0, y0 = 0, w = d.Width, h = d.Height;
        if (m_keepAspect && ws::g_k == 1.f) {  // the bars compose draws
            if (w * 3 > h * 4) x0 = (w - h * 4 / 3) / 2, w = h * 4 / 3;
            else y0 = (h - w * 3 / 4) / 2, h = w * 3 / 4;
        }
        d.BindFlags = 0;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        d.MiscFlags = 0;
        ID3D11Texture2D* st = nullptr;
        if (SUCCEEDED(m_dev->CreateTexture2D(&d, nullptr, &st))) {
            m_ctx->CopyResource(st, bb);
            D3D11_MAPPED_SUBRESOURCE m;
            if (SUCCEEDED(m_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m))) {
                {
                    std::vector<uint8_t> px((size_t)w * h * 4);
                    for (UINT y = 0; y < h; ++y)
                        memcpy(&px[(size_t)y * w * 4], (const uint8_t*)m.pData + (size_t)(y0 + y) * m.RowPitch + x0 * 4,
                               (size_t)w * 4);
                    m_ctx->Unmap(st, 0);
                    d.Width = w, d.Height = h;
                    wchar_t path[MAX_PATH];
                    GetModuleFileNameW(nullptr, path, MAX_PATH);
                    wchar_t* slash = wcsrchr(path, L'\\');
                    SYSTEMTIME t;
                    GetLocalTime(&t);
                    if (slash) {
                        wcscpy(slash + 1, L"screenshots");
                        CreateDirectoryW(path, nullptr);
                        size_t n = wcslen(path);
                        swprintf(path + n, MAX_PATH - n, L"\\maxpayne_%04u%02u%02u_%02u%02u%02u.png", t.wYear, t.wMonth,
                                 t.wDay, t.wHour, t.wMinute, t.wSecond);
                        bool ok = photo::save_png(path, px.data(), d.Width, d.Height, d.Width * 4);
                        logf("photo mode: %ux%u %s %ls", d.Width, d.Height, ok ? "saved" : "NOT saved", path);
                        const wchar_t* name = wcsrchr(path, L'\\');
                        wchar_t msg[MAX_PATH + 32];
                        swprintf(msg, MAX_PATH + 32, ok ? L"Screenshot saved: %ls" : L"Screenshot NOT saved: %ls",
                                 name ? name + 1 : path);
                        show_message(msg);
                    }
                }
            }
            st->Release();
        }
        bb->Release();
    }
    // debug (widescreen study): E2_D3D11_FRAMESTATS=1 logs what each frame contains when its kind changes, and
    // every 120 frames: T&L draws, flat 2D draws (and their x extent), XYZRHW draws with depth, partial clears
    void log_frame_stats() {
        static int on = -1;
        if (on < 0) {
            char b[8] = {};
            on = GetEnvironmentVariableA("E2_D3D11_FRAMESTATS", b, sizeof b) && b[0] == '1';
        }
        auto& s = g_render.frameStats;
        if (on) {
            static unsigned lastKind = ~0u;
            unsigned kind = (s.ffp ? 1u : 0u) | (s.rhwFlat ? 2u : 0u) | (s.rhwDepth ? 4u : 0u) | (s.partialClears ? 8u : 0u);
            if (kind != lastKind || m_frames % 120 == 0)
                logf("frame %u: %s3D %u, flat 2D %u (x %.0f..%.0f), XYZRHW with depth %u, partial clears %u", m_frames,
                     kind != lastKind ? "CHANGE " : "", s.ffp, s.rhwFlat, s.rhwFlat ? s.minX : 0.f,
                     s.rhwFlat ? s.maxX : 0.f, s.rhwDepth, s.partialClears);
            static unsigned lastCams = ~0u;
            if (kind != lastKind || s.ncams != lastCams || m_frames % 120 == 0)
                for (unsigned i = 0; i < s.ncams; ++i) {
                    auto& c = s.cams[i];
                    const uint8_t* cb = static_cast<const uint8_t*>(c.cam);
                    logf("   camera %p: %u draws, proj %.3f %.3f (w from z %.0f), viewport %.0f,%.0f %.0fx%.0f, fov %.3f, "
                         "rect %.0f..%.0f x %.0f..%.0f",
                         c.cam, c.draws, c.p0, c.p5, c.p11, c.vpX, c.vpY, c.vpW, c.vpH, *(const float*)(cb + 0x110),
                         *(const float*)(cb + 0x1c4), *(const float*)(cb + 0x1c8), *(const float*)(cb + 0x1cc),
                         *(const float*)(cb + 0x1d0));
                }
            if (kind != lastKind || m_frames % 120 == 0)
                for (unsigned i = 0; i < s.partialClears && i < 4; ++i)
                    logf("   clear rect %ld,%ld - %ld,%ld", s.clears[i].left, s.clears[i].top, s.clears[i].right,
                         s.clears[i].bottom);
            lastCams = s.ncams;
            lastKind = kind;
            if (m_wsInstalled && (kind != lastKind || m_frames % 120 == 0))
                logf("   widescreen: k %.3f, %u validate calls", ws::g_k, ws::g_validates);
        }
        widescreen_mode();
        ws::g_validates = 0;
        s = {};
    }
    // OPTIONAL widescreen: every camera gets k = frame aspect / (4/3). Menus, HUD, text and graphic novel panels are
    // placed for the 4:3 view, so they end up in the centred 4:3 area (the menu cursor with them). Widescreen=1:
    // cutscenes (the cinema bars: full-width clears at the top and bottom) stay 4:3 (k = 1, KeepAspect bars);
    // Widescreen=2: cutscenes wide too. A change needs 10 frames in a row.
    bool m_wsInstalled = false, m_wsCut = false;
    unsigned m_wsRun = 0;
    // OPTIONAL field of view: in levels (the character loop ran since the last frame) and outside cutscenes, every
    // camera but the overlay one gets tan(fov / 2) x tan(FOV / 2) / tan(35 degrees) (ws::g_fov); photo mode uses
    // the panel's value. Cutscenes are told by the cinema bars, with their own 10-frame rule (independent of
    // Widescreen=2, which only keeps them wide).
    bool m_fovReady = false, m_cutscene = false;
    pad::Pad m_pad;  // OPTIONAL XInput gamepad (gamepad.h)
    bool m_padReady = false;
    unsigned m_cutRun = 0, m_lastLevelTicks = 0;
    float m_photoFov = 0;  // degrees, 0 = take the gameplay value when photo mode starts
    float gameplay_fov() const { return options().fov > 0 ? options().fov : 70.f; }
    void fov_mode(bool barsNow) {
        m_cutRun = barsNow != m_cutscene ? m_cutRun + 1 : 0;
        if (m_cutRun >= 10) m_cutscene = barsNow, m_cutRun = 0;
        bool level = photo::g_levelTicks != m_lastLevelTicks;
        m_lastLevelTicks = photo::g_levelTicks;
        float fov = m_photo && m_photoFov > 0 ? m_photoFov : options().fov;
        float g = m_fovReady && fov > 0 && (level || m_photo) && !m_cutscene
                      ? (float)(tan(fov * 0.5 * 3.14159265358979 / 180) / tan(35 * 3.14159265358979 / 180))
                      : 1.f;
        if (g != ws::g_fov) {
            ws::g_fov = g;
            // a camera the game does not update now (the Esc menu over the paused level) would keep the old field
            // of view (user: the photo mode's FOV stayed in the menu)
            ws::refresh();
        }
    }
    void widescreen_mode() {
        if (!m_wsInstalled && !m_fovReady) return;
        auto& s = g_render.frameStats;
        float k = height ? (float)width / (float)height / (4.f / 3.f) : 1.f;
        if (k < 1.f) k = 1.f;
        bool top = false, bottom = false;
        for (unsigned i = 0; i < s.partialClears && i < 4; ++i) {
            const RECT& c = s.clears[i];
            if (c.left == 0 && c.right == (LONG)width) {
                if (c.top == 0 && c.bottom < (LONG)height / 4) top = true;
                if (c.bottom == (LONG)height && c.top > (LONG)height * 3 / 4) bottom = true;
            }
        }
        fov_mode(top && bottom);
        if (!m_wsInstalled) return;
        bool cut = top && bottom && !options().widescreenAlways;
        m_wsRun = cut != m_wsCut ? m_wsRun + 1 : 0;
        if (m_wsRun >= 10) {
            m_wsCut = cut;
            m_wsRun = 0;
            logf("widescreen: %s (frame %u)", cut ? "cutscene, 4:3" : "wide", m_frames);
        }
        float nk = m_wsCut ? 1.f : k;
        if (nk != ws::g_k) ws::g_k = nk, ws::refresh();  // the same for the widescreen factor
        g_render.wideK = ws::g_k;
    }
    // OPTIONAL exclusive fullscreen: the output switches to the game's mode (no back buffer views may exist)
    bool m_exclusive = false;
    bool m_tearing = false;  // VSync=0 in a window: the swap chain allows tearing (else capped at the refresh rate)
    unsigned m_vrrCap = 0;   // AdaptiveSync: frames capped 3 below the monitor's refresh rate (0 = none)
    unsigned m_swapBuffers = 2;
    void enter_exclusive() {
        DXGI_MODE_DESC md = {};
        md.Width = width;
        md.Height = height;
        md.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        m_swap->ResizeTarget(&md);
        HRESULT h = m_swap->SetFullscreenState(TRUE, nullptr);
        HRESULT r = SUCCEEDED(h) ? m_swap->ResizeBuffers(m_swapBuffers, 0, 0, DXGI_FORMAT_UNKNOWN,
                                                        DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH)
                                 : h;
        logf("exclusive fullscreen %ux%u: SetFullscreenState hr=0x%08lx, ResizeBuffers hr=0x%08lx", width, height, h, r);
    }
    // after a task switch DXGI leaves exclusive mode; back in front, enter it again (checked every 30 frames)
    void keep_exclusive() {
        if (!m_exclusive || !m_swap || m_frames % 30) return;
        BOOL fs = FALSE;
        if (FAILED(m_swap->GetFullscreenState(&fs, nullptr)) || fs) return;
        HWND w = hwnd();
        if (GetForegroundWindow() != w || IsIconic(w)) return;
        if (m_bbRtv) { m_bbRtv->Release(); m_bbRtv = nullptr; }
        m_ctx->OMSetRenderTargets(0, nullptr, nullptr);
        m_ctx->Flush();
        enter_exclusive();
        ID3D11Texture2D* bb = nullptr;
        if (SUCCEEDED(m_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb))) {
            m_dev->CreateRenderTargetView(bb, nullptr, &m_bbRtv);
            bb->Release();
        }
    }
    // FrameLimit: wait until the next frame's time. Sleep() has the system timer's resolution (~15.6 ms by default):
    // at 240 fps (4.2 ms a frame) it overslept unevenly (measured ~130 fps, 7.4-8.1 ms frames; the mouse felt wrong).
    // A high-resolution waitable timer (Windows 10 1803+; else timeBeginPeriod(1) + Sleep) waits until ~0.5 ms
    // before the time, the rest is a spin.
    void limit_frame() {
        unsigned fps = options().frameLimit;
        if (m_vrrCap && (!fps || m_vrrCap < fps)) fps = m_vrrCap;  // AdaptiveSync: inside the variable range
        if (!fps) return;
        static LARGE_INTEGER freq = {}, next = {};
        static HANDLE timer = nullptr;
        static bool init = false;
        if (!init) {
            init = true;
            QueryPerformanceFrequency(&freq);
            timer = CreateWaitableTimerExW(nullptr, nullptr, 0x2 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
            if (!timer) {
                typedef UINT(WINAPI * tbp_t)(UINT);
                HMODULE wm = LoadLibraryA("winmm.dll");
                tbp_t tbp = wm ? (tbp_t)GetProcAddress(wm, "timeBeginPeriod") : nullptr;
                if (tbp) tbp(1);
            }
            logf("FrameLimit %u fps: %s", fps, timer ? "high-resolution timer" : "timeBeginPeriod(1) + Sleep");
        }
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        LONGLONG step = freq.QuadPart / fps;
        if (!next.QuadPart || now.QuadPart - next.QuadPart > step) next.QuadPart = now.QuadPart;  // late: restart
        LONGLONG margin = freq.QuadPart / 2000;  // 0.5 ms spin at the end
        LONGLONG left = next.QuadPart - now.QuadPart - margin;
        if (left > 0) {
            if (timer) {
                LARGE_INTEGER due;
                due.QuadPart = -(left * 10000000 / freq.QuadPart);  // relative, 100 ns units
                if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 100);
            } else {
                DWORD ms = (DWORD)(left * 1000 / freq.QuadPart);
                if (ms) Sleep(ms);
            }
        }
        do QueryPerformanceCounter(&now);
        while (now.QuadPart < next.QuadPart);
        next.QuadPart += step;
    }
    unsigned m_rw = 0, m_rh = 0;               // the frame texture's size (game size x RenderScale)
    ID3D11RenderTargetView* m_frontRtv = nullptr;  // m_frontTex as a target (the RenderScale reduction)
    ID3D11Texture2D* m_postTex = nullptr;      // FXAA output (frame size)
    ID3D11RenderTargetView* m_postRtv = nullptr;
    ID3D11ShaderResourceView* m_postSrv = nullptr;
    ID3D11Texture2D* m_backTex = nullptr;      // getBackBuffer's reduced copy (RenderScale only)
    ID3D11RenderTargetView* m_backRtv = nullptr;
    unsigned m_textures = 0;
};
static_assert(sizeof(P_Driver) <= 0xcc, "P_Driver grew past the original P_D3D's first own field");

// ---------------------------------------------------------------------------------------------------------------
// CPU driver: the engine side that builds meshes, buffers and primitives for a driver API.
//
// MaxPayne.exe lists a driver in the start-up dialog only if a CPU driver with the same API_ID and a non-zero
// CPUDriverID exists; a level-4 (HW T&L) entry needs CPUDriverID 1 (exe 0x406a80). The original registers its
// P_D3DCPUDriver the same way (ctor 0x100015b4: P_CPUDriver(), linkCPUDriver(name, 1, 1), initialize()).
//
// BRIDGE: every factory forwards to e2mfc's reference CPU driver (P_ReferenceCPUDriver, CPUDriverID 0, API 0), so the
// engine gets working objects while our own D3D11 objects are written.

static P_CPUDriver* find_reference_cpu_driver() {
    HMODULE e2 = GetModuleHandleA("e2mfc.dll");
    typedef P_CPUDriver*(__thiscall * first_t)(void*);
    typedef P_CPUDriver*(__thiscall * next_t)(void*, P_CPUDriver*);
    auto first = (first_t)GetProcAddress(e2, "?getFirstCPUDriver@P_Device@@QBEPAVP_CPUDriver@@XZ");
    auto next = (next_t)GetProcAddress(e2, "?getNextCPUDriver@P_Device@@QBEPAVP_CPUDriver@@PAV2@@Z");
    void* dev = P_Driver::getDevice();
    if (!first || !next || !dev) return nullptr;
    P_CPUDriver* found = nullptr;
    for (P_CPUDriver* c = first(dev); c; c = next(dev, c)) {
        int id = at<int>(c, 4), api = at<int>(c, 8);  // P_CPUDriver +4 CPUDriverID, +8 API_ID, +0xc name
        const char* name = at<const char*>(c, 0xc);
        logf("  cpu driver %p: '%s' id %d api %d", (void*)c, name ? name : "", id, api);
        if (id == 0 && api == 0 && !found) found = c;
    }
    return found;
}

class P_D3D11CPUDriver : public P_CPUDriver {
public:
    P_D3D11CPUDriver() {
        linkCPUDriver("D3D11", (enum P_CPUDriver::CPUDriverID)1, (enum P_Device::API_ID)API_ID_D3D11);
        initialize();
        logf("P_D3D11CPUDriver: registered (id 1, api %u)", API_ID_D3D11);
    }
    ~P_D3D11CPUDriver() override {}

    // MaxPayne.exe picks the FIRST CPU driver whose CPUDriverID equals the registry's "CPU Driver" (exe 0x40dbb8,
    // no API check), and ours links before the original's (e2driver DLLs load in name order). So when the original
    // D3D8 driver is the one in use, every call goes to its CPU driver, as if ours were not there.
    bool supportsParticleSystems() override { return other() ? other()->supportsParticleSystems() : true; }
    // the original's P_D3DCPUDriver factories (0x1000b4c0..0x1000b600): our T&L objects (tnl.h, particles.h)
    P_DeviceDependentVirtualObject* createDeviceDependentVirtualObject(P_VirtualObject* o) override {
        if (other()) return other()->createDeviceDependentVirtualObject(o);
        return new P_D3D11VirtualObject(o);
    }
    P_DeviceDependentBaseObject* createDeviceDependentBaseObject(P_BaseObject* o) override {  // 0x1000b4e0
        return other() ? other()->createDeviceDependentBaseObject(o) : nullptr;
    }
    P_TriangleMesh* createTriangleMesh(P_VertexFormat const& f) override {
        return other() ? other()->createTriangleMesh(f) : new P_D3D11TriangleMesh(this, f);
    }
    P_SkinMesh* createSkinMesh(P_VertexFormat const& f) override {
        return other() ? other()->createSkinMesh(f) : new P_D3D11SkinMesh(this, f);
    }
    P_ParticlePrimitive* createParticlePrimitive() override {
        return other() ? other()->createParticlePrimitive() : new P_D3D11ParticlePrimitive(this);
    }
    P_LinePrimitive* createLinePrimitive() override {  // ours: STUB, draws nothing
        return other() ? other()->createLinePrimitive() : new P_D3D11LinePrimitive(this);
    }
    P_VertexBuffer* createVertexBuffer() override {
        return other() ? other()->createVertexBuffer() : new P_D3D11VertexBuffer(this);
    }
    P_TriangleBuffer* createTriangleBuffer() override {
        return other() ? other()->createTriangleBuffer() : new P_D3D11TriangleBuffer(this);
    }
    P_ParticleBuffer* createParticleBuffer() override {
        return other() ? other()->createParticleBuffer() : new P_D3D11ParticleBuffer(this);
    }
    P_LineBuffer* createLineBuffer() override {
        return other() ? other()->createLineBuffer() : new P_D3D11LineBuffer(this);
    }
    void prepareSceneDirectionalLight(P_DirectionalLight* l, int i) override {
        if (other()) other()->prepareSceneDirectionalLight(l, i); else tnl::prepare_directional(l, i);
    }
    void prepareScenePointLight(P_PointLight* l, int i) override {
        if (other()) other()->prepareScenePointLight(l, i); else tnl::prepare_point(l, i);
    }
    void prepareSceneSpotLight(P_SpotLight* l, int i) override {
        if (other()) other()->prepareSceneSpotLight(l, i); else tnl::prepare_spot(l, i);
    }

private:
    P_CPUDriver* ref() {
        if (!m_ref) {
            m_ref = find_reference_cpu_driver();
            logf("P_D3D11CPUDriver: forwarding to reference CPU driver %p", (void*)m_ref);
        }
        return m_ref;
    }
    P_CPUDriver* m_ref = nullptr;
    static P_CPUDriver* orig();
    static P_CPUDriver* other();  // the original's CPU driver when another driver than ours is initialised

public:
    static P_CPUDriver* d3d_role() { return m_D3D8CPUDriver; }
    static void set_d3d_role(P_CPUDriver* c) { m_D3D8CPUDriver = c; }
};

static P_D3D11* g_driver;
static P_D3D11CPUDriver* g_cpuDriver;

P_CPUDriver* P_D3D11OutputPrimitive::cpu() { return g_cpuDriver; }

P_CPUDriver* reference_cpu_driver() {  // particles.h
    static P_CPUDriver* r = nullptr;
    if (!r) r = find_reference_cpu_driver();
    return r;
}

static P_CPUDriver* g_prevD3DRole;
// the original driver's CPU driver (API 1, id 1); found by name in e2mfc's list
P_CPUDriver* P_D3D11CPUDriver::orig() {
    static P_CPUDriver* o = nullptr;
    if (o) return o;
    HMODULE e2 = GetModuleHandleA("e2mfc.dll");
    typedef P_CPUDriver*(__thiscall * first_t)(void*);
    typedef P_CPUDriver*(__thiscall * next_t)(void*, P_CPUDriver*);
    auto first = (first_t)GetProcAddress(e2, "?getFirstCPUDriver@P_Device@@QBEPAVP_CPUDriver@@XZ");
    auto next = (next_t)GetProcAddress(e2, "?getNextCPUDriver@P_Device@@QBEPAVP_CPUDriver@@PAV2@@Z");
    void* dev = P_Driver::getDevice();
    for (P_CPUDriver* c = first(dev); c; c = next(dev, c))
        if (at<int>(c, 8) == 1) o = c;  // API_ID 1 = D3D8
    logf("P_D3D11CPUDriver: original D3D8 CPU driver %p", (void*)o);
    return o;
}
P_CPUDriver* P_D3D11CPUDriver::other() {
    static void** init = (void**)GetProcAddress(GetModuleHandleA("e2mfc.dll"), "?m_initializedDriver@P_Driver@@0PAV1@A");
    if (!init || !*init || *init == (void*)g_driver) return nullptr;
    return orig();
}
static void cpu_take_d3d_role() {
    if (!g_cpuDriver || P_D3D11CPUDriver::d3d_role() == g_cpuDriver) return;
    g_prevD3DRole = P_D3D11CPUDriver::d3d_role();
    P_D3D11CPUDriver::set_d3d_role(g_cpuDriver);
}
static void cpu_restore_d3d_role() {
    if (g_cpuDriver && P_D3D11CPUDriver::d3d_role() == g_cpuDriver) P_D3D11CPUDriver::set_d3d_role(g_prevD3DRole);
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        open_log(inst);
        snddiag::start(inst);  // diagnostics only, off unless E2_D3D11_SNDTRACE=1
        // Registration from DllMain, as the original does; nothing here may load another DLL implicitly
        // (D3D11 and DXGI are only touched later, from DRV_init / DRV_setFullscreen).
        try {
            g_driver = new P_D3D11(0);
            g_cpuDriver = new P_D3D11CPUDriver();  // after the driver, as the original's DllMain does
        } catch (...) {
            logf("P_D3D11: registration threw; driver not available");
            g_driver = nullptr;
        }
    } else if (reason == DLL_PROCESS_DETACH) {
        logf("unloaded");
        if (g_log) fclose(g_log);
        g_log = nullptr;
    }
    return TRUE;
}
