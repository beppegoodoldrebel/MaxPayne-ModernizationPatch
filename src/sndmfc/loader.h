// Wave loader: the part of the original S_WaveLoader the sound code uses. The file is read through the game's file
// system (R_File: loose files and .ras archives), RIFF WAVE with PCM (format 1) or MS ADPCM (format 2) data;
// the output is PCM (ADPCM -> 16 bit). getData behaves as the original (0x1000dd40): it fills the request,
// restarting at the loop start while loops are left, and at the end pads with silence and returns 0.
// Unlike the original, the reported average byte rate is the PCM one (rate x block align): the original reported
// the ADPCM header's rate x 4, which modern DirectSound rejects (docs/sound_diagnosis.md).
#pragma once
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <algorithm>
#include <map>
#include <string>
#include <vector>
#include "imports.h"

// File data shared by the loaders of the same file, reference counted, as in the original (S_WaveLoader+0x1c4):
// sounds are created again while the game runs (copies, re-created effects), at times when the archive the file came
// from is no longer reachable through the file system, so a second open must not go back to it.
struct SharedFile {
    int ref = 0;
    std::vector<char> bytes;
};
inline std::map<std::string, SharedFile*>& shared_files()
{
    static std::map<std::string, SharedFile*> m;
    return m;
}
inline std::string file_key(const char* name)
{
    std::string k(name);
    for (char& c : k) c = c == '/' ? '\\' : (char)tolower((unsigned char)c);
    return k;
}

struct WaveLoader {
    char* file = nullptr;  // whole file (read through R_FileStream)
    SharedFile* shared = nullptr;
    std::string key;
    unsigned fileSize = 0;
    const uint8_t* data = nullptr;  // "data" chunk
    unsigned dataSize = 0;
    unsigned format = 0, channels = 0, rate = 0, bits = 0;  // output format (bits of the PCM produced)
    unsigned blockAlign = 0, samplesPerBlock = 0;          // ADPCM blocks
    int coef[256][2] = {};
    unsigned numCoef = 0;
    unsigned length = 0;     // samples per channel
    unsigned pos = 0;        // next output sample (per channel)
    unsigned loopStart = 0;  // sample the loops restart at (the original's +0x144)
    int loopsLeft = 0;       // the original's +0x14c
    // ADPCM decode cache: one block
    std::vector<int16_t> block;
    int cachedBlock = -1;

    ~WaveLoader()
    {
        if (shared && --shared->ref == 0) {
            shared_files().erase(key);
            delete shared;
        }
    }

    static uint16_t u16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
    static uint32_t u32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

    // false: missing file or unsupported format
    bool open(const char* name)
    {
        key = file_key(name);
        auto it = shared_files().find(key);
        if (it != shared_files().end()) shared = it->second;
        else {
            void* st = imp::stream_open(name);
            if (!st) return false;  // not found
            unsigned size = imp::stream_size(st);
            SharedFile* sf = new SharedFile;
            sf->bytes.resize(size);
            unsigned got = size ? imp::stream_read(st, sf->bytes.data(), size) : 0;
            imp::stream_close(st);
            sf->bytes.resize(got);
            shared = sf;
            shared_files()[key] = sf;
        }
        shared->ref++;
        return parse(shared->bytes.data(), (unsigned)shared->bytes.size());
    }

    // the RIFF WAVE header and data of a whole file in memory (kept alive by the caller)
    bool parse(char* bytes, unsigned size)
    {
        fileSize = size;
        if (fileSize < 12) return false;
        file = bytes;
        const uint8_t* p = (const uint8_t*)file;
        if (memcmp(p, "RIFF", 4) || memcmp(p + 8, "WAVE", 4)) return false;
        const uint8_t* fmt = nullptr;
        unsigned fmtSize = 0;
        for (unsigned off = 12; off + 8 <= fileSize;) {
            unsigned sz = u32(p + off + 4);
            if (!memcmp(p + off, "fmt ", 4)) fmt = p + off + 8, fmtSize = sz;
            if (!memcmp(p + off, "data", 4)) {
                data = p + off + 8;
                dataSize = sz <= fileSize - off - 8 ? sz : fileSize - off - 8;
            }
            off += 8 + ((sz + 1) & ~1u);
        }
        if (!fmt || fmtSize < 16 || !data) return false;
        format = u16(fmt);
        channels = u16(fmt + 2);
        rate = u32(fmt + 4);
        blockAlign = u16(fmt + 12);
        bits = u16(fmt + 14);
        if (!channels || channels > 2 || !rate) return false;
        if (format == 1) {
            if (bits != 8 && bits != 16) return false;
            length = dataSize / (channels * (bits / 8));
            return true;
        }
        if (format == 2 && fmtSize >= 22) {
            samplesPerBlock = u16(fmt + 18);
            numCoef = u16(fmt + 20);
            if (numCoef > 256 || fmtSize < 22 + numCoef * 4u || !samplesPerBlock || !blockAlign) return false;
            for (unsigned i = 0; i < numCoef; i++) {
                coef[i][0] = (int16_t)u16(fmt + 22 + i * 4);
                coef[i][1] = (int16_t)u16(fmt + 24 + i * 4);
            }
            bits = 16;
            unsigned blocks = dataSize / blockAlign;
            length = blocks * samplesPerBlock;
            unsigned rest = dataSize % blockAlign;  // a final short block
            if (rest > 7 * channels) length += 2 + (rest - 7 * channels) * 2 / channels;
            block.resize(samplesPerBlock * channels);
            return true;
        }
        return false;
    }

    unsigned frameBytes() const { return channels * (bits / 8); }
    unsigned avgBytesPerSecond() const { return rate * frameBytes(); }

    void setDataOffset(unsigned sample) { pos = sample < length ? sample : (length ? length - 1 : 0); }

    // MS ADPCM block decode into the cache
    void decodeBlock(int b)
    {
        static const int adapt[16] = {230, 230, 230, 230, 307, 409, 512, 614, 768, 614, 512, 409, 307, 230, 230, 230};
        unsigned off = (unsigned)b * blockAlign;
        unsigned avail = dataSize - off < blockAlign ? dataSize - off : blockAlign;
        const uint8_t* p = data + off;
        std::fill(block.begin(), block.end(), (int16_t)0);
        cachedBlock = b;
        unsigned ch = channels;
        if (avail < 7 * ch) return;
        int pred[2], delta[2], s1[2], s2[2];
        for (unsigned c = 0; c < ch; c++) pred[c] = p[c] < numCoef ? p[c] : 0;
        for (unsigned c = 0; c < ch; c++) delta[c] = (int16_t)u16(p + ch + c * 2);
        for (unsigned c = 0; c < ch; c++) s1[c] = (int16_t)u16(p + 3 * ch + c * 2);
        for (unsigned c = 0; c < ch; c++) s2[c] = (int16_t)u16(p + 5 * ch + c * 2);
        for (unsigned c = 0; c < ch; c++) block[c] = (int16_t)s2[c], block[ch + c] = (int16_t)s1[c];
        unsigned n = 2 * ch, total = samplesPerBlock * ch;
        for (unsigned i = 7 * ch; i < avail && n < total; i++) {
            for (int half = 0; half < 2 && n < total; half++) {
                unsigned c = n % ch;
                int nib = half ? p[i] & 15 : p[i] >> 4;
                int snib = nib & 8 ? nib - 16 : nib;
                int v = ((s1[c] * coef[pred[c]][0] + s2[c] * coef[pred[c]][1]) >> 8) + snib * delta[c];  // arithmetic shift, as the codec
                v = v < -32768 ? -32768 : v > 32767 ? 32767 : v;
                s2[c] = s1[c];
                s1[c] = v;
                delta[c] = (adapt[nib] * delta[c]) >> 8;
                if (delta[c] < 16) delta[c] = 16;
                block[n++] = (int16_t)v;
            }
        }
    }

    // copy `frames` frames from pos into dst (dst may be null: skip); returns frames copied
    unsigned read(uint8_t* dst, unsigned frames)
    {
        unsigned left = length > pos ? length - pos : 0;
        if (frames > left) frames = left;
        unsigned fb = frameBytes();
        if (format == 1) {
            if (dst) memcpy(dst, data + (size_t)pos * fb, (size_t)frames * fb);
            pos += frames;
            return frames;
        }
        unsigned done = 0;
        while (done < frames) {
            int b = (int)(pos / samplesPerBlock);
            unsigned in = pos % samplesPerBlock;
            unsigned n = samplesPerBlock - in;
            if (n > frames - done) n = frames - done;
            if (dst) {
                if (b != cachedBlock) decodeBlock(b);
                memcpy(dst + (size_t)done * fb, &block[in * channels], (size_t)n * fb);
            }
            pos += n;
            done += n;
        }
        return frames;
    }

    // the original's getData: nonzero while data remains, 0 once the sound has ended (rest padded with silence)
    int getData(void* dst, unsigned bytes)
    {
        unsigned fb = frameBytes();
        uint8_t* d = (uint8_t*)dst;
        for (;;) {
            unsigned want = bytes / fb;
            unsigned got = read(d, want);
            if (got >= want) return 1;
            if (d) d += got * fb;
            bytes -= got * fb;
            if (loopsLeft != 0) loopsLeft--;
            if (loopsLeft != 0 && length) {
                setDataOffset(loopStart);
                continue;
            }
            if (d) memset(d, bits == 8 ? 0x80 : 0, bytes);
            return 0;
        }
    }
};
