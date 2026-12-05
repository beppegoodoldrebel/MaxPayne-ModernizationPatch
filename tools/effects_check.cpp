// Offline check of effects.h: compiles its shaders on a WARP device, runs every effect on a test picture and the
// LUT loader on e2driver\luts. Usage: effects_check.exe [luts dir]   (build: tools\build_effects_check.bat)
#include <windows.h>
#include <d3d11.h>
#include <stdarg.h>
#include <stdio.h>
#include <algorithm>
#include "../src/e2_d3d11_driver/effects.h"
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")

void logf(const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

// effects_check.exe bokeh <out.bmp> <shape 0..3> [rotation]: one bright dot far away, out of focus (depth of field
// 1), the 96 x 96 pixels around it written as a 24-bit BMP (the bokeh's shape); env BOKEH_DOT = the dot's size
static int bokeh_test(Effects& fx, ID3D11Device* dev, ID3D11DeviceContext* ctx, int argc, char** argv)
{
    const unsigned W = 400, H = 2000;  // tall: the blur radius is 1.2% of the height (24 px here)
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = W, d.Height = H, d.MipLevels = 1, d.ArraySize = 1, d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1, d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    std::vector<uint32_t> px(W * H, 0xff080808u);
    unsigned dot = getenv("BOKEH_DOT") ? (unsigned)atoi(getenv("BOKEH_DOT")) : 2;  // the light's size in pixels
    for (unsigned y = H / 2 - dot / 2; y < H / 2 - dot / 2 + dot; ++y)
        for (unsigned x = W / 2 - dot / 2; x < W / 2 - dot / 2 + dot; ++x) px[y * W + x] = 0xffffffffu;
    D3D11_SUBRESOURCE_DATA init = {px.data(), W * 4, 0};
    ID3D11Texture2D *src = nullptr, *dst = nullptr, *st = nullptr, *dt = nullptr;
    dev->CreateTexture2D(&d, &init, &src);
    dev->CreateTexture2D(&d, nullptr, &dst);
    ID3D11ShaderResourceView *srv = nullptr, *dsrv = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    dev->CreateShaderResourceView(src, nullptr, &srv);
    dev->CreateRenderTargetView(dst, nullptr, &rtv);
    // depth: everything 40 m away (projection near 0.1, far 100); the manual focus at 2 m -> fully blurred
    const float n = 0.1f, f = 100, Q = f / (f - n);
    std::vector<uint32_t> dpx(W * H, (uint32_t)((Q - Q * n / 40.f) * 16777215.0));
    D3D11_TEXTURE2D_DESC dd = d;
    dd.Format = DXGI_FORMAT_R24G8_TYPELESS, dd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA dinit = {dpx.data(), W * 4, 0};
    dev->CreateTexture2D(&dd, &dinit, &dt);
    D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
    sv.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS, sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D, sv.Texture2D.MipLevels = 1;
    dev->CreateShaderResourceView(dt, &sv, &dsrv);
    float zp[4] = {Q, 1, -Q * n, 0};
    EffectSettings s;
    s.dof = 1, s.dofAuto = false, s.dofFocus = 2, s.dofRange = 0;
    s.bokehShape = atoi(argv[3]);
    s.bokehRotation = argc > 4 ? (float)atof(argv[4]) : 0;
    fx.apply(s, srv, rtv, W, H, 0.f, dsrv, false, zp);
    d.BindFlags = 0, d.Usage = D3D11_USAGE_STAGING, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    dev->CreateTexture2D(&d, nullptr, &st);
    ctx->CopyResource(st, dst);
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ctx->Map(st, 0, D3D11_MAP_READ, 0, &m))) return printf("map FAILED\n"), 1;
    const int S = 96;
    std::vector<uint8_t> out;
    for (int y = S - 1; y >= 0; --y)  // BMP rows bottom up
        for (int x = 0; x < S; ++x) {
            const uint8_t* p = (const uint8_t*)m.pData + (H / 2 - S / 2 + y) * m.RowPitch + (W / 2 - S / 2 + x) * 4;
            uint8_t v = p[0] * 8 > 255 ? 255 : p[0] * 8;  // brightened 8x: the spread-out dot is faint
            out.insert(out.end(), {v, v, v});
        }
    ctx->Unmap(st, 0);
    FILE* fo = fopen(argv[2], "wb");
    if (!fo) return 1;
    unsigned size = 54 + (unsigned)out.size();
    uint8_t hdr[54] = {'B', 'M'};
    memcpy(hdr + 2, &size, 4);
    hdr[10] = 54, hdr[14] = 40;
    int w = S, h = S;
    memcpy(hdr + 18, &w, 4), memcpy(hdr + 22, &h, 4);
    hdr[26] = 1, hdr[28] = 24;
    fwrite(hdr, 1, 54, fo), fwrite(out.data(), 1, out.size(), fo), fclose(fo);
    printf("bokeh shape %d written to %s\n", s.bokehShape, argv[2]);
    return 0;
}

int main(int argc, char** argv)
{
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx)))
        return printf("no WARP device\n"), 1;
    Effects fx;
    if (!fx.init(dev, ctx)) return printf("init FAILED\n"), 1;
    if (argc > 3 && !strcmp(argv[1], "bokeh")) return bokeh_test(fx, dev, ctx, argc, argv);
    const unsigned W = 320, H = 240;
    D3D11_TEXTURE2D_DESC d = {};
    d.Width = W, d.Height = H, d.MipLevels = 1, d.ArraySize = 1, d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1, d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    std::vector<uint32_t> px(W * H);
    for (unsigned y = 0; y < H; ++y)
        for (unsigned x = 0; x < W; ++x) px[y * W + x] = 0xff000000u | ((x * 255 / W) << 16) | ((y * 255 / H) << 8) | 0x40;
    D3D11_SUBRESOURCE_DATA init = {px.data(), W * 4, 0};
    ID3D11Texture2D *src = nullptr, *dst = nullptr, *st = nullptr;
    dev->CreateTexture2D(&d, &init, &src);
    dev->CreateTexture2D(&d, nullptr, &dst);
    ID3D11ShaderResourceView* srv = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    dev->CreateShaderResourceView(src, nullptr, &srv);
    dev->CreateRenderTargetView(dst, nullptr, &rtv);
    d.BindFlags = 0, d.Usage = D3D11_USAGE_STAGING, d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    dev->CreateTexture2D(&d, nullptr, &st);
    EffectSettings s;
    s.enable = true, s.contrast = 1.2f, s.saturation = 0.8f, s.temperature = 0.3f, s.bw = 0.5f, s.keepRed = true;
    s.vignette = 0.6f, s.grain = 0.3f, s.chroma = 0.5f, s.bloom = 1, s.bloomThreshold = 0.5f;
    if (argc > 1) {
        snprintf(s.lut, sizeof s.lut, "teal_orange.cube");
        fx.lut(argv[1], s.lut);
    }
    fx.apply(s, srv, rtv, W, H, 0.5f);
    fx.copy(srv, rtv, W, H);
    {  // photo mode shutter: the running mean of the gradient (weight 1) and a white picture (weight 1/2)
        std::vector<uint32_t> wpx(W * H, 0xffffffffu);
        D3D11_TEXTURE2D_DESC wd = d;
        wd.Usage = D3D11_USAGE_DEFAULT, wd.CPUAccessFlags = 0, wd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA winit = {wpx.data(), W * 4, 0};
        ID3D11Texture2D* wt = nullptr;
        ID3D11ShaderResourceView* wsrv = nullptr;
        dev->CreateTexture2D(&wd, &winit, &wt);
        dev->CreateShaderResourceView(wt, nullptr, &wsrv);
        fx.accumulate(srv, W, H, 1.f);
        ID3D11ShaderResourceView* mean = fx.accumulate(wsrv, W, H, 0.5f);
        fx.copy(mean, rtv, W, H);
        ctx->CopyResource(st, dst);
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(ctx->Map(st, 0, D3D11_MAP_READ, 0, &m))) return printf("map FAILED\n"), 1;
        const uint8_t* p = (const uint8_t*)m.pData + (H / 2) * m.RowPitch + (W / 2) * 4;  // BGRA
        uint32_t g = px[(H / 2) * W + W / 2];
        int want[3] = {(int)((g & 0xff) + 255) / 2, (int)(((g >> 8) & 0xff) + 255) / 2, (int)(((g >> 16) & 0xff) + 255) / 2};
        bool ok = abs(p[0] - want[0]) <= 2 && abs(p[1] - want[1]) <= 2 && abs(p[2] - want[2]) <= 2;
        printf("shutter mean: got %d %d %d, want %d %d %d: %s\n", p[0], p[1], p[2], want[0], want[1], want[2],
               ok ? "OK" : "WRONG");
        ctx->Unmap(st, 0);
        wsrv->Release(), wt->Release();
        if (!ok) return 1;
    }
    // depth of field on a depth ramp (near on the left, far on the right), projection near 0.1, far 100
    std::vector<uint32_t> dpx(W * H);
    const float n = 0.1f, f = 100, Q = f / (f - n);
    for (unsigned y = 0; y < H; ++y)
        for (unsigned x = 0; x < W; ++x) {
            float z = 0.5f + 40.f * x / W, d = Q - Q * n / z;
            dpx[y * W + x] = (uint32_t)(d * 16777215.0);
        }
    D3D11_TEXTURE2D_DESC dd = {};
    dd.Width = W, dd.Height = H, dd.MipLevels = 1, dd.ArraySize = 1, dd.Format = DXGI_FORMAT_R24G8_TYPELESS;
    dd.SampleDesc.Count = 1, dd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA dinit = {dpx.data(), W * 4, 0};
    ID3D11Texture2D* dt = nullptr;
    ID3D11ShaderResourceView* dsrv = nullptr;
    if (FAILED(dev->CreateTexture2D(&dd, &dinit, &dt))) return printf("depth texture FAILED\n"), 1;
    D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
    sv.Format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sv.Texture2D.MipLevels = 1;
    if (FAILED(dev->CreateShaderResourceView(dt, &sv, &dsrv))) return printf("depth view FAILED\n"), 1;
    float zp[4] = {Q, 1, -Q * n, 0};
    // without and with depth of field, on a striped picture: far right must get blurred, the centre (focus) not
    for (unsigned y = 0; y < H; ++y)
        for (unsigned x = 0; x < W; ++x) px[y * W + x] = (x / 2) % 2 ? 0xffffffffu : 0xff000000u;
    ctx->UpdateSubresource(src, 0, nullptr, px.data(), W * 4, 0);
    {  // the room reverb's measure on the depth ramp (0.5 m left .. 40.5 m right): median ~20 m, no sky
        D3D11_TEXTURE2D_DESC rd = {};
        rd.Width = 32, rd.Height = 18, rd.MipLevels = 1, rd.ArraySize = 1, rd.Format = DXGI_FORMAT_R32G32_FLOAT;
        rd.SampleDesc.Count = 1, rd.BindFlags = D3D11_BIND_RENDER_TARGET;
        ID3D11Texture2D *rt = nullptr, *rs = nullptr;
        ID3D11RenderTargetView* rv = nullptr;
        dev->CreateTexture2D(&rd, nullptr, &rt);
        dev->CreateRenderTargetView(rt, nullptr, &rv);
        rd.BindFlags = 0, rd.Usage = D3D11_USAGE_STAGING, rd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        dev->CreateTexture2D(&rd, nullptr, &rs);
        fx.measure_space(dsrv, false, zp, W, H, rv, 32, 18);
        ctx->CopyResource(rs, rt);
        D3D11_MAPPED_SUBRESOURCE mm;
        ctx->Map(rs, 0, D3D11_MAP_READ, 0, &mm);
        std::vector<float> dist;
        int sky = 0;
        for (int y = 0; y < 18; ++y)
            for (int x = 0; x < 32; ++x) {
                const float* c = (const float*)((const uint8_t*)mm.pData + y * mm.RowPitch) + x * 2;
                if (c[1] > 0.5f) ++sky;
                else dist.push_back(c[0]);
            }
        ctx->Unmap(rs, 0);
        std::sort(dist.begin(), dist.end());
        printf("room measure: %zu cells, sky %d, nearest %.1f m, median %.1f m, farthest %.1f m\n", dist.size(), sky,
               dist.empty() ? 0 : dist.front(), dist.empty() ? 0 : dist[dist.size() / 2], dist.empty() ? 0 : dist.back());
    }
    EffectSettings plain;
    auto probe = [&](const char* what) {
        ctx->CopyResource(st, dst);
        D3D11_MAPPED_SUBRESOURCE mm;
        ctx->Map(st, 0, D3D11_MAP_READ, 0, &mm);
        const uint8_t* r = (const uint8_t*)mm.pData + (H / 2) * mm.RowPitch;
        int vc = 0, vr = 0;  // stripe contrast near the centre and near the right
        for (unsigned x = W / 2 - 8; x < W / 2 + 8; ++x) vc += abs(r[x * 4] - r[(x + 1) * 4]);
        for (unsigned x = W - 24; x < W - 8; ++x) vr += abs(r[x * 4] - r[(x + 1) * 4]);
        ctx->Unmap(st, 0);
        printf("%s: stripe contrast centre %d, right %d\n", what, vc, vr);
    };
    fx.apply(plain, srv, rtv, W, H, 0.f);
    probe("no depth of field");
    plain.dof = 1;
    fx.apply(plain, srv, rtv, W, H, 0.f, dsrv, false, zp);
    probe("depth of field");
    // motion blur on the vertical stripes: across them (0 deg) they go, along them (90 deg) they stay; with the sharp
    // subject the centre (autofocus) keeps them and the far right loses them
    EffectSettings mb;
    mb.mblur = 0.5f, mb.mblurAngle = 0;
    fx.apply(mb, srv, rtv, W, H, 0.f);
    probe("motion blur 0 deg");
    mb.mblurAngle = 90;
    fx.apply(mb, srv, rtv, W, H, 0.f);
    probe("motion blur 90 deg");
    mb.mblurAngle = 0, mb.mblurSubject = true, mb.dofRange = 0.1f;
    fx.apply(mb, srv, rtv, W, H, 0.f, dsrv, false, zp);
    probe("motion blur 0 deg, sharp subject");
    EffectSettings zb;
    zb.mblurZoom = 1;
    fx.apply(zb, srv, rtv, W, H, 0.f);
    probe("zoom blur");
    // gameplay camera blur: a still camera (identity) leaves the stripes; the last frame's camera 0.05 clip units to
    // the side (8 pixels here) blurs them across
    float id[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    fx.camera_blur(srv, rtv, W, H, dsrv, false, id, 1, 20);
    probe("camera blur, still camera");
    id[12] = 0.05f;
    fx.camera_blur(srv, rtv, W, H, dsrv, false, id, 1, 20);
    probe("camera blur, camera moved sideways");
    fx.camera_blur(srv, rtv, W, H, dsrv, false, id, 1, 20, 0.5f);
    probe("camera blur, camera moved sideways, clear centre 0.5");
    fx.camera_blur(srv, rtv, W, H, dsrv, false, id, 1, 20, 0.5f, 0.f);
    probe("camera blur, clear centre 0.5, fade 0 (right fully blurred)");
    fx.camera_blur(srv, rtv, W, H, dsrv, false, id, 1, 20, 0.5f, 1.f);
    probe("camera blur, clear centre 0.5, fade 1 (right partly blurred)");
    // Max's travel as a uniform streak (MotionBlurMovementStyle speed): still camera, 0.03 uv sideways -> blurred
    // everywhere; a forward zoom -> the centre kept, the right edge blurred
    id[12] = 0;
    float side[2] = {0.03f, 0};
    fx.camera_blur(srv, rtv, W, H, dsrv, false, id, 1, 40, 0, 0.35f, side, 0);
    probe("uniform sideways streak, still camera (both blurred)");
    fx.camera_blur(srv, rtv, W, H, dsrv, false, id, 1, 40, 0, 0.35f, nullptr, 0.1f);
    probe("uniform forward zoom, still camera (centre kept, right blurred)");
    s.dof = 1, s.dofAuto = true;
    fx.apply(s, srv, rtv, W, H, 0.7f, dsrv, false, zp);
    ctx->CopyResource(st, dst);
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ctx->Map(st, 0, D3D11_MAP_READ, 0, &m))) return printf("map FAILED\n"), 1;
    const uint32_t* o = (const uint32_t*)m.pData;
    // bloom alone: a dark picture with one bright 8x8 spot; the glow at 6 / 20 / 40 pixels from it
    {
        std::vector<uint32_t> spot(W * H, 0xff101010u);
        for (unsigned y = H / 2 - 4; y < H / 2 + 4; ++y)
            for (unsigned x = W / 2 - 4; x < W / 2 + 4; ++x) spot[y * W + x] = 0xffffffffu;
        ctx->UpdateSubresource(src, 0, nullptr, spot.data(), W * 4, 0);
        for (float amount : {0.f, 1.f, 2.f})
            for (float thr : {0.7f, 0.4f}) {
                EffectSettings b;
                b.bloom = amount, b.bloomThreshold = thr;
                fx.apply(b, srv, rtv, W, H, 0.f);
                ctx->CopyResource(st, dst);
                D3D11_MAPPED_SUBRESOURCE mm;
                ctx->Map(st, 0, D3D11_MAP_READ, 0, &mm);
                const uint8_t* row = (const uint8_t*)mm.pData + (H / 2) * mm.RowPitch;
                printf("bloom %.0f threshold %.1f: red at +6 px %d, +20 px %d, +40 px %d (background 16)\n", amount, thr,
                       row[(W / 2 + 4 + 6) * 4 + 2], row[(W / 2 + 4 + 20) * 4 + 2], row[(W / 2 + 4 + 40) * 4 + 2]);
                ctx->Unmap(st, 0);
            }
    }
    printf("centre pixel in %08x out %08x, corner in %08x out %08x\n", px[H / 2 * W + W / 2],
           o[(H / 2) * (m.RowPitch / 4) + W / 2], px[0], o[0]);
    ctx->Unmap(st, 0);
    printf("OK\n");
    return 0;
}
