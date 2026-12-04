// Compare our MS ADPCM decoder (src/sndmfc/loader.h) with Windows' ACM codec on WAV files dumped by the game
// (SNDMFC_DUMP=<n> -> <game>\sndmfc_dump). Usage: adpcm_check <dir>
// Build: tools\build_adpcm_check.bat
#include <windows.h>
#include <mmreg.h>
#include <msacm.h>
#include <stdio.h>
#include <string>
#include <vector>
#include "../src/sndmfc/loader.h"

int main(int argc, char** argv)
{
    if (argc < 2) return printf("usage: adpcm_check <dir>\n"), 1;
    std::string dir = argv[1];
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "\\*.wav").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return printf("no files\n"), 1;
    int files = 0, bad = 0;
    do {
        std::string path = dir + "\\" + fd.cFileName;
        FILE* f = fopen(path.c_str(), "rb");
        std::vector<char> bytes;
        if (f) {
            fseek(f, 0, SEEK_END);
            bytes.resize(ftell(f));
            fseek(f, 0, SEEK_SET);
            fread(bytes.data(), 1, bytes.size(), f);
            fclose(f);
        }
        WaveLoader ld;
        if (!ld.parse(bytes.data(), (unsigned)bytes.size())) {
            printf("%-60s parse failed\n", fd.cFileName);
            continue;
        }
        if (ld.format != 2) continue;
        // ours
        std::vector<int16_t> mine((size_t)ld.length * ld.channels);
        ld.setDataOffset(0);
        unsigned got = ld.read((uint8_t*)mine.data(), ld.length);
        // ACM: the source format is the file's fmt chunk
        const uint8_t* p = (const uint8_t*)bytes.data();
        const uint8_t* fmt = nullptr;
        for (unsigned off = 12; off + 8 <= bytes.size();) {
            unsigned sz = WaveLoader::u32(p + off + 4);
            if (!memcmp(p + off, "fmt ", 4)) fmt = p + off + 8;
            off += 8 + ((sz + 1) & ~1u);
        }
        WAVEFORMATEX dst = {WAVE_FORMAT_PCM, (WORD)ld.channels, ld.rate, ld.rate * ld.channels * 2, (WORD)(ld.channels * 2), 16, 0};
        HACMSTREAM s;
        MMRESULT r = acmStreamOpen(&s, nullptr, (WAVEFORMATEX*)fmt, &dst, nullptr, 0, 0, ACM_STREAMOPENF_NONREALTIME);
        if (r) {
            printf("%-60s acmStreamOpen %u\n", fd.cFileName, r);
            continue;
        }
        DWORD outBytes = 0;
        acmStreamSize(s, ld.dataSize, &outBytes, ACM_STREAMSIZEF_SOURCE);
        std::vector<uint8_t> src(ld.data, ld.data + ld.dataSize), out(outBytes + 64);
        ACMSTREAMHEADER hd = {sizeof hd};
        hd.pbSrc = src.data();
        hd.cbSrcLength = (DWORD)src.size();
        hd.pbDst = out.data();
        hd.cbDstLength = (DWORD)out.size();
        acmStreamPrepareHeader(s, &hd, 0);
        acmStreamConvert(s, &hd, ACM_STREAMCONVERTF_START | ACM_STREAMCONVERTF_END);
        acmStreamUnprepareHeader(s, &hd, 0);
        acmStreamClose(s, 0);
        const int16_t* ref = (const int16_t*)out.data();
        size_t nref = hd.cbDstLengthUsed / 2, n = (size_t)got * ld.channels;
        size_t cmp = n < nref ? n : nref, diff = 0;
        int maxd = 0;
        for (size_t i = 0; i < cmp; i++) {
            int d = abs(mine[i] - ref[i]);
            if (d) diff++;
            if (d > maxd) maxd = d;
        }
        files++;
        bool ok = maxd <= 1 && (n > nref ? n - nref : nref - n) <= ld.channels * ld.samplesPerBlock;
        if (!ok) bad++;
        printf("%-60s %s ours %zu acm %zu samples, %zu differ, max diff %d\n", fd.cFileName, ok ? "ok " : "BAD", n,
               nref, diff, maxd);
    } while (FindNextFileA(h, &fd));
    printf("%d ADPCM files, %d bad\n", files, bad);
    return bad ? 2 : 0;
}
