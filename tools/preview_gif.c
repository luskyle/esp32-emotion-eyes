/*
 * Host preview: renders an animated sequence of raw RGB888 frames so
 * tools/preview.gif (or any encoder) can show how the eyes move.
 *
 * Usage: preview_gif <out.raw> <seconds> <fps> [emotion|-1 = auto cycle|-2 = demo all]
 *
 * In demo mode (-2) every emotion is shown in order for `seconds` each.
 */
#include "../main/eye_core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void put565(uint8_t *dst, uint16_t p)
{
    dst[0] = (uint8_t)(((p >> 11) & 31) * 255 / 31);
    dst[1] = (uint8_t)(((p >> 5) & 63) * 255 / 63);
    dst[2] = (uint8_t)((p & 31) * 255 / 31);
}

int main(int argc, char **argv)
{
    const char *out = argc > 1 ? argv[1] : "preview.raw";
    float secs = argc > 2 ? (float)atof(argv[2]) : 12.0f;
    float fps = argc > 3 ? (float)atof(argv[3]) : 20.0f;
    int emo = argc > 4 ? atoi(argv[4]) : -1;   /* -1 = auto cycle, -2 = demo all */

    eye_render_init();
    static uint16_t fbL[EYE_W * EYE_H], fbR[EYE_W * EYE_H];
    static EmotionEngine eng;
    static FrameState fs;
    emotion_init(&eng);
    eng.auto_mode = (emo == -1) ? 1 : 0;
    if (emo >= 0) emotion_set(&eng, emo);

    FILE *f = fopen(out, "wb");
    if (!f) { perror("fopen"); return 1; }

    if (emo == -2) {
        /* demo: each emotion in order, `secs` seconds each; the brightness
         * fade between emotions is kept visible so the blink is shown too */
        int per = (int)(secs * fps);
        int settle = (int)(0.65f * fps);   /* past the fade-out transition */
        /* start the first emotion fully visible */
        emotion_set(&eng, 0);
        for (int i = 0; i < settle; i++) {
            emotion_tick(&eng, 1.0f / fps);
            memset(&fs, 0, sizeof(fs));
            emotion_frame(&eng, &fs);
        }
        for (int e = 0; e < EMO_COUNT; e++) {
            if (e > 0) emotion_set(&eng, e);
            for (int i = 0; i < per; i++) {
                emotion_tick(&eng, 1.0f / fps);
                memset(&fs, 0, sizeof(fs));
                emotion_frame(&eng, &fs);
                eye_render_frame(fbL, fbR, &fs);
                for (int y = 0; y < EYE_H; y++) {
                    for (int x = 0; x < EYE_W; x++) {
                        uint8_t px[3];
                        put565(px, fbL[y * EYE_W + x]);
                        fwrite(px, 1, 3, f);
                        put565(px, fbR[y * EYE_W + x]);
                        fwrite(px, 1, 3, f);
                    }
                }
            }
        }
        fclose(f);
        fprintf(stderr, "wrote %d frames (%dx%d) to %s\n", per * EMO_COUNT, EYE_W * 2, EYE_H, out);
        return 0;
    }

    /* settle past the initial transition blink so the preview starts open */
    for (int i = 0; i < (int)(1.5f * fps); i++) {
        emotion_tick(&eng, 1.0f / fps);
        memset(&fs, 0, sizeof(fs));
        emotion_frame(&eng, &fs);
    }
    int frames = (int)(secs * fps);
    for (int i = 0; i < frames; i++) {
        emotion_tick(&eng, 1.0f / fps);
        memset(&fs, 0, sizeof(fs));
        emotion_frame(&eng, &fs);
        eye_render_frame(fbL, fbR, &fs);
        for (int y = 0; y < EYE_H; y++) {
            for (int x = 0; x < EYE_W; x++) {
                uint8_t px[3];
                put565(px, fbL[y * EYE_W + x]);
                fwrite(px, 1, 3, f);
                put565(px, fbR[y * EYE_W + x]);
                fwrite(px, 1, 3, f);
            }
        }
    }
    fclose(f);
    fprintf(stderr, "wrote %d frames (%dx%d) to %s\n", frames, EYE_W * 2, EYE_H, out);
    return 0;
}
