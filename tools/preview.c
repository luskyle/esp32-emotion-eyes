/*
 * Host preview renderer: renders every emotion into a 2x2 grid PPM.
 * Usage: preview <out.ppm>
 */
#include "../main/eye_core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void put565(uint8_t *dst, uint16_t p)
{
    /* RGB565 -> RGB888 */
    int r = ((p >> 11) & 31) * 255 / 31;
    int g = ((p >> 5) & 63) * 255 / 63;
    int b = (p & 31) * 255 / 31;
    dst[0] = (uint8_t)r;
    dst[1] = (uint8_t)g;
    dst[2] = (uint8_t)b;
}

int main(int argc, char **argv)
{
    const char *out = argc > 1 ? argv[1] : "preview.ppm";
    eye_render_init();

    int cols = 2, rows = (EMO_COUNT + 1) / 2;
    int w = 480 * cols, h = 240 * rows;
    uint8_t *img = calloc((size_t)w * h * 3, 1);
    if (!img) return 1;

    static uint16_t fbL[EYE_W * EYE_H], fbR[EYE_W * EYE_H];
    EmotionEngine eng;
    FrameState fs;

    for (int emo = 0; emo < EMO_COUNT; emo++) {
        emotion_init(&eng);
        eng.auto_mode = 0;
        emotion_set(&eng, emo);
        /* advance into the emotion past the transition blink */
        for (int i = 0; i < 30; i++) emotion_tick(&eng, 0.033f);
        memset(&fs, 0, sizeof(fs));
        emotion_frame(&eng, &fs);
        memset(fbL, 0, sizeof(fbL));
        memset(fbR, 0, sizeof(fbR));
        eye_render_frame(fbL, fbR, &fs);

        int cx = (emo % cols) * 480;
        int cy = (emo / cols) * 240;
        for (int y = 0; y < EYE_H; y++) {
            for (int x = 0; x < EYE_W; x++) {
                uint8_t *pl = img + ((size_t)(cy + y) * w + (cx + x)) * 3;
                uint8_t *pr = img + ((size_t)(cy + y) * w + (cx + EYE_W + x)) * 3;
                put565(pl, fbL[y * EYE_W + x]);
                put565(pr, fbR[y * EYE_W + x]);
            }
        }
        printf("%d %s ok\n", emo, EMO_NAMES[emo]);
    }

    FILE *f = fopen(out, "wb");
    if (!f) { perror("fopen"); return 1; }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    fwrite(img, 1, (size_t)w * h * 3, f);
    fclose(f);
    free(img);
    return 0;
}
