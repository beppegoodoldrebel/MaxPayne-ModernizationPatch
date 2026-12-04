// Reproduce sndmfc.dll's DirectSound sequence outside the game (diagnostics for the missing music):
// IDirectSound (DX3) via CoCreateInstance, SetCooperativeLevel(desktop, EXCLUSIVE), a 3D primary buffer, then a
// non-3D looping stream buffer (flags 0x100e0) and Play(0, 0, LOOPING). Each variant changes one factor.
// Build: cl /EHsc tools\dsound_repro.cpp ole32.lib dsound.lib dxguid.lib user32.lib
#include <windows.h>
#include <mmreg.h>
#include <dsound.h>
#include <cstdio>

static LONG g_vol = 1;  // 1 = do not call SetVolume
static DWORD g_freq = 0;  // 0 = do not call SetFrequency
static HRESULT run(DWORD coop, bool primary3d, DWORD flags, DWORD rate, WORD ch, DWORD bytes, bool fill,
                   int channels3d = 0, WORD ch3d = 2) {
    IDirectSound* ds = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_DirectSound, nullptr, CLSCTX_INPROC_SERVER, IID_IDirectSound, (void**)&ds);
    if (FAILED(hr)) return hr;
    ds->Initialize(nullptr);
    ds->SetCooperativeLevel(GetDesktopWindow(), coop);
    IDirectSoundBuffer* prim = nullptr;
    if (primary3d) {
        DSBUFFERDESC pd = {sizeof pd, DSBCAPS_PRIMARYBUFFER | DSBCAPS_CTRL3D, 0, 0, nullptr};
        ds->CreateSoundBuffer(&pd, &prim, nullptr);
    }
    // the game's channel pool: 3D buffers created at start-up (flags 0x300f0, 44100 Hz, 88200 bytes)
    IDirectSoundBuffer* pool[64] = {};
    int made = 0;
    for (int i = 0; i < channels3d && i < 64; ++i) {
        WAVEFORMATEX pw = {WAVE_FORMAT_PCM, ch3d, 44100, 44100u * ch3d * 2, (WORD)(ch3d * 2), 16, 0};
        DSBUFFERDESC pdsc = {sizeof pdsc, 0x300f0, 88200u * ch3d / 2, 0, &pw};
        if (SUCCEEDED(ds->CreateSoundBuffer(&pdsc, &pool[i], nullptr))) ++made;
    }
    if (channels3d) printf("    (%d of %d 3D %s pool buffers created)\n", made, channels3d, ch3d == 2 ? "stereo" : "mono");
    WAVEFORMATEX w = {WAVE_FORMAT_PCM, ch, rate, rate * ch * 2, (WORD)(ch * 2), 16, 0};
    DSBUFFERDESC d = {sizeof d, flags, bytes, 0, &w};
    IDirectSoundBuffer* b = nullptr;
    hr = ds->CreateSoundBuffer(&d, &b, nullptr);
    if (SUCCEEDED(hr)) {
        if (g_vol != 1) b->SetVolume(g_vol);
        if (g_freq) b->SetFrequency(g_freq);
        if (fill) {
            void *p1, *p2;
            DWORD n1, n2;
            if (SUCCEEDED(b->Lock(0, bytes, &p1, &n1, &p2, &n2, 0))) {
                memset(p1, 0, n1);
                if (p2) memset(p2, 0, n2);
                b->Unlock(p1, n1, p2, n2);
            }
        }
        hr = b->Play(0, 0, DSBPLAY_LOOPING);
        b->Stop();
        b->Release();
    } else {
        printf("    (create failed 0x%08lx)\n", hr);
    }
    for (auto* p : pool)
        if (p) p->Release();
    if (prim) prim->Release();
    ds->Release();
    return hr;
}


// Play from another thread (the game's sound thread), with or without COM initialised there
struct ThreadArgs { IDirectSoundBuffer* b; int com; HRESULT hr; };
static DWORD WINAPI player(void* p) {
    ThreadArgs* a = static_cast<ThreadArgs*>(p);
    if (a->com == 1) CoInitialize(nullptr);
    if (a->com == 2) CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    a->hr = a->b->Play(0, 0, DSBPLAY_LOOPING);
    a->b->Stop();
    if (a->com) CoUninitialize();
    return 0;
}
static HRESULT run_thread(int com) {
    IDirectSound* ds = nullptr;
    CoCreateInstance(CLSID_DirectSound, nullptr, CLSCTX_INPROC_SERVER, IID_IDirectSound, (void**)&ds);
    ds->Initialize(nullptr);
    ds->SetCooperativeLevel(GetDesktopWindow(), 3);
    WAVEFORMATEX w = {WAVE_FORMAT_PCM, 2, 44100, 176400, 4, 16, 0};
    DSBUFFERDESC d = {sizeof d, 0x100e0, 88720, 0, &w};
    IDirectSoundBuffer* b = nullptr;
    ds->CreateSoundBuffer(&d, &b, nullptr);
    ThreadArgs a = {b, com, E_FAIL};
    HANDLE t = CreateThread(nullptr, 0, player, &a, 0, nullptr);
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
    b->Release();
    ds->Release();
    return a.hr;
}

#include <float.h>
// Play with the x87 control word the game's code sets (precision / rounding / exception masks)
// the DirectX 3 buffer description (DSBUFFERDESC1, 20 bytes: no guid3DAlgorithm)
static HRESULT run_desc1(DWORD flags) {
    IDirectSound* ds = nullptr;
    CoCreateInstance(CLSID_DirectSound, nullptr, CLSCTX_INPROC_SERVER, IID_IDirectSound, (void**)&ds);
    ds->Initialize(nullptr);
    ds->SetCooperativeLevel(GetDesktopWindow(), 3);
    WAVEFORMATEX w = {WAVE_FORMAT_PCM, 2, 44100, 176400, 4, 16, 0};
    DSBUFFERDESC1 d = {sizeof d, flags, 88720, 0, &w};
    IDirectSoundBuffer* b = nullptr;
    HRESULT hr = ds->CreateSoundBuffer((LPCDSBUFFERDESC)&d, &b, nullptr);
    if (SUCCEEDED(hr)) {
        b->SetVolume(-10000);
        b->SetFrequency(44100);
        hr = b->Play(0, 0, DSBPLAY_LOOPING);
        b->Stop();
        b->Release();
    } else printf("    (create failed 0x%08lx)\n", hr);
    ds->Release();
    return hr;
}
// the game's stream buffers: nAvgBytesPerSec = 2 x buffer bytes instead of rate x block align
static HRESULT run_avg(DWORD rate, WORD ch, DWORD bytes, DWORD avg, DWORD flags = 0x100e0, DWORD playFlags = DSBPLAY_LOOPING) {
    IDirectSound* ds = nullptr;
    CoCreateInstance(CLSID_DirectSound, nullptr, CLSCTX_INPROC_SERVER, IID_IDirectSound, (void**)&ds);
    ds->Initialize(nullptr);
    ds->SetCooperativeLevel(GetDesktopWindow(), 3);
    WAVEFORMATEX w = {WAVE_FORMAT_PCM, ch, rate, avg, (WORD)(ch * 2), 16, 0};
    DSBUFFERDESC d = {sizeof d, 0x100e0, bytes, 0, &w};
    IDirectSoundBuffer* b = nullptr;
    HRESULT hr = ds->CreateSoundBuffer(&d, &b, nullptr);
    if (SUCCEEDED(hr)) {
        b->SetVolume(-10000);
        b->SetFrequency(rate);
        hr = b->Play(0, 0, DSBPLAY_LOOPING);
        b->Stop();
        b->Release();
    } else printf("    (create failed 0x%08lx)\n", hr);
    ds->Release();
    return hr;
}
static HRESULT run_fpu(unsigned int value, unsigned int mask) {
    IDirectSound* ds = nullptr;
    CoCreateInstance(CLSID_DirectSound, nullptr, CLSCTX_INPROC_SERVER, IID_IDirectSound, (void**)&ds);
    ds->Initialize(nullptr);
    ds->SetCooperativeLevel(GetDesktopWindow(), 3);
    WAVEFORMATEX w = {WAVE_FORMAT_PCM, 2, 44100, 176400, 4, 16, 0};
    DSBUFFERDESC d = {sizeof d, 0x100e0, 88720, 0, &w};
    IDirectSoundBuffer* b = nullptr;
    ds->CreateSoundBuffer(&d, &b, nullptr);
    b->SetVolume(-10000);
    b->SetFrequency(44100);
    unsigned int old = 0;
    _controlfp_s(&old, 0, 0);
    unsigned int cur = 0;
    _controlfp_s(&cur, value, mask);
    HRESULT hr = b->Play(0, 0, DSBPLAY_LOOPING);
    _controlfp_s(&cur, old, _MCW_PC | _MCW_RC | _MCW_EM);
    b->Stop();
    b->Release();
    ds->Release();
    return hr;
}

int main() {
    CoInitialize(nullptr);
    struct V { const char* name; DWORD coop; bool p3d; DWORD flags; DWORD rate; WORD ch; DWORD bytes; bool fill; };
    const V vs[] = {
        {"game: exclusive, 3D primary, 0x100e0, 44100 stereo 88720 B", 3, true, 0x100e0, 44100, 2, 88720, true},
        {"game, 22050 stereo 44624 B", 3, true, 0x100e0, 22050, 2, 44624, true},
        {"no 3D primary", 3, false, 0x100e0, 44100, 2, 88720, true},
        {"priority level (2) instead of exclusive", 2, true, 0x100e0, 44100, 2, 88720, true},
        {"normal level (1)", 1, true, 0x100e0, 44100, 2, 88720, true},
        {"without GETCURRENTPOSITION2", 3, true, 0x000e0, 44100, 2, 88720, true},
        {"without CTRLPAN", 3, true, 0x100a0, 44100, 2, 88720, true},
        {"without CTRLFREQUENCY", 3, true, 0x100c0, 44100, 2, 88720, true},
        {"only CTRLVOLUME", 3, true, 0x10080, 44100, 2, 88720, true},
        {"mono", 3, true, 0x100e0, 44100, 1, 44360, true},
        {"3D flags like the effect buffers (0x300f0, mono)", 3, true, 0x300f0, 22050, 1, 22312, true},
        {"not filled before Play", 3, true, 0x100e0, 44100, 2, 88720, false},
    };
    for (const V& v : vs) printf("%-60s -> 0x%08lx\n", v.name, run(v.coop, v.p3d, v.flags, v.rate, v.ch, v.bytes, v.fill));
    // with the game's pool of 12 stereo 3D buffers first, then other pool sizes / mono
    const int sizes[] = {1, 4, 8, 11, 12, 16};
    for (int n : sizes) {
        char name[80];
        sprintf(name, "after %d stereo 3D pool buffers", n);
        printf("%-60s -> 0x%08lx\n", name, run(3, true, 0x100e0, 44100, 2, 88720, true, n, 2));
    }
    printf("%-60s -> 0x%08lx\n", "after 12 MONO 3D pool buffers", run(3, true, 0x100e0, 44100, 2, 88720, true, 12, 1));
    // the game's calls before Play: SetVolume(-10000) then SetFrequency(44100)
    g_vol = -10000; g_freq = 0;
    printf("%-60s -> 0x%08lx\n", "SetVolume(-10000) before Play", run(3, true, 0x100e0, 44100, 2, 88720, true));
    g_vol = 1; g_freq = 44100;
    printf("%-60s -> 0x%08lx\n", "SetFrequency(44100) before Play", run(3, true, 0x100e0, 44100, 2, 88720, true));
    g_vol = -10000; g_freq = 44100;
    printf("%-60s -> 0x%08lx\n", "both (the game sequence)", run(3, true, 0x100e0, 44100, 2, 88720, true));
    printf("%-60s -> 0x%08lx\n", "both + 12 stereo 3D pool", run(3, true, 0x100e0, 44100, 2, 88720, true, 12, 2));
    g_vol = -9999; g_freq = 0;
    printf("%-60s -> 0x%08lx\n", "SetVolume(-9999) before Play", run(3, true, 0x100e0, 44100, 2, 88720, true));
    g_vol = -10000;
    printf("%-60s -> 0x%08lx\n", "SetVolume(-10000), 3D buffer 0x300f0 mono", run(3, true, 0x300f0, 22050, 1, 22312, true));
    printf("%-60s -> 0x%08lx\n", "DSBUFFERDESC1 (DirectX 3 size 20), flags 0x100e0", run_desc1(0x100e0));
    printf("%-60s -> 0x%08lx\n", "DSBUFFERDESC1, flags 0x000e0 (no GETPOS2)", run_desc1(0x000e0));
    printf("%-60s -> 0x%08lx\n", "game: 44100 stereo, avg 177436 (2 x 88720)", run_avg(44100, 2, 88720, 177436));
    printf("%-60s -> 0x%08lx\n", "same with avg 176400 (rate x align)", run_avg(44100, 2, 88720, 176400));
    printf("%-60s -> 0x%08lx\n", "game: 22050 stereo, avg 89244 (2 x 44624)", run_avg(22050, 2, 44624, 89244));
    printf("%-60s -> 0x%08lx\n", "game: 44100 mono, avg 88716 (2 x 44360)", run_avg(44100, 1, 44360, 88716));
    printf("%-60s -> 0x%08lx\n", "3D buffer (0x300f0) 22050 mono, avg 44620, one-shot", run_avg(22050, 1, 22312, 44620, 0x300f0, 0));
    printf("%-60s -> 0x%08lx\n", "3D buffer (0x300f0) 22050 mono, avg 44620, looping", run_avg(22050, 1, 22312, 44620, 0x300f0));
    printf("%-60s -> 0x%08lx\n", "FPU 24-bit precision", run_fpu(_PC_24, _MCW_PC));
    printf("%-60s -> 0x%08lx\n", "FPU 53-bit precision", run_fpu(_PC_53, _MCW_PC));
    printf("%-60s -> 0x%08lx\n", "FPU round toward zero", run_fpu(_RC_CHOP, _MCW_RC));
    printf("%-60s -> 0x%08lx\n", "FPU 24-bit + round toward zero", run_fpu(_PC_24 | _RC_CHOP, _MCW_PC | _MCW_RC));
    printf("%-60s -> 0x%08lx\n", "Play from another thread, no COM there", run_thread(0));
    printf("%-60s -> 0x%08lx\n", "Play from another thread, STA COM", run_thread(1));
    printf("%-60s -> 0x%08lx\n", "Play from another thread, MTA COM", run_thread(2));
    CoUninitialize();
    return 0;
}
