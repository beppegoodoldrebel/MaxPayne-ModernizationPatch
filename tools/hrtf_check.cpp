// Steam Audio HRTF check (x86, like sndmfc.dll): is a binaural render worth it for headphones, and what does it cost?
// Writes two WAVs (48 kHz stereo) with the same sounds: one through Steam Audio's binaural effect, one through a plain
// constant-power stereo pan (about what the game's stereo gets now). Listen to both with headphones.
//   part 1: a gunshot-like burst every 1.2 s from: front, right, behind, left, above, below
//   part 2: steady noise circling the head once in 6 s (front -> right -> behind -> left -> front)
// Then times the binaural effect alone (one voice, 512-sample frames) and reports the cost per voice.
// Build: tools\build_hrtf_check.bat (needs the SDK extracted in out\steamaudio\sdk). Run from out\build\hrtf_check.
#include <windows.h>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <vector>
#include "phonon.h"

static const int kRate = 48000, kFrame = 512;
static const float kPi = 3.14159265f;

static uint32_t g_seed = 12345;
static float noise() {  // white noise -1..1
    g_seed = g_seed * 1664525u + 1013904223u;
    return (float)((g_seed >> 9) & 0x7fff) / 16384.f - 1.f;
}

static bool write_wav(const char* path, const std::vector<float>& lr) {
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    uint32_t n = (uint32_t)lr.size(), bytes = n * 2;
    auto u32 = [&](uint32_t v) { fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { fwrite(&v, 2, 1, f); };
    fwrite("RIFF", 1, 4, f), u32(36 + bytes), fwrite("WAVEfmt ", 1, 8, f), u32(16), u16(1), u16(2), u32(kRate),
        u32(kRate * 4), u16(4), u16(16), fwrite("data", 1, 4, f), u32(bytes);
    for (float s : lr) {
        float c = s < -1 ? -1 : s > 1 ? 1 : s;
        int16_t v = (int16_t)lrintf(c * 32767);
        fwrite(&v, 2, 1, f);
    }
    fclose(f);
    return true;
}

struct Event {  // one sound: a mono signal and where it is (listener space: +x right, +y up, -z ahead)
    std::vector<float> mono;
    std::vector<IPLVector3> dir;  // per frame
    size_t at;                    // first sample in the output
};

static IPLVector3 dir_from(float azimuthDeg, float elevationDeg) {  // azimuth 0 ahead, 90 right
    float a = azimuthDeg * kPi / 180, e = elevationDeg * kPi / 180;
    return IPLVector3{sinf(a) * cosf(e), sinf(e), -cosf(a) * cosf(e)};
}

int main() {
    // ---- the sounds ----
    std::vector<Event> events;
    struct { float az, el; const char* name; } shots[] = {{0, 0, "front"}, {90, 0, "right"}, {180, 0, "behind"},
                                                          {270, 0, "left"}, {0, 75, "above"}, {0, -60, "below"}};
    size_t t = kRate / 2;
    for (auto& s : shots) {
        Event e;
        int len = kRate * 6 / 10;  // 0.6 s: a sharp attack, a fast decay, a low body
        float lp = 0;
        for (int i = 0; i < len; ++i) {
            float env = expf(-i / (kRate * 0.06f)), body = expf(-i / (kRate * 0.15f));
            float n = noise();
            lp += (n - lp) * 0.08f;
            e.mono.push_back(0.25f * env * n + 0.42f * body * lp);
        }
        for (int i = 0; i < (len + kFrame - 1) / kFrame; ++i) e.dir.push_back(dir_from(s.az, s.el));
        e.at = t;
        events.push_back(e);
        t += kRate * 12 / 10;
    }
    {  // the circle
        Event e;
        int len = kRate * 6;
        float lp = 0;
        for (int i = 0; i < len; ++i) {
            lp += (noise() - lp) * 0.3f;
            float fade = (std::min)(1.f, (std::min)(i, len - i) / (kRate * 0.2f));
            e.mono.push_back(0.5f * lp * fade);
        }
        int frames = (len + kFrame - 1) / kFrame;
        for (int i = 0; i < frames; ++i) e.dir.push_back(dir_from(360.f * i / frames, 0));
        e.at = t + kRate / 2;
        events.push_back(e);
        t = e.at + len;
    }
    size_t total = (t + kRate + kFrame - 1) / kFrame * kFrame;

    // ---- Steam Audio ----
    IPLContextSettings cs{};
    cs.version = STEAMAUDIO_VERSION;
    IPLContext ctx = nullptr;
    if (iplContextCreate(&cs, &ctx) != IPL_STATUS_SUCCESS) return printf("iplContextCreate failed\n"), 1;
    IPLAudioSettings as{kRate, kFrame};
    IPLHRTFSettings hs{};
    hs.type = IPL_HRTFTYPE_DEFAULT;
    hs.volume = 1.f;
    hs.normType = IPL_HRTFNORMTYPE_NONE;
    IPLHRTF hrtf = nullptr;
    if (iplHRTFCreate(ctx, &as, &hs, &hrtf) != IPL_STATUS_SUCCESS) return printf("iplHRTFCreate failed\n"), 1;

    std::vector<float> outB(total * 2, 0.f), outP(total * 2, 0.f);
    std::vector<float> in(kFrame), l(kFrame), r(kFrame);
    float* inCh[1] = {in.data()};
    float* outCh[2] = {l.data(), r.data()};
    IPLAudioBuffer inBuf{1, kFrame, inCh}, outBuf{2, kFrame, outCh};
    for (auto& e : events) {
        IPLBinauralEffectSettings bs{hrtf};
        IPLBinauralEffect fx = nullptr;
        if (iplBinauralEffectCreate(ctx, &as, &bs, &fx) != IPL_STATUS_SUCCESS) return printf("effect failed\n"), 1;
        size_t frames = e.dir.size();
        for (size_t f = 0; f < frames + 4; ++f) {  // + a few frames of the filter's tail
            for (int i = 0; i < kFrame; ++i) {
                size_t k = f * kFrame + i;
                in[i] = k < e.mono.size() ? e.mono[k] : 0.f;
            }
            IPLVector3 d = e.dir[(std::min)(f, frames - 1)];
            IPLBinauralEffectParams p{};
            p.direction = d;
            p.interpolation = IPL_HRTFINTERPOLATION_BILINEAR;
            p.spatialBlend = 1.f;
            p.hrtf = hrtf;
            iplBinauralEffectApply(fx, &p, &inBuf, &outBuf);
            // plain pan: constant power from the left / right part of the direction only (front = back)
            float pan = (d.x + 1) * 0.25f * kPi;
            float gl = cosf(pan), gr = sinf(pan);
            for (int i = 0; i < kFrame; ++i) {
                size_t k = e.at + f * kFrame + i;
                if (k >= total) break;
                outB[k * 2] += l[i], outB[k * 2 + 1] += r[i];
                outP[k * 2] += in[i] * gl, outP[k * 2 + 1] += in[i] * gr;
            }
        }
        iplBinauralEffectRelease(&fx);
    }
    CreateDirectoryA("..\\..\\hrtf", nullptr);
    bool ok = write_wav("..\\..\\hrtf\\hrtf_binaural.wav", outB) && write_wav("..\\..\\hrtf\\hrtf_plain_pan.wav", outP);
    printf("WAVs %s: out\\hrtf\\hrtf_binaural.wav, out\\hrtf\\hrtf_plain_pan.wav (%.1f s)\n", ok ? "written" : "NOT written",
           total / (double)kRate);

    // ---- cost: one voice, a moving source, 2000 frames ----
    IPLBinauralEffectSettings bs{hrtf};
    IPLBinauralEffect fx = nullptr;
    iplBinauralEffectCreate(ctx, &as, &bs, &fx);
    for (int i = 0; i < kFrame; ++i) in[i] = noise();
    LARGE_INTEGER a, b, fq;
    QueryPerformanceFrequency(&fq);
    const int n = 2000;
    QueryPerformanceCounter(&a);
    for (int f = 0; f < n; ++f) {
        IPLBinauralEffectParams p{};
        p.direction = dir_from(f * 1.7f, 10);
        p.interpolation = IPL_HRTFINTERPOLATION_NEAREST;
        p.spatialBlend = 1.f;
        p.hrtf = hrtf;
        iplBinauralEffectApply(fx, &p, &inBuf, &outBuf);
    }
    QueryPerformanceCounter(&b);
    double us = (double)(b.QuadPart - a.QuadPart) * 1e6 / fq.QuadPart / n;
    double frameUs = kFrame * 1e6 / kRate;  // the audio time one frame stands for
    printf("binaural effect, one voice: %.1f us per %d-sample frame (%.2f%% of one core per voice; 32 voices %.1f%%)\n",
           us, kFrame, 100 * us / frameUs, 3200 * us / frameUs);
    iplBinauralEffectRelease(&fx);
    iplHRTFRelease(&hrtf);
    iplContextRelease(&ctx);
    return ok ? 0 : 1;
}
