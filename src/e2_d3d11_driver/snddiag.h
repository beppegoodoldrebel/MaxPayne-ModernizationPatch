// DIAGNOSTICS ONLY (not part of the driver's function): a recorder of the DirectSound calls the game's sound
// library (sndmfc.dll) makes, to find why music is missing and sounds get cut on modern Windows.
// Enabled only with the environment variable E2_D3D11_SNDTRACE=1; writes e2driver\snddiag.log.
//
// sndmfc creates DirectSound through COM (CoCreateInstance CLSID_DirectSound / IID_IDirectSound, the DirectX 3
// interface), so a dsound.dll proxy would not see it. Instead a worker thread creates its own DirectSound object and
// secondary buffer once, and replaces entries of their vtables (shared by every object of the class in dsound.dll)
// with recorders that log and call the original. Nothing of the game's behaviour changes.
#pragma once
#include <windows.h>
#include <mmreg.h>
#include <dsound.h>
#include <cstdio>
#include <cstdarg>
#include <map>
#include <mutex>

#pragma comment(lib, "dsound.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "ole32.lib")

namespace snddiag {

static FILE* g_f;
static std::mutex g_m;
static DWORD g_t0;

inline void log(const char* fmt, ...) {
    if (!g_f) return;
    std::lock_guard<std::mutex> l(g_m);
    fprintf(g_f, "[%7.2f] ", (GetTickCount() - g_t0) / 1000.0);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_f, fmt, ap);
    va_end(ap);
    fputc('\n', g_f);
    fflush(g_f);
}

struct BufInfo {
    unsigned id = 0;
    DWORD flags = 0, bytes = 0;
    WORD tag = 0, ch = 0, bits = 0;
    DWORD rate = 0;
    unsigned plays = 0, stops = 0, locks = 0, lockFails = 0, playFails = 0, lost = 0, setPos = 0, getPos = 0;
    bool looping = false, playing = false;
};
static std::map<void*, BufInfo> g_bufs;
static unsigned g_nextId = 1, g_live = 0, g_maxLive = 0, g_createFails = 0;
static void* g_gameDS;  // the game's IDirectSound (first one that creates a buffer)

// originals
typedef HRESULT(__stdcall* CreateSB_t)(void*, LPCDSBUFFERDESC, void**, void*);
typedef HRESULT(__stdcall* Dup_t)(void*, void*, void**);
typedef HRESULT(__stdcall* Coop_t)(void*, HWND, DWORD);
typedef ULONG(__stdcall* Release_t)(void*);
typedef HRESULT(__stdcall* Play_t)(void*, DWORD, DWORD, DWORD);
typedef HRESULT(__stdcall* Stop_t)(void*);
typedef HRESULT(__stdcall* Lock_t)(void*, DWORD, DWORD, void**, DWORD*, void**, DWORD*, DWORD);
typedef HRESULT(__stdcall* SetPos_t)(void*, DWORD);
typedef HRESULT(__stdcall* GetPos_t)(void*, DWORD*, DWORD*);
typedef HRESULT(__stdcall* Status_t)(void*, DWORD*);
typedef HRESULT(__stdcall* Restore_t)(void*);
typedef HRESULT(__stdcall* SetFmt_t)(void*, LPCWAVEFORMATEX);
typedef HRESULT(__stdcall* SetL_t)(void*, LONG);
typedef HRESULT(__stdcall* SetD_t)(void*, DWORD);
typedef HRESULT(__stdcall* Unlock_t)(void*, void*, DWORD, void*, DWORD);
typedef HRESULT(__stdcall* QI_t)(void*, REFIID, void**);
static CreateSB_t o_create;
static Dup_t o_dup;
static Coop_t o_coop;
static Release_t o_release;
static Play_t o_play;
static Stop_t o_stop;
static Lock_t o_lock;
static SetPos_t o_setpos;
static GetPos_t o_getpos;
static Status_t o_status;
static Restore_t o_restore;
static SetFmt_t o_setfmt;
static SetL_t o_setvol, o_setpan;
static SetD_t o_setfreq;
static Unlock_t o_unlock;
static QI_t o_qi;

inline BufInfo* info(void* b) {
    std::lock_guard<std::mutex> l(g_m);
    auto it = g_bufs.find(b);
    return it == g_bufs.end() ? nullptr : &it->second;
}
inline void add(void* b, LPCDSBUFFERDESC d, const char* how) {
    BufInfo bi;
    bi.flags = d ? d->dwFlags : 0;
    bi.bytes = d ? d->dwBufferBytes : 0;
    if (d && d->lpwfxFormat) {
        bi.tag = d->lpwfxFormat->wFormatTag;
        bi.ch = d->lpwfxFormat->nChannels;
        bi.rate = d->lpwfxFormat->nSamplesPerSec;
        bi.bits = d->lpwfxFormat->wBitsPerSample;
    }
    {
        std::lock_guard<std::mutex> l(g_m);
        bi.id = g_nextId++;
        g_bufs[b] = bi;
        if (++g_live > g_maxLive) g_maxLive = g_live;
    }
    log("%s buffer #%u %p: desc size %lu, flags 0x%08lx (%s%s%s%s%s), %lu bytes, fmt %u ch %u %lu Hz %u bit", how, bi.id, b, d ? d->dwSize : 0, bi.flags,
        (bi.flags & DSBCAPS_PRIMARYBUFFER) ? "PRIMARY " : "", (bi.flags & DSBCAPS_LOCHARDWARE) ? "LOCHARDWARE " : "",
        (bi.flags & DSBCAPS_CTRL3D) ? "3D " : "", (bi.flags & DSBCAPS_GETCURRENTPOSITION2) ? "GETPOS2 " : "",
        (bi.flags & DSBCAPS_STATIC) ? "STATIC" : "", bi.bytes, bi.tag, bi.ch, bi.rate, bi.bits);
}

static HRESULT __stdcall h_create(void* ds, LPCDSBUFFERDESC d, void** out, void* unk) {
    if (d && !(d->dwFlags & (DSBCAPS_PRIMARYBUFFER | DSBCAPS_CTRL3D))) {  // every field of the stream buffers' description
        static unsigned shown = 0;
        if (shown < 6) {
            ++shown;
            const WAVEFORMATEX* w = d->lpwfxFormat;
            log("  desc: size %lu flags 0x%lx bytes %lu reserved %lu alg {%08lx-%04x-%04x}; wfx tag %u ch %u rate %lu avg %lu "
                "align %u bits %u cbSize %u", d->dwSize, d->dwFlags, d->dwBufferBytes, d->dwReserved,
                d->dwSize >= sizeof(DSBUFFERDESC) ? d->guid3DAlgorithm.Data1 : 0,
                d->dwSize >= sizeof(DSBUFFERDESC) ? d->guid3DAlgorithm.Data2 : 0,
                d->dwSize >= sizeof(DSBUFFERDESC) ? d->guid3DAlgorithm.Data3 : 0, w ? w->wFormatTag : 0, w ? w->nChannels : 0,
                w ? w->nSamplesPerSec : 0, w ? w->nAvgBytesPerSec : 0, w ? w->nBlockAlign : 0, w ? w->wBitsPerSample : 0,
                w ? w->cbSize : 0);
        }
    }
    HRESULT hr = o_create(ds, d, out, unk);
    if (!g_gameDS && ds) { g_gameDS = ds; reinterpret_cast<IUnknown*>(ds)->AddRef(); }
    if (FAILED(hr)) {
        ++g_createFails;
        log("CreateSoundBuffer FAILED 0x%08lx: flags 0x%08lx, %lu bytes, fmt %u ch %u %lu Hz", hr, d ? d->dwFlags : 0,
            d ? d->dwBufferBytes : 0, d && d->lpwfxFormat ? d->lpwfxFormat->wFormatTag : 0,
            d && d->lpwfxFormat ? d->lpwfxFormat->nChannels : 0, d && d->lpwfxFormat ? d->lpwfxFormat->nSamplesPerSec : 0);
    } else if (out && *out) {
        add(*out, d, "create");
    }
    return hr;
}
static HRESULT __stdcall h_dup(void* ds, void* src, void** out) {
    HRESULT hr = o_dup(ds, src, out);
    BufInfo* s = info(src);
    if (FAILED(hr)) {
        ++g_createFails;
        log("DuplicateSoundBuffer of #%u FAILED 0x%08lx", s ? s->id : 0, hr);
    } else if (out && *out) {
        DSBUFFERDESC d = {sizeof d};
        WAVEFORMATEX w = {};
        if (s) { d.dwFlags = s->flags; d.dwBufferBytes = s->bytes; w.wFormatTag = s->tag; w.nChannels = s->ch; w.nSamplesPerSec = s->rate; w.wBitsPerSample = s->bits; d.lpwfxFormat = &w; }
        add(*out, &d, "duplicate");
    }
    return hr;
}
static HRESULT __stdcall h_coop(void* ds, HWND w, DWORD level) {
    HRESULT hr = o_coop(ds, w, level);
    log("SetCooperativeLevel(hwnd %p, level %lu) -> 0x%08lx", (void*)w, level, hr);
    return hr;
}
static ULONG __stdcall h_release(void* b) {
    ULONG n = o_release(b);
    if (n == 0) {
        std::lock_guard<std::mutex> l(g_m);
        auto it = g_bufs.find(b);
        if (it != g_bufs.end()) {
            BufInfo& bi = it->second;
            if (bi.bytes > 65536 || bi.lockFails || bi.playFails || bi.lost)  // the interesting ones only
                fprintf(g_f, "[%7.2f] release #%u (%lu bytes): plays %u stops %u locks %u (failed %u) play fails %u lost %u\n",
                        (GetTickCount() - g_t0) / 1000.0, bi.id, bi.bytes, bi.plays, bi.stops, bi.locks, bi.lockFails,
                        bi.playFails, bi.lost);
            g_bufs.erase(it);
            --g_live;
        }
    }
    return n;
}
static HRESULT __stdcall h_play(void* b, DWORD r1, DWORD prio, DWORD flags) {
    HRESULT hr = o_play(b, r1, prio, flags);
    BufInfo* bi = info(b);
    if (bi) {
        ++bi->plays;
        bi->looping = (flags & DSBPLAY_LOOPING) != 0;
        bi->playing = SUCCEEDED(hr);
        if (FAILED(hr)) {
            ++bi->playFails;
            DWORD st = 0;
            o_status(b, &st);
            log("Play #%u FAILED 0x%08lx (reserved %lu, priority %lu, flags 0x%lx; status 0x%lx)", bi->id, hr, r1, prio, flags, st);
            // the same call again, same thread and buffer, from this module: caller-dependent or buffer state?
            HRESULT again = o_play(b, r1, prio, flags);
            unsigned short cw = 0;
            __asm fnstcw cw
            log("  retry from the recorder -> 0x%08lx (thread %lu, x87 control word 0x%04x, vtable slot %p)", again,
                GetCurrentThreadId(), cw, (*reinterpret_cast<void***>(b))[12]);
            if (SUCCEEDED(again)) { hr = again; bi->playing = true; }
        }
        else if (bi->looping && bi->bytes > 65536) log("Play #%u looping (%lu bytes: a stream?)", bi->id, bi->bytes);
    }
    return hr;
}
static HRESULT __stdcall h_stop(void* b) {
    HRESULT hr = o_stop(b);
    BufInfo* bi = info(b);
    if (bi) { ++bi->stops; bi->playing = false; if (bi->looping && bi->bytes > 65536) log("Stop #%u (stream)", bi->id); }
    return hr;
}
static HRESULT __stdcall h_lock(void* b, DWORD off, DWORD n, void** p1, DWORD* n1, void** p2, DWORD* n2, DWORD flags) {
    HRESULT hr = o_lock(b, off, n, p1, n1, p2, n2, flags);
    BufInfo* bi = info(b);
    if (bi) {
        ++bi->locks;
        if (FAILED(hr)) {
            ++bi->lockFails;
            if (hr == DSERR_BUFFERLOST) ++bi->lost;
            if (bi->lockFails <= 5) log("Lock #%u FAILED 0x%08lx (off %lu n %lu)", bi->id, hr, off, n);
        }
        if (!(bi->flags & DSBCAPS_CTRL3D) && !(bi->flags & DSBCAPS_PRIMARYBUFFER) && bi->id < 40 && bi->locks <= 4)
            log("  Lock #%u off %lu n %lu flags 0x%lx -> 0x%08lx (got %lu + %lu)", bi->id, off, n, flags, hr, n1 ? *n1 : 0, n2 ? *n2 : 0);
    }
    return hr;
}
static HRESULT __stdcall h_setpos(void* b, DWORD pos) {
    HRESULT hr = o_setpos(b, pos);
    BufInfo* bi = info(b);
    if (bi) { ++bi->setPos; if (FAILED(hr)) log("SetCurrentPosition #%u FAILED 0x%08lx", bi->id, hr); }
    return hr;
}
static HRESULT __stdcall h_getpos(void* b, DWORD* play, DWORD* write) {
    HRESULT hr = o_getpos(b, play, write);
    BufInfo* bi = info(b);
    if (bi) ++bi->getPos;
    return hr;
}
static HRESULT __stdcall h_status(void* b, DWORD* st) {
    HRESULT hr = o_status(b, st);
    BufInfo* bi = info(b);
    if (bi && SUCCEEDED(hr) && st && (*st & DSBSTATUS_BUFFERLOST)) { ++bi->lost; if (bi->lost <= 3) log("GetStatus #%u: BUFFERLOST", bi->id); }
    return hr;
}
static HRESULT __stdcall h_restore(void* b) {
    HRESULT hr = o_restore(b);
    BufInfo* bi = info(b);
    log("Restore #%u -> 0x%08lx", bi ? bi->id : 0, hr);
    return hr;
}
static HRESULT __stdcall h_setfmt(void* b, LPCWAVEFORMATEX w) {
    HRESULT hr = o_setfmt(b, w);
    log("SetFormat (primary) %u ch %lu Hz %u bit -> 0x%08lx", w ? w->nChannels : 0, w ? w->nSamplesPerSec : 0, w ? w->wBitsPerSample : 0, hr);
    return hr;
}

// every call on the first non-3D stream buffers, in order (why does their Play fail?)
inline bool watched(BufInfo* bi) { return bi && !(bi->flags & DSBCAPS_CTRL3D) && !(bi->flags & DSBCAPS_PRIMARYBUFFER) && bi->id < 40; }
static HRESULT __stdcall h_setvol(void* b, LONG v) {
    HRESULT hr = o_setvol(b, v);
    BufInfo* bi = info(b);
    if (watched(bi) || FAILED(hr)) log("  SetVolume #%u %ld -> 0x%08lx", bi ? bi->id : 0, v, hr);
    return hr;
}
static HRESULT __stdcall h_setpan(void* b, LONG v) {
    HRESULT hr = o_setpan(b, v);
    BufInfo* bi = info(b);
    if (watched(bi) || FAILED(hr)) log("  SetPan #%u %ld -> 0x%08lx", bi ? bi->id : 0, v, hr);
    return hr;
}
static HRESULT __stdcall h_setfreq(void* b, DWORD v) {
    HRESULT hr = o_setfreq(b, v);
    BufInfo* bi = info(b);
    if (watched(bi) || FAILED(hr)) log("  SetFrequency #%u %lu -> 0x%08lx", bi ? bi->id : 0, v, hr);
    return hr;
}
static HRESULT __stdcall h_unlock(void* b, void* p1, DWORD n1, void* p2, DWORD n2) {
    HRESULT hr = o_unlock(b, p1, n1, p2, n2);
    BufInfo* bi = info(b);
    if ((watched(bi) && bi->locks <= 3) || FAILED(hr)) log("  Unlock #%u %lu+%lu -> 0x%08lx", bi ? bi->id : 0, n1, n2, hr);
    return hr;
}
static HRESULT __stdcall h_qi(void* b, REFIID iid, void** out) {
    HRESULT hr = o_qi(b, iid, out);
    BufInfo* bi = info(b);
    if (bi && (watched(bi) || FAILED(hr)))
        log("  QueryInterface #%u {%08lx-...} -> 0x%08lx", bi->id, iid.Data1, hr);
    return hr;
}

template <class T> inline void patch(void** vt, int slot, void* hook, T& orig) {
    if (vt[slot] == hook) return;
    DWORD old;
    VirtualProtect(&vt[slot], sizeof(void*), PAGE_READWRITE, &old);
    orig = (T)vt[slot];
    vt[slot] = hook;
    VirtualProtect(&vt[slot], sizeof(void*), old, &old);
}

static DWORD WINAPI install(void*) {
    CoInitialize(nullptr);
    IDirectSound* ds = nullptr;
    if (FAILED(CoCreateInstance(CLSID_DirectSound, nullptr, CLSCTX_INPROC_SERVER, IID_IDirectSound, (void**)&ds)) || !ds) {
        log("diag: no DirectSound object");
        return 0;
    }
    ds->Initialize(nullptr);
    ds->SetCooperativeLevel(GetDesktopWindow(), DSSCL_NORMAL);
    WAVEFORMATEX w = {WAVE_FORMAT_PCM, 1, 22050, 44100, 2, 16, 0};
    DSBUFFERDESC d = {sizeof d, DSBCAPS_CTRLVOLUME | DSBCAPS_CTRLFREQUENCY | DSBCAPS_CTRLPAN, 4410, 0, &w};
    IDirectSoundBuffer* b = nullptr;
    HRESULT hr = ds->CreateSoundBuffer(&d, &b, nullptr);
    void** vds = *reinterpret_cast<void***>(ds);
    // IDirectSound: 3 CreateSoundBuffer, 5 DuplicateSoundBuffer, 6 SetCooperativeLevel
    patch(vds, 3, (void*)h_create, o_create);
    patch(vds, 5, (void*)h_dup, o_dup);
    patch(vds, 6, (void*)h_coop, o_coop);
    if (SUCCEEDED(hr) && b) {
        void** vb = *reinterpret_cast<void***>(b);
        // IDirectSoundBuffer: 2 Release, 4 GetCurrentPosition, 9 GetStatus, 11 Lock, 12 Play, 13 SetCurrentPosition,
        // 14 SetFormat, 18 Stop, 20 Restore
        patch(vb, 2, (void*)h_release, o_release);
        patch(vb, 4, (void*)h_getpos, o_getpos);
        patch(vb, 9, (void*)h_status, o_status);
        patch(vb, 11, (void*)h_lock, o_lock);
        patch(vb, 12, (void*)h_play, o_play);
        patch(vb, 13, (void*)h_setpos, o_setpos);
        patch(vb, 14, (void*)h_setfmt, o_setfmt);
        patch(vb, 18, (void*)h_stop, o_stop);
        patch(vb, 20, (void*)h_restore, o_restore);
        patch(vb, 15, (void*)h_setvol, o_setvol);
        patch(vb, 16, (void*)h_setpan, o_setpan);
        patch(vb, 17, (void*)h_setfreq, o_setfreq);
        patch(vb, 19, (void*)h_unlock, o_unlock);
        patch(vb, 0, (void*)h_qi, o_qi);
        o_release(b);  // our buffer, through the original (not counted)
    }
    DSCAPS caps = {sizeof caps};
    ds->GetCaps(&caps);
    log("diag: hooks installed (buffer 0x%08lx). Device caps: flags 0x%08lx, hw mixing buffers %lu (static %lu, streaming %lu), "
        "hw 3D %lu, free hw mixing %lu, min/max secondary rate %lu..%lu",
        hr, caps.dwFlags, caps.dwMaxHwMixingAllBuffers, caps.dwMaxHwMixingStaticBuffers, caps.dwMaxHwMixingStreamingBuffers,
        caps.dwMaxHw3DAllBuffers, caps.dwFreeHwMixingAllBuffers, caps.dwMinSecondarySampleRate, caps.dwMaxSecondarySampleRate);
    ds->Release();
    // (the in-process tests that located the cause live in tools/dsound_repro.cpp; removed so they cannot disturb the game)
    // summary every 10 s: live buffers, playing, failures
    for (;;) {
        Sleep(10000);
        std::lock_guard<std::mutex> l(g_m);
        unsigned playing = 0, streams = 0, lockFails = 0, playFails = 0, lost = 0;
        for (auto& kv : g_bufs) {
            playing += kv.second.playing;
            streams += kv.second.playing && kv.second.looping && kv.second.bytes > 65536;
            lockFails += kv.second.lockFails;
            playFails += kv.second.playFails;
            lost += kv.second.lost;
        }
        fprintf(g_f, "[%7.2f] summary: %u buffers alive (max %u), %u playing (%u looping streams), create fails %u, "
                     "lock fails %u, play fails %u, lost %u\n",
                (GetTickCount() - g_t0) / 1000.0, g_live, g_maxLive, playing, streams, g_createFails, lockFails, playFails, lost);
        fflush(g_f);
    }
}

inline void start(HMODULE self) {
    char v[8] = {};
    if (!GetEnvironmentVariableA("E2_D3D11_SNDTRACE", v, sizeof v) || v[0] != '1') return;
    char path[MAX_PATH];
    GetModuleFileNameA(self, path, MAX_PATH);
    char* slash = strrchr(path, '\\');
    if (!slash) return;
    strcpy(slash + 1, "snddiag.log");
    g_f = fopen(path, "w");
    g_t0 = GetTickCount();
    log("snddiag: recording sndmfc's DirectSound calls");
    CloseHandle(CreateThread(nullptr, 0, install, nullptr, 0, nullptr));  // COM must not start inside DllMain
}

}  // namespace snddiag
