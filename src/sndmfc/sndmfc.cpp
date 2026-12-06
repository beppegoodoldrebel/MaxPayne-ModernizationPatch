// sndmfc.dll rebuilt: the original's sound logic (ported from ghidra/export/sndmfc, addresses in the comments) over
// an emulated DirectSound buffer (backend.h). The objects keep the original layouts and offsets because maxpayne.exe
// allocates them (S_Sound 0x1f4, S_SoundOmni 0x1f5, S_Listener 0x199 bytes) and P_BaseObject (e2mfc) owns the
// first 0x110 bytes. Methods are exported under the original mangled names (sndmfc.def) as __fastcall functions
// with an unused edx: the same register / stack layout as the original __thiscall.
// docs/sndmfc_port.md describes the design.
#include <windows.h>
#include <math.h>
#include <stdio.h>
#include <stdarg.h>
#include <algorithm>
#include <vector>
#include "imports.h"
#include "loader.h"
#include "backend.h"

typedef uint8_t u8;
template <class T>
static inline T& F(void* o, int off)
{
    return *(T*)((u8*)o + off);
}
#define FC __fastcall
#define SELF void *self, void *

// ------------------------------------------------------------------------------------------------ log
static FILE* g_log;
static void logf(const char* fmt, ...)
{
    if (!g_log) return;
    va_list a;
    va_start(a, fmt);
    vfprintf(g_log, fmt, a);
    va_end(a);
    fputc('\n', g_log);
    fflush(g_log);
}

// ------------------------------------------------------------------------------------------------ RTTI
// The exe dynamic_casts scene objects to S_Sound / S_SoundOmni, so our vtables carry real MSVC RTTI with the
// original hierarchy (S_Sound > P_BaseObject > P_ObjectContainer at 0 + P_UserData at 16). These classes exist
// only so the compiler emits that RTTI; the objects themselves are built by hand.
class P_ObjectContainer {
public:
    virtual void rtti_a() {}
    int pad_[3];
};
class P_UserData {
public:
    virtual void rtti_b() {}
};
class P_BaseObject : public P_ObjectContainer, public P_UserData {};
class S_Sound : public P_BaseObject {
public:
    void rtti_a() override {}
    void rtti_b() override {}
    // exported data (?STREAM@S_Sound@@2IB ...): the sound type flags
    static __declspec(dllexport) const unsigned STREAM, MUSIC, DESTROY;
};
const unsigned S_Sound::STREAM = 1, S_Sound::MUSIC = 2, S_Sound::DESTROY = 8;
class S_SoundOmni : public S_Sound {
public:
    void rtti_a() override {}
    void rtti_b() override {}
};
class S_Listener : public P_BaseObject {
public:
    void rtti_a() override {}
    void rtti_b() override {}
};
class S_Device {
public:
    virtual void rtti_a() {}
};
static S_Sound r_sound;
static S_SoundOmni r_omni;
static S_Listener r_listener;
static S_Device r_device;
static void* col_main(void* o) { return (*(void***)o)[-1]; }
static void* col_ud(P_UserData* o) { return (*(void***)o)[-1]; }

// ------------------------------------------------------------------------------------------------ state
struct Ctx {  // the original's listener group (S_Listener+0x195): shared by copies of a listener
    int ref = 1;
    std::vector<u8*> sounds, listeners;
    u8* active = nullptr;
};
struct Channel {  // the original's S_CHANNEL: owner + DirectSound buffer (+ its 3D interface)
    u8* owner = nullptr;
    Buffer* buf = nullptr;
};
struct Device {  // S_Device as the exe sees it: vtable, GUID pointer at +0x24 (0x88 bytes)
    void* vt;
    u8 pad[0x20];
    const GUID* guid;
    u8 rest[0x88 - 0x28];
};

static HANDLE g_mutex;
static HANDLE g_event, g_thread;
static unsigned g_channelCount = 8, g_rate = 44100;  // 0x10015020 / 0x10015024
static int g_speakers = 3;                           // 0x10015028
static void* g_device;                               // 0x100159bc
static HWND g_hwnd;
static float g_interval = 0.05f;                     // 0x10015030
static float g_musicVolume = 1, g_effectsVolume = 1; // 0x10015034 / 0x10015038
static bool g_playingEnabled = true;                 // 0x10015690
static volatile LONG g_threadStopped = 1;            // 0x1001502c
static int g_mechanism = 0;                          // 0x100159ec: 0 thread, 1 manual
static int g_threadPriority = 0;                     // 0x100159f0
static volatile bool g_skipUpdate = false;           // 0x100159f4
static float g_updateAgeStart;
static int g_listenerCount = 0;                      // 0x100159b0
static std::vector<Ctx*> g_ctxs;                     // 0x100159b8
static std::vector<u8*> g_listeners;                 // 0x100159b4
static std::vector<Channel*> g_channels;             // 0x100159e8
static bool g_output = false;                        // the original's IDirectSound (0x100159d0) exists
static double g_updateTimer;                         // R_Timer at 0x10015988 (manual updates)

static const GUID g_nullGuid = {0x11d3c78a, 0xa306, 0xe2a2, {0, 0, 0, 0, 0, 0, 0, 0}};  // 0x10015040 (1st dword)
static const GUID g_outGuid = {0x5a6b1c2d, 0x3e4f, 0x4a5b, {0x8c, 0x9d, 0xae, 0xbf, 0xc0, 0xd1, 0xe2, 0xf3}};
static Device g_devices[2];
static unsigned g_deviceIter;

struct Lock {
    Lock() { WaitForSingleObject(g_mutex, INFINITE); }
    ~Lock() { ReleaseMutex(g_mutex); }
};

// vtables: [0] = RTTI locator, then the slots; the object points at [1]
static void* vt_sound[26], *ud_sound[4], *vt_omni[26], *ud_omni[4], *vt_listener[27], *ud_listener[4], *vt_device[2];

template <class R = void, class... A>
static R vcall(void* o, int slot, A... a)
{
    typedef R(FC * f_t)(void*, void*, A...);
    return ((f_t)(*(void***)o)[slot])(o, nullptr, a...);
}

// ------------------------------------------------------------------------------------------------ helpers
static u8* sound_listener(u8* s)  // FUN_1000bda0: the active listener of the sound's group
{
    u8* l = F<u8*>(s, 0x19e);
    return l ? F<Ctx*>(l, 0x195)->active : nullptr;
}
static float dist_to_listener(u8* s, u8* l)
{
    float dx = F<float>(l, 0x141) - F<float>(s, 0x169), dy = F<float>(l, 0x145) - F<float>(s, 0x16d),
          dz = F<float>(l, 0x149) - F<float>(s, 0x171);
    return sqrtf(dx * dx + dy * dy + dz * dz);
}
static WaveLoader* loader(u8* s) { return F<WaveLoader*>(s, 0x1d2); }
static Channel* channel(u8* s) { return F<Channel*>(s, 0x143); }
static bool alive(Ctx* c, u8* s) { return std::find(c->sounds.begin(), c->sounds.end(), s) != c->sounds.end(); }
static void dirty_listener(u8* l)  // FUN_10003fc0
{
    for (u8* s : F<Ctx*>(l, 0x195)->sounds) F<u8>(s, 0x13d) = 1;
}
static void world_pos(u8* o)
{
    if (!(F<u8>(o, 0xe0) >> 5 & 1)) imp::base_calc_world(o);
}

// forward
static void FC Sound_stop(SELF);
static unsigned FC Sound_getPlayingPosition(SELF);
static void FC Sound_destruct(SELF);

static void params(u8* s)  // FUN_1000ae20: volume, frequency and 3D parameters of the sound's channel
{
    Lock lk;
    u8* l = sound_listener(s);
    Channel* ch = channel(s);
    if (ch && ch->buf && l) {
        long vol;
        if (F<u8>(l, 0x17d) == 1) vol = -10000;
        else {
            float v = (F<unsigned>(s, 0x120) & 2) ? g_musicVolume * F<float>(l, 0x165)
                                                   : g_effectsVolume * F<float>(l, 0x169);
            v *= F<float>(s, 0x124);
            vol = v < 0.01f ? -10000 : (long)floor(0.3010299956639812 * log2((double)v) * 0.33333334 * 10000.0 + 0.5);
        }
        float lf = 1.0f;
        if (F<u8>(s, 300))
            lf = (F<unsigned>(s, 0x120) & 2) ? F<float>(l, 0x175) : F<u8>(s, 0x147) ? F<float>(l, 0x171) : F<float>(l, 0x16d);
        int freq = (int)((float)F<unsigned>(s, 0x1a2) * F<float>(s, 0x128) * lf);
        freq = freq < 6000 ? 6000 : freq > 100000 ? 100000 : freq;
        ch->buf->setVolume(vol);
        ch->buf->setFrequency((unsigned)freq);
        if (ch->buf->is3D) {
            // the sound's position, cone and velocity in listener space (listener matrix +0x111, translation +0x135)
            const float* m = &F<float>(l, 0x111);
            float px = F<float>(s, 0x169), py = F<float>(s, 0x16d), pz = F<float>(s, 0x171);
            float cx = F<float>(s, 0x175), cy = F<float>(s, 0x179), cz = F<float>(s, 0x17d);
            Params3D& p = ch->buf->p3d;
            p.pos[0] = pz * m[6] + py * m[3] + px * m[0] + m[9];
            p.pos[1] = pz * m[7] + py * m[4] + px * m[1] + m[10];
            p.pos[2] = pz * m[8] + py * m[5] + px * m[2] + m[11];
            p.cone[0] = cz * m[6] + cy * m[3] + cx * m[0];
            p.cone[1] = cz * m[7] + cy * m[4] + cx * m[1];
            p.cone[2] = cz * m[8] + cy * m[5] + cx * m[2];
            p.vel[0] = F<float>(s, 0x15d), p.vel[1] = F<float>(s, 0x161), p.vel[2] = F<float>(s, 0x165);
            if (F<u8>(l, 0x17e)) {  // Doppler from the movement in listener space since the last update
                p.vel[0] += p.pos[0] - F<float>(s, 0x151);
                p.vel[1] += p.pos[1] - F<float>(s, 0x155);
                p.vel[2] += p.pos[2] - F<float>(s, 0x159);
            }
            p.minDist = F<float>(s, 0x149);
            p.maxDist = F<float>(s, 0x14d);
            p.coneInside = p.coneOutside = (unsigned)(F<float>(s, 0x181) * 57.29578f);
            p.coneOutsideVolume = 0;
            F<float>(s, 0x151) = p.pos[0], F<float>(s, 0x155) = p.pos[1], F<float>(s, 0x159) = p.pos[2];
            ch->buf->apply();  // CommitDeferredSettings
        }
    }
    F<u8>(s, 0x13d) = 0;
}

static void refill(u8* s, unsigned n)  // FUN_1000a140: decode into the ring from the write position
{
    Lock lk;
    Channel* ch = channel(s);
    if (!n || !ch || !ch->buf) return;
    uint8_t *p1, *p2;
    unsigned n1, n2;
    ch->buf->lock(F<unsigned>(s, 0x1ec), n, &p1, &n1, &p2, &n2);
    auto ended = [&](unsigned bytes) {
        if (F<u8>(s, 0x197) == 1) F<unsigned>(s, 0x198) += bytes;
        else F<u8>(s, 0x197) = 1, F<unsigned>(s, 0x198) = 0;
    };
    if (!loader(s)->getData(p1, n1)) ended(n1);
    if (p2 && !loader(s)->getData(p2, n2)) ended(n2);
    F<unsigned>(s, 0x1ec) = (F<unsigned>(s, 0x1ec) + n1 + n2) % F<unsigned>(s, 0x1e8);
}

static void play_on_channel(u8* s)  // FUN_1000b260: fill the whole ring and start the looping buffer
{
    Lock lk;
    Channel* ch = channel(s);
    if (!ch || !ch->buf) return;
    F<unsigned>(s, 0x1e8) = ch->buf->bytes;
    F<unsigned>(s, 0x1ec) = 0;
    refill(s, F<unsigned>(s, 0x1e8));
    ch->buf->setPosition(0);
    ch->buf->play();
}

static void calc_priority(u8* s)  // FUN_1000a8f0
{
    u8* l = sound_listener(s);
    if (!F<u8>(s, 0x18d) || !l) return;
    float age = (float)imp::app_age();
    float d = F<u8>(s, 0x147) ? -dist_to_listener(s, l) : F<float>(s, 0x124) - 1.0f;
    float p = F<float>(s, 0x18e);
    int mode = F<int>(l, 0x189);
    if (mode == 1 || mode == 3) p = F<float>(s, 0x18e) - (age - F<float>(s, 0x1f0)) * 5.0f * F<float>(l, 0x181);
    if (mode == 2 || mode == 3) p = d * F<float>(l, 0x185) + p;
    if (p < -1.1342745e+38f) p = -1.1342745e+38f;
    if (p > 1.1342745e+38f) p = 1.1342745e+38f;
    F<float>(s, 0x193) = p;
}

static void release_channel(u8* s)  // FUN_1000bb60: back to virtual playback, keeping the position
{
    Lock lk;
    Channel* ch = channel(s);
    if (!F<u8>(s, 0x18d) || !ch) return;
    void* t = s + 0x1b9;
    imp::timer_reset(t);
    if (F<u8>(s, 0x148)) imp::timer_pause(t), imp::timer_set_age(t, 0.0f);
    unsigned pos = Sound_getPlayingPosition(s, nullptr);
    F<unsigned>(s, 0x1b1) = pos;
    F<unsigned>(s, 0x1b5) = pos;
    F<int>(s, 0x1ce) = loader(s)->loopsLeft;
    if (ch->buf) ch->buf->stop();
    ch->owner = nullptr;
    F<Channel*>(s, 0x143) = nullptr;
}

static Buffer* create_buffer(u8* s)  // FUN_10002c90: 3D (mono / stereo) or 2D buffer of the sound's format
{
    unsigned ch = F<uint16_t>(s, 0x1d8), rate = F<unsigned>(s, 0x1da), bits = F<uint16_t>(s, 0x1e4);
    unsigned fb = ch * (bits / 8);
    unsigned bytes = F<unsigned>(s, 0x1de) / 2;  // half a second
    bytes = (bytes + 3) & ~3u;
    bytes -= bytes % fb;
    if (bytes < fb) bytes = fb;
    return new Buffer(F<u8>(s, 0x147) != 0, ch, rate, bits, bytes);
}

static void acquire_channel(u8* s)  // FUN_1000aad0: a free channel, else steal the lowest priority one
{
    Lock lk;
    Channel* got = nullptr;
    for (Channel* c : g_channels)
        if (!c->owner) {
            got = c;
            break;
        }
    if (!got) {
        std::vector<u8*> owners;
        for (Channel* c : g_channels)
            if (c->owner && !F<u8>(c->owner, 0x192)) calc_priority(c->owner), owners.push_back(c->owner);
        if (owners.empty()) return;  // every channel holds a priority-override sound (the original crashed)
        std::stable_sort(owners.begin(), owners.end(),
                         [](u8* a, u8* b) { return F<float>(a, 0x193) < F<float>(b, 0x193); });
        got = channel(owners[0]);
    }
    if (got->owner) release_channel(got->owner);
    Buffer* b = got->buf;
    if (!b || b->channels != F<uint16_t>(s, 0x1d8) || b->rate != F<unsigned>(s, 0x1da) ||
        b->bits != F<uint16_t>(s, 0x1e4) || b->is3D != (F<u8>(s, 0x147) != 0)) {
        delete b;
        got->buf = create_buffer(s);
    }
    F<Channel*>(s, 0x143) = got;
    got->owner = s;
}

static void stop_same_id(u8* s, u8* l)
{
    if (F<int>(s, 0x13f) <= 0) return;
    std::vector<u8*> snd = F<Ctx*>(F<u8*>(s, 0x19e), 0x195)->sounds;
    Ctx* c = F<Ctx*>(F<u8*>(s, 0x19e), 0x195);
    (void)l;
    for (u8* o : snd)
        if (o && o != s && alive(c, o) && F<int>(o, 0x13f) == F<int>(s, 0x13f) &&
            (F<u8>(o, 0x18d) || F<u8>(o, 0x19c) || F<u8>(o, 0x19d)))
            Sound_stop(o, nullptr);
}

static void reset_for_start(u8* s, u8* l, u8& audible)
{
    stop_same_id(s, l);
    F<u8>(s, 0x1ae) = 0, F<u8>(s, 0x148) = 0, F<u8>(s, 0x197) = 0, F<unsigned>(s, 0x198) = 0, F<u8>(s, 0x18d) = 0;
    if (F<u8>(l, 0x17f)) F<u8>(s, 0x148) = 1, audible = 0;
    loader(s)->loopsLeft = (int)F<unsigned>(s, 0x12d);  // setRepeatCount(getRepeatCount())
    loader(s)->setDataOffset(F<unsigned>(s, 0x139));
}
static void start_virtual_fields(u8* s)
{
    void* t = s + 0x1b9;
    imp::timer_reset(t);
    if (F<u8>(s, 0x148)) imp::timer_pause(t), imp::timer_set_age(t, 0.0f);
    F<unsigned>(s, 0x1b5) = F<unsigned>(s, 0x139);
    F<unsigned>(s, 0x1b1) = F<unsigned>(s, 0x139);
    F<int>(s, 0x1ce) = loader(s)->loopsLeft;
    F<Channel*>(s, 0x143) = nullptr;
}
static void mark_started(u8* s)
{
    F<u8>(s, 0x18d) = 1, F<u8>(s, 0x19c) = 0, F<u8>(s, 0x19d) = 0;
    F<unsigned>(s, 0x1a6) = Sound_getPlayingPosition(s, nullptr);
    F<float>(s, 0x1f0) = (float)imp::app_age();
}

static void start(u8* s)  // FUN_1000b380: start (or resume) a sound, on a channel when it is audible
{
    u8* l = sound_listener(s);
    if (!l) return;
    u8 audible = F<u8>(s, 0x13e);
    if (F<u8>(s, 0x147) && !F<u8>(s, 0x1af) && dist_to_listener(s, l) > F<float>(s, 0x14d)) audible = 0;
    if (F<u8>(s, 0x148) == 1) {
        if (channel(s) && channel(s)->buf && audible == 1) play_on_channel(s);
        imp::timer_resume(s + 0x1b9);
        F<u8>(s, 0x148) = 0, F<u8>(s, 0x19c) = 0, F<u8>(s, 0x19d) = 0;
    } else if (F<u8>(s, 0x18d) != 1) {
        reset_for_start(s, l, audible);
        if (!g_output || audible != 1) start_virtual_fields(s);
        else acquire_channel(s);
        params(s);
        play_on_channel(s);
        mark_started(s);
    }
}

static void start_virtual(u8* s)  // FUN_1000b6e0: a 3D sound whose play() was not followed by a scene update
{
    u8* l = sound_listener(s);
    if (!l) return;
    if (F<u8>(s, 0x148) == 1) {
        if (channel(s) && channel(s)->buf) play_on_channel(s);
        imp::timer_resume(s + 0x1b9);
        F<u8>(s, 0x148) = 0, F<u8>(s, 0x19c) = 0, F<u8>(s, 0x19d) = 0;
    } else if (F<u8>(s, 0x18d) != 1) {
        u8 dummy = 1;
        reset_for_start(s, l, dummy);
        start_virtual_fields(s);
        mark_started(s);
    }
}

static void to_channel(u8* s)  // FUN_1000ba90: a virtual sound gets a channel, continuing at its position
{
    Lock lk;
    if (!F<u8>(s, 0x18d) || channel(s)) return;
    acquire_channel(s);
    if (!channel(s)) return;
    params(s);
    loader(s)->setDataOffset(F<unsigned>(s, 0x1b5));
    F<unsigned>(s, 0x1b5) = 0;
    if (!F<u8>(s, 0x148)) play_on_channel(s);
}

static void advance_virtual(u8* s)  // FUN_1000bc60: the position of a sound without a channel, from its timer
{
    float age = imp::timer_age(s + 0x1b9);
    unsigned rate = loader(s)->rate;
    int wraps = 0;
    F<unsigned>(s, 0x1b5) = F<unsigned>(s, 0x1b1) + (unsigned)(int)floorf((float)rate * age + 0.5f);
    unsigned ls = F<unsigned>(s, 0x131), len = loader(s)->length, le = F<unsigned>(s, 0x135);
    unsigned end = len < le ? len : le;
    if (end <= ls) {  // empty sound (the original divided by zero)
        if (F<unsigned>(s, 0x1b5) > end && F<int>(s, 0x1ce) >= 0) F<unsigned>(s, 0x1b5) = 0, Sound_stop(s, nullptr);
        return;
    }
    if (end < F<unsigned>(s, 0x1b5)) {
        int over = (int)(F<unsigned>(s, 0x1b5) - end);
        F<unsigned>(s, 0x1b5) = over % (int)(end - ls) + ls;
        wraps = (int)floorf((float)over / (float)(int)(end - ls) + 0.5f) + 1;
    }
    loader(s)->loopsLeft = F<int>(s, 0x1ce) - wraps;
    if (F<int>(s, 0x1ce) - wraps < 1 && F<int>(s, 0x1ce) >= 0) {
        F<unsigned>(s, 0x1b5) = 0;
        Sound_stop(s, nullptr);
    }
}

// ------------------------------------------------------------------------------------------------ update
static void update_all()  // FUN_10002d70
{
    Lock lk;
    std::vector<u8*> active;
    for (size_t ci = 0; ci < g_ctxs.size(); ci++) {
        Ctx* c = g_ctxs[ci];
        std::vector<u8*> snd = c->sounds;
        for (u8* s : snd) {
            if (!alive(c, s)) continue;
            Channel* ch = channel(s);
            if (F<u8>(s, 0x18d) == 1 && ch && ch->buf) {
                unsigned play = ch->buf->position(), w = F<unsigned>(s, 0x1ec);
                refill(s, play < w ? play + F<unsigned>(s, 0x1e8) - w : play - w);
            }
            if (F<u8>(s, 0x13d) == 1 && F<u8>(s, 0x18d) == 1) params(s);
            if (F<u8>(s, 0x19c) == 1) start(s);
            if (!alive(c, s)) continue;
            u8* l = sound_listener(s);
            if (l && F<u8>(s, 0x147) == 1 && F<u8>(s, 0x18d) == 1 && channel(s) && !F<u8>(s, 0x1af) &&
                F<float>(s, 0x14d) < dist_to_listener(s, l))
                release_channel(s);
            if (F<u8>(s, 0x19d) && (double)F<float>(s, 0x1f0) + 0.20000000298023224 < imp::app_age()) start_virtual(s);
            if (!alive(c, s)) continue;
            if (F<u8>(s, 0x18d) == 1 && !channel(s)) advance_virtual(s);
            if (!alive(c, s)) continue;
            if (F<u8>(s, 0x197) == 1 && F<unsigned>(s, 0x1e8) < F<unsigned>(s, 0x198)) {
                Sound_stop(s, nullptr);
                if (!alive(c, s)) continue;
                F<u8>(s, 0x197) = 0;
                F<unsigned>(s, 0x198) = 0;
            }
            if (F<u8>(s, 0x18d) == 1 && !F<u8>(s, 0x148)) {
                calc_priority(s);
                active.push_back(s);
            }
        }
    }
    if (!active.empty() && g_output) {
        std::stable_sort(active.begin(), active.end(),
                         [](u8* a, u8* b) { return F<float>(a, 0x193) > F<float>(b, 0x193); });
        int left = (int)g_channelCount;
        for (u8* s : active) {
            if (left < 1) break;
            if (!channel(s)) {
                if (F<u8>(s, 0x13e) != 1) continue;
                u8* l = sound_listener(s);
                if (!F<u8>(s, 0x147) || (!F<u8>(s, 0x1af) && l && dist_to_listener(s, l) < F<float>(s, 0x14d))) {
                    to_channel(s);
                    left--;
                }
            } else
                left--;
        }
    }
}

static void log_stats()  // diagnostics, every 10 s: sounds, playing, on channels
{
    static double last = 0;
    static float maxPeak = 0;
    float pk = output_peak();
    if (pk > maxPeak) maxPeak = pk;
    double t = now_seconds();
    if (t - last < 10) return;
    last = t;
    Lock lk;
    int n = 0, playing = 0, onCh = 0, busy = 0, music = 0, d2 = 0;
    for (Ctx* c : g_ctxs)
        for (u8* s : c->sounds) {
            n++;
            playing += F<u8>(s, 0x18d) != 0;
            onCh += channel(s) != nullptr;
            if (channel(s)) music += (F<unsigned>(s, 0x120) & 2) != 0, d2 += !F<u8>(s, 0x147);
        }
    for (Channel* c : g_channels) busy += c->owner != nullptr;
    logf("stats: %d sounds, %d playing, %d on channels (%d 2D, %d music; %d channels busy), %u files, output peak %.3f",
         n, playing, onCh, d2, music, busy, (unsigned)shared_files().size(), maxPeak);
    maxPeak = 0;
    if (output().binaural) {
        static bool rateShown = false;
        if (!rateShown && !phonon().hrtfs.empty())
            rateShown = true, logf("  binaural: HRTF at %u Hz, %u-sample frames", phonon().hrtfs[0].rate, phonon().hrtfs[0].frame);
        logf("  binaural: %ld voices, %ld effects failed, %ld odd-sized frames", phonon().voices, phonon().failedEffects,
             phonon().oddFrames);
    }
    for (Ctx* c : g_ctxs)  // music: playing position against its length (streaming check)
        for (u8* s : c->sounds)
            if ((F<unsigned>(s, 0x120) & 2) && F<u8>(s, 0x18d))
                logf("  music %s: position %u / %u samples at %u Hz, loops left %d, %s, freq %u",
                     F<const char*>(s, 0x114), Sound_getPlayingPosition(s, nullptr), loader(s)->length, loader(s)->rate,
                     loader(s)->loopsLeft, channel(s) ? "on channel" : "virtual",
                     channel(s) && channel(s)->buf ? channel(s)->buf->freq : 0);
    int shown = 0;
    for (Channel* c : g_channels)
        if (c->owner && c->buf && c->buf->is3D && shown++ < 3) {
            const Params3D& p = c->buf->p3d;
            Buffer::Out3D o = c->buf->model3D();
            logf("  3D %s: pos %.1f %.1f %.1f min %.1f max %.1f vol %ld -> gain %.3f L %.2f R %.2f doppler %.3f",
                 F<const char*>(c->owner, 0x114), p.pos[0], p.pos[1], p.pos[2], p.minDist, p.maxDist, c->buf->volume,
                 o.gain, o.left, o.right, o.doppler);
        }
}

static DWORD WINAPI update_thread(void*)  // LAB_10003360
{
    g_threadStopped = 0;
    while (WaitForSingleObject(g_event, (DWORD)(g_interval * 1000.0f)) != WAIT_OBJECT_0) {
        if (!g_skipUpdate) update_all();
        g_skipUpdate = false;
        log_stats();
    }
    g_threadStopped = 1;
    return 0;
}
static void start_thread()  // FUN_10003300
{
    g_thread = CreateThread(nullptr, 0, update_thread, nullptr, 0, nullptr);
    SetThreadPriority(g_thread, g_threadPriority);
}
static void stop_thread()  // FUN_10003330
{
    if (g_threadStopped != 1 && g_thread) {
        SetEvent(g_event);
        WaitForSingleObject(g_thread, INFINITE);
    }
    if (g_thread) CloseHandle(g_thread), g_thread = nullptr;
    g_threadStopped = 1;
}

// ------------------------------------------------------------------------------------------------ S_Sound
static const float PI2 = 6.2831855f;

static void sound_fields_init(u8* s)  // the members' constructors in ??0S_Sound (0x10008b20)
{
    imp::str_tidy(s + 0x110, false);
    memset(s + 0x120, 0, 0x1f4 - 0x120);
    imp::timer_ctor(s + 0x1b9);
    F<int>(s, 0x135) = -1;
    imp::timer_reset(s + 0x1b9);
}
static void build_vtables();
static void ensure_init()  // the vtables are filled at first use (not in DllMain: e2mfc may not be initialised)
{
    static LONG done = 0;
    if (InterlockedCompareExchange(&done, 1, 0) == 0) build_vtables();
}
static void set_vt(u8* o, void** vt, void** ud)
{
    ensure_init();
    F<void**>(o, 0) = vt + 1;
    F<void**>(o, 0x10) = ud + 1;
}

static void FC Sound_attach(SELF, u8* l)  // 0x10009e00
{
    u8* s = (u8*)self;
    Lock lk;
    u8* old = F<u8*>(s, 0x19e);
    if (old) {
        auto& v = F<Ctx*>(old, 0x195)->sounds;
        v.erase(std::remove(v.begin(), v.end(), s), v.end());
    }
    if (l) F<Ctx*>(l, 0x195)->sounds.push_back(s);
    F<u8*>(s, 0x19e) = l;
}

static void set_format_fields(u8* s)
{
    WaveLoader* ld = loader(s);
    F<unsigned>(s, 0x1a2) = ld->rate;
    F<unsigned>(s, 0x1e8) = ld->avgBytesPerSecond() >> 1;
    F<uint16_t>(s, 0x1d6) = 1;
    F<uint16_t>(s, 0x1d8) = (uint16_t)ld->channels;
    F<unsigned>(s, 0x1da) = ld->rate;
    F<unsigned>(s, 0x1de) = ld->avgBytesPerSecond();
    F<uint16_t>(s, 0x1e4) = (uint16_t)ld->bits;
    F<uint16_t>(s, 0x1e6) = 0;
    F<uint16_t>(s, 0x1e2) = (uint16_t)((ld->bits >> 3) * ld->channels);
}
static WaveLoader* open_loader(const char* name)
{
    Lock lk;  // the shared file table is also touched by the update thread (sounds that destroy themselves)
    WaveLoader* ld = new WaveLoader;
    if (!ld->open(name)) {
        logf("cannot load %s", name);
        ld->format = 1, ld->channels = 1, ld->rate = 22050, ld->bits = 16, ld->length = 0;
    } else {
        // diagnostics: SNDMFC_DUMP=<n> writes the first n distinct files to <game>\sndmfc_dump (decoder tests)
        static int dumpLeft = [] {
            char v[16] = "";
            return GetEnvironmentVariableA("SNDMFC_DUMP", v, sizeof v) ? atoi(v) : 0;
        }();
        if (dumpLeft > 0 && ld->shared->ref == 1) {
            dumpLeft--;
            CreateDirectoryA("sndmfc_dump", nullptr);
            std::string fn = "sndmfc_dump\\" + ld->key;
            for (size_t i = 12; i < fn.size(); i++)
                if (fn[i] == '\\') fn[i] = '_';
            if (FILE* f = fopen(fn.c_str(), "wb")) fwrite(ld->shared->bytes.data(), 1, ld->shared->bytes.size(), f), fclose(f);
        }
        static int n = 0;
        if (n++ < 20) logf("loaded %s: format %u, %u ch, %u Hz, %u bits, %u samples", name, ld->format, ld->channels, ld->rate, ld->bits, ld->length);
    }
    return ld;
}

static unsigned FC Sound_setRepeatCount(SELF, unsigned n)  // 0x1000a6e0
{
    u8* s = (u8*)self;
    unsigned old = F<unsigned>(s, 0x12d);
    F<unsigned>(s, 0x12d) = n;
    if (loader(s)) loader(s)->loopsLeft = (int)n;
    return old;
}

// ?construct@S_Sound@@QAEXPBDIMMPAVS_Listener@@H@Z (0x10009410)
static void FC Sound_construct(SELF, const char* name, unsigned type, float volume, float freq, u8* l, int id)
{
    u8* s = (u8*)self;
    Sound_destruct(s, nullptr);
    F<u8>(s, 0x1b0) = 1;
    F<int>(s, 0x13f) = id;
    F<unsigned>(s, 0x120) = type;
    F<float>(s, 0x124) = volume;
    F<float>(s, 0x128) = freq;
    F<unsigned>(s, 0x198) = 0;
    F<u8>(s, 300) = 1;
    F<uint16_t>(s, 0xe0) &= 0xfffd;
    F<u8>(s, 0x197) = 0;
    imp::str_assign(s + 0x110, name, (unsigned)strlen(name));
    F<unsigned>(s, 0x131) = 0, F<int>(s, 0x135) = -1, F<unsigned>(s, 0x139) = 0;
    F<unsigned>(s, 0x1a6) = 0, F<unsigned>(s, 0x1aa) = 0, F<unsigned>(s, 0x1e8) = 0, F<unsigned>(s, 0x1ec) = 0;
    F<Channel*>(s, 0x143) = nullptr;
    F<u8>(s, 0x13e) = 1;
    F<u8>(s, 0x192) = (type & 2) != 0;
    F<float>(s, 0x18e) = 1.0f;
    F<float>(s, 0x175) = 0, F<float>(s, 0x179) = 0, F<float>(s, 0x17d) = 1.0f;
    F<float>(s, 0x14d) = 100.0f, F<float>(s, 0x149) = 100.0f;
    F<float>(s, 0x15d) = 0, F<float>(s, 0x161) = 0, F<float>(s, 0x165) = 0, F<float>(s, 0x185) = 0;
    F<u8>(s, 0x148) = 0, F<u8>(s, 0x147) = 0, F<u8>(s, 0x18d) = 0;
    F<float>(s, 0x181) = PI2;
    size_t n = strlen(name);
    if (n < 3 || _stricmp(name + n - 3, "wav")) logf("unsupported audio format in %s", name);  // the original threw
    F<WaveLoader*>(s, 0x1d2) = open_loader(name);
    set_format_fields(s);
    Sound_setRepeatCount(s, nullptr, 1);
    F<unsigned>(s, 0x1b1) = 0, F<unsigned>(s, 0x1b5) = 0;
    imp::timer_reset(s + 0x1b9);
    F<unsigned>(s, 0x189) = 0;
    Sound_attach(s, nullptr, l);
}

// ?construct@S_Sound@@QAEXABV1@@Z (0x10009820)
static void FC Sound_constructCopy(SELF, u8* o)
{
    u8* s = (u8*)self;
    if (s == o) return;
    Sound_destruct(s, nullptr);
    F<u8>(s, 0x1b0) = 1;
    F<int>(s, 0x13f) = F<int>(o, 0x13f);
    F<unsigned>(s, 0x120) = F<unsigned>(o, 0x120);
    F<float>(s, 0x124) = F<float>(o, 0x124);
    F<float>(s, 0x128) = F<float>(o, 0x128);
    F<u8>(s, 300) = F<u8>(o, 300);
    imp::str_copy(s + 0x110, o + 0x110);
    F<uint16_t>(s, 0xe0) &= 0xfffd;
    static const int dw[] = {0x12d, 0x131, 0x135, 0x139, 0x149, 0x14d, 0x151, 0x155, 0x159, 0x15d, 0x161, 0x165,
                             0x175, 0x179, 0x17d, 0x181, 0x185, 0x18e};
    for (int off : dw) F<unsigned>(s, off) = F<unsigned>(o, off);
    F<u8>(s, 0x13e) = F<u8>(o, 0x13e), F<u8>(s, 0x147) = F<u8>(o, 0x147), F<u8>(s, 0x148) = F<u8>(o, 0x148);
    F<u8>(s, 0x192) = F<u8>(o, 0x192);
    const char* name = F<const char*>(s, 0x114);
    F<WaveLoader*>(s, 0x1d2) = open_loader(name ? name : "");
    set_format_fields(s);
    loader(s)->loopsLeft = (int)F<unsigned>(s, 0x12d);
    F<unsigned>(s, 0x189) = 0;
    Sound_attach(s, nullptr, F<u8*>(o, 0x19e));
}

static void FC Sound_destruct(SELF)  // 0x10009c20
{
    u8* s = (u8*)self;
    Lock lk;
    if (!F<u8>(s, 0x1b0)) return;
    if (vcall<int>(s, 1) || F<int>(s, 0xf4)) vcall(s, 3);  // remove from the scene
    F<unsigned>(s, 0x120) &= ~8u;
    if (F<u8>(s, 0x18d) == 1) Sound_stop(s, nullptr);
    delete loader(s);
    F<WaveLoader*>(s, 0x1d2) = nullptr;
    Sound_attach(s, nullptr, nullptr);
    void* tsave[6];
    memcpy(tsave, s + 0x1b9, 0x15);
    memset(s + 0x120, 0, 0x1f4 - 0x120);
    memcpy(s + 0x1b9, tsave, 0x15);
    F<int>(s, 0x135) = -1;
    imp::timer_reset(s + 0x1b9);
}

static void* FC Sound_ctor(SELF)  // ??0S_Sound@@QAE@XZ (0x10008b20)
{
    u8* s = (u8*)self;
    imp::base_ctor(s);
    sound_fields_init(s);
    set_vt(s, vt_sound, ud_sound);
    return s;
}
// ??0S_Sound@@QAE@PBDIMMPAVS_Listener@@H@Z (0x10008d60)
static void* FC Sound_ctorArgs(SELF, const char* name, unsigned type, float vol, float freq, u8* l, int id)
{
    Sound_ctor(self, nullptr);
    Sound_construct(self, nullptr, name, type, vol, freq, l, id);
    return self;
}
static void FC Sound_dtor(SELF)  // ??1S_Sound@@UAE@XZ (0x100091d0)
{
    u8* s = (u8*)self;
    set_vt(s, vt_sound, ud_sound);
    Sound_destruct(s, nullptr);
    imp::timer_dtor(s + 0x1b9);
    imp::str_tidy(s + 0x110, true);
    imp::base_dtor(s);
}
static void msvcrt_delete(void* p)
{
    typedef void(__cdecl * del_t)(void*);
    static del_t d = (del_t)imp::proc("msvcrt.dll", "??3@YAXPAX@Z");
    d(p);
}
static void* FC Sound_sdtor(SELF, unsigned flags)  // 0x10008d40
{
    Sound_dtor(self, nullptr);
    if (flags & 1) msvcrt_delete(self);
    return self;
}
static void* FC Sound_sdtorUD(SELF, unsigned flags) { return Sound_sdtor((u8*)self - 0x10, nullptr, flags); }
static int FC Obj_slot1(SELF) { return F<int>(self, 0xe8); }  // 0x10006a90
static const char* FC Sound_getObjectType(SELF) { return "S_Sound"; }

static bool FC Sound_executeAlways(SELF)  // 0x1000a0b0
{
    u8* s = (u8*)self;
    if (F<u8>(s, 0x147)) {
        if (F<u8>(s, 0x19d)) F<u8>(s, 0x19c) = 1, F<u8>(s, 0x19d) = 0;
        F<u8>(s, 0x13d) = 1;
        world_pos(s);
        F<float>(s, 0x169) = F<float>(s, 0x80), F<float>(s, 0x16d) = F<float>(s, 0x84), F<float>(s, 0x171) = F<float>(s, 0x88);
        if (F<u8>(s, 0x1af) == 1) {
            F<float>(s, 0x151) = F<float>(s, 0x80), F<float>(s, 0x155) = F<float>(s, 0x84), F<float>(s, 0x159) = F<float>(s, 0x88);
            F<u8>(s, 0x1af) = 0;
        }
    }
    return false;
}
static void FC Sound_addTo(SELF, void* parent)  // 0x1000a320
{
    u8* s = (u8*)self;
    imp::base_add_to(s, parent);
    world_pos(s);
    F<float>(s, 0x151) = F<float>(s, 0x80), F<float>(s, 0x155) = F<float>(s, 0x84), F<float>(s, 0x159) = F<float>(s, 0x88);
}
static void FC Sound_destroy(SELF)  // 0x1000a070
{
    if (vcall<int>(self, 1) || F<int>(self, 0xf4)) vcall(self, 3);
    vcall<void*>(self, 0, 1u);
}

static void FC Sound_play(SELF)  // 0x1000b8d0
{
    u8* s = (u8*)self;
    if (!g_playingEnabled) return;
    if (F<u8>(s, 0x147)) {
        if (!F<u8>(s, 0x18d) && !F<u8>(s, 0x148)) F<u8>(s, 0x1af) = 1;
        F<u8>(s, 0x19d) = 1;
        F<float>(s, 0x1f0) = (float)imp::app_age();
        return;
    }
    Lock lk;
    start(s);
}
static void FC Sound_stop(SELF)  // 0x1000b9a0
{
    u8* s = (u8*)self;
    Lock lk;
    if (F<u8>(s, 0x18d) == 1) {
        if (channel(s) && channel(s)->buf) channel(s)->buf->stop();
        F<u8>(s, 0x18d) = 0;
        F<u8>(s, 0x148) = 0;
    }
    if (channel(s)) channel(s)->owner = nullptr;
    F<Channel*>(s, 0x143) = nullptr;
    F<unsigned>(s, 0x1b1) = 0, F<unsigned>(s, 0x1b5) = 0;
    F<u8>(s, 0x19d) = 0, F<u8>(s, 0x19c) = 0;
    if (F<unsigned>(s, 0x120) & 8) vcall(s, 24);  // DESTROY: the sound deletes itself when it stops
}
static void FC Sound_pause(SELF)  // 0x1000b930
{
    u8* s = (u8*)self;
    Lock lk;
    if (F<u8>(s, 0x18d) == 1 && !F<u8>(s, 0x148)) {
        F<u8>(s, 0x148) = 1;
        if (channel(s) && channel(s)->buf) release_channel(s);
        else imp::timer_pause(s + 0x1b9);
    }
}
static bool FC Sound_isSoundPlaying(SELF)  // 0x1000a600
{
    return F<u8>(self, 0x18d) || F<u8>(self, 0x19c) || F<u8>(self, 0x19d);
}
static unsigned FC Sound_getPlayingPosition(SELF)  // 0x1000a460
{
    u8* s = (u8*)self;
    Lock lk;
    Channel* ch = channel(s);
    if (!ch || !ch->buf) return F<unsigned>(s, 0x1b5);
    unsigned play = ch->buf->position(), w = F<unsigned>(s, 0x1ec);
    unsigned ahead = play < w ? w - play : w + F<unsigned>(s, 0x1e8) - play;
    WaveLoader* ld = loader(s);
    float r = (float)(int)ld->pos - (float)ahead / ((float)ld->channels * (float)(ld->bits >> 3));
    int v = (int)r;
    return v < 0 ? 0 : (unsigned)v;
}
static void set_playing_position(u8* s, unsigned p)  // 0x1000a390
{
    Lock lk;
    Channel* ch = channel(s);
    if (!ch || !ch->buf) return;
    loader(s)->setDataOffset(p);
    F<unsigned>(s, 0x1ec) = ch->buf->position();
    refill(s, F<unsigned>(s, 0x1e8));
    F<unsigned>(s, 0x1a6) = Sound_getPlayingPosition(s, nullptr);
}
static bool FC Sound_restart(SELF)  // 0x1000ba40
{
    u8* s = (u8*)self;
    Lock lk;
    if (F<u8>(s, 0x18d) && channel(s)) {
        set_playing_position(s, 0);
        F<u8>(s, 0x197) = 0;
        return true;
    }
    return false;
}
static unsigned FC Sound_getSamplesPerSecond(SELF) { return loader((u8*)self) ? loader((u8*)self)->rate : 0; }
static void FC Sound_setPlayStart(SELF, unsigned p) { F<unsigned>(self, 0x139) = p; }
static float FC Sound_setVolume(SELF, float v)  // 0x1000a750
{
    float old = F<float>(self, 0x124);
    F<float>(self, 0x124) = v < 0 ? 0 : v > 1 ? 1 : v;
    F<u8>(self, 0x13d) = 1;
    return old;
}
static float FC Sound_setFrequency(SELF, float v)  // 0x1000a7c0
{
    float old = F<float>(self, 0x128);
    F<float>(self, 0x128) = v < 0 ? 0 : v;
    F<u8>(self, 0x13d) = 1;
    return old;
}
static float FC Sound_getFrequency(SELF) { return F<float>(self, 0x128); }
static void FC Sound_setListenerFrequencyAffects(SELF, bool b) { F<u8>(self, 300) = b; }
static const void* FC Sound_getFileName(SELF) { return (u8*)self + 0x110; }
static float FC Sound_setPriority(SELF, float p)
{
    float old = F<float>(self, 0x18e);
    F<float>(self, 0x18e) = p;
    return old;
}
static float FC Sound_getInternalPriority(SELF) { return F<float>(self, 0x193); }
static void FC Sound_setID(SELF, int id) { F<int>(self, 0x13f) = id; }
static void FC Sound_setAudibility(SELF, bool b)  // 0x1000bdc0
{
    u8* s = (u8*)self;
    if (F<u8>(s, 0x13e) == 1 && !b) release_channel(s);
    F<u8>(s, 0x13e) = b;
}

// ------------------------------------------------------------------------------------------------ S_SoundOmni
static const char* FC Omni_getObjectType(SELF) { return "S_SoundOmni"; }
static float FC Omni_setHotspot(SELF, float v)  // 0x1000c350
{
    u8* s = (u8*)self;
    float old = F<float>(s, 0x149);
    F<float>(s, 0x149) = v;
    if (F<float>(s, 0x14d) < v) F<float>(s, 0x14d) = v;
    F<u8>(s, 0x13d) = 1;
    return old;
}
static float FC Omni_setFalloff(SELF, float v)  // 0x1000c3a0
{
    u8* s = (u8*)self;
    float old = F<float>(s, 0x14d);
    F<float>(s, 0x14d) = v;
    if (v < F<float>(s, 0x149)) F<float>(s, 0x149) = v;
    F<u8>(s, 0x13d) = 1;
    return old;
}
static float FC Omni_getFalloff(SELF) { return F<float>(self, 0x14d); }
static void FC Omni_setPositionV(SELF, const float* v)  // 0x1000c300
{
    imp::base_set_position(self, v);
    F<u8>(self, 0x1af) = 1;
    F<u8>(self, 0x13d) = 1;
}
static void FC Omni_setPosition3(SELF, float x, float y, float z)  // 0x1000c320
{
    float v[3] = {x, y, z};
    vcall(self, 6, (const float*)v);
}
static void omni_setup(u8* s, float hot, float fall, const float* vel)  // FUN_1000c0d0 / FUN_1000c1e0
{
    F<float>(s, 0x149) = hot;
    F<u8>(s, 0x1f4) = 1;
    F<float>(s, 0x14d) = fall < hot ? hot : fall;
    F<float>(s, 0x15d) = vel[0], F<float>(s, 0x161) = vel[1], F<float>(s, 0x165) = vel[2];
    F<u8>(s, 0x13d) = 1;
}
static void FC Omni_destruct(SELF)  // 0x1000c2e0
{
    if (F<u8>(self, 0x1b0)) {
        Sound_destruct(self, nullptr);
        F<u8>(self, 0x1f4) = 0;
    }
}
// ?construct@S_SoundOmni@@QAEXPBDIMMABV?$M_Vector3Template@M@@MM1PAVS_Listener@@H@Z (0x1000c050)
static void FC Omni_construct(SELF, const char* name, unsigned type, float vol, float freq, const float* pos, float hot,
                              float fall, const float* vel, u8* l, int id)
{
    u8* s = (u8*)self;
    Omni_destruct(s, nullptr);
    Sound_construct(s, nullptr, name, type, vol, freq, l, id);
    omni_setup(s, hot, fall, vel);
    F<u8>(s, 0x147) = 1;
    vcall(s, 6, pos);
    world_pos(s);
    F<float>(s, 0x151) = F<float>(s, 0x80), F<float>(s, 0x155) = F<float>(s, 0x84), F<float>(s, 0x159) = F<float>(s, 0x88);
}
static void FC Omni_constructCopy(SELF, u8* o)  // 0x1000c0a0
{
    u8* s = (u8*)self;
    if (s == o) return;
    Omni_destruct(s, nullptr);
    Sound_constructCopy(s, nullptr, o);
    omni_setup(s, F<float>(o, 0x149), F<float>(o, 0x14d), &F<float>(o, 0x15d));
    F<u8>(s, 0x147) = F<u8>(o, 0x147);
    vcall(s, 6, vcall<const float*>(o, 7));
    F<float>(s, 0x151) = F<float>(o, 0x151), F<float>(s, 0x155) = F<float>(o, 0x155), F<float>(s, 0x159) = F<float>(o, 0x159);
}
static void* FC Omni_ctor(SELF)  // ??0S_SoundOmni@@QAE@XZ (0x1000be80)
{
    u8* s = (u8*)self;
    Sound_ctor(s, nullptr);
    set_vt(s, vt_omni, ud_omni);
    F<u8>(s, 0x1f4) = 0;
    return s;
}
static void FC Omni_dtor(SELF)  // ??1S_SoundOmni@@UAE@XZ (0x1000c000)
{
    set_vt((u8*)self, vt_omni, ud_omni);
    Omni_destruct(self, nullptr);
    Sound_dtor(self, nullptr);
}
static void* FC Omni_sdtor(SELF, unsigned flags)  // 0x1000bee0
{
    Omni_dtor(self, nullptr);
    if (flags & 1) msvcrt_delete(self);
    return self;
}
static void* FC Omni_sdtorUD(SELF, unsigned flags) { return Omni_sdtor((u8*)self - 0x10, nullptr, flags); }

// ------------------------------------------------------------------------------------------------ S_Listener
static float FC Listener_setScaleFactor(SELF, float f)  // 0x10003a50 (DS3D distance factor)
{
    float old = F<float>(self, 0x179);
    F<float>(self, 0x179) = f < 0 ? 0 : f;
    output().rolloff = F<float>(self, 0x179);  // IDirectSound3DListener::SetRolloffFactor (global, as DirectSound)
    return old;
}
static void listener_defaults(u8* l)  // the field initialisation of the constructors / destruct
{
    memset(l + 0x110, 0, 0x199 - 0x110);
    static const float ident[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    memcpy(l + 0x111, ident, sizeof ident);
    F<u8>(l, 0x17e) = 1;
    F<float>(l, 0x181) = 1.0f;
    F<float>(l, 0x185) = 1.0f;
    F<int>(l, 0x189) = 2;
}
static void FC Listener_setActive(SELF)  // 0x10004200
{
    Lock lk;
    F<Ctx*>(self, 0x195)->active = (u8*)self;
    dirty_listener((u8*)self);
}

static void system_init()  // the first listener: FUN_10001950 (device) + the channel pool, mutex, thread
{
    const GUID* g = g_device ? ((Device*)g_device)->guid : &g_nullGuid;
    g_output = g != &g_nullGuid;
    if (g_output && !output_init(g_rate)) {
        logf("XAudio2 initialisation failed: no sound");
        g_output = false;
    }
    for (unsigned i = 0; i < g_channelCount; i++) g_channels.push_back(new Channel);
    logf("sound system: %u channels, %u Hz, output %s", g_channelCount, g_rate, g_output ? "XAudio2" : "null");
    if (g_output)
        logf("output: %u speakers (mask 0x%lx)%s", output().channels, output().channelMask,
             output().channels > 2 ? ", 3D sounds panned by X3DAudio" : "");
    if (g_output && output().binauralWanted)
        logf(output().binaural ? "binaural: 3D sounds through Steam Audio's HRTF (headphones)"
                               : "binaural: NOT available (%s): plain stereo",
             phonon().error);
    if (g_mechanism == 0) start_thread();
}
static void system_shutdown()
{
    stop_thread();
    for (Channel* c : g_channels) delete c->buf, delete c;
    g_channels.clear();
    output_shutdown();
}

// ?construct@S_Listener@@QAEXABV?$M_Vector3Template@M@@ABV?$M_Matrix3Template@M@@0MM@Z (0x10001f50)
static void FC Listener_destruct(SELF);
static void FC Listener_construct(SELF, const float* pos, const float* rot, const float* vel, float music, float fx)
{
    u8* l = (u8*)self;
    Listener_destruct(l, nullptr);
    F<u8>(l, 0x110) = 1;
    if (g_listenerCount++ == 0) system_init();
    Lock lk;
    Ctx* c = new Ctx;
    g_ctxs.push_back(c);
    c->listeners.push_back(l);
    F<Ctx*>(l, 0x195) = c;
    vcall(l, 6, pos);
    vcall(l, 25, rot);
    world_pos(l);
    F<float>(l, 0x14d) = F<float>(l, 0x80), F<float>(l, 0x151) = F<float>(l, 0x84), F<float>(l, 0x155) = F<float>(l, 0x88);
    F<float>(l, 0x159) = vel[0], F<float>(l, 0x15d) = vel[1], F<float>(l, 0x161) = vel[2];
    F<float>(l, 0x165) = music;
    F<float>(l, 0x169) = fx;
    F<float>(l, 0x16d) = 1.0f, F<float>(l, 0x171) = 1.0f, F<float>(l, 0x175) = 1.0f;
    F<u8>(l, 0x17f) = 0;
    Listener_setScaleFactor(l, nullptr, 1.0f);
    static const float ident[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    memcpy(l + 0x111, ident, sizeof ident);
    F<uint16_t>(l, 0xe0) &= 0xfffd;
    g_listeners.push_back(l);
    Listener_setActive(l, nullptr);
}
static void FC Listener_constructCopy(SELF, u8* o)  // 0x10002640
{
    u8* l = (u8*)self;
    if (l == o) return;
    Listener_destruct(l, nullptr);
    F<u8>(l, 0x110) = 1;
    g_listenerCount++;
    Lock lk;
    Ctx* c = F<Ctx*>(o, 0x195);
    F<Ctx*>(l, 0x195) = c;
    c->ref++;
    c->listeners.push_back(l);
    vcall(l, 25, (const float*)(o + 0x2c));
    for (int off = 0x14d; off <= 0x175; off += 4) F<unsigned>(l, off) = F<unsigned>(o, off);
    F<u8>(l, 0x17f) = F<u8>(o, 0x17f);
    Listener_setScaleFactor(l, nullptr, F<float>(o, 0x179));
    F<uint16_t>(l, 0xe0) &= 0xfffd;
    g_listeners.push_back(l);
}
static void FC Listener_destruct(SELF)  // 0x10002830
{
    u8* l = (u8*)self;
    if (!F<u8>(l, 0x110)) return;
    {
        Lock lk;
        Ctx* c = F<Ctx*>(l, 0x195);
        if (c) {
            c->listeners.erase(std::remove(c->listeners.begin(), c->listeners.end(), l), c->listeners.end());
            if (--c->ref == 0) {
                std::vector<u8*> snd = c->sounds;  // the group's sounds go with its last listener
                for (u8* s : snd)
                    if (alive(c, s)) vcall(s, 24);
                g_ctxs.erase(std::remove(g_ctxs.begin(), g_ctxs.end(), c), g_ctxs.end());
                delete c;
            } else if (c->active == l)
                c->active = c->listeners.empty() ? nullptr : c->listeners[0];
            F<Ctx*>(l, 0x195) = nullptr;
        }
        g_listeners.erase(std::remove(g_listeners.begin(), g_listeners.end(), l), g_listeners.end());
    }
    if (--g_listenerCount == 0) system_shutdown();
    listener_defaults(l);
}
// ??0S_Listener@@QAE@ABV?$M_Vector3Template@M@@ABV?$M_Matrix3Template@M@@0MM@Z (0x10001a90)
static void* FC Listener_ctor(SELF, const float* pos, const float* rot, const float* vel, float music, float fx)
{
    u8* l = (u8*)self;
    imp::base_ctor(l);
    listener_defaults(l);
    set_vt(l, vt_listener, ud_listener);
    Listener_construct(l, nullptr, pos, rot, vel, music, fx);
    return l;
}
static void* FC Listener_ctorCopy(SELF, u8* o)  // ??0S_Listener@@QAE@ABV0@@Z (0x10001d00)
{
    u8* l = (u8*)self;
    imp::base_ctor(l);
    listener_defaults(l);
    set_vt(l, vt_listener, ud_listener);
    Listener_constructCopy(l, nullptr, o);
    return l;
}
static void FC Listener_dtor(SELF)  // 0x10001f10
{
    set_vt((u8*)self, vt_listener, ud_listener);
    Listener_destruct(self, nullptr);
    imp::base_dtor(self);
}
static void* FC Listener_sdtor(SELF, unsigned flags)  // 0x10001ce0
{
    Listener_dtor(self, nullptr);
    if (flags & 1) msvcrt_delete(self);
    return self;
}
static void* FC Listener_sdtorUD(SELF, unsigned flags) { return Listener_sdtor((u8*)self - 0x10, nullptr, flags); }
static const char* FC Listener_getObjectType(SELF) { return "S_Listener"; }
static bool FC Listener_executeAlways(SELF)  // 0x100033c0
{
    u8* l = (u8*)self;
    world_pos(l);
    memcpy(l + 0x111, l + 0x8c, 0x30);  // the world-to-listener matrix (rotation + translation)
    world_pos(l);
    F<float>(l, 0x141) = F<float>(l, 0x80), F<float>(l, 0x145) = F<float>(l, 0x84), F<float>(l, 0x149) = F<float>(l, 0x88);
    if (F<u8>(l, 0x180) == 1) {
        F<float>(l, 0x14d) = F<float>(l, 0x80), F<float>(l, 0x151) = F<float>(l, 0x84), F<float>(l, 0x155) = F<float>(l, 0x88);
        F<u8>(l, 0x180) = 0;
    }
    dirty_listener(l);
    return false;
}
static void FC Listener_addTo(SELF, void* parent)  // 0x100034b0
{
    u8* l = (u8*)self;
    imp::base_add_to(l, parent);
    world_pos(l);
    F<float>(l, 0x14d) = F<float>(l, 0x80), F<float>(l, 0x151) = F<float>(l, 0x84), F<float>(l, 0x155) = F<float>(l, 0x88);
}
static void FC Listener_setPosition(SELF, const float* v)  // 0x10003ad0
{
    imp::base_set_position(self, v);
    F<u8>(self, 0x180) = 1;
    dirty_listener((u8*)self);
}
static void FC Listener_setMatrix(SELF, const float* m)  // 0x10003af0 (M_Matrix4x3: 3 rows + translation)
{
    u8* l = (u8*)self;
    memcpy(l + 0x2c, m, 0x30);
    imp::base_invalidate(l);
    vcall(l, 6, vcall<const float*>(l, 7));
    vcall(l, 25, (const float*)(l + 0x2c));
}
static void FC Listener_setRotation(SELF, const float* m)  // 0x10003b80
{
    u8* l = (u8*)self;
    memcpy(l + 0x2c, m, 0x24);
    imp::base_invalidate(l);
    dirty_listener(l);
}
// diagnostics: listener changes (frequency = bullet time, pause, focus), at most 300 lines
static void trace(const char* fmt, ...)
{
    static int left = 300;
    if (left <= 0 || !g_log) return;
    left--;
    char b[512];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    logf("[%.2f] %s", imp::app_age(), b);
}
static const char* field_name(int off)
{
    switch (off) {
    case 0x165: return "music volume";
    case 0x169: return "effects volume";
    case 0x16d: return "2D frequency";
    case 0x171: return "3D frequency";
    case 0x175: return "music frequency";
    }
    return "?";
}
static void FC Listener_mute(SELF) { F<u8>(self, 0x17d) = 1, dirty_listener((u8*)self); }
static void FC Listener_unmute(SELF) { F<u8>(self, 0x17d) = 0, dirty_listener((u8*)self); }
static float set_clamped(u8* l, int off, float v, bool clampTop)
{
    Lock lk;
    float old = F<float>(l, off);
    F<float>(l, off) = v < 0 ? 0 : (clampTop && v > 1) ? 1 : v;
    if (old != F<float>(l, off)) trace("listener %p: %s %.3f -> %.3f", l, field_name(off), old, F<float>(l, off));
    dirty_listener(l);
    return old;
}
static float FC Listener_setMusicVolume(SELF, float v) { return set_clamped((u8*)self, 0x165, v, true); }
static float FC Listener_getMusicVolume(SELF) { return F<float>(self, 0x165); }
static float FC Listener_setEffectsVolume(SELF, float v) { return set_clamped((u8*)self, 0x169, v, true); }
static float FC Listener_getEffectsVolume(SELF) { return F<float>(self, 0x169); }
static float FC Listener_set2DSoundFrequency(SELF, float v) { return set_clamped((u8*)self, 0x16d, v, false); }
static float FC Listener_set3DSoundFrequency(SELF, float v) { return set_clamped((u8*)self, 0x171, v, false); }
static float FC Listener_setMusicFrequency(SELF, float v) { return set_clamped((u8*)self, 0x175, v, false); }
static void FC Listener_pause(SELF, bool keepMusic)  // 0x10004080
{
    u8* l = (u8*)self;
    Lock lk;
    trace("listener %p: pause (keep music %d)%s", l, keepMusic, F<u8>(l, 0x17f) ? " - already paused" : "");
    if (F<u8>(l, 0x17f)) return;
    Ctx* c = F<Ctx*>(l, 0x195);
    std::vector<u8*> snd = c->sounds;
    for (u8* s : snd)
        if (alive(c, s) && (!keepMusic || !(F<unsigned>(s, 0x120) & 2))) Sound_pause(s, nullptr);
    for (u8* o : c->listeners) F<u8>(o, 0x17f) = 1;
}
static void FC Listener_resume(SELF)  // 0x10004120
{
    u8* l = (u8*)self;
    Lock lk;
    trace("listener %p: resume", l);
    if (F<u8>(l, 0x17f) != 1) return;
    Ctx* c = F<Ctx*>(l, 0x195);
    for (u8* o : c->listeners) F<u8>(o, 0x17f) = 0;
    std::vector<u8*> snd = c->sounds;
    for (u8* s : snd)
        if (alive(c, s) && Sound_isSoundPlaying(s, nullptr) && F<u8>(s, 0x148)) Sound_play(s, nullptr);
}
static void FC Listener_stop(SELF)  // 0x100041b0
{
    u8* l = (u8*)self;
    Lock lk;
    trace("listener %p: stop", l);
    Ctx* c = F<Ctx*>(l, 0x195);
    std::vector<u8*> snd = c->sounds;
    for (u8* s : snd)
        if (alive(c, s)) Sound_stop(s, nullptr);
    F<u8>(l, 0x17f) = 0;
}

// ---- statics (__fastcall) ----
static void FC Listener_setProperties(unsigned channels, unsigned rate, int speakers, void* dev, HWND hwnd)  // 0x10003500
{
    ensure_init();
    g_channelCount = channels;
    g_rate = rate;
    g_speakers = speakers;
    g_device = dev ? dev : &g_devices[0];  // the original: DAT_100159c4 (the default device)
    g_hwnd = hwnd;
    logf("setProperties: %u channels, %u Hz, speakers %d, device %s", channels, rate, speakers,
         !dev ? "default" : ((Device*)dev)->guid == &g_nullGuid ? "null" : "output");
}
static void FC Listener_update()  // 0x10004230 (manual updates)
{
    if (g_listenerCount <= 0) return;
    double t = imp::app_age();
    if (g_interval < (float)(t - g_updateTimer)) {
        g_skipUpdate = true;
        update_all();
        g_updateTimer = t;
    }
}
static void FC Listener_setUpdateMechanism(int m)  // 0x100035e0
{
    if (g_listenerCount > 0) {
        if (g_mechanism == 0 && m == 1) stop_thread(), Listener_update();
        else if (g_mechanism == 1 && m == 0) start_thread(), Listener_update();
    }
    g_mechanism = m;
    g_skipUpdate = false;
}
static void FC Listener_setUpdateInterval(float f) { g_interval = f, g_skipUpdate = false; }
static void FC Listener_setThreadPriority(int p)
{
    g_threadPriority = p;
    if (g_listenerCount > 0 && g_threadStopped != 1 && g_thread) SetThreadPriority(g_thread, p);
}
static void FC Listener_setProgramFocus()  // 0x100036c0
{
    if (g_listenerCount <= 0) return;
    Lock lk;
    trace("setProgramFocus");
    for (u8* l : std::vector<u8*>(g_listeners)) {
        Ctx* c = F<Ctx*>(l, 0x195);
        std::vector<u8*> snd = c->sounds;
        for (u8* s : snd) {
            if (!alive(c, s)) continue;
            if (Sound_isSoundPlaying(s, nullptr) && F<u8>(s, 0x148) && F<u8>(s, 0x1ae) == 1) {
                Sound_play(s, nullptr);
                F<u8>(s, 0x1ae) = 0;
            }
            params(s);
        }
    }
}
static void FC Listener_killProgramFocus(bool pauseAll)  // 0x10003790
{
    trace("killProgramFocus(%d)", pauseAll);
    if (g_listenerCount <= 0 || !pauseAll) return;
    Lock lk;
    for (u8* l : std::vector<u8*>(g_listeners)) {
        Ctx* c = F<Ctx*>(l, 0x195);
        std::vector<u8*> snd = c->sounds;
        for (u8* s : snd)
            if (alive(c, s) && Sound_isSoundPlaying(s, nullptr) && !F<u8>(s, 0x148)) {
                Sound_pause(s, nullptr);
                F<u8>(s, 0x1ae) = 1;
            }
    }
}
static const void* FC Listener_getSoundOnChannel(int i)  // 0x10003850
{
    Lock lk;
    return i >= 0 && (size_t)i < g_channels.size() ? g_channels[i]->owner : nullptr;
}
static int FC Listener_getChannelCount() { return (int)g_channelCount; }
static void set_global(float& g, float v)
{
    Lock lk;
    g = v < 0 ? 0 : v > 1 ? 1 : v;
    for (u8* l : g_listeners) dirty_listener(l);
}
static void FC Listener_setGlobalMusicVolume(float v) { set_global(g_musicVolume, v); }
static void FC Listener_setGlobalEffectsVolume(float v) { set_global(g_effectsVolume, v); }
static void* FC Listener_getFirstDevice()  // 0x100018c0
{
    ensure_init();
    g_deviceIter = 0;
    return &g_devices[0];
}
static void* FC Listener_getNextDevice()  // 0x100018e0
{
    if (++g_deviceIter >= 2) {
        g_deviceIter = 0;
        return nullptr;
    }
    return &g_devices[g_deviceIter];
}
static const GUID* FC Device_getGUID(SELF) { return ((Device*)self)->guid; }
static const GUID* FC Device_getNullDeviceGUID() { return &g_nullGuid; }
static void* FC Device_sdtor(SELF, unsigned) { return self; }

// ------------------------------------------------------------------------------------------------ vtables
static void build_vtables()
{
    static const char* inherited[25] = {
        nullptr,
        nullptr,
        "?addTo@P_BaseObject@@UAEXPAVP_ObjectContainer@@@Z",
        "?remove@P_BaseObject@@UAEXXZ",
        "?enable@P_BaseObject@@UAEX_N@Z",
        "?setPosition@P_BaseObject@@UAEXMMM@Z",
        "?setPosition@P_BaseObject@@UAEXABV?$M_Vector3Template@M@@@Z",
        "?getPosition@P_BaseObject@@UBEABV?$M_Vector3Template@M@@XZ",
        "?accessPosition@P_BaseObject@@UAEAAV?$M_Vector3Template@M@@XZ",
        "?getBoundingRadius@P_BaseObject@@UAEMXZ",
        "?getBoundingBoxMin@P_BaseObject@@UAEABV?$M_Vector3Template@M@@XZ",
        "?getBoundingBoxMax@P_BaseObject@@UAEABV?$M_Vector3Template@M@@XZ",
        "?isInsideViewVolume@P_BaseObject@@UAE_NPAVP_Camera@@@Z",
        "?calculateBoundingVolumes@P_BaseObject@@UAEXXZ",
        "?setCollisionGroup@P_BaseObject@@UAEXH@Z",
        "?setCollisionMask@P_BaseObject@@UAEXI@Z",
        nullptr,
        "?duplicate@P_BaseObject@@UAEXABV1@@Z",
        nullptr,
        "?executeVisible@P_BaseObject@@MAE_NXZ",
        "?linkToScene@P_BaseObject@@MAEXXZ",
        "?visualization@P_BaseObject@@MAEXXZ",
        "?vertexNormalVisualization@P_BaseObject@@MAEXXZ",
        nullptr,
        nullptr,
    };
    auto fill = [&](void** vt, void* col, int n) {
        vt[0] = col;
        for (int i = 0; i < n && i < 25; i++)
            if (inherited[i]) {
                vt[1 + i] = imp::e2(inherited[i]);
                if (!vt[1 + i]) logf("missing e2mfc export %s", inherited[i]);
            }
        vt[1 + 1] = (void*)Obj_slot1;
    };
    auto fill_ud = [&](void** ud, void* col, void* dtor) {
        ud[0] = col;
        ud[1] = dtor;
        ud[2] = imp::e2("?dump@P_BaseObject@@UBEX_N@Z");
        ud[3] = imp::e2("?duplicate@P_UserData@@UAEXABV1@@Z");
    };
    fill(vt_sound, col_main(&r_sound), 25);
    vt_sound[1 + 0] = (void*)Sound_sdtor;
    vt_sound[1 + 16] = (void*)Sound_getObjectType;
    vt_sound[1 + 18] = (void*)Sound_executeAlways;
    vt_sound[1 + 23] = (void*)Sound_addTo;
    vt_sound[1 + 24] = (void*)Sound_destroy;
    fill_ud(ud_sound, col_ud(&r_sound), (void*)Sound_sdtorUD);

    memcpy(vt_omni, vt_sound, sizeof vt_sound);
    vt_omni[0] = col_main(&r_omni);
    vt_omni[1 + 0] = (void*)Omni_sdtor;
    vt_omni[1 + 5] = (void*)Omni_setPosition3;
    vt_omni[1 + 6] = (void*)Omni_setPositionV;
    vt_omni[1 + 16] = (void*)Omni_getObjectType;
    fill_ud(ud_omni, col_ud(&r_omni), (void*)Omni_sdtorUD);

    fill(vt_listener, col_main(&r_listener), 25);
    vt_listener[1 + 0] = (void*)Listener_sdtor;
    vt_listener[1 + 6] = (void*)Listener_setPosition;
    vt_listener[1 + 16] = (void*)Listener_getObjectType;
    vt_listener[1 + 18] = (void*)Listener_executeAlways;
    vt_listener[1 + 23] = (void*)Listener_addTo;
    vt_listener[1 + 24] = (void*)Listener_setMatrix;
    vt_listener[1 + 25] = (void*)Listener_setRotation;
    fill_ud(ud_listener, col_ud(&r_listener), (void*)Listener_sdtorUD);

    vt_device[0] = col_main(&r_device);
    vt_device[1] = (void*)Device_sdtor;
    for (int i = 0; i < 2; i++) {
        memset(&g_devices[i], 0, sizeof g_devices[i]);
        g_devices[i].vt = vt_device + 1;
        g_devices[i].guid = i == 0 ? &g_outGuid : &g_nullGuid;
    }
}

// ------------------------------------------------------------------------------------------------ exports

// OPTIONAL room reverb (not in the original): the DX11 driver (e2_d3d11_driver_mfc.dll) measures the visible space
// and calls this (GetProcAddress "sndmfc_room"): size = the median distance seen (metres), open = the share of sky.
// Nothing happens unless sndmfc.ini [Reverb] Enable=1.
extern "C" __declspec(dllexport) void __cdecl sndmfc_room(float size, float open)
{
    if (!output().reverb) return;
    reverb_room(size, open);
    static unsigned calls = 0;
    if (calls++ % 100 == 0) logf("reverb room: size %.1f m, open %.2f (call %u)", size, open, calls);
}

// The .def file exports these by their original mangled names.
extern "C" {
void* FC xSound_ctor(SELF) { return Sound_ctor(self, nullptr); }
void* FC xSound_ctorArgs(SELF, const char* n, unsigned t, float v, float f, u8* l, int id) { return Sound_ctorArgs(self, nullptr, n, t, v, f, l, id); }
void FC xSound_dtor(SELF) { Sound_dtor(self, nullptr); }
void FC xSound_addTo(SELF, void* p) { Sound_addTo(self, nullptr, p); }
void FC xSound_attach(SELF, u8* l) { Sound_attach(self, nullptr, l); }
void FC xSound_constructCopy(SELF, u8* o) { Sound_constructCopy(self, nullptr, o); }
void FC xSound_construct(SELF, const char* n, unsigned t, float v, float f, u8* l, int id) { Sound_construct(self, nullptr, n, t, v, f, l, id); }
void FC xSound_destruct(SELF) { Sound_destruct(self, nullptr); }
bool FC xSound_executeAlways(SELF) { return Sound_executeAlways(self, nullptr); }
const void* FC xSound_getFileName(SELF) { return Sound_getFileName(self, nullptr); }
float FC xSound_getFrequency(SELF) { return Sound_getFrequency(self, nullptr); }
float FC xSound_getInternalPriority(SELF) { return Sound_getInternalPriority(self, nullptr); }
const char* FC xSound_getObjectType(SELF) { return Sound_getObjectType(self, nullptr); }
unsigned FC xSound_getPlayingPosition(SELF) { return Sound_getPlayingPosition(self, nullptr); }
unsigned FC xSound_getSamplesPerSecond(SELF) { return Sound_getSamplesPerSecond(self, nullptr); }
bool FC xSound_isSoundPlaying(SELF) { return Sound_isSoundPlaying(self, nullptr); }
void FC xSound_play(SELF) { Sound_play(self, nullptr); }
bool FC xSound_restart(SELF) { return Sound_restart(self, nullptr); }
void FC xSound_setAudibility(SELF, bool b) { Sound_setAudibility(self, nullptr, b); }
float FC xSound_setFrequency(SELF, float f) { return Sound_setFrequency(self, nullptr, f); }
void FC xSound_setID(SELF, int id) { Sound_setID(self, nullptr, id); }
void FC xSound_setListenerFrequencyAffects(SELF, bool b) { Sound_setListenerFrequencyAffects(self, nullptr, b); }
void FC xSound_setPlayStart(SELF, unsigned p) { Sound_setPlayStart(self, nullptr, p); }
float FC xSound_setPriority(SELF, float p) { return Sound_setPriority(self, nullptr, p); }
unsigned FC xSound_setRepeatCount(SELF, unsigned n) { return Sound_setRepeatCount(self, nullptr, n); }
float FC xSound_setVolume(SELF, float v) { return Sound_setVolume(self, nullptr, v); }
void FC xSound_stop(SELF) { Sound_stop(self, nullptr); }

void* FC xOmni_ctor(SELF) { return Omni_ctor(self, nullptr); }
void FC xOmni_dtor(SELF) { Omni_dtor(self, nullptr); }
void FC xOmni_constructCopy(SELF, u8* o) { Omni_constructCopy(self, nullptr, o); }
void FC xOmni_construct(SELF, const char* n, unsigned t, float v, float f, const float* pos, float hot, float fall, const float* vel, u8* l, int id) { Omni_construct(self, nullptr, n, t, v, f, pos, hot, fall, vel, l, id); }
void FC xOmni_destruct(SELF) { Omni_destruct(self, nullptr); }
float FC xOmni_getFalloff(SELF) { return Omni_getFalloff(self, nullptr); }
const char* FC xOmni_getObjectType(SELF) { return Omni_getObjectType(self, nullptr); }
float FC xOmni_setFalloff(SELF, float v) { return Omni_setFalloff(self, nullptr, v); }
float FC xOmni_setHotspot(SELF, float v) { return Omni_setHotspot(self, nullptr, v); }
void FC xOmni_setPositionV(SELF, const float* v) { Omni_setPositionV(self, nullptr, v); }
void FC xOmni_setPosition3(SELF, float x, float y, float z) { Omni_setPosition3(self, nullptr, x, y, z); }

void* FC xListener_ctorCopy(SELF, u8* o) { return Listener_ctorCopy(self, nullptr, o); }
void* FC xListener_ctor(SELF, const float* p, const float* r, const float* v, float m, float f) { return Listener_ctor(self, nullptr, p, r, v, m, f); }
int FC xListener_getChannelCount() { return Listener_getChannelCount(); }
float FC xListener_getEffectsVolume(SELF) { return Listener_getEffectsVolume(self, nullptr); }
void* FC xListener_getFirstDevice() { return Listener_getFirstDevice(); }
float FC xListener_getMusicVolume(SELF) { return Listener_getMusicVolume(self, nullptr); }
void* FC xListener_getNextDevice() { return Listener_getNextDevice(); }
const void* FC xListener_getSoundOnChannel(int i) { return Listener_getSoundOnChannel(i); }
void FC xListener_killProgramFocus(bool b) { Listener_killProgramFocus(b); }
void FC xListener_mute(SELF) { Listener_mute(self, nullptr); }
void FC xListener_pause(SELF, bool b) { Listener_pause(self, nullptr, b); }
void FC xListener_resume(SELF) { Listener_resume(self, nullptr); }
float FC xListener_set2DSoundFrequency(SELF, float v) { return Listener_set2DSoundFrequency(self, nullptr, v); }
float FC xListener_set3DSoundFrequency(SELF, float v) { return Listener_set3DSoundFrequency(self, nullptr, v); }
void FC xListener_setActive(SELF) { Listener_setActive(self, nullptr); }
float FC xListener_setEffectsVolume(SELF, float v) { return Listener_setEffectsVolume(self, nullptr, v); }
void FC xListener_setGlobalEffectsVolume(float v) { Listener_setGlobalEffectsVolume(v); }
void FC xListener_setGlobalMusicVolume(float v) { Listener_setGlobalMusicVolume(v); }
float FC xListener_setMusicFrequency(SELF, float v) { return Listener_setMusicFrequency(self, nullptr, v); }
float FC xListener_setMusicVolume(SELF, float v) { return Listener_setMusicVolume(self, nullptr, v); }
void FC xListener_setProgramFocus() { Listener_setProgramFocus(); }
void FC xListener_setProperties(unsigned c, unsigned r, int sp, void* d, HWND h) { Listener_setProperties(c, r, sp, d, h); }
void FC xListener_setThreadPriority(int p) { Listener_setThreadPriority(p); }
void FC xListener_setUpdateInterval(float f) { Listener_setUpdateInterval(f); }
void FC xListener_setUpdateMechanism(int m) { Listener_setUpdateMechanism(m); }
void FC xListener_stop(SELF) { Listener_stop(self, nullptr); }
void FC xListener_unmute(SELF) { Listener_unmute(self, nullptr); }
void FC xListener_update() { Listener_update(); }

const GUID* FC xDevice_getGUID(SELF) { return Device_getGUID(self, nullptr); }
const GUID* FC xDevice_getNullDeviceGUID() { return Device_getNullDeviceGUID(); }
}

// diagnostics: the first access violations, with module + offset (first chance: some may be handled by the game)
static LONG CALLBACK on_exception(EXCEPTION_POINTERS* e)
{
    static LONG count = 0;
    DWORD code = e->ExceptionRecord->ExceptionCode;
    auto where = [](void* a) {
        static char buf[8][MAX_PATH + 32];
        static int k = 0;
        char* b = buf[k++ & 7];
        HMODULE m = nullptr;
        char name[MAX_PATH] = "?";
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)a, &m);
        if (m) GetModuleFileNameA(m, name, MAX_PATH);
        sprintf(b, "%s+0x%x", strrchr(name, '\\') ? strrchr(name, '\\') + 1 : name, (unsigned)((u8*)a - (u8*)m));
        return (const char*)b;
    };
    if (code == 0xE06D7363 && InterlockedIncrement(&count) <= 12) {  // C++ throw: type name + call stack
        const ULONG_PTR* info = e->ExceptionRecord->ExceptionInformation;
        const char* type = "?";
        __try {
            const int* ti = (const int*)info[2];
            const int* cta = (const int*)ti[3];
            const int* ct = (const int*)cta[1];
            type = (const char*)ct[1] + 8;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        __try {  // R_Exception*: getErrorMessage (vtable slot 7)
            if (strstr(type, "R_File")) {
                void* ex = *(void**)info[1];
                typedef const char*(__fastcall * msg_t)(void*, void*);
                logf("  message: %s", ((msg_t)(*(void***)ex)[7])(ex, nullptr));
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        void* fr[12];
        USHORT n = CaptureStackBackTrace(1, 12, fr, nullptr);
        char st[1024] = "";
        for (USHORT i = 0; i < n; i++) strcat(st, where(fr[i])), strcat(st, " ");
        logf("C++ exception %s; stack %s", type, st);
        return EXCEPTION_CONTINUE_SEARCH;
    }
    if (code == EXCEPTION_ACCESS_VIOLATION && InterlockedIncrement(&count) <= 12) {
        void* a = e->ExceptionRecord->ExceptionAddress;
        HMODULE m = nullptr;
        char name[MAX_PATH] = "?";
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)a, &m);
        if (m) GetModuleFileNameA(m, name, MAX_PATH);
        logf("access violation at %p (%s+0x%x) %s %p, thread %u", a, strrchr(name, '\\') ? strrchr(name, '\\') + 1 : name,
             (unsigned)((u8*)a - (u8*)m), e->ExceptionRecord->ExceptionInformation[0] ? "writing" : "reading",
             (void*)e->ExceptionRecord->ExceptionInformation[1], GetCurrentThreadId());
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        char path[MAX_PATH];
        GetModuleFileNameA(inst, path, MAX_PATH);
        char* slash = strrchr(path, '\\');
        if (slash) strcpy(slash + 1, "sndmfc.log");
        g_log = fopen(path, "w");
        g_mutex = CreateMutexA(nullptr, FALSE, "Remedy sound mutex");
        g_event = CreateEventA(nullptr, FALSE, FALSE, nullptr);
        AddVectoredExceptionHandler(0, on_exception);
        logf("sndmfc (XAudio2 port, milestone 4: 3D model) loaded");
    } else if (reason == DLL_PROCESS_DETACH)
        logf("process exit");
    return TRUE;
}
