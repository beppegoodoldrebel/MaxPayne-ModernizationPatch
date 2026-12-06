// OPTIONAL headphone 3D sound (sndmfc.ini [Output] Speakers=binaural; NOT in the original game, user 2026-12-06):
// each 3D sound goes through Steam Audio's HRTF (Valve, Apache 2.0), so with headphones it is heard from its direction,
// front / behind / above / below included, instead of the original's left / right pan.
// How: an XAPO (XAudio2 effect) on every 3D source voice: 1 or 2 channels in, 2 out (left / right ear). The voice's
// volume (distance, cone) and frequency (Doppler) stay as before; the XAPO gets the direction from Buffer::apply().
// phonon.dll (Steam Audio 4.8.1, x86) is loaded from the DLL's folder only in this mode; without it, plain stereo.
// tools/hrtf_check.cpp is the offline test this was chosen from (cost about 2.4 us per voice per 512 samples).
#pragma once
#include <windows.h>
#include <xapobase.h>
#include <string.h>
#include <vector>
#include "phonon.h"

struct Phonon {
    HMODULE dll = nullptr;
    IPLContext ctx = nullptr;
    struct Hrtf {
        unsigned rate, frame;
        IPLHRTF hrtf;
    };
    std::vector<Hrtf> hrtfs;  // one per processing rate / frame size the voices ask for (normally one)
    decltype(&iplContextCreate) contextCreate = nullptr;
    decltype(&iplContextRelease) contextRelease = nullptr;
    decltype(&iplHRTFCreate) hrtfCreate = nullptr;
    decltype(&iplHRTFRelease) hrtfRelease = nullptr;
    decltype(&iplBinauralEffectCreate) effectCreate = nullptr;
    decltype(&iplBinauralEffectRelease) effectRelease = nullptr;
    decltype(&iplBinauralEffectApply) effectApply = nullptr;
    // diagnostics for the log (written on the audio thread, read now and then)
    volatile LONG voices = 0, oddFrames = 0, failedEffects = 0;
    const char* error = nullptr;
};
inline Phonon& phonon()
{
    static Phonon p;
    return p;
}

// load phonon.dll from sndmfc.dll's folder and create the Steam Audio context; false (with phonon().error) if not
inline bool phonon_load()
{
    Phonon& p = phonon();
    if (p.ctx) return true;
    char path[MAX_PATH];
    GetModuleFileNameA(GetModuleHandleA("sndmfc.dll"), path, MAX_PATH);
    char* slash = strrchr(path, '\\');
    if (!slash) return p.error = "no module path", false;
    strcpy(slash + 1, "phonon.dll");
    p.dll = LoadLibraryA(path);
    if (!p.dll) return p.error = "phonon.dll not found next to sndmfc.dll", false;
    // the x86 DLL exports the __stdcall names decorated (_name@bytes); try both spellings
    auto get = [&](const char* name, int argBytes) -> FARPROC {
        FARPROC f = GetProcAddress(p.dll, name);
        if (f) return f;
        char dec[96];
        sprintf(dec, "_%s@%d", name, argBytes);
        return GetProcAddress(p.dll, dec);
    };
    p.contextCreate = (decltype(p.contextCreate))get("iplContextCreate", 8);
    p.contextRelease = (decltype(p.contextRelease))get("iplContextRelease", 4);
    p.hrtfCreate = (decltype(p.hrtfCreate))get("iplHRTFCreate", 16);
    p.hrtfRelease = (decltype(p.hrtfRelease))get("iplHRTFRelease", 4);
    p.effectCreate = (decltype(p.effectCreate))get("iplBinauralEffectCreate", 16);
    p.effectRelease = (decltype(p.effectRelease))get("iplBinauralEffectRelease", 4);
    p.effectApply = (decltype(p.effectApply))get("iplBinauralEffectApply", 16);
    if (!p.contextCreate || !p.contextRelease || !p.hrtfCreate || !p.hrtfRelease || !p.effectCreate ||
        !p.effectRelease || !p.effectApply) {
        FreeLibrary(p.dll), p.dll = nullptr;
        return p.error = "phonon.dll lacks the Steam Audio functions (another version?)", false;
    }
    IPLContextSettings cs = {};
    cs.version = STEAMAUDIO_VERSION;
    if (p.contextCreate(&cs, &p.ctx) != IPL_STATUS_SUCCESS) {
        p.ctx = nullptr;
        FreeLibrary(p.dll), p.dll = nullptr;
        return p.error = "iplContextCreate failed (phonon.dll of another version?)", false;
    }
    return true;
}
// the HRTF for a rate / frame size (made on first use: from the thread creating the voice, not the audio thread)
inline IPLHRTF phonon_hrtf(unsigned rate, unsigned frame)
{
    Phonon& p = phonon();
    if (!p.ctx) return nullptr;
    for (auto& h : p.hrtfs)
        if (h.rate == rate && h.frame == frame) return h.hrtf;
    IPLAudioSettings as = {(IPLint32)rate, (IPLint32)frame};
    IPLHRTFSettings hs = {};
    hs.type = IPL_HRTFTYPE_DEFAULT;
    hs.volume = 1.0f;
    hs.normType = IPL_HRTFNORMTYPE_NONE;
    IPLHRTF h = nullptr;
    if (p.hrtfCreate(p.ctx, &as, &hs, &h) != IPL_STATUS_SUCCESS) return nullptr;
    p.hrtfs.push_back({rate, frame, h});
    return h;
}
inline void phonon_unload()
{
    Phonon& p = phonon();
    for (auto& h : p.hrtfs) p.hrtfRelease(&h.hrtf);
    p.hrtfs.clear();
    if (p.ctx) p.contextRelease(&p.ctx), p.ctx = nullptr;
    // phonon.dll stays loaded: XAudio2 may still hold effects until its own release
}

// what Buffer::apply() sends: the direction to the sound in Steam Audio's listener space (+x right, +y up, -z ahead,
// a unit vector) and how much of the HRTF to use (0 = the dry sound on both ears, for a sound at the listener)
struct BinauralParams {
    float dir[3];
    float blend;
};

class __declspec(uuid("6b7f3c1e-3f0a-4e5d-9a52-6d1f0c8b2a71")) BinauralXAPO : public CXAPOParametersBase {
    static const XAPO_REGISTRATION_PROPERTIES* props()
    {
        static const XAPO_REGISTRATION_PROPERTIES r = {
            __uuidof(BinauralXAPO), L"sndmfc binaural", L"Steam Audio HRTF (Valve, Apache 2.0)", 1, 0,
            XAPO_FLAG_FRAMERATE_MUST_MATCH | XAPO_FLAG_BITSPERSAMPLE_MUST_MATCH | XAPO_FLAG_BUFFERCOUNT_MUST_MATCH,
            1, 1, 1, 1};
        return &r;
    }
    BinauralParams m_blocks[3];
    IPLBinauralEffect m_fx = nullptr;
    IPLHRTF m_hrtf = nullptr;
    unsigned m_inCh = 1, m_frame = 0, m_silent = 0;
    std::vector<float> m_in[2], m_out[2];

public:
    BinauralXAPO() : CXAPOParametersBase(props(), (BYTE*)m_blocks, sizeof(BinauralParams), FALSE)
    {
        BinauralParams ahead = {{0, 0, -1}, 0};
        for (auto& b : m_blocks) b = ahead;
        InterlockedIncrement(&phonon().voices);
    }
    ~BinauralXAPO() override
    {
        if (m_fx) phonon().effectRelease(&m_fx);
        InterlockedDecrement(&phonon().voices);
    }
    STDMETHOD(LockForProcess)(UINT32 nIn, const XAPO_LOCKFORPROCESS_BUFFER_PARAMETERS* in, UINT32 nOut,
                              const XAPO_LOCKFORPROCESS_BUFFER_PARAMETERS* out) override
    {
        HRESULT hr = CXAPOParametersBase::LockForProcess(nIn, in, nOut, out);
        if (FAILED(hr)) return hr;
        m_inCh = in[0].pFormat->nChannels > 1 ? 2 : 1;
        m_frame = in[0].MaxFrameCount;
        for (int c = 0; c < 2; c++) m_in[c].assign(m_frame, 0.0f), m_out[c].assign(m_frame, 0.0f);
        if (m_fx) phonon().effectRelease(&m_fx), m_fx = nullptr;
        m_hrtf = phonon_hrtf(in[0].pFormat->nSamplesPerSec, m_frame);
        if (m_hrtf) {
            IPLAudioSettings as = {(IPLint32)in[0].pFormat->nSamplesPerSec, (IPLint32)m_frame};
            IPLBinauralEffectSettings bs = {m_hrtf};
            if (phonon().effectCreate(phonon().ctx, &as, &bs, &m_fx) != IPL_STATUS_SUCCESS) m_fx = nullptr;
        }
        if (!m_fx) InterlockedIncrement(&phonon().failedEffects);
        m_silent = 0;
        return S_OK;
    }
    STDMETHOD_(void, Process)(UINT32, const XAPO_PROCESS_BUFFER_PARAMETERS* in, UINT32,
                              XAPO_PROCESS_BUFFER_PARAMETERS* out, BOOL enabled) override
    {
        const BinauralParams* p = (const BinauralParams*)BeginProcess();
        const float* src = (const float*)in[0].pBuffer;
        float* dst = (float*)out[0].pBuffer;
        UINT32 n = in[0].ValidFrameCount;
        if (n > m_frame) n = m_frame;
        bool silentIn = in[0].BufferFlags == XAPO_BUFFER_SILENT;
        m_silent = silentIn ? (m_silent < 8 ? m_silent + 1 : 8) : 0;
        out[0].ValidFrameCount = n;
        if (silentIn && m_silent >= 8) {  // 80 ms of silence: the HRTF's tail (a few ms) is over
            memset(dst, 0, n * 2 * sizeof(float));
            out[0].BufferFlags = XAPO_BUFFER_SILENT;
        } else if (!enabled || !m_fx) {  // no HRTF: the sound on both ears as it is (a stereo one as is)
            for (UINT32 i = 0; i < n; i++) {
                float l = silentIn ? 0 : src[i * m_inCh], r = silentIn ? 0 : src[i * m_inCh + m_inCh - 1];
                dst[i * 2] = l, dst[i * 2 + 1] = r;
            }
            out[0].BufferFlags = in[0].BufferFlags;
        } else {
            if (n != m_frame) InterlockedIncrement(&phonon().oddFrames);
            for (unsigned c = 0; c < m_inCh; c++) {
                float* b = m_in[c].data();
                for (UINT32 i = 0; i < m_frame; i++) b[i] = (silentIn || i >= n) ? 0.0f : src[i * m_inCh + c];
            }
            float* ins[2] = {m_in[0].data(), m_in[1].data()};
            float* outs[2] = {m_out[0].data(), m_out[1].data()};
            IPLAudioBuffer ib = {(IPLint32)m_inCh, (IPLint32)m_frame, ins}, ob = {2, (IPLint32)m_frame, outs};
            IPLBinauralEffectParams bp = {};
            bp.direction = IPLVector3{p->dir[0], p->dir[1], p->dir[2]};
            bp.interpolation = IPL_HRTFINTERPOLATION_BILINEAR;
            bp.spatialBlend = p->blend;
            bp.hrtf = m_hrtf;
            phonon().effectApply(m_fx, &bp, &ib, &ob);
            for (UINT32 i = 0; i < n; i++) dst[i * 2] = outs[0][i], dst[i * 2 + 1] = outs[1][i];
            out[0].BufferFlags = XAPO_BUFFER_VALID;
        }
        EndProcess();
    }
};
