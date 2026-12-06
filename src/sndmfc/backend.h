// The DirectSound buffer the original sound code drives, emulated: a ring buffer in memory with a play cursor,
// Lock / Unlock, looping Play, Stop, SetCurrentPosition, volume (1/100 dB) and frequency, plus the deferred
// DirectSound 3D parameters.
// Output: an XAudio2 source voice per buffer plays the ring memory itself (one looping XAUDIO2_BUFFER over the whole
// ring), so writing into the ring behind the play cursor works as with DirectSound; the play cursor comes from the
// voice's SamplesPlayed. Without XAudio2 (null device) the cursor advances with a clock and nothing is heard.
#pragma once
#include <windows.h>
#include <xaudio2.h>
#include <xaudio2fx.h>
#include <x3daudio.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include "binaural.h"

// DirectSound 3D parameters as the original sets them (all deferred, applied at commit)
struct Params3D {
    float pos[3] = {0, 0, 0}, vel[3] = {0, 0, 0}, cone[3] = {0, 0, 1};
    float minDist = 1, maxDist = 1e9f;
    unsigned coneInside = 360, coneOutside = 360;
    long coneOutsideVolume = 0;
};

inline double now_seconds()
{
    static LARGE_INTEGER f = [] {
        LARGE_INTEGER x;
        QueryPerformanceFrequency(&x);
        return x;
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}

// ---- the XAudio2 device (the original's IDirectSound + primary buffer) ----
struct Output {
    IXAudio2* xa = nullptr;
    IXAudio2MasteringVoice* master = nullptr;
    unsigned channels = 2;     // the output's channels (the device's, or 2: sndmfc.ini [Output] Speakers)
    DWORD channelMask = SPEAKER_STEREO;
    X3DAUDIO_HANDLE x3d = {};  // OPTIONAL surround (more than 2 channels): X3DAudio pans the 3D sounds
    // the DirectSound 3D listener: at the origin, +z front, +y up (the game moves the sounds into listener space);
    // distance factor 1, Doppler factor 1; rolloff = S_Listener::setScaleFactor (IDirectSound3DListener slot 15)
    float rolloff = 1.0f;
    // OPTIONAL room reverb (sndmfc.ini [Reverb], user 2026-12-04; NOT in the original: its sndmfc has no EAX): a stereo
    // submix with XAudio2's reverb; the 3D sounds send to it besides the output, at reverbSend; its room comes from
    // the DX11 driver's measure of the visible space (sndmfc_room), blended between I3DL2 presets
    IXAudio2SubmixVoice* reverb = nullptr;
    float reverbSend = 1.0f;
    // OPTIONAL headphones (Speakers=binaural, binaural.h): the 3D sounds through Steam Audio's HRTF, stereo output
    bool binauralWanted = false, binaural = false;
};
inline Output& output()
{
    static Output o;
    return o;
}
// sndmfc.ini next to the DLL, [Output] Speakers=stereo (default: 2 channels, the original's output).
// EXPERIMENTAL, not in the original game: auto (the device's channels: 5.1 / 7.1 / Windows Sonic / Dolby Atmos for
// Headphones present 7.1), 5.1 / 7.1 (that layout whatever the device). The game's mix was made for stereo.
// binaural = stereo for headphones with the 3D sounds through an HRTF (binaural.h).
inline unsigned speakers_setting(DWORD* mask, bool* binaural)  // 0 = the device's
{
    *binaural = false;
    char path[MAX_PATH], v[32] = "stereo";
    GetModuleFileNameA(GetModuleHandleA("sndmfc.dll"), path, MAX_PATH);
    char* slash = strrchr(path, '\\');
    if (slash) {
        strcpy(slash + 1, "sndmfc.ini");
        GetPrivateProfileStringA("Output", "Speakers", "stereo", v, sizeof v, path);
    }
    if (!_stricmp(v, "auto")) return 0;
    if (!_stricmp(v, "5.1")) return *mask = SPEAKER_5POINT1, 6;
    if (!_stricmp(v, "7.1")) return *mask = SPEAKER_7POINT1_SURROUND, 8;
    if (!_stricmp(v, "binaural")) *binaural = true;
    return *mask = SPEAKER_STEREO, 2;  // stereo, or anything else
}
// sndmfc.ini [Reverb] Enable=1 (default 0), Amount 0..2 (how much of the 3D sounds goes to the room, default 1)
inline bool reverb_setting(float* amount)
{
    char path[MAX_PATH], v[32] = "1";
    GetModuleFileNameA(GetModuleHandleA("sndmfc.dll"), path, MAX_PATH);
    char* slash = strrchr(path, '\\');
    if (!slash) return false;
    strcpy(slash + 1, "sndmfc.ini");
    GetPrivateProfileStringA("Reverb", "Amount", "1", v, sizeof v, path);
    float a = (float)atof(v);
    *amount = a < 0 ? 0 : a > 2 ? 2 : a;
    return GetPrivateProfileIntA("Reverb", "Enable", 0, path) != 0;
}
// The room: I3DL2 presets blended by the measured size (metres, the median distance of what is seen) and openness
// (the share of sky): 2 m small room .. 5 medium .. 10 large .. 20 hall .. 40 hangar; open spaces towards a city
// street, then a plain
inline void reverb_room(float size, float open)
{
    Output& o = output();
    if (!o.reverb) return;
    typedef XAUDIO2FX_REVERB_I3DL2_PARAMETERS P;
    static const P small_ = XAUDIO2FX_I3DL2_PRESET_SMALLROOM, medium = XAUDIO2FX_I3DL2_PRESET_MEDIUMROOM,
                   large = XAUDIO2FX_I3DL2_PRESET_LARGEROOM, hall = XAUDIO2FX_I3DL2_PRESET_MEDIUMHALL,
                   hangar = XAUDIO2FX_I3DL2_PRESET_HANGAR, city = XAUDIO2FX_I3DL2_PRESET_CITY,
                   plain = XAUDIO2FX_I3DL2_PRESET_PLAIN;
    auto mix = [](const P& a, const P& b, float t) {
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        P r;
        r.WetDryMix = a.WetDryMix + (b.WetDryMix - a.WetDryMix) * t;
        r.Room = (int)(a.Room + (b.Room - a.Room) * t);
        r.RoomHF = (int)(a.RoomHF + (b.RoomHF - a.RoomHF) * t);
        r.RoomRolloffFactor = a.RoomRolloffFactor + (b.RoomRolloffFactor - a.RoomRolloffFactor) * t;
        r.DecayTime = a.DecayTime + (b.DecayTime - a.DecayTime) * t;
        r.DecayHFRatio = a.DecayHFRatio + (b.DecayHFRatio - a.DecayHFRatio) * t;
        r.Reflections = (int)(a.Reflections + (b.Reflections - a.Reflections) * t);
        r.ReflectionsDelay = a.ReflectionsDelay + (b.ReflectionsDelay - a.ReflectionsDelay) * t;
        r.Reverb = (int)(a.Reverb + (b.Reverb - a.Reverb) * t);
        r.ReverbDelay = a.ReverbDelay + (b.ReverbDelay - a.ReverbDelay) * t;
        r.HFReference = a.HFReference + (b.HFReference - a.HFReference) * t;
        r.Diffusion = a.Diffusion + (b.Diffusion - a.Diffusion) * t;
        r.Density = a.Density + (b.Density - a.Density) * t;
        return r;
    };
    const P* steps[5] = {&small_, &medium, &large, &hall, &hangar};
    static const float at[5] = {2, 5, 10, 20, 40};
    P room = *steps[0];
    if (size >= at[4]) room = *steps[4];
    else
        for (int i = 0; i < 4; i++)
            if (size < at[i + 1]) {
                room = mix(*steps[i], *steps[i + 1], (size - at[i]) / (at[i + 1] - at[i]));
                break;
            }
    P outdoor = mix(city, plain, (open - 0.5f) / 0.4f);
    room = mix(room, outdoor, (open - 0.15f) / 0.45f);
    room.WetDryMix = 100;  // the submix is all reverb: the dry sound goes to the output directly
    XAUDIO2FX_REVERB_PARAMETERS native;
    ReverbConvertI3DL2ToNative(&room, &native);
    o.reverb->SetEffectParameters(0, &native, sizeof native);
}
inline bool output_init(unsigned rate)
{
    Output& o = output();
    if (o.xa) return true;
    if (FAILED(XAudio2Create(&o.xa, 0, XAUDIO2_DEFAULT_PROCESSOR))) return o.xa = nullptr, false;
    DWORD forcedMask = 0;
    unsigned forced = speakers_setting(&forcedMask, &o.binauralWanted);
    o.binaural = o.binauralWanted && phonon_load();  // without phonon.dll: plain stereo (the log says why)
    if (FAILED(o.xa->CreateMasteringVoice(&o.master, forced ? forced : XAUDIO2_DEFAULT_CHANNELS, rate))) {
        o.xa->Release();
        o.xa = nullptr;
        return false;
    }
    XAUDIO2_VOICE_DETAILS vd = {};
    o.master->GetVoiceDetails(&vd);
    o.channels = vd.InputChannels;
    o.master->GetChannelMask(&o.channelMask);
    if (forced) o.channelMask = forcedMask;
    if (o.channels < 2) o.channels = 2;  // a mono device: treat as stereo (the matrices below assume L / R first)
    if (o.channels > 2) X3DAudioInitialize(o.channelMask, X3DAUDIO_SPEED_OF_SOUND, o.x3d);
    // diagnostics: a level meter on the output (read by output_peak for the log)
    IUnknown* meter = nullptr;
    if (SUCCEEDED(XAudio2CreateVolumeMeter(&meter))) {
        XAUDIO2_EFFECT_DESCRIPTOR d = {meter, TRUE, o.channels};
        XAUDIO2_EFFECT_CHAIN chain = {1, &d};
        o.master->SetEffectChain(&chain);
        meter->Release();
    }
    // OPTIONAL room reverb: a stereo submix carrying XAudio2's reverb, into the output
    if (reverb_setting(&o.reverbSend)) {
        IUnknown* fx = nullptr;
        if (SUCCEEDED(XAudio2CreateReverb(&fx, 0))) {
            XAUDIO2_EFFECT_DESCRIPTOR d = {fx, TRUE, 2};
            XAUDIO2_EFFECT_CHAIN chain = {1, &d};
            if (FAILED(o.xa->CreateSubmixVoice(&o.reverb, 2, rate, 0, 0, nullptr, &chain))) o.reverb = nullptr;
            fx->Release();
        }
        // (a +6 dB base and Amount up to 4 were tried and taken back, user 2026-12-04: too strong)
        if (o.reverb) reverb_room(5, 0);  // a medium room until the driver measures one
    }
    return true;
}
inline float output_peak()  // the output's peak level over the last audio quantum (all channels)
{
    Output& o = output();
    if (!o.master) return 0;
    float peak[8] = {}, rms[8] = {};
    XAUDIO2FX_VOLUMEMETER_LEVELS lv = {peak, rms, o.channels > 8 ? 8u : o.channels};
    if (o.channels > 8 || FAILED(o.master->GetEffectParameters(0, &lv, sizeof lv))) return -1;
    float m = 0;
    for (unsigned i = 0; i < o.channels; i++) m = peak[i] > m ? peak[i] : m;
    return m;
}
inline void output_shutdown()
{
    Output& o = output();
    if (o.reverb) o.reverb->DestroyVoice(), o.reverb = nullptr;
    if (o.master) o.master->DestroyVoice(), o.master = nullptr;
    if (o.xa) o.xa->Release(), o.xa = nullptr;
    phonon_unload();
    o.binaural = false;
}

struct Buffer {
    bool is3D = false;
    unsigned channels = 1, rate = 22050, bits = 16, bytes = 0;
    std::vector<uint8_t> ring;
    long volume = 0;     // 1/100 dB, 0 = full
    unsigned freq = 0;   // Hz
    Params3D p3d;        // deferred values (what the game set)
    bool playing = false;

    // ---- play cursor: frames played so far = framesAtStart + frames since the last (re)start ----
    double framesAtStart = 0;
    double clockStart = 0;          // null output: time of the last (re)start or frequency change
    IXAudio2SourceVoice* voice = nullptr;
    UINT64 samplesAtStart = 0;      // the voice's SamplesPlayed at the last start
    bool submitted = false;
    unsigned submitFrame = 0;       // the ring frame the submitted buffer starts at
    bool toReverb = false;          // the voice also sends to the OPTIONAL room reverb
    bool binaural = false;          // OPTIONAL: a 3D voice through the HRTF (BinauralXAPO): 2 channels out

    unsigned frameBytes() const { return channels * (bits / 8); }
    unsigned frames() const { return bytes / frameBytes(); }
    UINT64 samplesPlayed() const
    {
        XAUDIO2_VOICE_STATE st;
        voice->GetState(&st);
        return st.SamplesPlayed;
    }
    double framesNow() const
    {
        if (!playing) return framesAtStart;
        if (voice) return framesAtStart + (double)(samplesPlayed() - samplesAtStart);
        return framesAtStart + (now_seconds() - clockStart) * freq;
    }
    void rebase()
    {
        framesAtStart = framesNow();
        clockStart = now_seconds();
        if (voice) samplesAtStart = samplesPlayed();
    }

    Buffer(bool d3, unsigned ch, unsigned r, unsigned b, unsigned size)
        : is3D(d3), channels(ch), rate(r), bits(b), bytes(size), ring(size), freq(r)
    {
        memset(ring.data(), bits == 8 ? 0x80 : 0, size);
        Output& o = output();
        if (!o.xa) return;
        WAVEFORMATEX wf = {};
        wf.wFormatTag = WAVE_FORMAT_PCM;
        wf.nChannels = (WORD)ch;
        wf.nSamplesPerSec = r;
        wf.wBitsPerSample = (WORD)b;
        wf.nBlockAlign = (WORD)frameBytes();
        wf.nAvgBytesPerSec = r * wf.nBlockAlign;
        // frequencies are clamped to 6000..100000 Hz by the caller: up to 100000 / 6000 above an 6 kHz sound
        // a 3D sound also feeds the OPTIONAL room reverb (music, menus and voices stay dry)
        XAUDIO2_SEND_DESCRIPTOR sends[2] = {{0, o.master}, {0, o.reverb}};
        XAUDIO2_VOICE_SENDS vs = {d3 && o.reverb ? 2u : 1u, sends};
        // OPTIONAL headphones: a 3D sound goes through the HRTF effect, which makes it 2 channels (the ears)
        BinauralXAPO* hrtf = d3 && o.binaural ? new BinauralXAPO : nullptr;
        XAUDIO2_EFFECT_DESCRIPTOR fx = {(IXAPO*)hrtf, TRUE, 2};
        XAUDIO2_EFFECT_CHAIN chain = {1, &fx};
        HRESULT hr = o.xa->CreateSourceVoice(&voice, &wf, 0, 20.0f, nullptr, &vs, hrtf ? &chain : nullptr);
        if (FAILED(hr) && hrtf) hr = o.xa->CreateSourceVoice(&voice, &wf, 0, 20.0f, nullptr, &vs), hrtf->Release(), hrtf = nullptr;
        if (hrtf) hrtf->Release();  // the voice holds it now
        if (FAILED(hr)) {
            voice = nullptr;
            return;
        }
        binaural = hrtf != nullptr;
        toReverb = vs.SendCount == 2;
        apply();
    }
    ~Buffer()
    {
        if (voice) voice->DestroyVoice();
    }

    // DirectSound's GetCurrentPosition (play cursor; the write cursor is not used by the game's code)
    unsigned position() const
    {
        unsigned n = frames();
        if (!n) return 0;
        unsigned long long f = (unsigned long long)framesNow();
        return (unsigned)(f % n) * frameBytes();
    }
    void setPosition(unsigned off)
    {
        unsigned f = off / frameBytes();
        framesAtStart = (double)f;
        clockStart = now_seconds();
        if (voice) {
            if (playing) voice->Stop();
            voice->FlushSourceBuffers();
            submitted = false;
            submitFrame = f;
            if (playing) start_voice();
        }
    }
    // Lock: up to two regions of the ring from `off`
    void lock(unsigned off, unsigned len, uint8_t** p1, unsigned* n1, uint8_t** p2, unsigned* n2)
    {
        off %= bytes ? bytes : 1;
        if (len > bytes) len = bytes;
        *p1 = ring.data() + off;
        *n1 = len <= bytes - off ? len : bytes - off;
        *p2 = len > *n1 ? ring.data() : nullptr;
        *n2 = len - *n1;
    }
    void start_voice()
    {
        if (!submitted) {
            // the whole ring, looping forever (as a looping DirectSound buffer), from the requested frame
            XAUDIO2_BUFFER xb = {};
            xb.AudioBytes = frames() * frameBytes();
            xb.pAudioData = ring.data();
            xb.PlayBegin = submitFrame < frames() ? submitFrame : 0;
            xb.LoopBegin = 0;
            xb.LoopLength = 0;
            xb.LoopCount = XAUDIO2_LOOP_INFINITE;
            voice->SubmitSourceBuffer(&xb);
            submitted = true;
        }
        voice->Start();
        samplesAtStart = samplesPlayed();
    }
    void play()
    {
        if (playing) return;
        clockStart = now_seconds();
        playing = true;
        if (voice) start_voice();
    }
    void stop()
    {
        if (!playing) return;
        framesAtStart = framesNow();
        if (voice) voice->Stop();
        playing = false;
    }
    void setFrequency(unsigned f)
    {
        if (f == freq) return;
        if (!voice) rebase();  // the voice's SamplesPlayed already counts at the new rate
        freq = f;
        apply();
    }
    void setVolume(long v)  // 1/100 dB (-10000 = silence), as IDirectSoundBuffer::SetVolume
    {
        volume = v;
        apply();
    }

    // ---- the DirectSound 3D model (software, "no virtualization": volume, stereo pan, Doppler) ----
    struct Out3D {
        float gain = 1, left = 1, right = 1, doppler = 1;
    };
    static float len3(const float* v) { return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
    Out3D model3D() const
    {
        Out3D o;
        const Params3D& p = p3d;
        float d = len3(p.pos);
        // DSBCAPS_MUTE3DATMAXDISTANCE: silent beyond the maximum distance; inside, the distance stops at max
        if (d > p.maxDist) {
            o.gain = 0;
            return o;
        }
        float minD = p.minDist > 0 ? p.minDist : 1e-6f;
        if (d > minD) o.gain = minD / (minD + output().rolloff * (d - minD));  // inverse distance rolloff
        // sound cone: full inside the inside angle, coneOutsideVolume outside, linear (in dB) in between
        if (p.coneInside < 360 && d > 0) {
            float cl = len3(p.cone);
            if (cl > 0) {
                float c = -(p.cone[0] * p.pos[0] + p.cone[1] * p.pos[1] + p.cone[2] * p.pos[2]) / (cl * d);
                float ang = acosf(c < -1 ? -1 : c > 1 ? 1 : c) * 2.0f * 57.29578f;  // full angle to the listener
                float in = (float)p.coneInside, out = (float)(p.coneOutside < p.coneInside ? p.coneInside : p.coneOutside);
                float db = 0;
                if (ang >= out) db = (float)p.coneOutsideVolume;
                else if (ang > in && out > in) db = (float)p.coneOutsideVolume * (ang - in) / (out - in);
                o.gain *= powf(10.0f, db / 2000.0f);
            }
        }
        // stereo pan from the direction (listener +x is right): equal power, centre when on the listener
        float s = d > 1e-4f ? p.pos[0] / d : 0;
        float a = (s + 1) * 0.25f * 3.14159265f;
        o.left = cosf(a) * 1.41421356f;
        o.right = sinf(a) * 1.41421356f;
        if (o.left > 1) o.left = 1;
        if (o.right > 1) o.right = 1;
        // Doppler (listener at rest): speed of sound 343.3 m/s, distance and Doppler factors 1
        if (d > 1e-4f) {
            float vr = (p.vel[0] * p.pos[0] + p.vel[1] * p.pos[1] + p.vel[2] * p.pos[2]) / d;  // away from listener
            const float c = 343.3f;
            if (vr > c * 0.9f) vr = c * 0.9f;
            if (vr < -c * 0.9f) vr = -c * 0.9f;
            o.doppler = c / (c + vr);
        }
        return o;
    }

    // volume, output matrix and frequency ratio of the voice from the DirectSound values
    // OPTIONAL surround: the 3D sound's direction over all the speakers (X3DAudio), at the same loudness as the
    // stereo centre (energy 2, as DirectSound's 0 dB on both); distance and Doppler stay ours (flat curve here)
    static void surround(const Params3D& p, unsigned dst, float* out)
    {
        Output& o = output();
        static X3DAUDIO_DISTANCE_CURVE_POINT flatPts[2] = {{0.0f, 1.0f}, {1.0f, 1.0f}};
        static X3DAUDIO_DISTANCE_CURVE flat = {flatPts, 2};
        X3DAUDIO_LISTENER lis = {};
        lis.OrientFront = {0, 0, 1};
        lis.OrientTop = {0, 1, 0};
        X3DAUDIO_EMITTER em = {};
        em.OrientFront = {0, 0, 1};
        em.OrientTop = {0, 1, 0};
        em.Position = {p.pos[0], p.pos[1], p.pos[2]};
        em.ChannelCount = 1;
        em.CurveDistanceScaler = 1;
        em.pVolumeCurve = &flat;
        em.DopplerScaler = 1;
        float mono[8] = {};
        X3DAUDIO_DSP_SETTINGS dsp = {};
        dsp.SrcChannelCount = 1;
        dsp.DstChannelCount = dst;
        dsp.pMatrixCoefficients = mono;
        X3DAudioCalculate(o.x3d, &lis, &em, X3DAUDIO_CALCULATE_MATRIX, &dsp);
        float e = 0;
        for (unsigned d = 0; d < dst; d++) e += mono[d] * mono[d];
        float k = e > 0 ? sqrtf(2.0f / e) : 0;
        for (unsigned d = 0; d < dst; d++) out[d] = mono[d] * k > 1 ? 1 : mono[d] * k;
    }

    void apply()
    {
        if (!voice) return;
        float amp = volume <= -10000 ? 0.0f : powf(10.0f, (float)volume / 2000.0f);
        unsigned dst = output().channels;
        // XAudio2 matrix: level of source channel s in output channel d = m[channels * d + s]; outputs 0 / 1 are the
        // front left / right in every channel mask
        float m[2 * 8] = {};
        if (dst > 8) dst = 2;
        m[0] = 1, m[channels * 1 + (channels - 1)] = 1;  // 2D: mono to both fronts (DirectSound's centre pan), stereo as is
        if (channels == 1) m[1] = 1;
        float ratio = (float)freq / (float)rate;
        unsigned src = channels;  // the voice's output channels (2 after the HRTF effect)
        if (binaural) {
            // the HRTF places the sound; the voice keeps the distance / cone gain and the Doppler. Direction in Steam
            // Audio's space: DirectSound's +z front is its -z. Within 1 unit (a sound on Max) the HRTF fades out
            // towards the plain sound on both ears, so nothing jumps sideways as it passes through the head.
            Out3D o = model3D();
            amp *= o.gain;
            ratio *= o.doppler;
            const float* q = p3d.pos;
            float d = len3(q);
            BinauralParams bp = {{0, 0, -1}, 0};
            if (d > 1e-4f) {
                bp.dir[0] = q[0] / d, bp.dir[1] = q[1] / d, bp.dir[2] = -q[2] / d;
                bp.blend = d >= 1 ? 1.0f : d;
            }
            voice->SetEffectParameters(0, &bp, sizeof bp);
            src = 2;
            m[0] = 1, m[1] = 0, m[2] = 0, m[3] = 1;  // left ear -> left, right ear -> right (the output is stereo)
            dst = 2;
        } else if (is3D) {
            Out3D o = model3D();
            amp *= o.gain;
            ratio *= o.doppler;
            float g[8] = {o.left, o.right};
            if (dst > 2) surround(p3d, dst, g);
            for (unsigned d = 0; d < dst; d++)
                for (unsigned s = 0; s < channels; s++)
                    m[channels * d + s] = g[d] / channels;  // a stereo 3D buffer is mixed to mono
        }
        if (ratio > 20) ratio = 20;
        if (ratio < 1.0f / 1024) ratio = 1.0f / 1024;
        Output& out = output();
        voice->SetOutputMatrix(out.master, src, dst, m);
        if (toReverb && out.reverb) {  // the room: the sound's level (the volume below: distance too), no pan
            float r[2 * 2];
            for (unsigned d = 0; d < 2; d++)
                for (unsigned s = 0; s < src; s++) r[src * d + s] = out.reverbSend / src;
            voice->SetOutputMatrix(out.reverb, src, 2, r);
        }
        voice->SetVolume(amp);
        voice->SetFrequencyRatio(ratio);
    }
};
