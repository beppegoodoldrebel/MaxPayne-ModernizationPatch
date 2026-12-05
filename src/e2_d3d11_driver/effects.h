// OPTIONAL post-processing effects (not in the original game), set in e2_d3d11.ini [Effects] or in the photo mode's
// panel. They work on the 3D scene only: the driver runs them when the first overlay draw of the frame (HUD, text,
// menus) comes, so those are drawn on top unchanged (or at the present when a frame has no overlay).
//  - bloom: bright parts (threshold) blurred through a chain of half-size textures and added back
//  - colour: brightness, contrast, saturation, temperature, tint
//  - black and white (amount), optionally keeping the reds
//  - LUT: a .cube 3D colour table from e2driver\luts, blended by an amount
//  - vignette, film grain, chromatic aberration
//  - depth of field; motion blur (streak / zoom burst, optionally the subject in focus kept sharp)
#pragma once
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

void logf(const char* fmt, ...);

struct EffectSettings {
    bool enable = true;  // effects on (they only ever show in photo mode)
    float brightness = 0, contrast = 1, saturation = 1, temperature = 0, tint = 0;
    float dof = 0, dofFocus = 5, dofRange = 0.1f;  // depth of field: blur size, manual focus distance, in-focus band
    bool dofAuto = true;                           // focus on what is at the centre of the screen
    // the depth of field's bokeh (2026-12-04, user): shape 0 circle, 1 pentagon, 2 hexagon, 3 octagon; rotation in
    // degrees
    int bokehShape = 0;
    float bokehRotation = 0;
    float bw = 0;
    bool keepRed = false;
    char lut[128] = "";
    float lutAmount = 1;
    float vignette = 0, vignetteSize = 0.55f;
    float grain = 0, chroma = 0;
    float bloom = 0, bloomThreshold = 0.7f, bloomRadius = 1;
    // motion blur (a look, not measured movement: the photo mode's frame is still): a streak of mblur (0..1, up to 8%
    // of the screen height) along mblurAngle (degrees, 0 = horizontal), a zoom burst from the centre (0..1), and the
    // subject (what the depth of field focuses on, within its in-focus range) kept sharp: a panning shot
    float mblur = 0, mblurAngle = 0, mblurZoom = 0;
    bool mblurSubject = false;
    // photo mode, not an effect but saved with the panel: bullets in flight stay drawn (the driver holds the bullet-time
    // speed while the game is paused; driver.cpp photo_keys)
    bool bullets = true;
    // photo mode shutter speed (2026-12-05, user): the moving objects drawn in their poses over the last shutter time
    // of game time and the pictures averaged, as a long exposure. Index into kShutters (0 = off, a sharp instant)
    int shutter = 0;
    // what the camera holds still during the exposure (user, 2026-12-05): 0 the scene (moving things streak), 1 Max
    // (a panning shot: he stays sharp, the rest streaks with his movement)
    int shutterFollow = 0;
    static const char* const* follow_names() {
        static const char* const n[2] = {"Scene", "Max"};
        return n;
    }
    static constexpr int kShutterCount = 9;
    static const char* const* shutter_names() {
        static const char* const n[kShutterCount] = {"Off", "1/250 s", "1/125 s", "1/60 s", "1/30 s",
                                                     "1/15 s", "1/8 s", "1/4 s", "1/2 s"};
        return n;
    }
    static float shutter_seconds(int i) {
        static const float s[kShutterCount] = {0, 1 / 250.f, 1 / 125.f, 1 / 60.f, 1 / 30.f, 1 / 15.f, 1 / 8.f, 0.25f, 0.5f};
        return s[i < 0 || i >= kShutterCount ? 0 : i];
    }

    static float num(const char* path, const char* key, float def)
    {
        char b[32], d[32];
        snprintf(d, sizeof d, "%g", def);
        GetPrivateProfileStringA("Effects", key, d, b, sizeof b, path);
        return (float)atof(b);
    }
    static void put(const char* path, const char* key, float v)
    {
        char b[32];
        snprintf(b, sizeof b, "%g", v);
        WritePrivateProfileStringA("Effects", key, b, path);
    }
    void load(const char* path)
    {
        enable = num(path, "Enable", 1) != 0;
        dof = num(path, "DOF", 0);
        dofAuto = num(path, "DOFAutofocus", 1) != 0;
        dofFocus = num(path, "DOFFocus", 5);
        dofRange = num(path, "DOFRange", 0.1f);
        bokehShape = (int)num(path, "BokehShape", 0);
        bokehRotation = num(path, "BokehRotation", 0);
        brightness = num(path, "Brightness", 0);
        contrast = num(path, "Contrast", 1);
        saturation = num(path, "Saturation", 1);
        temperature = num(path, "Temperature", 0);
        tint = num(path, "Tint", 0);
        bw = num(path, "BlackAndWhite", 0);
        keepRed = num(path, "KeepRed", 0) != 0;
        GetPrivateProfileStringA("Effects", "LUT", "", lut, sizeof lut, path);
        lutAmount = num(path, "LUTAmount", 1);
        vignette = num(path, "Vignette", 0);
        vignetteSize = num(path, "VignetteSize", 0.55f);
        grain = num(path, "Grain", 0);
        chroma = num(path, "ChromaticAberration", 0);
        bloom = num(path, "Bloom", 0);
        bloomThreshold = num(path, "BloomThreshold", 0.7f);
        bloomRadius = num(path, "BloomRadius", 1);
        mblur = num(path, "MotionBlur", 0);
        mblurAngle = num(path, "MotionBlurAngle", 0);
        mblurZoom = num(path, "ZoomBlur", 0);
        mblurSubject = num(path, "MotionBlurSharpSubject", 0) != 0;
        bullets = num(path, "Bullets", 1) != 0;
        float sh = num(path, "Shutter", 0);  // seconds of game time: the nearest choice
        shutter = 0;
        float best = 1e9f;
        for (int i = 1; sh > 0 && i < kShutterCount; ++i)
            if (float d = fabsf(logf(sh / shutter_seconds(i))); d < best) best = d, shutter = i;
        shutterFollow = num(path, "ShutterFollow", 0) != 0;
    }
    void save(const char* path) const
    {
        put(path, "Enable", enable);
        put(path, "DOF", dof);
        put(path, "DOFAutofocus", dofAuto);
        put(path, "DOFFocus", dofFocus);
        put(path, "DOFRange", dofRange);
        put(path, "BokehShape", (float)bokehShape);
        put(path, "BokehRotation", bokehRotation);
        put(path, "Brightness", brightness);
        put(path, "Contrast", contrast);
        put(path, "Saturation", saturation);
        put(path, "Temperature", temperature);
        put(path, "Tint", tint);
        put(path, "BlackAndWhite", bw);
        put(path, "KeepRed", keepRed);
        WritePrivateProfileStringA("Effects", "LUT", lut, path);
        put(path, "LUTAmount", lutAmount);
        put(path, "Vignette", vignette);
        put(path, "VignetteSize", vignetteSize);
        put(path, "Grain", grain);
        put(path, "ChromaticAberration", chroma);
        put(path, "Bloom", bloom);
        put(path, "BloomThreshold", bloomThreshold);
        put(path, "BloomRadius", bloomRadius);
        put(path, "MotionBlur", mblur);
        put(path, "MotionBlurAngle", mblurAngle);
        put(path, "ZoomBlur", mblurZoom);
        put(path, "MotionBlurSharpSubject", mblurSubject);
        put(path, "Bullets", bullets);
        put(path, "Shutter", shutter_seconds(shutter));
        put(path, "ShutterFollow", (float)shutterFollow);
    }
    bool motion_blur() const { return mblur > 0 || mblurZoom > 0; }
    bool needs_depth() const { return dof > 0 || (mblurSubject && motion_blur()); }
};

class Effects {
public:
    bool init(ID3D11Device* d, ID3D11DeviceContext* c)
    {
        dev = d, ctx = c;
        static const char* src = R"(
Texture2D scene : register(t0); Texture2D bloomTex : register(t1); Texture3D lut : register(t2);
SamplerState lin : register(s0);
cbuffer P : register(b0) {
    float brightness, contrast, saturation, bw;
    float temperature, tint, keepRed, lutAmount;
    float vignette, vignetteSize, grain, chroma;
    float bloom, threshold, radius, time;
    float2 texel; float aspect, lutSize;
    float4 zp;  // projection entries 10, 11, 14, 15: depth buffer -> camera distance
    float dofAmount, dofFocus, dofRange, dofAuto;
    float2 screen; float maxR, accW;  // accW: the shutter's running mean, the weight of the new picture
    float2 mbDir; float mbZoom, mbSubject;  // motion blur: streak (uv), zoom (scale), 1 = the subject stays sharp
    row_major float4x4 reproj;  // camera blur: this frame's clip space -> the last frame's
    float cbScale, cbMax, cbFade, cbCenter;  // camera blur: movement x scale (the shutter), longest streak (pixels),
                                             // the fade from the clear area to full blur (0 short .. 1 to the corners),
                                             // the clear area around the crosshair (0 none .. 1 large)
    float2 cbUni; float cbZoom, pad3;  // camera blur, Max's travel as a uniform streak: sideways (uv) and a zoom from
                                       // the centre (scale), the same at any depth
    float bkBlades, bkRot, pad4, pad5;  // depth of field's bokeh: 0 circle / 5 6 8 blades, rotation (rad)
};
struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
// depth of field: the game's depth (a copy; multisampled: sample 0), as camera distance
#ifdef MSAA
Texture2DMS<float> depthMS : register(t3);
float rawZ(int2 p) { return depthMS.Load(p, 0); }
#else
Texture2D<float> depthT : register(t3);
float rawZ(int2 p) { return depthT.Load(int3(p, 0)); }
#endif
float linZ(int2 p) {
    float d = rawZ(clamp(p, int2(0, 0), int2(screen) - 1));
    float den = d * zp.y - zp.x;
    return min(abs((zp.z - d * zp.w) / (abs(den) < 1e-7 ? 1e-7 : den)), 1e6);
}
// 0 sharp .. 1 fully blurred: the distance from the focus, relative to it, beyond the in-focus band
float coc(float z, float f) { return saturate((abs(z - f) / max(f, 1e-3) - dofRange) * 2); }
float focusZ() {
    if (dofAuto <= 0) return dofFocus;
    int2 c = int2(screen * 0.5);  // what is at the centre (5 points)
    int o = int(screen.y * 0.01);
    return (linZ(c) + linZ(c + int2(o, 0)) + linZ(c - int2(o, 0)) + linZ(c + int2(0, o)) + linZ(c - int2(0, o))) * 0.2;
}
float hash(float2 p) { return frac(sin(dot(p, float2(12.9898, 78.233))) * 43758.5453); }
// motion blur: 40 taps along the streak and / or towards the centre (jittered per pixel: no visible steps); with the
// subject kept sharp, a pixel's blur is scaled by how far it is from the focus (the depth of field's 0..1)
float4 mblur(V i) : SV_Target {
    float m = mbSubject > 0 ? coc(linZ(int2(i.pos.xy)), focusZ()) : 1;
    float2 d = mbDir * m;
    float zm = mbZoom * m;
    if (dot(d, d) + zm * zm < 1e-10) return float4(scene.SampleLevel(lin, i.uv, 0).rgb, 1);
    float j = hash(i.pos.xy) - 0.5;
    float3 sum = 0;
    [loop] for (int k = 0; k < 40; ++k) {
        float t = (k + 0.5 + j) / 40.0 - 0.5;
        sum += scene.SampleLevel(lin, i.uv + d * t + (i.uv - 0.5) * zm * t, 0).rgb;
    }
    return float4(sum / 40, 1);
}
// gameplay camera blur: where this pixel's point was on the last frame (its depth, reprojected with the two cameras),
// the screen movement scaled to the shutter, 24 jittered taps along it
float4 cblur(V i) : SV_Target {
    float3 c0 = scene.SampleLevel(lin, i.uv, 0).rgb;
    float4 q = mul(float4(i.uv.x * 2 - 1, 1 - i.uv.y * 2, rawZ(int2(i.pos.xy)), 1), reproj);
    if (q.w <= 1e-6) return float4(c0, 1);
    float2 prev = float2(q.x / q.w * 0.5 + 0.5, 0.5 - q.y / q.w * 0.5);
    float2 vp = (i.uv - prev) * screen * cbScale;  // pixels
    vp += (cbUni + (i.uv - 0.5) * cbZoom) * screen;  // Max's travel, uniform (MotionBlurMovementStyle speed)
    if (cbCenter > 0) {  // around the crosshair (the screen's centre) almost none, growing towards the sides
        float2 a = float2(screen.x / screen.y, 1);
        float r = length((i.uv - 0.5) * a);
        float r0 = 0.04 + 0.22 * cbCenter;
        // the fade's width: 0.05 (a sharp edge) .. all the way to the screen's corners (full blur only there)
        float w = lerp(0.05, max(length(a * 0.5) - r0, 0.05), cbFade);
        vp *= smoothstep(r0, r0 + w, r);
    }
    float len = length(vp);
    if (len < 0.5) return float4(c0, 1);
    if (len > cbMax) vp *= cbMax / len;
    float2 v = vp / screen;
    float j = hash(i.pos.xy) - 0.5;
    float3 sum = 0;
    // taps: 24 for short streaks, up to 128 for long ones (about one every 4 pixels: no grain)
    int taps = (int)clamp(min(len, cbMax) / 4, 24, 128);
    [loop] for (int k = 0; k < taps; ++k) sum += scene.SampleLevel(lin, i.uv + v * ((k + 0.5 + j) / taps - 0.5), 0).rgb;
    return float4(sum / taps, 1);
}
// OPTIONAL room reverb (sndmfc): the visible space on a small grid, one cell per output pixel: x = the distance at
// the cell's centre (metres, at most 100), y = 1 where nothing was drawn (the depth at its clear value: sky)
float4 space(V i) : SV_Target {
    int2 p = clamp(int2(i.uv * screen), int2(0, 0), int2(screen) - 1);
    float raw = rawZ(p);
    bool sky = raw >= 0.99999;
    return float4(sky ? 100 : min(linZ(p), 100), sky ? 1 : 0, 0, 1);
}
// the bokeh's aperture (2026-12-04, user): u = the sample's place from the centre (0) to the shape's edge (1) along
// angle a; the offset in units of the blur radius. bkBlades 0 = a circle, else a polygon of that many blades turned
// by bkRot. (Anamorphic, ring, cat's eye and highlights were tried and taken out again: the user keeps the shape.)
float2 aperture(float u, float a) {
    float k = 1;
    if (bkBlades > 2) {
        float seg = 6.2831853 / bkBlades, t = a - bkRot;
        float m = t - seg * floor(t / seg);
        k = cos(seg * 0.5) / cos(m - seg * 0.5);  // the polygon's edge along this angle (1 at its corners)
    }
    return float2(cos(a), sin(a)) * u * k;
}
float4 dof(V i) : SV_Target {
    int2 p = int2(i.pos.xy);
    float f = focusZ();
    float z0 = linZ(p), c0 = coc(z0, f);
    float3 sum = scene.Sample(lin, i.uv).rgb;
    float wsum = 1;
    // gather over the aperture (golden-angle spiral, 80 samples): a sample counts when its own blur reaches this
    // pixel; samples behind this pixel are limited by this pixel's blur (sharp things in front keep their edges).
    // The spiral is turned per pixel (and its radii jittered) and the samples read the picture between pixels
    // (bilinear): else a small bright point showed as the 80 samples' dots instead of a filled shape (offline test)
    float jr = hash(float2(p)) * 6.2831853, ju = hash(float2(p) + 17.3);
    [loop] for (int k = 1; k < 80; ++k) {
        float u = sqrt(saturate((k - 0.5 + ju) / 79.0)), a = k * 2.39996 + jr;
        float2 o = aperture(u, a);
        // within a pixel of the centre: the pixel itself (bilinear there softened what is in focus)
        float2 qf = float2(p) + 0.5 + (length(o) * maxR < 1 ? 0 : o * maxR);
        int2 q = int2(qf);
        float zt = linZ(q), ct = coc(zt, f);
        float reach = (zt < z0 ? ct : min(ct, c0)) * maxR;
        float w = saturate(reach - u * maxR + 1);
        sum += scene.SampleLevel(lin, qf / screen, 0).rgb * w;
        wsum += w;
    }
    return float4(sum / wsum, 1);
}
V vs(uint id : SV_VertexID) {
    V o; o.uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1); return o;
}
float luma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }
// bloom: the bright part of the scene (soft knee)
float4 bright(V i) : SV_Target {
    float3 c = scene.Sample(lin, i.uv).rgb;
    float l = max(c.r, max(c.g, c.b));
    float k = saturate((l - threshold) / max(1 - threshold, 1e-3));
    return float4(c * k * k, 1);
}
// 4 bilinear taps = a 4x4 box
float4 down(V i) : SV_Target {
    float2 o = texel;
    float3 c = scene.Sample(lin, i.uv + float2(-o.x, -o.y)).rgb + scene.Sample(lin, i.uv + float2(o.x, -o.y)).rgb +
               scene.Sample(lin, i.uv + float2(-o.x, o.y)).rgb + scene.Sample(lin, i.uv + float2(o.x, o.y)).rgb;
    return float4(c * 0.25, 1);
}
// 3x3 tent, added to the bigger level (additive blend)
float4 up(V i) : SV_Target {
    float2 o = texel * radius;
    float3 c = scene.Sample(lin, i.uv).rgb * 4;
    c += (scene.Sample(lin, i.uv + float2(o.x, 0)).rgb + scene.Sample(lin, i.uv - float2(o.x, 0)).rgb +
          scene.Sample(lin, i.uv + float2(0, o.y)).rgb + scene.Sample(lin, i.uv - float2(0, o.y)).rgb) * 2;
    c += scene.Sample(lin, i.uv + o).rgb + scene.Sample(lin, i.uv - o).rgb +
         scene.Sample(lin, i.uv + float2(o.x, -o.y)).rgb + scene.Sample(lin, i.uv + float2(-o.x, o.y)).rgb;
    return float4(c / 16, 1);
}
float4 grade(V i) : SV_Target {
    float2 uv = i.uv;
    float3 c;
    if (chroma > 0) {  // chromatic aberration: red and blue pulled apart towards the edges
        float2 d = (uv - 0.5) * chroma * 0.02;
        c = float3(scene.Sample(lin, uv + d).r, scene.Sample(lin, uv).g, scene.Sample(lin, uv - d).b);
    } else
        c = scene.Sample(lin, uv).rgb;
    if (bloom > 0) c += bloomTex.Sample(lin, uv).rgb * bloom;
    c += brightness * 0.25;
    c = (c - 0.5) * contrast + 0.5;
    c += float3(temperature, 0, -temperature) * 0.08 + float3(0, tint, 0) * 0.08;
    c = max(c, 0);
    float l = luma(c);
    c = lerp(l.xxx, c, saturation);
    if (bw > 0) {
        float red = keepRed > 0 ? saturate((c.r - max(c.g, c.b)) * 4 - 0.15) : 0;
        c = lerp(c, lerp(luma(c).xxx, c, red), bw);
    }
    if (lutSize > 0 && lutAmount > 0) {
        float3 lc = lut.SampleLevel(lin, saturate(c) * ((lutSize - 1) / lutSize) + 0.5 / lutSize, 0).rgb;
        c = lerp(c, lc, lutAmount);
    }
    if (vignette > 0) {
        float2 d = (uv - 0.5) * float2(aspect, 1);
        float v = smoothstep(vignetteSize + 0.45, vignetteSize - 0.25, length(d) * 1.2);
        c *= lerp(1, v, vignette);
    }
    if (grain > 0) {
        float n = hash(uv * 1000 + frac(time) * 100) - 0.5;
        c += n * grain * 0.2 * (1 - luma(saturate(c)) * 0.5);
    }
    return float4(saturate(c), 1);
}
float4 copy(V i) : SV_Target { return float4(scene.Sample(lin, i.uv).rgb, 1); }
// photo mode shutter: the running mean of the pictures (t1, float) and the new one (t0)
float4 accum(V i) : SV_Target {
    int3 p = int3(i.pos.xy, 0);
    return float4(lerp(bloomTex.Load(p).rgb, scene.Load(p).rgb, accW), 1);
}
)";
        auto ps = [&](const char* entry, ID3D11PixelShader** out, bool msaa = false) {
            ID3DBlob *b = nullptr, *e = nullptr;
            D3D_SHADER_MACRO defs[] = {{"MSAA", "1"}, {nullptr, nullptr}};
            if (FAILED(D3DCompile(src, strlen(src), "effects", msaa ? defs : nullptr, nullptr, entry, "ps_5_0", 0, 0, &b, &e))) {
                logf("effects: %s: %s", entry, e ? (const char*)e->GetBufferPointer() : "?");
                if (e) e->Release();
                return false;
            }
            dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, out);
            b->Release();
            return true;
        };
        ID3DBlob *vb = nullptr, *ve = nullptr;
        if (FAILED(D3DCompile(src, strlen(src), "effects", nullptr, nullptr, "vs", "vs_4_0", 0, 0, &vb, &ve))) {
            logf("effects: vs: %s", ve ? (const char*)ve->GetBufferPointer() : "?");
            return false;
        }
        dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &m_vs);
        vb->Release();
        if (!ps("bright", &m_bright) || !ps("down", &m_down) || !ps("up", &m_up) || !ps("grade", &m_grade) ||
            !ps("copy", &m_copy) || !ps("dof", &m_dof) || !ps("dof", &m_dofMS, true) || !ps("mblur", &m_mb) ||
            !ps("mblur", &m_mbMS, true) || !ps("cblur", &m_cb2) || !ps("cblur", &m_cb2MS, true) ||
            !ps("space", &m_space) || !ps("space", &m_spaceMS, true) || !ps("accum", &m_accum))
            return false;
        D3D11_BUFFER_DESC cb = {sizeof(Params), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        dev->CreateBuffer(&cb, nullptr, &m_cb);
        D3D11_SAMPLER_DESC sd = {};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        dev->CreateSamplerState(&sd, &m_lin);
        D3D11_BLEND_DESC bd = {};
        bd.RenderTarget[0].BlendEnable = TRUE;
        bd.RenderTarget[0].SrcBlend = bd.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
        bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
        bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        dev->CreateBlendState(&bd, &m_add);
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        dev->CreateRasterizerState(&rd, &m_rs);
        D3D11_DEPTH_STENCIL_DESC dd = {};
        dev->CreateDepthStencilState(&dd, &m_ds);
        return ok = true;
    }
    void release_targets()
    {
        for (auto& l : m_levels) {
            if (l.rtv) l.rtv->Release();
            if (l.srv) l.srv->Release();
            if (l.tex) l.tex->Release();
        }
        m_levels.clear();
        for (Level* l : {&m_dofOut, &m_mbOut, &m_acc[0], &m_acc[1]}) {
            if (l->rtv) l->rtv->Release();
            if (l->srv) l->srv->Release();
            if (l->tex) l->tex->Release();
            *l = Level();
        }
        m_w = m_h = 0;
    }
    // the bloom chain for a w x h scene: up to 6 half-size levels
    void targets(unsigned w, unsigned h)
    {
        if (w == m_w && h == m_h) return;
        release_targets();
        m_w = w, m_h = h;
        // the depth of field's and the motion blur's outputs, the shutter's running mean (float: 64 pictures averaged
        // without banding), the scene's size
        for (Level* l : {&m_dofOut, &m_mbOut, &m_acc[0], &m_acc[1]}) {
            D3D11_TEXTURE2D_DESC d = {};
            d.Width = w, d.Height = h, d.MipLevels = 1, d.ArraySize = 1;
            d.Format = l == &m_acc[0] || l == &m_acc[1] ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
            d.SampleDesc.Count = 1;
            d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            if (SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &l->tex))) {
                dev->CreateRenderTargetView(l->tex, nullptr, &l->rtv);
                dev->CreateShaderResourceView(l->tex, nullptr, &l->srv);
                l->w = w, l->h = h;
            }
        }
        for (unsigned i = 0, lw = w / 2, lh = h / 2; i < 6 && lw >= 8 && lh >= 8; ++i, lw /= 2, lh /= 2) {
            Level l;
            l.w = lw, l.h = lh;
            D3D11_TEXTURE2D_DESC d = {};
            d.Width = lw, d.Height = lh, d.MipLevels = 1, d.ArraySize = 1;
            d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;  // bloom sums over 1
            d.SampleDesc.Count = 1;
            d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(dev->CreateTexture2D(&d, nullptr, &l.tex))) break;
            dev->CreateRenderTargetView(l.tex, nullptr, &l.rtv);
            dev->CreateShaderResourceView(l.tex, nullptr, &l.srv);
            m_levels.push_back(l);
        }
    }
    // e2driver\luts\<name>: a .cube file (LUT_3D_SIZE n, then n^3 lines "r g b", red fastest)
    void lut(const char* dir, const char* name)
    {
        if (m_lutName == name) return;
        m_lutName = name;
        if (m_lutSrv) m_lutSrv->Release(), m_lutSrv = nullptr;
        m_lutSize = 0;
        if (!name[0]) return;
        std::string path = std::string(dir) + "\\" + name;
        FILE* f = fopen(path.c_str(), "r");
        if (!f) return logf("effects: LUT %s not found", path.c_str());
        char line[256];
        int n = 0;
        std::vector<float> rgba;
        while (fgets(line, sizeof line, f)) {
            if (sscanf(line, "LUT_3D_SIZE %d", &n) == 1) continue;
            float r, g, b;
            if (n > 0 && sscanf(line, "%f %f %f", &r, &g, &b) == 3) rgba.insert(rgba.end(), {r, g, b, 1});
        }
        fclose(f);
        if (n < 2 || n > 128 || rgba.size() != (size_t)n * n * n * 4) return logf("effects: LUT %s unreadable", path.c_str());
        D3D11_TEXTURE3D_DESC d = {};
        d.Width = d.Height = d.Depth = (UINT)n;
        d.MipLevels = 1;
        d.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA s = {rgba.data(), (UINT)n * 16, (UINT)(n * n * 16)};
        ID3D11Texture3D* t = nullptr;
        if (SUCCEEDED(dev->CreateTexture3D(&d, &s, &t))) {
            dev->CreateShaderResourceView(t, nullptr, &m_lutSrv);
            t->Release();
            m_lutSize = (float)n;
            logf("effects: LUT %s (%d^3)", name, n);
        }
    }
    // the scene (src, w x h) through the effects into dst (same size). depth: the game's depth (R24 view; msaa: a
    // multisampled one) and zp = projection entries 10, 11, 14, 15, for the depth of field (none: no depth of field)
    void apply(const EffectSettings& s, ID3D11ShaderResourceView* src, ID3D11RenderTargetView* dst, unsigned w, unsigned h,
               float time, ID3D11ShaderResourceView* depth = nullptr, bool msaa = false, const float* zp = nullptr)
    {
        if (!ok) return;
        targets(w, h);
        Params p = {};
        p.screen[0] = (float)w, p.screen[1] = (float)h;
        bool haveDepth = depth && zp;
        if (haveDepth) {  // the focus: the depth of field's, also the motion blur's sharp subject
            p.zp[0] = zp[0], p.zp[1] = zp[1], p.zp[2] = zp[2], p.zp[3] = zp[3];
            p.dofFocus = s.dofFocus, p.dofRange = s.dofRange, p.dofAuto = s.dofAuto ? 1.f : 0.f;
        }
        if (s.dof > 0 && haveDepth && m_dofOut.rtv) {
            p.dofAmount = s.dof;
            static const float blades[4] = {0, 5, 6, 8};
            p.bkBlades = blades[s.bokehShape < 0 || s.bokehShape > 3 ? 0 : s.bokehShape];
            p.bkRot = s.bokehRotation * 3.14159265f / 180;
            p.maxR = s.dof * h * 0.012f;  // up to ~17 pixels at 1440 lines
            common();
            ctx->PSSetShaderResources(3, 1, &depth);
            pass(msaa ? m_dofMS : m_dof, src, m_dofOut, p, nullptr);
            ID3D11ShaderResourceView* none = nullptr;
            ctx->PSSetShaderResources(3, 1, &none);
            src = m_dofOut.srv;  // the rest works on the blurred scene
        }
        if (s.motion_blur() && m_mbOut.rtv) {
            float a = s.mblurAngle * 3.14159265f / 180, len = s.mblur * 0.08f;  // of the screen height
            p.mbDir[0] = cosf(a) * len * h / w, p.mbDir[1] = -sinf(a) * len;
            p.mbZoom = s.mblurZoom * 0.25f;
            p.mbSubject = s.mblurSubject && haveDepth ? 1.f : 0.f;
            common();
            if (p.mbSubject > 0) ctx->PSSetShaderResources(3, 1, &depth);
            pass(msaa && p.mbSubject > 0 ? m_mbMS : m_mb, src, m_mbOut, p, nullptr);
            ID3D11ShaderResourceView* none = nullptr;
            ctx->PSSetShaderResources(3, 1, &none);
            src = m_mbOut.srv;
        }
        p.brightness = s.brightness, p.contrast = s.contrast, p.saturation = s.saturation, p.bw = s.bw;
        p.temperature = s.temperature, p.tint = s.tint, p.keepRed = s.keepRed ? 1.f : 0.f, p.lutAmount = s.lutAmount;
        p.vignette = s.vignette, p.vignetteSize = s.vignetteSize, p.grain = s.grain, p.chroma = s.chroma;
        p.bloom = m_levels.empty() ? 0 : s.bloom, p.threshold = s.bloomThreshold, p.radius = s.bloomRadius, p.time = time;
        p.aspect = (float)w / (float)h;
        p.lutSize = m_lutSrv ? m_lutSize : 0;
        common();
        if (p.bloom > 0) {
            // bright pass into level 0, down the chain, then up again adding each level into the bigger one
            pass(m_bright, src, m_levels[0], p, nullptr);
            for (size_t i = 1; i < m_levels.size(); ++i) {
                p.texel[0] = 0.5f / m_levels[i - 1].w, p.texel[1] = 0.5f / m_levels[i - 1].h;
                pass(m_down, m_levels[i - 1].srv, m_levels[i], p, nullptr);
            }
            for (size_t i = m_levels.size() - 1; i > 0; --i) {
                p.texel[0] = 1.f / m_levels[i].w, p.texel[1] = 1.f / m_levels[i].h;
                pass(m_up, m_levels[i].srv, m_levels[i - 1], p, m_add);
            }
        }
        Level out = {};
        out.rtv = dst, out.w = w, out.h = h;
        // the last bloom pass rendered into level 0: unbind it first, else binding it as an input is silently refused
        // (D3D11 hazard rule) and the bloom never reached the picture (fixed 2026-11-30, effects_check)
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        ID3D11ShaderResourceView* extra[2] = {p.bloom > 0 ? m_levels[0].srv : nullptr, m_lutSrv};
        ctx->PSSetShaderResources(1, 2, extra);
        pass(m_grade, src, out, p, nullptr);
        ID3D11ShaderResourceView* none[3] = {};
        ctx->PSSetShaderResources(0, 3, none);
    }
    // gameplay camera blur: src (the scene) into dst (same size, not multisampled). reproj (row vectors): this frame's
    // clip space -> the last frame's; scale: the screen movement's share that is blurred (shutter / frame time);
    // maxPx: the longest streak; center: the clear area around the crosshair (0 none .. 1 large)
    void camera_blur(ID3D11ShaderResourceView* src, ID3D11RenderTargetView* dst, unsigned w, unsigned h,
                     ID3D11ShaderResourceView* depth, bool msaa, const float* reproj, float scale, float maxPx,
                     float center = 0, float fade = 0.35f, const float* uni = nullptr, float zoom = 0)
    {
        if (!ok || !depth) return;
        Params p = {};
        p.screen[0] = (float)w, p.screen[1] = (float)h;
        memcpy(p.reproj, reproj, sizeof p.reproj);
        p.cbScale = scale, p.cbMax = maxPx, p.cbCenter = center, p.cbFade = fade;
        if (uni) p.cbUni[0] = uni[0], p.cbUni[1] = uni[1];
        p.cbZoom = zoom;
        common();
        Level out = {};
        out.rtv = dst, out.w = w, out.h = h;
        ctx->PSSetShaderResources(3, 1, &depth);
        pass(msaa ? m_cb2MS : m_cb2, src, out, p, nullptr);
        ID3D11ShaderResourceView* none[5] = {};
        ctx->PSSetShaderResources(0, 5, none);
    }
    // OPTIONAL room reverb: the scene's depth (w x h; msaa: multisampled) measured into rt (rw x rh, R32G32_FLOAT)
    void measure_space(ID3D11ShaderResourceView* depth, bool msaa, const float* zp, unsigned w, unsigned h,
                       ID3D11RenderTargetView* rt, unsigned rw, unsigned rh)
    {
        if (!ok || !depth || !rt) return;
        Params p = {};
        p.screen[0] = (float)w, p.screen[1] = (float)h;
        p.zp[0] = zp[0], p.zp[1] = zp[1], p.zp[2] = zp[2], p.zp[3] = zp[3];
        common();
        ctx->PSSetShaderResources(3, 1, &depth);
        Level out = {};
        out.rtv = rt, out.w = rw, out.h = rh;
        pass(msaa ? m_spaceMS : m_space, nullptr, out, p, nullptr);
        ID3D11ShaderResourceView* none = nullptr;
        ctx->PSSetShaderResources(3, 1, &none);
    }
    // photo mode shutter: src (w x h) into the running mean with weight (1 = it replaces the mean); returns the mean
    ID3D11ShaderResourceView* accumulate(ID3D11ShaderResourceView* src, unsigned w, unsigned h, float weight)
    {
        if (!ok) return src;
        targets(w, h);
        if (!m_acc[0].rtv || !m_acc[1].rtv) return src;
        Params p = {};
        p.accW = weight;
        common();
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        ID3D11ShaderResourceView* prev = m_acc[m_accCur].srv;
        ctx->PSSetShaderResources(1, 1, &prev);
        m_accCur ^= 1;
        pass(m_accum, src, m_acc[m_accCur], p, nullptr);
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        ID3D11ShaderResourceView* none[2] = {};
        ctx->PSSetShaderResources(0, 2, none);
        return m_acc[m_accCur].srv;
    }
    ID3D11ShaderResourceView* accumulated() const { return m_acc[m_accCur].srv; }
    // src into dst (dst may be multisampled: every sample gets the colour)
    void copy(ID3D11ShaderResourceView* src, ID3D11RenderTargetView* dst, unsigned w, unsigned h)
    {
        if (!ok) return;
        common();
        Level out = {};
        out.rtv = dst, out.w = w, out.h = h;
        Params p = {};
        pass(m_copy, src, out, p, nullptr);
        ID3D11ShaderResourceView* none = nullptr;
        ctx->PSSetShaderResources(0, 1, &none);
    }
    void release()
    {
        release_targets();
        ID3D11DeviceChild** all[] = {(ID3D11DeviceChild**)&m_vs,  (ID3D11DeviceChild**)&m_bright,
                                     (ID3D11DeviceChild**)&m_down, (ID3D11DeviceChild**)&m_up,
                                     (ID3D11DeviceChild**)&m_grade, (ID3D11DeviceChild**)&m_copy,
                                     (ID3D11DeviceChild**)&m_dof,   (ID3D11DeviceChild**)&m_dofMS,
                                     (ID3D11DeviceChild**)&m_mb,    (ID3D11DeviceChild**)&m_mbMS,
                                     (ID3D11DeviceChild**)&m_cb2,   (ID3D11DeviceChild**)&m_cb2MS,
                                     (ID3D11DeviceChild**)&m_space, (ID3D11DeviceChild**)&m_spaceMS,
                                     (ID3D11DeviceChild**)&m_accum,
                                     (ID3D11DeviceChild**)&m_cb,  (ID3D11DeviceChild**)&m_lin,
                                     (ID3D11DeviceChild**)&m_add, (ID3D11DeviceChild**)&m_rs,
                                     (ID3D11DeviceChild**)&m_ds,  (ID3D11DeviceChild**)&m_lutSrv};
        for (auto q : all)
            if (*q) (*q)->Release(), *q = nullptr;
        m_lutName.clear();
        ok = false;
    }
    bool ok = false;

private:
    struct Params {
        float brightness, contrast, saturation, bw;
        float temperature, tint, keepRed, lutAmount;
        float vignette, vignetteSize, grain, chroma;
        float bloom, threshold, radius, time;
        float texel[2], aspect, lutSize;
        float zp[4];
        float dofAmount, dofFocus, dofRange, dofAuto;
        float screen[2], maxR, accW;
        float mbDir[2], mbZoom, mbSubject;
        float reproj[16];
        float cbScale, cbMax, cbFade, cbCenter;
        float cbUni[2], cbZoom, pad3;
        float bkBlades, bkRot, pad4, pad5;
    };
    struct Level {
        ID3D11Texture2D* tex = nullptr;
        ID3D11RenderTargetView* rtv = nullptr;
        ID3D11ShaderResourceView* srv = nullptr;
        unsigned w = 0, h = 0;
    };
    void common()
    {
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(m_vs, nullptr, 0);
        ctx->PSSetSamplers(0, 1, &m_lin);
        ctx->PSSetConstantBuffers(0, 1, &m_cb);
        ctx->RSSetState(m_rs);
        ctx->OMSetDepthStencilState(m_ds, 0);
    }
    void pass(ID3D11PixelShader* ps, ID3D11ShaderResourceView* src, const Level& dst, const Params& p, ID3D11BlendState* blend)
    {
        ID3D11ShaderResourceView* none = nullptr;
        ctx->PSSetShaderResources(0, 1, &none);
        ctx->UpdateSubresource(m_cb, 0, nullptr, &p, 0, 0);
        ctx->OMSetRenderTargets(1, &dst.rtv, nullptr);
        D3D11_VIEWPORT vp = {0, 0, (float)dst.w, (float)dst.h, 0, 1};
        ctx->RSSetViewports(1, &vp);
        ctx->OMSetBlendState(blend, nullptr, 0xffffffff);
        ctx->PSSetShader(ps, nullptr, 0);
        ctx->PSSetShaderResources(0, 1, &src);
        ctx->Draw(3, 0);
    }

    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    ID3D11VertexShader* m_vs = nullptr;
    ID3D11PixelShader *m_bright = nullptr, *m_down = nullptr, *m_up = nullptr, *m_grade = nullptr, *m_copy = nullptr;
    ID3D11PixelShader *m_dof = nullptr, *m_dofMS = nullptr, *m_mb = nullptr, *m_mbMS = nullptr;
    ID3D11PixelShader *m_cb2 = nullptr, *m_cb2MS = nullptr;  // camera blur
    ID3D11PixelShader *m_space = nullptr, *m_spaceMS = nullptr;  // the room reverb's measure
    ID3D11PixelShader* m_accum = nullptr;                         // the photo mode shutter's running mean
    Level m_acc[2];
    int m_accCur = 0;
    ID3D11Buffer* m_cb = nullptr;
    ID3D11SamplerState* m_lin = nullptr;
    ID3D11BlendState* m_add = nullptr;
    ID3D11RasterizerState* m_rs = nullptr;
    ID3D11DepthStencilState* m_ds = nullptr;
    std::vector<Level> m_levels;
    Level m_dofOut, m_mbOut;
    unsigned m_w = 0, m_h = 0;
    ID3D11ShaderResourceView* m_lutSrv = nullptr;
    float m_lutSize = 0;
    std::string m_lutName;
};
