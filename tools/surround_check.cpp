// Print the speaker levels sndmfc's surround output gives a 3D sound in several directions (src/sndmfc/backend.h,
// Buffer::surround), for 5.1 and 7.1. Build: tools\build_surround_check.bat
#include <stdio.h>
#include "../src/sndmfc/backend.h"

int main()
{
    struct Layout {
        const char* name;
        unsigned ch;
        DWORD mask;
        const char* labels;
    } layouts[] = {{"5.1", 6, SPEAKER_5POINT1, "FL    FR    C     LFE   BL    BR"},
                   {"7.1", 8, SPEAKER_7POINT1_SURROUND, "FL    FR    C     LFE   BL    BR    SL    SR"}};
    struct Dir {
        const char* name;
        float x, y, z;
    } dirs[] = {{"front", 0, 0, 5}, {"front-right", 3.5f, 0, 3.5f}, {"right", 5, 0, 0}, {"back-right", 3.5f, 0, -3.5f},
                {"back", 0, 0, -5}, {"left", -5, 0, 0}, {"below (feet)", 0, -1.7f, 0}};
    for (auto& l : layouts) {
        Output& o = output();
        o.channels = l.ch;
        o.channelMask = l.mask;
        X3DAudioInitialize(l.mask, X3DAUDIO_SPEED_OF_SOUND, o.x3d);
        printf("%s            %s\n", l.name, l.labels);
        for (auto& d : dirs) {
            Params3D p;
            p.pos[0] = d.x, p.pos[1] = d.y, p.pos[2] = d.z;
            float g[8] = {};
            Buffer::surround(p, l.ch, g);
            printf("  %-14s", d.name);
            for (unsigned i = 0; i < l.ch; i++) printf("%.2f  ", g[i]);
            printf("\n");
        }
    }
    return 0;
}
