// P_DriverCaps for the D3D11 driver: a port of the original's caps builder (driver 0x10026b30 and its helpers
// 0x1002aad0 z formats, 0x1002acd0 multisampling, 0x1002a680 render target format, 0x1002aff0 bump support,
// 0x1002b110 / 0x1002b140 cube / volume maps, 0x1002b280 + 0x1002b170 texture formats and preferred formats).
//
// The original asked D3D8: GetDeviceCaps (a D3DCAPS8, kept whole at caps +0x16c), CheckDeviceFormat,
// CheckDepthStencilMatch, CheckDeviceMultiSampleType. Here those questions go to a CapsSource:
//  - D3D11Source (normal): the D3DCAPS8 our renderer emulates (the fixed-function pipeline of render.h) with the
//    limits and format support of the D3D11 device;
//  - D3D8Source (debug, E2_D3D11_CAPS=d3d8): Windows' own d3d8.dll, to check the port: its result must equal the
//    snapshot captured from the original driver (caps_snapshot.h), byte for byte.
#pragma once
#include <windows.h>
#include <d3d11.h>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <vector>

void logf(const char* fmt, ...);

// D3DCAPS8 as 53 dwords (the indices the original reads)
namespace d3dcaps {
enum : unsigned {
    DeviceType = 0, AdapterOrdinal, Caps, Caps2, Caps3, PresentationIntervals, CursorCaps, DevCaps,
    PrimitiveMiscCaps, RasterCaps, ZCmpCaps, SrcBlendCaps, DestBlendCaps, AlphaCmpCaps, ShadeCaps, TextureCaps,
    TextureFilterCaps, CubeTextureFilterCaps, VolumeTextureFilterCaps, TextureAddressCaps, VolumeTextureAddressCaps,
    LineCaps, MaxTextureWidth, MaxTextureHeight, MaxVolumeExtent, MaxTextureRepeat, MaxTextureAspectRatio,
    MaxAnisotropy, MaxVertexW, GuardBandLeft, GuardBandTop, GuardBandRight, GuardBandBottom, ExtentsAdjust,
    StencilCaps, FVFCaps, TextureOpCaps, MaxTextureBlendStages, MaxSimultaneousTextures, VertexProcessingCaps,
    MaxActiveLights, MaxUserClipPlanes, MaxVertexBlendMatrices, MaxVertexBlendMatrixIndex, MaxPointSize,
    MaxPrimitiveCount, MaxVertexIndex, MaxStreams, MaxStreamStride, VertexShaderVersion, MaxVertexShaderConst,
    PixelShaderVersion, MaxPixelShaderValue, Count
};
}

struct CapsSource {
    virtual ~CapsSource() {}
    virtual bool caps(uint32_t c[d3dcaps::Count]) = 0;
    // CheckDeviceFormat(adapter, HAL, adapterFormat, usage, resourceType, format)
    virtual bool format(uint32_t adapterFmt, uint32_t usage, uint32_t rtype, uint32_t fmt) = 0;
    virtual bool depthMatch(uint32_t adapterFmt, uint32_t rtFmt, uint32_t dsFmt) = 0;
    virtual bool multisample(uint32_t fmt, bool windowed, uint32_t type) = 0;
};

// ---- the original's format descriptions (P_D3D::getRedMask 0x100258e0, getGreenMask 0x100259d0, getBlueMask
// 0x10025ac0, getAlphaMask 0x100257d0, getBitsPerPixel 0x100256f0, getZMask / getStencilMask) ----
namespace d3dfmt {
inline unsigned bpp(uint32_t f) {
    switch (f) {
    case 0x14: return 24;
    case 0x15: case 0x16: case 0x3e: case 0x3f: case 0x40: case 0x41: case 0x47: case 0x4b: case 0x4d: case 0x4f: return 32;
    case 0x17: case 0x18: case 0x19: case 0x1a: case 0x1d: case 0x1e: case 0x28: case 0x33: case 0x3c: case 0x3d:
    case 0x46: case 0x49: case 0x50: return 16;
    case 0x1b: case 0x1c: case 0x29: case 0x32: case 0x34: return 8;
    default: return 0;
    }
}
inline uint32_t alpha(uint32_t f) {
    switch (f) {
    case 0x34: return 0xf0;
    case 0x15: case 0x3e: case 0x3f: return 0xff000000;
    case 0x19: return 0x8000;
    case 0x1a: return 0xf000;
    case 0x1c: return 0xff;
    case 0x1d: case 0x28: case 0x33: return 0xff00;
    case 0x33545844: case 0x35545844: return 0xf000;
    default: return 0;
    }
}
inline uint32_t red(uint32_t f) {
    switch (f) {
    case 0x14: case 0x15: case 0x16: case 0x3e: case 0x3f: return 0xff0000;
    case 0x17: return 0xf800;
    case 0x18: case 0x19: return 0x7c00;
    case 0x1a: case 0x1e: return 0xf00;
    case 0x1b: case 0x1d: return 0xe0;
    case 0x3d: return 0xfc00;
    case 0x41: return 0xffe00000;
    case 0x31545844: return 0xf800;
    case 0x33545844: case 0x35545844: return 0xf00;
    default: return 0;
    }
}
inline uint32_t green(uint32_t f) {
    switch (f) {
    case 0x14: case 0x15: case 0x16: case 0x3c: case 0x3e: case 0x3f: return 0xff00;
    case 0x17: case 0x31545844: return 0x7e0;
    case 0x18: case 0x19: case 0x3d: return 0x3e0;
    case 0x1a: case 0x1e: case 0x33545844: case 0x35545844: return 0xf0;
    case 0x1b: case 0x1d: return 0x1c;
    case 0x40: return 0xffff0000;
    case 0x41: return 0x1ffc00;
    default: return 0;
    }
}
inline uint32_t blue(uint32_t f) {
    switch (f) {
    case 0x14: case 0x15: case 0x16: case 0x3c: case 0x3e: case 0x3f: return 0xff;
    case 0x17: case 0x18: case 0x19: case 0x3d: case 0x31545844: return 0x1f;
    case 0x1a: case 0x1e: case 0x33545844: case 0x35545844: return 0xf;
    case 0x1b: case 0x1d: return 3;
    case 0x40: return 0xffff;
    case 0x41: return 0x3ff;
    default: return 0;
    }
}
inline uint32_t zmask(uint32_t f) {
    switch (f) {
    case 0x47: return 0xffffffff;
    case 0x4b: case 0x4d: case 0x4f: return 0xffffff00;
    case 0x49: return 0xfffe;
    case 0x46: case 0x50: return 0xffff;
    default: return 0;
    }
}
inline uint32_t stencil(uint32_t f) {
    switch (f) {
    case 0x4b: return 0xff;
    case 0x4f: return 0xf;
    case 0x49: return 1;
    default: return 0;
    }
}
}  // namespace d3dfmt

// ---------------------------------------------------------------------------------------------------------------
// D3D8 (debug / verification): Windows' d3d8.dll, IDirect3D8 vtable 0x18 GetAdapterModeCount ... 0x34 GetDeviceCaps
struct D3D8Source : CapsSource {
    void* d3d = nullptr;
    unsigned adapter = 0;
    explicit D3D8Source(unsigned a) : adapter(a) {
        HMODULE m = LoadLibraryA("d3d8.dll");
        typedef void*(WINAPI * create_t)(UINT);
        create_t c = m ? (create_t)GetProcAddress(m, "Direct3DCreate8") : nullptr;
        d3d = c ? c(220) : nullptr;
        logf("caps: D3D8 source %p", d3d);
    }
    ~D3D8Source() override {
        if (d3d) { typedef ULONG(__stdcall * rel_t)(void*); ((rel_t)(*(void***)d3d)[2])(d3d); }
    }
    template <class F> F fn(unsigned slot) { return (F)(*(void***)d3d)[slot]; }
    bool caps(uint32_t c[d3dcaps::Count]) override {
        if (!d3d) return false;
        typedef HRESULT(__stdcall * f_t)(void*, UINT, UINT, void*);
        return fn<f_t>(0x34 / 4)(d3d, adapter, 1, c) == 0;
    }
    bool format(uint32_t af, uint32_t usage, uint32_t rtype, uint32_t f) override {
        typedef HRESULT(__stdcall * f_t)(void*, UINT, UINT, UINT, DWORD, UINT, UINT);
        return d3d && fn<f_t>(0x28 / 4)(d3d, adapter, 1, af, usage, rtype, f) == 0;
    }
    bool depthMatch(uint32_t af, uint32_t rt, uint32_t ds) override {
        typedef HRESULT(__stdcall * f_t)(void*, UINT, UINT, UINT, UINT, UINT);
        return d3d && fn<f_t>(0x30 / 4)(d3d, adapter, 1, af, rt, ds) == 0;
    }
    bool multisample(uint32_t f, bool windowed, uint32_t type) override {
        typedef HRESULT(__stdcall * f_t)(void*, UINT, UINT, UINT, BOOL, UINT);
        return d3d && fn<f_t>(0x2c / 4)(d3d, adapter, 1, f, windowed, type) == 0;
    }
};

// ---------------------------------------------------------------------------------------------------------------
// D3D11 (normal): what our renderer can do on this D3D11 device, said in D3D8's terms.
//  - device limits from the device: texture size (D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION for feature level 11),
//    MSAA sample counts from CheckMultisampleQualityLevels on the swap chain format;
//  - texture formats: e2mfc converts every texture to the format the driver picks and the driver converts it to
//    B8G8R8A8 (DRV_allocateMap / unconvertMap), so every format P_Driver::convertTexture handles is available;
//  - fixed-function capabilities: those vs_ffp / the material shader implement (8 lights, 4 blend matrices with
//    256 indices, 6 user clip planes, vertex fog, texture coordinate generation and transforms, 4 texture stages);
//    the flag words are D3D8's constants for exactly those features.
struct D3D11Source : CapsSource {
    ID3D11Device* dev = nullptr;
    explicit D3D11Source(ID3D11Device* d) : dev(d) {}
    // The D3DCAPS8 a feature level 11 GPU reports through Windows' D3D8 (captured on the RTX 4070 Ti with
    // E2_D3D11_CAPS=d3d8; the same on any FL11 hardware: D3D8 maps them from the DX9-class driver caps). With these the
    // game takes the same paths as with the original driver; what our renderer does with each:
    //  - texture formats, depth formats, multisampling: CapsSource::format / multisample below;
    //  - fixed-function T&L (8 lights, vertex fog, texture generation / transforms, 8 clip planes, vertex blending):
    //    vs_ffp. D3D8 says MaxVertexBlendMatrixIndex 0 (no indexed blending on this HAL), so the game skins with
    //    plain world matrices or on the CPU; vs_ffp does both;
    //  - 8 simultaneous textures: the material shader evaluates up to 4 working layers (longer chains are logged);
    //  - vertex / pixel shader versions 1.1 / 1.4: material shaders are not implemented (DRV_create*Shader log a
    //    stub); the game never creates one (runtime traces);
    //  - texture size from the D3D11 feature level (16384 at 11_0, as D3D8 reports).
    bool caps(uint32_t c[d3dcaps::Count]) override {
        using namespace d3dcaps;
        static const uint32_t fl11[Count] = {
            0x00000001, 0x00000000, 0x00020000, 0x200a0000, 0x00000420, 0x8000000f, 0x00000001, 0x001bbef0,  // 0..7
            0x00000ef2, 0x00f37191, 0x000000ff, 0x00001fff, 0x00001fff, 0x000000ff, 0x00084208, 0x0001ecc5,  // 8..15
            0x03030700, 0x03030300, 0x03030300, 0x0000003f, 0x0000003f, 0x0000001f, 16384, 16384,            // 16..23
            2048, 8192, 16384, 16, 0x501502f9, 0xccbebc20, 0xccbebc20, 0x4cbebc20,                          // 24..31
            0x4cbebc20, 0x00000000, 0x000000ff, 0x00180008, 0x03feffff, 8, 8, 0x0000003b,                    // 32..39
            8, 8, 4, 0, 0x46000000, 0x00ffffff, 0x00ffffff, 16,                                              // 40..47
            0xff, 0xfffe0101, 0x100, 0xffff0104, 0x477fe000};                                                // 48..52
        memcpy(c, fl11, sizeof fl11);
        unsigned tex = (dev && dev->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) ? 8192 : 16384;
        c[MaxTextureWidth] = c[MaxTextureHeight] = c[MaxTextureAspectRatio] = tex;
        return true;
    }
    bool format(uint32_t, uint32_t usage, uint32_t rtype, uint32_t f) override {
        if (usage & 2) return f == 0x4b || f == 0x4d || f == 0x50;  // depth: D24S8, D24X8, D16
        if (usage & 1) return f == 0x15 || f == 0x16;               // render target: A8R8G8B8, X8R8G8B8
        if (rtype != 3) return false;
        switch (f) {  // textures: what P_Driver::convertTexture turns into A8R8G8B8 for DRV_unconvertMap
        case 0x15: case 0x16: case 0x17: case 0x18: case 0x19: case 0x1a:
        case 0x31545844: case 0x33545844: case 0x35545844:
        case 0x3c: case 0x3e: case 0x3f: case 0x40:
            return true;
        default:
            return false;
        }
    }
    bool depthMatch(uint32_t, uint32_t, uint32_t ds) override { return ds == 0x4b || ds == 0x4d || ds == 0x50; }
    bool multisample(uint32_t, bool, uint32_t type) override {
        // without a device (the caps are built in DllMain, where creating one is not safe): the sample counts
        // every feature level 11 device has for B8G8R8A8 render targets
        if (!dev) return type == 2 || type == 4 || type == 8;
        if (type < 2 || type > 16) return false;
        UINT q = 0;
        return SUCCEEDED(dev->CheckMultisampleQualityLevels(DXGI_FORMAT_B8G8R8A8_UNORM, type, &q)) && q > 0;
    }
};

// ---------------------------------------------------------------------------------------------------------------
// The port. Needs e2mfc's P_DriverCaps / P_DisplayMode (e2mfc_draft.h included before this file).
namespace capsport {

template <class T> inline T& at(void* p, size_t off) { return *reinterpret_cast<T*>(static_cast<uint8_t*>(p) + off); }

// 0x1002b170: index of the texture format of a mode with bpp, alpha bits closest to `alpha` (any alpha > 0 when
// alpha > 0), compressed or not, of bump type `bump`; -1 if none
inline int find_format(P_DisplayMode* m, unsigned bpp, unsigned alpha, bool compressed, unsigned bump) {
    uint8_t* b = at<uint8_t*>(m, 0x38);
    uint8_t* e = at<uint8_t*>(m, 0x3c);
    int best = -1, bestd = 1000;
    if (!b) return -1;
    for (int i = 0; b + (size_t)(i + 1) * 0x2b <= e; ++i) {
        uint8_t* t = b + (size_t)i * 0x2b;
        if ((at<uint32_t>(t, 0x18) != 0) != compressed) continue;
        if (at<uint32_t>(t, 0x1c) != bump) continue;
        if (t[0x21] != bpp) continue;
        unsigned a = t[0x23];
        if (alpha > 0 && a == 0) continue;
        int d = (int)a - (int)alpha;
        if (d < 0) d = -d;
        if (d < bestd) { bestd = d; best = i; }
    }
    return best;
}
inline uint8_t alpha_of(P_DisplayMode* m, int i) { return at<uint8_t*>(m, 0x38)[(size_t)i * 0x2b + 0x23]; }
// a chain of (bpp, alpha) tries; every try but the last only counts when the format found has alpha bits
inline int pick_alpha(P_DisplayMode* m, const unsigned (*tries)[2], int n) {
    int i = -1;
    for (int k = 0; k < n; ++k) {
        i = find_format(m, tries[k][0], tries[k][1], false, 0);
        if (k == n - 1 || (i != -1 && alpha_of(m, i) != 0)) return i;
    }
    return i;
}
inline int pick_plain(P_DisplayMode* m, const unsigned* bpps, int n) {
    int i = -1;
    for (int k = 0; k < n && i == -1; ++k) i = find_format(m, bpps[k], 0, false, 0);
    return i;
}

// 0x1002b280: the texture formats the device takes for this adapter format, then the preferred ones (+0xa5..+0xaa),
// compressed ones (+0xab..+0xad) and bump ones (+0xae..+0xb6) with the support flags at +0xa1
inline void texture_formats(P_DisplayMode* m, CapsSource& s, uint32_t af) {
    static const uint32_t list[] = {0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1e, 0x1b, 0x1d, 0x31545844, 0x33545844,
                                    0x35545844, 0x3c, 0x3d, 0x3e, 0x3f, 0x40, 0x41};
    for (uint32_t f : list) {
        if (!s.format(af, 0, 3, f)) continue;
        unsigned comp = f == 0x31545844 ? 1 : f == 0x32545844 ? 2 : f == 0x33545844 ? 3 : f == 0x34545844 ? 4 : f == 0x35545844 ? 5 : 0;
        unsigned bump = f == 0x3c ? 1 : f == 0x40 ? 5 : f == 0x3f ? 4 : f == 0x41 ? 6 : f == 0x3d ? 2 : f == 0x3e ? 3 : 0;
        m->linkTextureFormat(d3dfmt::bpp(f), d3dfmt::alpha(f), d3dfmt::red(f), d3dfmt::green(f), d3dfmt::blue(f),
                             (enum P_TextureFormat::CompressionType)comp, f, (enum P_TextureFormat::BumpType)bump);
    }
    static const unsigned p16[] = {16, 24, 32, 8}, p32[] = {32, 24, 16, 8}, p8[] = {8, 16, 24, 32};
    static const unsigned a16[][2] = {{16, 4}, {24, 4}, {32, 4}, {8, 4}};
    static const unsigned a32[][2] = {{32, 8}, {24, 8}, {16, 4}, {8, 4}};
    static const unsigned a8[][2] = {{8, 4}, {16, 4}, {24, 4}, {32, 4}};
    uint8_t* mb = reinterpret_cast<uint8_t*>(m);
    mb[0xa5] = (uint8_t)pick_plain(m, p16, 4);
    mb[0xa6] = (uint8_t)pick_alpha(m, a16, 4);
    mb[0xa9] = (uint8_t)pick_plain(m, p32, 4);
    mb[0xaa] = (uint8_t)pick_alpha(m, a32, 4);
    mb[0xa7] = (uint8_t)pick_plain(m, p8, 4);
    mb[0xa8] = (uint8_t)pick_alpha(m, a8, 4);
    uint32_t& flags = at<uint32_t>(m, 0xa1);
    bool b1 = false, b2 = false, b3 = false, b4 = false, b5 = false, b6 = false;
    uint8_t* tb = at<uint8_t*>(m, 0x38);
    uint8_t* te = at<uint8_t*>(m, 0x3c);
    for (int i = 0; tb && tb + (size_t)(i + 1) * 0x2b <= te; ++i) {
        uint8_t* t = tb + (size_t)i * 0x2b;
        uint32_t comp = at<uint32_t>(t, 0x18);
        if (comp == 1) { mb[0xab] = (uint8_t)i; flags |= 0x102; continue; }
        if (comp == 3) { mb[0xac] = (uint8_t)i; flags |= 0x202; continue; }
        if (comp == 5) { mb[0xad] = (uint8_t)i; flags |= 0x402; continue; }
        if (comp != 0) continue;
        switch (at<uint32_t>(t, 0x1c)) {
        case 1: mb[0xae] = (uint8_t)i; b1 = true; break;
        case 2: mb[0xb1] = (uint8_t)i; b2 = true; break;
        case 3: mb[0xb2] = (uint8_t)i; mb[0xb3] = (uint8_t)i; b3 = true; break;
        case 4: mb[0xb4] = (uint8_t)i; mb[0xb5] = (uint8_t)i; b4 = true; break;
        case 5: mb[0xb0] = (uint8_t)i; b5 = true; break;
        case 6: mb[0xb6] = (uint8_t)i; b6 = true; break;
        default: break;
        }
    }
    // fallbacks between the bump formats, literally (0x1002ba29..0x1002bbeb; the original's branches, kept as is)
    {
        bool cl = b1, al = b1, B = b5;
        if (!cl) {
            if (al) { mb[0xae] = mb[0xaf]; flags |= 0x20; goto L8c; }
            if (!B) goto Lf0;
            mb[0xae] = mb[0xb0]; flags |= 0x20; goto L90;
        }
    L8c:
        if (al) goto Laaa;
    L90:
        if (!B) goto Lac4;
        mb[0xaf] = mb[0xb0]; flags |= 0x20;
    Laaa:
        if (B) goto Lf0;
        if (al) { mb[0xb0] = mb[0xaf]; goto Lea; }
        goto Lda;
    Lac4:
        if (!cl) goto Lf0;
        mb[0xaf] = mb[0xae]; flags |= 0x20;
    Lda:
        if (!cl) goto Lf0;
        mb[0xb0] = mb[0xae];
    Lea:
        flags |= 0x20;
    Lf0:;
    }
    {
        bool c20 = b2, c18 = b3, p4 = b3;
        if (!c20) {
            if (c18) { mb[0xb1] = mb[0xaf]; flags |= 0x40; goto L53; }
            if (p4) { mb[0xae] = mb[0xb0]; flags |= 0x40; goto L57; }
            goto Lbf;
        }
    L53:
        if (c18) goto L79;
    L57:
        if (p4) { mb[0xaf] = mb[0xb0]; flags |= 0x40; goto L79; }
        if (!c20) goto Lbf;
        mb[0xaf] = mb[0xae]; flags |= 0x40;
    La9:
        if (c20) { mb[0xb0] = mb[0xae]; flags |= 0x40; }
        goto Lbf;
    L79:
        if (!p4) {
            if (!c18) goto La9;
            mb[0xb0] = mb[0xaf]; flags |= 0x40;
        }
    Lbf:;
    }
    if (b4 || b6) {
        if (!b4) { mb[0xb4] = mb[0xb6]; mb[0xb5] = mb[0xb6]; }
        flags |= 0x80;
    }
}

// the per-mode helpers in the original's order (fullscreen modes: 0x10027970..; window mode: 0x10027c40..)
inline void setup_mode(P_DisplayMode* m, CapsSource& s, uint8_t* caps, uint32_t af, bool windowed) {
    static const uint32_t zl[] = {0x4b, 0x47, 0x4d, 0x4f, 0x50, 0x49, 0x46};
    for (uint32_t z : zl)  // 0x1002aad0 (with 0x1002a600: depth-stencil usage + match against the adapter format)
        if (s.format(af, 2, 1, z) && s.depthMatch(af, af, z)) m->linkZBufferFormat(d3dfmt::zmask(z), d3dfmt::stencil(z), z);
    m->addMultiSampleMode(P_DisplayMode::MULTISAMPLE_NONE);  // 0x1002acd0
    for (uint32_t t = 2; t <= 16; ++t)
        if (s.multisample(af, windowed, t)) m->addMultiSampleMode(t);
    static const uint32_t rl[] = {0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1e};
    for (uint32_t r : rl) {  // 0x1002a680: the first render-target texture format and its depth format
        if (!s.format(af, 1, 3, r)) continue;
        P_TextureFormat rt(d3dfmt::bpp(r), d3dfmt::alpha(r), d3dfmt::red(r), d3dfmt::green(r), d3dfmt::blue(r),
                           (enum P_TextureFormat::CompressionType)0, r, (enum P_TextureFormat::BumpType)0);
        for (uint32_t z : zl)
            if (s.format(af, 2, 1, z) && s.depthMatch(af, r, z)) {
                P_ZBufferFormat zb(d3dfmt::zmask(z), d3dfmt::stencil(z), z);
                m->setRenderTargetFormat(&rt, &zb);
                break;
            }
        break;
    }
    bool bumpFmt = s.format(af, 0, 3, 0x3c) || s.format(af, 0, 3, 0x40);  // 0x1002aff0
    bool env = bumpFmt && caps[0x1a];
    m->setBumpSupport(env, caps[0x1b] && env, false);
    m->setCubeMapSupport(caps[0x1c] != 0);    // 0x1002b110
    m->setVolumeMapSupport(caps[0x1d] != 0);  // 0x1002b140
    texture_formats(m, s, af);                // 0x1002b280
}

// 0x10026b30 without the mode enumeration (the caller adds modes): D3DCAPS8 -> P_DriverCaps. Returns false when
// the device cannot draw pre-transformed vertices (DevCaps DRAWPRIMTLVERTEX), as the original then fails.
inline bool translate(P_DriverCaps* caps, const uint32_t* c) {
    using namespace d3dcaps;
    uint8_t* p = reinterpret_cast<uint8_t*>(caps);
    memcpy(p + 0x16c, c, Count * 4);
    auto u32 = [&](size_t o) -> uint32_t& { return *reinterpret_cast<uint32_t*>(p + o); };
    auto f32 = [&](unsigned i) { float f; memcpy(&f, &c[i], 4); return f; };
    p[8] = (c[Caps2] & 0x20000) != 0;
    u32(0x50) = (int)c[MaxSimultaneousTextures] < 1 ? 1 : c[MaxSimultaneousTextures];
    u32(0x54) = (int)c[MaxTextureBlendStages] < 1 ? 1 : c[MaxTextureBlendStages];
    u32(0x4c) = (c[FVFCaps] & 0xffff) ? (c[FVFCaps] & 0xffff) : 1;
    bool usable = (c[DevCaps] & 0x400) != 0;
    uint32_t dev = c[DevCaps];
    p[0x240] = (dev & 0x4000) != 0;
    p[0x1f] = p[0x20] = (dev & 0x1000) != 0;
    p[0x241] = (dev & 0x100) != 0;
    p[0x242] = (dev & 0x200) != 0;
    p[0x243] = (dev & 0x40) != 0;
    p[0x244] = (dev & 0x80) != 0;
    if (f32(GuardBandLeft) == 0 && f32(GuardBandRight) == 0 && f32(GuardBandTop) == 0 && f32(GuardBandBottom) == 0) {
        p[0x21] = 0;
    } else {
        p[0x21] = 1;
        u32(0x24) = c[GuardBandLeft];
        u32(0x28) = c[GuardBandRight];
        u32(0x2c) = c[GuardBandTop];
        u32(0x30) = c[GuardBandBottom];
    }
    uint32_t op = c[TextureOpCaps];
    p[0x70] = (op & 0x40) != 0;
    p[0x71] = (op & 8) != 0;
    p[0x72] = (op & 2) != 0;
    p[0x73] = (op & 4) != 0;
    p[0x74] = (op & 1) != 0;
    p[0x75] = (op & 0x1000) != 0;
    p[0x1a] = (op & 0x200000) && c[MaxTextureBlendStages] > 2;
    p[0x1b] = (op & 0x400000) && c[MaxTextureBlendStages] > 2;
    uint32_t misc = c[PrimitiveMiscCaps], raster = c[RasterCaps], zc = c[ZCmpCaps], src = c[SrcBlendCaps],
             dst = c[DestBlendCaps], shade = c[ShadeCaps], tcaps = c[TextureCaps], filt = c[TextureFilterCaps],
             addr = c[TextureAddressCaps];
    if (misc & 0x10) u32(0x168) = 1;
    else if (misc & 0x40) u32(0x168) = 3;
    else if (misc & 0x20) u32(0x168) = 2;
    p[0x5a] = (raster & 0x10000) != 0;
    p[0x59] = (raster & 0x100) != 0;
    p[0x5b] = (raster & 0x100000) != 0;
    p[0x148] = 1;
    p[0x1e] = (raster & 0x40000) != 0;
    u32(0x164) = (zc & 8) ? 4 : (zc & 2) ? 2 : 0;
    if ((src & 2) && (dst & 2)) { u32(0x14c) = 2; u32(0x150) = 2; }
    if ((src & 0x100) && (dst & 1)) { u32(0x154) = 9; u32(0x158) = 1; }
    else if ((src & 1) && (dst & 4)) { u32(0x154) = 1; u32(0x158) = 3; }
    if ((src & 0x10) && (dst & 0x20)) { u32(0x15c) = 5; u32(0x160) = 6; }
    else if (src & 0x800) { u32(0x15c) = 0xc; u32(0x160) = 1; }
    p[0x5c] = p[0x5d] = p[0x5e] = 1;
    p[0x5f] = 0;
    p[0x60] = p[0x61] = 1;
    p[0x62] = p[0x63] = p[0x66] = p[0x67] = p[0x64] = p[0x65] = 0;
    if (shade & 8) {
        p[0x62] = p[0x63] = 1;
        if (op & 0x40) p[0x64] = p[0x65] = 1;
        if (op & 8) p[0x66] = p[0x67] = 1;
    }
    if (shade & 0x200) { p[0x65] = 1; p[0x68] = 1; }
    else p[0x68] = 0;
    p[0x69] = (filt & 0x4000000) && (filt & 0x400) && (filt & 0x20000);
    p[0x6a] = (filt & 0x2000000) && (filt & 0x200) && (filt & 0x20000);
    p[0x6b] = (filt & 0x2000000) && (filt & 0x200) && (filt & 0x10000);
    p[0x6c] = (filt & 0x2000000) && (filt & 0x200);
    p[0x6d] = (filt & 0x1000000) && (filt & 0x100) && (filt & 0x20000);
    p[0x6e] = (filt & 0x1000000) && (filt & 0x100) && (filt & 0x10000);
    p[0x6f] = (filt & 0x1000000) && (filt & 0x100);
    if (!p[0x69] && !p[0x6a] && !p[0x6b] && !p[0x6c] && !p[0x6d] && !p[0x6e] && !p[0x6f]) p[0x6f] = 1;
    p[0x76] = 1;
    p[0x77] = (src & 2) && (dst & 2);
    p[0x78] = ((src & 0x100) && (dst & 1)) || ((src & 1) && (dst & 4));
    p[0x7a] = p[0x79] = p[0x7b] = 0;
    if (((src & 0x10) && (dst & 0x20)) || (src & 0x800)) {
        p[0x7a] = 1;
        if (shade & 0x4000) p[0x79] = p[0x7b] = 1;
    }
    p[0x7c] = (src & 0x10) && (dst & 2);
    p[0x58] = (shade & 0x80000) && (raster & 0x80);
    p[0x7d] = (addr & 1) != 0;
    p[0x7e] = (addr & 4) != 0;
    if (raster & 0x80) p[0x19] = 1;
    p[0xf] = (tcaps & 0x400) != 0;
    p[0x1c] = (tcaps & 0x800) != 0;
    p[0x1d] = (tcaps & 0x2000) != 0;
    uint32_t vp = c[VertexProcessingCaps];
    if (vp & 8) p[9] = 1;
    if (vp & 0x10) { p[0xa] = 1; p[0xb] = 1; }
    if (vp & 0x20) p[0xc] = 1;
    if (vp & 2) p[0xd] = 1;
    if (vp & 1) p[0xe] = 1;
    if (dev & 0x1000000) p[0x18] = 1;
    u32(0x10) = c[VertexShaderVersion];
    u32(0x14) = c[MaxUserClipPlanes];
    u32(0x34) = c[MaxTextureWidth] ? c[MaxTextureWidth] : 0x100;
    u32(0x38) = c[MaxTextureHeight] ? c[MaxTextureHeight] : 0x100;
    u32(0x3c) = 8;
    u32(0x40) = 8;
    if (tcaps & 0x20) {  // SQUAREONLY
        p[0x48] = 1;
        u32(0x44) = 1;
    } else {
        p[0x48] = 0;
        u32(0x44) = c[MaxTextureAspectRatio];
        if (!u32(0x44)) u32(0x44) = u32(0x34) < u32(0x38) ? u32(0x34) : u32(0x38);
    }
    return usable;
}

}  // namespace capsport
