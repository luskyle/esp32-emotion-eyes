/*
 * Blue tech-anime eyeball renderer for ESP32-S3-DualEye-LCD-1.28.
 *
 * Pure C, no ESP-IDF dependency: the same code runs on the host for preview
 * and on the ESP32-S3.  The eye is one electric-blue iris orb: no eyelids,
 * no eyebrow, no sclera.  Blinking is done by fading the whole eye's
 * brightness.
 *
 * Each emotion picks a complete eyeball design ("mood"): iris gradient,
 * fibres, broken rings, outer halo, gloss and a dedicated pupil shape.
 *
 * Coordinate system: 240x240, origin top-left, y grows downward.
 * Pixels are native little-endian RGB565; the display layer swaps bytes for
 * DMA to the GC9A01 panels.
 */

#include "eye_core.h"
#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979f
#endif

#define CX8 ((int32_t)(EYE_CX * 256.0f))
#define CY8 ((int32_t)(EYE_CY * 256.0f))
#define R8  ((int32_t)(EYE_R * 256.0f))
#define R2  ((int64_t)R8 * R8)
#define RAD_LUT 128
#define MAX_R2 16384          /* covers radius up to 128 px */

#define PUP_SZ 64             /* pupil mask resolution */
#define PUP_UNIT 25.6f        /* mask pixels per pupil radius (64 wide = 2.5 r) */
#define PUP_CENTER 32.0f

/* ---------- per-mood whole-eye design ---------- */
typedef struct {
    float k1a, k1b;
    float bright, center_boost;
    float fib_amp;
    int fib_freq;
    float ring1_pos, ring1_w, ring1_gain;
    float ring2_pos, ring2_w, ring2_gain;
    float crescent_gain, rim_gain;
    int arc_seg;
    float arc_gain;
    int spiral_mode;
    float halo_len;
    int halo_seg1, halo_seg2;
    float halo_speed1, halo_speed2;
    float top_gain, bot_gain;
    float bg_aura;
    float g_rx, g_ry, g_theta, g_alpha, g_dx, g_dy;
    float d_r, d_dx, d_dy, d_alpha;
    float sparkle_alpha;
    float sweep_speed;
} MoodDef;

static const MoodDef MOODS[MOOD_COUNT] = {
    /* CALM: balanced tech iris, steady gloss */
    { .k1a = 0.24f, .k1b = 0.88f, .bright = 1.00f, .center_boost = 0.45f,
      .fib_amp = 0.52f, .fib_freq = 1,
      .ring1_pos = 0.70f, .ring1_w = 0.016f, .ring1_gain = 0.72f,
      .ring2_pos = 0.82f, .ring2_w = 0.011f, .ring2_gain = 0.42f,
      .crescent_gain = 0.42f, .rim_gain = 0.36f,
      .arc_seg = 2, .arc_gain = 0.55f, .spiral_mode = 0,
      .halo_len = 0.70f, .halo_seg1 = 3, .halo_seg2 = 4,
      .halo_speed1 = 0.60f, .halo_speed2 = 0.35f,
      .top_gain = 0.62f, .bot_gain = 1.30f, .bg_aura = 1.00f,
      .g_rx = 21.0f, .g_ry = 27.0f, .g_theta = -0.34f, .g_alpha = 0.92f,
      .g_dx = -34.0f, .g_dy = -35.0f,
      .d_r = 10.5f, .d_dx = 38.0f, .d_dy = 36.0f, .d_alpha = 0.86f,
      .sparkle_alpha = 0.55f, .sweep_speed = 1.00f },
    /* WARM: happy, brighter and wider rings, bigger glossy smile */
    { .k1a = 0.30f, .k1b = 0.92f, .bright = 1.08f, .center_boost = 0.68f,
      .fib_amp = 0.42f, .fib_freq = 1,
      .ring1_pos = 0.56f, .ring1_w = 0.024f, .ring1_gain = 0.85f,
      .ring2_pos = 0.78f, .ring2_w = 0.020f, .ring2_gain = 0.58f,
      .crescent_gain = 0.36f, .rim_gain = 0.34f,
      .arc_seg = 2, .arc_gain = 0.68f, .spiral_mode = 0,
      .halo_len = 0.84f, .halo_seg1 = 6, .halo_seg2 = 5,
      .halo_speed1 = 1.10f, .halo_speed2 = 0.70f,
      .top_gain = 0.72f, .bot_gain = 1.28f, .bg_aura = 1.12f,
      .g_rx = 24.0f, .g_ry = 24.0f, .g_theta = -0.22f, .g_alpha = 0.95f,
      .g_dx = -32.0f, .g_dy = -34.0f,
      .d_r = 11.0f, .d_dx = 37.0f, .d_dy = 30.0f, .d_alpha = 0.90f,
      .sparkle_alpha = 0.75f, .sweep_speed = 1.15f },
    /* AFFECTION: strong inner light, paired soft rings, doubled gloss */
    { .k1a = 0.20f, .k1b = 0.86f, .bright = 1.05f, .center_boost = 0.80f,
      .fib_amp = 0.36f, .fib_freq = 1,
      .ring1_pos = 0.44f, .ring1_w = 0.026f, .ring1_gain = 0.90f,
      .ring2_pos = 0.66f, .ring2_w = 0.022f, .ring2_gain = 0.56f,
      .crescent_gain = 0.30f, .rim_gain = 0.38f,
      .arc_seg = 2, .arc_gain = 0.62f, .spiral_mode = 0,
      .halo_len = 0.74f, .halo_seg1 = 2, .halo_seg2 = 4,
      .halo_speed1 = 0.80f, .halo_speed2 = 0.50f,
      .top_gain = 0.70f, .bot_gain = 1.30f, .bg_aura = 1.10f,
      .g_rx = 22.0f, .g_ry = 28.0f, .g_theta = -0.30f, .g_alpha = 0.98f,
      .g_dx = -33.0f, .g_dy = -34.0f,
      .d_r = 13.0f, .d_dx = 36.0f, .d_dy = 34.0f, .d_alpha = 0.95f,
      .sparkle_alpha = 0.70f, .sweep_speed = 1.05f },
    /* HYPER: excited, bright sharp rings, fast halo, lots of glints */
    { .k1a = 0.28f, .k1b = 0.94f, .bright = 1.12f, .center_boost = 0.92f,
      .fib_amp = 0.55f, .fib_freq = 2,
      .ring1_pos = 0.50f, .ring1_w = 0.012f, .ring1_gain = 0.88f,
      .ring2_pos = 0.68f, .ring2_w = 0.010f, .ring2_gain = 0.78f,
      .crescent_gain = 0.26f, .rim_gain = 0.42f,
      .arc_seg = 6, .arc_gain = 0.72f, .spiral_mode = 0,
      .halo_len = 0.90f, .halo_seg1 = 10, .halo_seg2 = 8,
      .halo_speed1 = 1.80f, .halo_speed2 = 1.25f,
      .top_gain = 0.75f, .bot_gain = 1.32f, .bg_aura = 1.20f,
      .g_rx = 21.0f, .g_ry = 30.0f, .g_theta = -0.34f, .g_alpha = 1.00f,
      .g_dx = -34.0f, .g_dy = -35.0f,
      .d_r = 11.5f, .d_dx = 38.0f, .d_dy = 34.0f, .d_alpha = 0.95f,
      .sparkle_alpha = 1.00f, .sweep_speed = 1.25f },
    /* ALERT: surprised, crisp thin outer ring and small sharp catchlight */
    { .k1a = 0.36f, .k1b = 0.90f, .bright = 1.02f, .center_boost = 0.32f,
      .fib_amp = 0.38f, .fib_freq = 1,
      .ring1_pos = 0.86f, .ring1_w = 0.014f, .ring1_gain = 0.92f,
      .ring2_pos = 0.94f, .ring2_w = 0.008f, .ring2_gain = 0.50f,
      .crescent_gain = 0.24f, .rim_gain = 0.46f,
      .arc_seg = 1, .arc_gain = 0.34f, .spiral_mode = 0,
      .halo_len = 0.42f, .halo_seg1 = 4, .halo_seg2 = 6,
      .halo_speed1 = 0.42f, .halo_speed2 = 0.26f,
      .top_gain = 0.58f, .bot_gain = 1.22f, .bg_aura = 0.95f,
      .g_rx = 12.0f, .g_ry = 15.0f, .g_theta = -0.28f, .g_alpha = 1.00f,
      .g_dx = -30.0f, .g_dy = -34.0f,
      .d_r = 7.0f, .d_dx = 32.0f, .d_dy = 26.0f, .d_alpha = 0.95f,
      .sparkle_alpha = 0.30f, .sweep_speed = 0.85f },
    /* SHARP: angry, dense needle fibres, hard dark ring, narrow glare */
    { .k1a = 0.16f, .k1b = 0.80f, .bright = 0.94f, .center_boost = 0.50f,
      .fib_amp = 0.82f, .fib_freq = 4,
      .ring1_pos = 0.46f, .ring1_w = 0.009f, .ring1_gain = 0.98f,
      .ring2_pos = 0.60f, .ring2_w = 0.008f, .ring2_gain = 0.32f,
      .crescent_gain = 0.18f, .rim_gain = 0.46f,
      .arc_seg = 1, .arc_gain = 0.75f, .spiral_mode = 0,
      .halo_len = 0.50f, .halo_seg1 = 2, .halo_seg2 = 2,
      .halo_speed1 = 1.40f, .halo_speed2 = 0.95f,
      .top_gain = 0.48f, .bot_gain = 1.10f, .bg_aura = 0.85f,
      .g_rx = 15.0f, .g_ry = 20.0f, .g_theta = -0.20f, .g_alpha = 0.95f,
      .g_dx = -29.0f, .g_dy = -38.0f,
      .d_r = 8.0f, .d_dx = 34.0f, .d_dy = 30.0f, .d_alpha = 0.78f,
      .sparkle_alpha = 0.65f, .sweep_speed = 1.18f },
    /* MELANCHOLY: sad, muted diffuse wide rings, strong bottom reflection */
    { .k1a = 0.28f, .k1b = 0.92f, .bright = 0.78f, .center_boost = 0.40f,
      .fib_amp = 0.30f, .fib_freq = 1,
      .ring1_pos = 0.60f, .ring1_w = 0.050f, .ring1_gain = 0.40f,
      .ring2_pos = 0.82f, .ring2_w = 0.040f, .ring2_gain = 0.26f,
      .crescent_gain = 0.90f, .rim_gain = 0.26f,
      .arc_seg = 1, .arc_gain = 0.26f, .spiral_mode = 0,
      .halo_len = 0.55f, .halo_seg1 = 1, .halo_seg2 = 2,
      .halo_speed1 = 0.24f, .halo_speed2 = 0.18f,
      .top_gain = 0.45f, .bot_gain = 1.08f, .bg_aura = 0.65f,
      .g_rx = 20.0f, .g_ry = 25.0f, .g_theta = -0.44f, .g_alpha = 0.55f,
      .g_dx = -28.0f, .g_dy = -22.0f,
      .d_r = 10.0f, .d_dx = 34.0f, .d_dy = 42.0f, .d_alpha = 0.42f,
      .sparkle_alpha = 0.15f, .sweep_speed = 0.65f },
    /* DROWSY: sleepy, dim, wide soft rings, diffuse glints, slow halo */
    { .k1a = 0.30f, .k1b = 0.95f, .bright = 0.70f, .center_boost = 0.26f,
      .fib_amp = 0.22f, .fib_freq = 1,
      .ring1_pos = 0.58f, .ring1_w = 0.090f, .ring1_gain = 0.32f,
      .ring2_pos = 0.80f, .ring2_w = 0.070f, .ring2_gain = 0.20f,
      .crescent_gain = 0.22f, .rim_gain = 0.18f,
      .arc_seg = 1, .arc_gain = 0.16f, .spiral_mode = 0,
      .halo_len = 0.50f, .halo_seg1 = 1, .halo_seg2 = 1,
      .halo_speed1 = 0.16f, .halo_speed2 = 0.12f,
      .top_gain = 0.40f, .bot_gain = 1.02f, .bg_aura = 0.55f,
      .g_rx = 27.0f, .g_ry = 29.0f, .g_theta = -0.16f, .g_alpha = 0.50f,
      .g_dx = -30.0f, .g_dy = -30.0f,
      .d_r = 12.0f, .d_dx = 36.0f, .d_dy = 34.0f, .d_alpha = 0.26f,
      .sparkle_alpha = 0.02f, .sweep_speed = 0.40f },
    /* ODD: confused, broken asymmetric rings, uneven fibre density, offset gloss */
    { .k1a = 0.30f, .k1b = 0.90f, .bright = 0.98f, .center_boost = 0.52f,
      .fib_amp = 0.60f, .fib_freq = 3,
      .ring1_pos = 0.56f, .ring1_w = 0.022f, .ring1_gain = 0.68f,
      .ring2_pos = 0.74f, .ring2_w = 0.020f, .ring2_gain = 0.52f,
      .crescent_gain = 0.22f, .rim_gain = 0.42f,
      .arc_seg = 3, .arc_gain = 0.45f, .spiral_mode = 0,
      .halo_len = 0.42f, .halo_seg1 = 3, .halo_seg2 = 5,
      .halo_speed1 = 0.90f, .halo_speed2 = 0.60f,
      .top_gain = 0.55f, .bot_gain = 1.18f, .bg_aura = 0.95f,
      .g_rx = 18.0f, .g_ry = 22.0f, .g_theta = -0.10f, .g_alpha = 0.85f,
      .g_dx = -32.0f, .g_dy = -36.0f,
      .d_r = 9.0f, .d_dx = 36.0f, .d_dy = 32.0f, .d_alpha = 0.72f,
      .sparkle_alpha = 0.55f, .sweep_speed = 0.95f },
    /* HYPNOTIC: dizzy, rotating spiral iris, fast counter-rotating halos */
    { .k1a = 0.24f, .k1b = 0.95f, .bright = 1.05f, .center_boost = 0.66f,
      .fib_amp = 0.30f, .fib_freq = 1,
      .ring1_pos = 0.72f, .ring1_w = 0.014f, .ring1_gain = 0.50f,
      .ring2_pos = 0.86f, .ring2_w = 0.012f, .ring2_gain = 0.32f,
      .crescent_gain = 0.30f, .rim_gain = 0.34f,
      .arc_seg = 2, .arc_gain = 0.64f, .spiral_mode = 1,
      .halo_len = 0.60f, .halo_seg1 = 2, .halo_seg2 = 4,
      .halo_speed1 = 1.60f, .halo_speed2 = 1.15f,
      .top_gain = 0.66f, .bot_gain = 1.28f, .bg_aura = 1.15f,
      .g_rx = 20.0f, .g_ry = 28.0f, .g_theta = -0.32f, .g_alpha = 0.90f,
      .g_dx = -31.0f, .g_dy = -35.0f,
      .d_r = 11.0f, .d_dx = 37.0f, .d_dy = 35.0f, .d_alpha = 0.80f,
      .sparkle_alpha = 0.65f, .sweep_speed = 1.08f },
};

/* ---------- static tables ---------- */
static uint8_t  ang_tbl[EYE_W * EYE_H];   /* atan2(dy,dx) -> 0..255 turns */
static uint16_t r8_tbl[MAX_R2];           /* sqrt(px^2) * 256 */
static uint16_t rk_tbl[MAX_R2];           /* (iris LUT index << 9) | edge coverage */
static uint8_t  gauss_tbl[65];            /* exp(-(i/8)^2), 0..255 */
static uint8_t  ell_tbl[256];             /* exp(-q^2 * 2.1), q^2 in px^2 */
static uint8_t  sweep_base[256];          /* rotating inner-ring glint */
static uint8_t  star_mask[32 * 32];       /* soft 4-point sparkle */
static uint8_t  pupil_cur[PUP_SZ * PUP_SZ]; /* current pupil shape mask */
static uint16_t polar_tex[RAD_LUT * 256];  /* current mood iris texture */
static uint8_t  ring_cur[RAD_LUT];         /* current mood ring profile */
static uint16_t row_gain_cur[EYE_H];       /* current mood vertical lighting */
static uint8_t  halo_cur[2][256];          /* current mood halo arcs */
static uint8_t  bg_lut_cur[256][3];        /* current mood backdrop */
static uint8_t  r5_to_8[32], g6_to_8[64];
static int16_t  ff16[256];                 /* fibre field, signed */
static int s_baked_mood = -1;
static int s_baked_shape = -1;
static int tables_ready = 0;

/* Single blue palette. */
enum {
    C_HI_R = 118, C_HI_G = 224, C_HI_B = 255,
    C_MID_R = 18, C_MID_G = 96, C_MID_B = 236,
    C_DEEP_R = 5, C_DEEP_G = 28, C_DEEP_B = 118,
    C_LIM_R = 1, C_LIM_G = 8, C_LIM_B = 30,
    C_GLOW_R = 40, C_GLOW_G = 150, C_GLOW_B = 255,
    C_CORE_R = 214, C_CORE_G = 248, C_CORE_B = 255,
    C_BG_R = 2, C_BG_G = 4, C_BG_B = 10
};

static inline float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline uint8_t c8(float v)
{
    if (v < 0.0f) v = 0.0f;
    if (v > 1.0f) v = 1.0f;
    return (uint8_t)(v * 255.0f + 0.5f);
}

static inline float smoothf(float a, float b, float v)
{
    float t = clampf((v - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static inline float gaussf(float v, float s)
{
    float d = v / s;
    return expf(-d * d);
}

static inline uint16_t pack565i(int32_t r, int32_t g, int32_t b)
{
    r = clampi(r, 0, 255); g = clampi(g, 0, 255); b = clampi(b, 0, 255);
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

static inline void unpack565i(uint16_t p, int32_t *r, int32_t *g, int32_t *b)
{
    *r = ((p >> 11) & 31) * 255 / 31;
    *g = ((p >> 5) & 63) * 255 / 63;
    *b = (p & 31) * 255 / 31;
}

static inline int32_t blend8(int32_t dst, int32_t src, int32_t a)
{
    return dst + (((src - dst) * a) >> 8);
}

static inline uint32_t isqrt32(uint32_t x)
{
    uint32_t res = 0, bit = 1u << 30;
    while (bit > x) bit >>= 2;
    while (bit) {
        if (x >= res + bit) { x -= res + bit; res = (res >> 1) + bit; }
        else res >>= 1;
        bit >>= 2;
    }
    return res;
}

/* ---------- pupil shape masks (current shape only, 4x4 supersampled) ---------- */
static int pupil_inside(int kind, float x, float y)
{
    float r2 = x * x + y * y;
    switch (kind) {
    case PUPIL_CIRCLE:
        return r2 <= 1.0f;
    case PUPIL_SMILE: {
        /* bottom crescent = smiling eye */
        float d1 = sqrtf(x * x + (y - 0.06f) * (y - 0.06f));
        float d2 = sqrtf(x * x + (y + 0.40f) * (y + 0.40f));
        return d1 <= 1.05f && d2 >= 0.80f;
    }
    case PUPIL_HEART: {
        /* classic heart curve (y up on screen) */
        float X = x * 1.12f;
        float Y = -y * 1.12f + 0.10f;
        float a = X * X + Y * Y - 1.0f;
        return (a * a * a - X * X * Y * Y * Y) < 0.0f;
    }
    case PUPIL_STAR5: {
        float r = sqrtf(r2);
        if (r > 1.0f) return 0;
        float ang = atan2f(x, -y) + (float)M_PI;
        float seg = 2.0f * (float)M_PI / 5.0f;
        float a = fabsf(fmodf(ang + seg * 0.5f, seg) - seg * 0.5f);
        float k = 0.45f;
        float ca = cosf(seg * 0.5f), sa = sinf(seg * 0.5f);
        float m = (1.0f - k * ca) / (k * sa);
        float rmax = 1.0f / (cosf(a) + m * sinf(a));
        return r <= rmax * 0.98f;
    }
    case PUPIL_RING: {
        float r = sqrtf(r2);
        return r <= 1.0f && r >= 0.45f;
    }
    case PUPIL_SLIT_V:
        return (x * x) / (0.28f * 0.28f) + (y * y) / (1.05f * 1.05f) <= 1.0f;
    case PUPIL_DROP: {
        float f1 = 0.58f - sqrtf(x * x + (y - 0.34f) * (y - 0.34f));
        float w = 0.58f * (y + 1.02f) / 1.36f;
        float ft = (y <= 0.34f) ? (w - fabsf(x)) : -1.0f;
        return fmaxf(f1, ft) >= 0.0f;
    }
    case PUPIL_SLIT_H:
        return (x * x) / (1.05f * 1.05f) + (y * y) / (0.28f * 0.28f) <= 1.0f;
    case PUPIL_DIAMOND: {
        float q = powf(fabsf(x), 1.55f) + powf(fabsf(y), 1.55f);
        return q <= powf(0.88f, 1.55f);
    }
    case PUPIL_SPIRAL: {
        float r = sqrtf(r2);
        if (r > 1.0f) return 0;
        if (r < 0.16f) return 1;
        float th = atan2f(x, -y) / (2.0f * (float)M_PI);
        if (th < 0.0f) th += 1.0f;
        float p = th * 2.0f + r * 1.8f;
        p -= floorf(p);
        return p < 0.44f;
    }
    default:
        return r2 <= 1.0f;
    }
}

static void ensure_pupil_mask(int shape)
{
    if (shape < 0 || shape >= PUPIL_COUNT) shape = PUPIL_CIRCLE;
    if (s_baked_shape == shape) return;
    s_baked_shape = shape;
    for (int y = 0; y < PUP_SZ; y++) {
        for (int x = 0; x < PUP_SZ; x++) {
            int hits = 0;
            for (int sy = 0; sy < 4; sy++) {
                for (int sx = 0; sx < 4; sx++) {
                    float u = ((float)x + (sx + 0.5f) * 0.25f - PUP_CENTER) / PUP_UNIT;
                    float v = ((float)y + (sy + 0.5f) * 0.25f - PUP_CENTER) / PUP_UNIT;
                    hits += pupil_inside(shape, u, v);
                }
            }
            pupil_cur[y * PUP_SZ + x] = (uint8_t)(hits * 255 / 16);
        }
    }
}

/* ---------- static table build ---------- */
static void build_tables(void)
{
    if (tables_ready) return;
    tables_ready = 1;

    for (int y = 0; y < EYE_H; y++) {
        int dy = y - (int)EYE_CY;
        for (int x = 0; x < EYE_W; x++) {
            int dx = x - (int)EYE_CX;
            if (dx * dx + dy * dy > 127 * 127) continue;
            float a = atan2f((float)dy, (float)dx);
            if (a < 0.0f) a += 2.0f * (float)M_PI;
            ang_tbl[y * EYE_W + x] =
                (uint8_t)((int)(a * (256.0f / (2.0f * (float)M_PI))) & 255);
        }
    }

    for (int i = 0; i < MAX_R2; i++) {
        float r = sqrtf((float)i);
        r8_tbl[i] = (uint16_t)(r * 256.0f + 0.5f);
        int ri = (int)(r * (float)(RAD_LUT - 1) / EYE_R + 0.5f);
        ri = clampi(ri, 0, RAD_LUT - 1);
        int cov = (int)((EYE_R - r + 0.5f) * 256.0f + 0.5f);
        cov = clampi(cov, 0, 256);
        rk_tbl[i] = (uint16_t)((ri << 9) | cov);
    }

    for (int i = 0; i <= 64; i++) {
        float d = (float)i * 0.125f;
        gauss_tbl[i] = c8(expf(-d * d));
    }
    for (int i = 0; i < 256; i++) {
        float q2 = (float)i * 0.015625f;
        ell_tbl[i] = c8(expf(-q2 * 2.1f));
    }
    for (int i = 0; i < 256; i++) {
        float a = (float)i * (2.0f * (float)M_PI / 256.0f);
        sweep_base[i] = c8(powf(clampf(0.5f + 0.5f * cosf(a), 0.0f, 1.0f), 5.0f));
    }
    for (int i = 0; i < 32; i++) r5_to_8[i] = (uint8_t)(i * 255 / 31);
    for (int i = 0; i < 64; i++) g6_to_8[i] = (uint8_t)(i * 255 / 63);

    /* two-octave angular fibre field */
    uint32_t s = 0x13579BDFu;
    uint8_t fa[256], fb[256];
    for (int i = 0; i < 256; i++) {
        s = s * 1664525u + 1013904223u;
        fa[i] = (uint8_t)((s >> 16) & 0xFF);
    }
    for (int i = 0; i < 256; i++) {
        fb[i] = (uint8_t)((fa[(i * 3 + 11) & 255] + fa[(i * 5 + 37) & 255]) / 2);
    }
    for (int i = 0; i < 256; i++) {
        float f1 = fa[i] * (1.0f / 255.0f);
        float f2 = fb[i] * (1.0f / 255.0f);
        ff16[i] = (int16_t)((f1 * 0.52f + f2 * 0.36f - 0.40f) * 256.0f);
    }

    /* soft 4-point sparkle */
    for (int y = 0; y < 32; y++) {
        for (int x = 0; x < 32; x++) {
            float u = fabsf((x + 0.5f - 16.0f) / 15.0f);
            float v = fabsf((y + 0.5f - 16.0f) / 15.0f);
            float m = expf(-(powf(u, 1.55f) + powf(v, 1.55f)) * 3.6f);
            star_mask[y * 32 + x] = c8(clampf(m * 1.15f, 0.0f, 1.0f));
        }
    }


}

/* Build the polar iris texture for one mood.  Runs only when the mood
 * changes; the expression engine fades the eye to black across the switch. */
static void bake_mood(int mood)
{
    if (mood < 0) mood = 0;
    if (mood >= MOOD_COUNT) mood = MOOD_COUNT - 1;
    if (s_baked_mood == mood) return;
    s_baked_mood = mood;
    const MoodDef *d = &MOODS[mood];

    /* per-mood radial ring profile, vertical lighting, halo arcs, backdrop */
    for (int ri = 0; ri < RAD_LUT; ri++) {
        float t = (float)ri / (float)(RAD_LUT - 1);
        float rg = gaussf(t - d->ring1_pos, d->ring1_w) * d->ring1_gain
                 + gaussf(t - d->ring2_pos, d->ring2_w) * d->ring2_gain;
        ring_cur[ri] = c8(clampf(rg, 0.0f, 1.0f));
    }
    for (int y = 0; y < EYE_H; y++) {
        float ty = ((float)y - EYE_CY) / EYE_R;
        float g = d->top_gain + (d->bot_gain - d->top_gain) *
                  smoothf(-0.85f, 0.90f, ty);
        row_gain_cur[y] = (uint16_t)(g * 256.0f + 0.5f);
    }
    for (int i = 0; i < 256; i++) {
        float a = (float)i * (2.0f * (float)M_PI / 256.0f);
        for (int h = 0; h < 2; h++) {
            int seg = h ? d->halo_seg2 : d->halo_seg1;
            float ph = h ? 1.1f : 0.4f;
            float s1 = sinf((float)seg * a + ph);
            float s2 = fabsf(cosf((float)seg * a + ph));
            float base = -0.35f;
            float len = 0.80f * d->halo_len;
            halo_cur[h][i] = c8(smoothf(base, base + len, s1) * smoothf(0.10f, 0.45f, s2));
        }
    }
    for (int i = 0; i < 256; i++) {
        float d2 = (float)i * 128.0f;
        float dist = sqrtf(d2);
        float aura = gaussf(dist - EYE_R, 11.0f) * 0.62f +
                     gaussf(dist - 112.0f, 5.0f) * 0.10f +
                     gaussf(dist, 120.0f) * 0.08f;
        aura *= d->bg_aura;
        if (aura > 1.0f) aura = 1.0f;
        bg_lut_cur[i][0] = c8((C_BG_R + 20.0f * aura) / 255.0f);
        bg_lut_cur[i][1] = c8((C_BG_G + 92.0f * aura) / 255.0f);
        bg_lut_cur[i][2] = c8((C_BG_B + 245.0f * aura) / 255.0f);
    }

    const float deep[3] = { C_DEEP_R / 255.0f, C_DEEP_G / 255.0f, C_DEEP_B / 255.0f };
    const float mid[3]  = { C_MID_R / 255.0f, C_MID_G / 255.0f, C_MID_B / 255.0f };
    const float hi[3]   = { C_HI_R / 255.0f, C_HI_G / 255.0f, C_HI_B / 255.0f };
    const float glow[3] = { C_GLOW_R / 255.0f, C_GLOW_G / 255.0f, C_GLOW_B / 255.0f };
    const float lim[3]  = { C_LIM_R / 255.0f, C_LIM_G / 255.0f, C_LIM_B / 255.0f };

    /* small scratch tables: radius (128) and angle (256) only (~5 KB) */
    static float r_col[RAD_LUT][3];
    static float r_env[RAD_LUT], r_ring[RAD_LUT], r_cres[RAD_LUT], r_rim[RAD_LUT];
    static float a_arc[256], a_cres[256], a_rim[256], a_fib[256];

    for (int ri = 0; ri < RAD_LUT; ri++) {
        float t = (float)ri / (float)(RAD_LUT - 1);
        float k1 = smoothf(d->k1a, d->k1b, t);
        r_ring[ri] = ring_cur[ri] * (1.0f / 255.0f);
        float et = clampf((t - 0.05f) / 0.86f, 0.0f, 1.0f);
        r_env[ri] = powf(clampf(sinf(et * (float)M_PI), 0.0f, 1.0f), 0.8f) * 0.78f;
        r_cres[ri] = gaussf(t - 0.74f, 0.078f) * d->crescent_gain;
        r_rim[ri] = gaussf(t - 0.925f, 0.020f) * d->rim_gain;
        for (int j = 0; j < 3; j++) {
            float c = mid[j] + (deep[j] * 0.9f - mid[j]) * k1;
            c += (glow[j] - c) * (1.0f - smoothf(0.0f, 0.42f, t)) * d->center_boost;
            c += (lim[j] - c) * smoothf(0.86f, 1.0f, t) * 0.95f;
            r_col[ri][j] = clampf(c * d->bright, 0.0f, 1.0f);
        }
    }
    for (int ai = 0; ai < 256; ai++) {
        float a = (float)ai * (2.0f * (float)M_PI / 256.0f);
        float s1 = sinf((float)d->arc_seg * a + 0.4f);
        float c1 = fabsf(cosf((float)d->arc_seg * a + 0.4f));
        a_arc[ai] = smoothf(0.22f, 0.55f, s1) * smoothf(0.05f, 0.30f, c1);
        float cb = cosf(a - 0.5f * (float)M_PI);
        float lobes = 0.70f + 0.30f * fabsf(sinf(4.0f * a + 0.6f));
        a_cres[ai] = smoothf(0.18f, 0.88f, cb) * lobes;
        a_rim[ai] = smoothf(0.10f, 0.85f, cb) * 0.9f;
        a_fib[ai] = (float)ff16[(ai * d->fib_freq) & 255] * (1.0f / 256.0f);
    }

    for (int ai = 0; ai < 256; ai++) {
        float af = (float)ai / 256.0f;
        float fib = a_fib[ai], arc = a_arc[ai], ca = a_cres[ai], ra = a_rim[ai];
        for (int ri = 0; ri < RAD_LUT; ri++) {
            float c[3];
            float t = (float)ri / (float)(RAD_LUT - 1);
            for (int j = 0; j < 3; j++) {
                c[j] = r_col[ri][j];
                c[j] += c[j] * (fib * r_env[ri] * d->fib_amp);
                float light = r_ring[ri] * arc * d->arc_gain;
                if (d->spiral_mode) {
                    /* 4 angular x 2 radial supersample so the spiral does not
                       alias on the 256-column polar texture */
                    float sp = 0.0f;
                    float da = 1.0f / (256.0f * 4.0f), dt = 1.0f / ((RAD_LUT - 1) * 2.0f);
                    for (int sa = 0; sa < 4; sa++) {
                        for (int st = 0; st < 2; st++) {
                            float fa = af + ((float)sa - 1.5f) * da;
                            float ft = t + ((float)st - 0.5f) * dt;
                            float p = fa * 2.0f + ft * 4.2f;
                            p -= floorf(p);
                            float v = (p < 0.42f) ? 1.0f : 0.0f;
                            sp += v;
                        }
                    }
                    sp *= 0.125f * d->arc_gain;
                    float band_soft = 0.45f + 0.55f * sinf(t * (float)M_PI);
                    sp *= band_soft;
                    float base_glow = 0.10f * (1.0f - smoothf(0.55f, 1.0f, t));
                    light = light > sp ? light : sp;
                    light += base_glow;
                }
                c[j] += (hi[j] * 0.25f + glow[j] * 0.55f) * light;
                c[j] += glow[j] * r_cres[ri] * ca * 0.55f;
                c[j] += glow[j] * r_rim[ri] * ra * 0.55f;
            }
            polar_tex[(ri << 8) | ai] =
                pack565i((int)(clampf(c[0], 0.0f, 1.0f) * 255.0f + 0.5f),
                         (int)(clampf(c[1], 0.0f, 1.0f) * 255.0f + 0.5f),
                         (int)(clampf(c[2], 0.0f, 1.0f) * 255.0f + 0.5f));
        }
    }
}

void eye_render_init(void)
{
    build_tables();
}

void eye_palette_build(RenderPal *rp, const FrameState *fs)
{
    int mood = fs->eye[0].mood;
    if (mood < 0) mood = 0;
    if (mood >= MOOD_COUNT) mood = MOOD_COUNT - 1;
    bake_mood(mood);
    const MoodDef *d = &MOODS[mood];

    memcpy(rp->bg_lut, bg_lut_cur, sizeof(rp->bg_lut));
    rp->glow[0] = C_GLOW_R; rp->glow[1] = C_GLOW_G; rp->glow[2] = C_GLOW_B;
    rp->core[0] = C_CORE_R; rp->core[1] = C_CORE_G; rp->core[2] = C_CORE_B;

    float phase = fs->eye[0].phase;
    int rot1 = (int)(phase * d->halo_speed1 * 256.0f / 5.0f) & 255;
    int rot2 = -(int)(phase * d->halo_speed2 * 256.0f / 5.0f) & 255;
    int sh = (int)(phase * d->sweep_speed * 0.45f * 256.0f);
    for (int i = 0; i < 256; i++) {
        rp->halo_seg1[i] = halo_cur[0][(i - rot1) & 255];
        rp->halo_seg2[i] = halo_cur[1][(i - rot2) & 255];
        rp->sweep_lut[i] = sweep_base[(i - sh) & 255];
    }
}

/* ---------- shading helpers ---------- */
static inline void add_rgb(uint16_t *p, int32_t r, int32_t g, int32_t b, int32_t a)
{
    if (a <= 0) return;
    int32_t dr, dg, db;
    unpack565i(*p, &dr, &dg, &db);
    *p = pack565i(dr + ((r * a) >> 8), dg + ((g * a) >> 8), db + ((b * a) >> 8));
}

static inline void mix_rgb(uint16_t *p, int32_t r, int32_t g, int32_t b, int32_t a)
{
    if (a <= 0) return;
    if (a > 256) a = 256;
    int32_t dr, dg, db;
    unpack565i(*p, &dr, &dg, &db);
    *p = pack565i(blend8(dr, r, a), blend8(dg, g, a), blend8(db, b, a));
}

static void draw_soft_ellipse(uint16_t *fb, int y0, int y1, float cx, float cy,
                              float rx, float ry, float theta, int32_t r, int32_t g,
                              int32_t b, int alpha_q8)
{
    int xa = (int)(cx - fmaxf(rx, ry) - 1.0f), xb = (int)(cx + fmaxf(rx, ry) + 2.0f);
    int ya = (int)(cy - fmaxf(rx, ry) - 1.0f), yb = (int)(cy + fmaxf(rx, ry) + 2.0f);
    if (xa < 0) xa = 0;
    if (xb > EYE_W) xb = EYE_W;
    if (ya < y0) ya = y0;
    if (yb > y1) yb = y1;
    float ct = cosf(theta * 2.0f * (float)M_PI);
    float st = sinf(theta * 2.0f * (float)M_PI);
    int32_t c8f = (int32_t)(ct * 256.0f), s8f = (int32_t)(st * 256.0f);
    int32_t irx = (int32_t)(65536.0f / rx), iry = (int32_t)(65536.0f / ry);
    for (int y = ya; y < yb; y++) {
        int32_t dy = y - (int)cy;
        uint16_t *row = &fb[(y - y0) * EYE_W];
        for (int x = xa; x < xb; x++) {
            int32_t dx = x - (int)cx;
            int32_t u = (dx * c8f + dy * s8f) >> 8;
            int32_t v = (-dx * s8f + dy * c8f) >> 8;
            int32_t qu = (u * irx) >> 8;
            int32_t qv = (v * iry) >> 8;
            int32_t q2 = ((qu * qu + qv * qv) >> 8);
            int q2i = q2 >> 2;
            if (q2i >= 256) continue;
            int32_t a = (ell_tbl[q2i] * alpha_q8) >> 8;
            mix_rgb(&row[x], r, g, b, a);
        }
    }
}

static void draw_soft_dot(uint16_t *fb, int y0, int y1, float cx, float cy,
                          float rad, int32_t r, int32_t g, int32_t b, int alpha_q8)
{
    int xa = (int)(cx - rad * 2.2f), xb = (int)(cx + rad * 2.2f) + 1;
    int ya = (int)(cy - rad * 2.2f), yb = (int)(cy + rad * 2.2f) + 1;
    if (xa < 0) xa = 0;
    if (xb > EYE_W) xb = EYE_W;
    if (ya < y0) ya = y0;
    if (yb > y1) yb = y1;
    int32_t icx = (int32_t)(cx * 256.0f), icy = (int32_t)(cy * 256.0f);
    int32_t inv2 = (int32_t)((2.6f * 256.0f * 256.0f) / (rad * rad));
    for (int y = ya; y < yb; y++) {
        int32_t dy = (y << 8) - icy;
        int32_t dy2 = dy * dy;
        uint16_t *row = &fb[(y - y0) * EYE_W];
        for (int x = xa; x < xb; x++) {
            int32_t dx = (x << 8) - icx;
            int32_t q2 = (dx * dx + dy2) >> 8;
            int32_t e = (q2 * inv2) >> 16;
            if (e >= 2048) continue;
            int32_t gi = e >> 5;
            if (gi > 64) continue;
            int32_t a = ((int32_t)gauss_tbl[gi] * alpha_q8) >> 8;
            mix_rgb(&row[x], r, g, b, a);
        }
    }
}

static void draw_sparkle(uint16_t *fb, int y0, int y1, float cx, float cy, float half,
                         int alpha_q8)
{
    if (alpha_q8 <= 2) return;
    int xa = (int)(cx - half), xb = (int)(cx + half) + 1;
    int ya = (int)(cy - half), yb = (int)(cy + half) + 1;
    if (xa < 0) xa = 0;
    if (xb > EYE_W) xb = EYE_W;
    if (ya < y0) ya = y0;
    if (yb > y1) yb = y1;
    if (xb <= xa || yb <= ya) return;
    int32_t inv = (int32_t)(15.0f * 256.0f / half);
    int32_t cx8 = (int32_t)(cx * 256.0f), cy8 = (int32_t)(cy * 256.0f);
    for (int y = ya; y < yb; y++) {
        int sy = (int)((((y << 8) - cy8) * inv) >> 16) + 16;
        if (sy < 0 || sy > 31) continue;
        uint16_t *row = &fb[(y - y0) * EYE_W];
        for (int x = xa; x < xb; x++) {
            int sx = (int)((((x << 8) - cx8) * inv) >> 16) + 16;
            if (sx < 0 || sx > 31) continue;
            int32_t a = ((int32_t)star_mask[sy * 32 + sx] * alpha_q8) >> 8;
            if (a <= 0) continue;
            add_rgb(&row[x], 255, 255, 255, a);
        }
    }
}

/* ---------- pass 1: backdrop + outer halo arcs ---------- */
static void pass_backdrop(uint16_t *fb, int y0, int y1, const RenderPal *rp)
{
    const int32_t ro2 = 116 * 116, ri2 = 101 * 101;
    for (int y = y0; y < y1; y++) {
        int32_t dy = y - (int)EYE_CY;
        int32_t dy2 = dy * dy;
        uint16_t *row = &fb[(y - y0) * EYE_W];

        for (int x = 0; x < EYE_W; x++) {
            int32_t dx = x - (int)EYE_CX;
            int ki = (dx * dx + dy2) >> 7;
            if (ki > 255) ki = 255;
            row[x] = pack565i(rp->bg_lut[ki][0], rp->bg_lut[ki][1], rp->bg_lut[ki][2]);
        }
        if (dy2 >= ro2) continue;

        const uint8_t *arow = &ang_tbl[y * EYE_W];
        int32_t hwo = (int32_t)isqrt32((uint32_t)(ro2 - dy2));
        int32_t hwi = (dy2 < ri2) ? (int32_t)isqrt32((uint32_t)(ri2 - dy2)) : -1;
        for (int side = 0; side < 2; side++) {
            int xa = side ? (int)EYE_CX + (hwi >= 0 ? hwi : 0)
                          : (int)EYE_CX - hwo;
            int xb = side ? (int)EYE_CX + hwo : (int)EYE_CX - (hwi >= 0 ? hwi : 0);
            if (xa < 0) xa = 0;
            if (xb > EYE_W) xb = EYE_W;
            for (int x = xa; x < xb; x++) {
                int32_t dx = x - (int)EYE_CX;
                int32_t r2 = dx * dx + dy2;
                if (r2 >= MAX_R2) continue;
                int ai = arow[x];
                int s1 = rp->halo_seg1[ai];
                int s2 = rp->halo_seg2[ai];
                if (!s1 && !s2) continue;
                int rr8 = r8_tbl[r2];
                int d1 = rr8 - 27008; if (d1 < 0) d1 = -d1;
                int d2 = rr8 - 28544; if (d2 < 0) d2 = -d2;
                int i1 = d1 >> 4, i2 = d2 >> 4;
                int32_t cr = 0, cg = 0, cb = 0;
                if (i1 < 64 && s1) {
                    int a8 = (((int)gauss_tbl[i1] * s1) >> 8) * 150 >> 8;
                    cr += (48 * a8) >> 8; cg += (165 * a8) >> 8; cb += (255 * a8) >> 8;
                }
                if (i2 < 64 && s2) {
                    int a8 = (((int)gauss_tbl[i2] * s2) >> 8) * 95 >> 8;
                    cr += (40 * a8) >> 8; cg += (140 * a8) >> 8; cb += (255 * a8) >> 8;
                }
                if (cr | cg | cb) {
                    int32_t dr, dg, db;
                    unpack565i(row[x], &dr, &dg, &db);
                    row[x] = pack565i(dr + cr, dg + cg, db + cb);
                }
            }
        }
    }
}

/* ---------- pass 2: iris orb ---------- */
static void pass_iris(uint16_t *fb, int y0, int y1, const EyeState *st, const RenderPal *rp)
{
    int mood = st->mood;
    if (mood < 0) mood = 0;
    if (mood >= MOOD_COUNT) mood = MOOD_COUNT - 1;
    if (s_baked_mood != mood) return;
    const MoodDef *d = &MOODS[mood];
    int dim8 = (int)(clampf(st->dim, 0.35f, 1.0f) * 256.0f);
    const int32_t rr2 = (int32_t)R2;
    int spin = 0;
    if (mood == MOOD_HYPNOTIC) spin = (int)(st->spiral * 256.0f) & 255;
    const uint8_t *sweep = rp->sweep_lut;
    const uint8_t *ring = ring_cur;

    for (int y = y0; y < y1; y++) {
        int32_t dy = y - (int)EYE_CY;
        int32_t dy2 = dy * dy;
        if (dy2 >= rr2) continue;
        int32_t hw = (int32_t)isqrt32((uint32_t)(rr2 - dy2));
        int x1 = (int)EYE_CX - hw - 1;
        int x2 = (int)EYE_CX + hw + 2;
        if (x1 < 0) x1 = 0;
        if (x2 > EYE_W) x2 = EYE_W;
        int32_t gain = (int32_t)row_gain_cur[y] * dim8 >> 8;
        int32_t dy2q = dy2 << 16;
        const uint8_t *arow = &ang_tbl[y * EYE_W];
        uint16_t *row = &fb[(y - y0) * EYE_W];
        int32_t dx = (x1 << 8) - CX8;
        for (int x = x1; x < x2; x++, dx += 256) {
            int32_t r2i = dx * dx + dy2q;
            int k = (uint32_t)r2i >> 16;
            if (k >= MAX_R2) k = MAX_R2 - 1;
            uint16_t pack = rk_tbl[k];
            int cov = pack & 511;
            if (cov <= 0) continue;
            int ri = pack >> 9;
            int ai = (arow[x] + spin) & 255;
            uint16_t bp = polar_tex[(ri << 8) | ai];
            int32_t r5 = bp >> 11;
            int32_t g6 = (bp >> 5) & 63;
            int32_t b5 = bp & 31;
            r5 = (r5 * gain) >> 8;
            g6 = (g6 * gain) >> 8;
            b5 = (b5 * gain) >> 8;
            int32_t rg = ring[ri];
            if (rg) {
                int32_t lt = (rg * (int32_t)sweep[ai]) >> 8;
                r5 += (lt * 5) >> 8;
                g6 += (lt * 31) >> 8;
                b5 += (lt * 29) >> 8;
            }
            if (r5 > 31) r5 = 31;
            if (g6 > 63) g6 = 63;
            if (b5 > 31) b5 = 31;
            if (cov < 256) {
                int kj = k >> 7;
                if (kj > 255) kj = 255;
                int32_t br = r5_to_8[r5], bg = g6_to_8[g6], bb = r5_to_8[b5];
                br = blend8(rp->bg_lut[kj][0], br, cov);
                bg = blend8(rp->bg_lut[kj][1], bg, cov);
                bb = blend8(rp->bg_lut[kj][2], bb, cov);
                row[x] = pack565i(br, bg, bb);
            } else {
                row[x] = (uint16_t)((r5 << 11) | (g6 << 5) | b5);
            }
        }
    }
    (void)d;
}

/* ---------- pupil mask sampling ---------- */
static inline int32_t sample_bilinear(const uint8_t *m, int32_t mx8, int32_t my8)
{
    int ix = mx8 >> 8, iy = my8 >> 8;
    if (ix < 0 || ix >= PUP_SZ - 1 || iy < 0 || iy >= PUP_SZ - 1) return 0;
    int fx = mx8 & 255, fy = my8 & 255;
    const uint8_t *r0 = &m[iy * PUP_SZ + ix];
    const uint8_t *r1 = r0 + PUP_SZ;
    int32_t a = r0[0] + (((int32_t)(r0[1] - r0[0]) * fx) >> 8);
    int32_t b = r1[0] + (((int32_t)(r1[1] - r1[0]) * fx) >> 8);
    return a + (((b - a) * fy) >> 8);
}

static inline int32_t sample_nearest(const uint8_t *m, int32_t mx8, int32_t my8)
{
    int ix = mx8 >> 8, iy = my8 >> 8;
    if (ix < 0 || ix >= PUP_SZ || iy < 0 || iy >= PUP_SZ) return 0;
    return m[iy * PUP_SZ + ix];
}

/* ---------- pass 3: shaped pupil + luminous contour ---------- */
static void pass_pupil(uint16_t *fb, int y0, int y1, const EyeState *st)
{
    float prf = clampf(EYE_PUPIL_R * st->pupil, 10.0f, 33.0f);
    int shape = st->pupil_shape;
    if (shape < 0 || shape >= PUPIL_COUNT) shape = PUPIL_CIRCLE;
    ensure_pupil_mask(shape);
    const uint8_t *mask = pupil_cur;
    int32_t pcx = CX8 + (int32_t)(st->gaze_x * 256.0f);
    int32_t pcy = CY8 + (int32_t)(st->gaze_y * 256.0f);
    int reach = (int)(prf * 1.55f) + 5;
    int ya = (pcy >> 8) - reach, yb = (pcy >> 8) + reach + 1;
    int xa = (pcx >> 8) - reach, xb = (pcx >> 8) + reach + 1;
    if (ya < y0) ya = y0;
    if (yb > y1) yb = y1;
    if (xa < 0) xa = 0;
    if (xb > EYE_W) xb = EYE_W;
    if (yb <= ya || xb <= xa) return;

    int32_t F_in = (int32_t)(PUP_UNIT * 256.0f / prf);
    int32_t F_exp = (int32_t)(PUP_UNIT * 256.0f / (prf * 1.16f));
    int32_t F_moat = (int32_t)(PUP_UNIT * 256.0f / (prf * 1.43f));
    int32_t pr8 = (int32_t)(prf * 256.0f);
    int32_t pr2 = pr8 * pr8;
    int32_t hr = pr8 / 5;
    int32_t hr2 = hr * hr;

    for (int y = ya; y < yb; y++) {
        int32_t dy8 = (y << 8) - pcy;
        uint16_t *row = &fb[(y - y0) * EYE_W];
        for (int x = xa; x < xb; x++) {
            int32_t dx8 = (x << 8) - pcx;
            int32_t mx = ((dx8 * F_in) >> 8) + (int32_t)(PUP_CENTER * 256.0f);
            int32_t my = ((dy8 * F_in) >> 8) + (int32_t)(PUP_CENTER * 256.0f);
            int32_t m_in = sample_bilinear(mask, mx, my);
            int32_t ex = ((dx8 * F_exp) >> 8) + (int32_t)(PUP_CENTER * 256.0f);
            int32_t ey = ((dy8 * F_exp) >> 8) + (int32_t)(PUP_CENTER * 256.0f);
            int32_t m_exp = sample_nearest(mask, ex, ey);
            if (m_in == 0 && m_exp == 0) {
                int32_t ox = ((dx8 * F_moat) >> 8) + (int32_t)(PUP_CENTER * 256.0f);
                int32_t oy = ((dy8 * F_moat) >> 8) + (int32_t)(PUP_CENTER * 256.0f);
                int32_t m_moat = sample_nearest(mask, ox, oy);
                if (m_moat > 0) {
                    int32_t ma = m_moat * 90 >> 8;
                    mix_rgb(&row[x], C_LIM_R, C_LIM_G, C_LIM_B, ma);
                }
                continue;
            }
            uint16_t *p = &row[x];
            int32_t ring_a = m_exp - m_in;
            if (ring_a > 0) {
                ring_a = (ring_a * 175) >> 8;
                add_rgb(p, 96, 218, 255, ring_a);
            }
            if (m_in > 0) {
                int32_t d2 = dx8 * dx8 + dy8 * dy8;
                int32_t r2px = d2 >> 16;
                int pi = (int)((int64_t)r2px * 39 / (pr2 >> 16) + 1);
                pi = clampi(pi, 0, 39);
                int32_t pc = m_in > 256 ? 256 : m_in;
                int32_t pr = 2 + ((18 * pi) / 39);
                int32_t pg = 8 + ((54 * pi) / 39);
                int32_t pb = 26 + ((110 * pi) / 39);
                mix_rgb(p, pr, pg, pb, pc);
                int32_t sx = dx8 + pr8 / 3, sy = dy8 + pr8 / 3;
                int32_t sd2 = sx * sx + sy * sy;
                if (sd2 < hr2) {
                    int32_t sa = (hr2 - sd2) * 60 / (hr2 + 1);
                    if (sa > 70) sa = 70;
                    if (sa > 0) add_rgb(p, 120, 210, 255, sa);
                }
            }
        }
    }

    /* three subtle reticle ticks around the pupil */
    for (int k = 0; k < 3; k++) {
        float a0 = (float)k * 2.0f * (float)M_PI / 3.0f + 0.5f * (float)M_PI;
        float ca = cosf(a0), sa = sinf(a0);
        float rad = prf + 15.0f;
        float tcx = (float)(pcx >> 8) + ca * rad;
        float tcy = (float)(pcy >> 8) + sa * rad;
        int tx = (int)tcx, ty = (int)tcy;
        int32_t ca8 = (int32_t)(ca * 256.0f), sa8 = (int32_t)(sa * 256.0f);
        for (int y = ty - 5; y <= ty + 5; y++) {
            if (y < y0 || y >= y1) continue;
            uint16_t *row = &fb[(y - y0) * EYE_W];
            for (int x = tx - 5; x <= tx + 5; x++) {
                if (x < 0 || x >= EYE_W) continue;
                int32_t dx = (x << 8) - (int32_t)(tcx * 256.0f);
                int32_t dy = (y << 8) - (int32_t)(tcy * 256.0f);
                int32_t u = (dx * ca8 + dy * sa8) >> 8;
                int32_t v = (-dx * sa8 + dy * ca8) >> 8;
                int32_t eu = (int32_t)((int64_t)u * u / 918);
                int32_t ev = (int32_t)((int64_t)v * v / 5900);
                int32_t gi = (eu + ev) >> 5;
                if (gi > 64) continue;
                int32_t a = ((int32_t)gauss_tbl[gi] * 80) >> 8;
                if (a > 0) add_rgb(&row[x], 120, 226, 255, a);
            }
        }
    }
}

/* ---------- pass 4: mood-specific anime gloss ---------- */
static void pass_glints(uint16_t *fb, int y0, int y1, const EyeState *st)
{
    int mood = st->mood;
    if (mood < 0) mood = 0;
    if (mood >= MOOD_COUNT) mood = MOOD_COUNT - 1;
    const MoodDef *d = &MOODS[mood];

    float tw = 0.55f + 0.45f * sinf(st->twinkle * 2.0f * (float)M_PI);
    float gx = EYE_CX + st->gaze_x * 0.22f;
    float gy = EYE_CY + st->gaze_y * 0.22f;
    float dim = clampf(st->dim, 0.4f, 1.0f);
    int a1 = (int)(d->g_alpha * 236.0f * dim);

    draw_soft_ellipse(fb, y0, y1, gx + d->g_dx, gy + d->g_dy,
                      d->g_rx * 1.42f, d->g_ry * 1.42f, d->g_theta,
                      150, 220, 255, (int)(95.0f * dim));
    draw_soft_ellipse(fb, y0, y1, gx + d->g_dx, gy + d->g_dy,
                      d->g_rx, d->g_ry, d->g_theta, 248, 253, 255, a1);
    draw_soft_ellipse(fb, y0, y1, gx + d->g_dx * 0.94f, gy + d->g_dy * 1.05f,
                      d->g_rx * 0.55f, d->g_ry * 0.58f, d->g_theta,
                      255, 255, 255, (int)(70.0f * dim));

    draw_soft_dot(fb, y0, y1, gx + d->d_dx, gy + d->d_dy, d->d_r,
                  232, 250, 255, (int)(d->d_alpha * 220.0f * dim));

    float acc = d->d_alpha;
    draw_soft_dot(fb, y0, y1, gx + 25.0f, gy - 38.0f, 3.6f, 220, 247, 255,
                  (int)(190.0f * acc * dim));
    draw_soft_dot(fb, y0, y1, gx - 8.0f, gy - 52.0f, 2.6f, 210, 242, 255,
                  (int)(150.0f * acc * dim));

    int sa = (int)((110.0f + 130.0f * tw) * d->sparkle_alpha * dim);
    if (sa > 0) draw_sparkle(fb, y0, y1, gx - 5.0f, gy - 48.0f, 17.0f, sa);

    if (mood == MOOD_HYPER) {
        draw_sparkle(fb, y0, y1, gx + 34.0f, gy - 28.0f, 12.0f, (int)(150 * dim));
        draw_sparkle(fb, y0, y1, gx - 40.0f, gy + 8.0f, 9.0f, (int)(120 * dim));
    } else if (mood == MOOD_AFFECTION) {
        draw_soft_dot(fb, y0, y1, gx + 32.0f, gy - 40.0f, 4.4f, 220, 247, 255,
                      (int)(190.0f * dim));
        draw_soft_dot(fb, y0, y1, gx - 42.0f, gy + 22.0f, 3.8f, 210, 240, 255,
                      (int)(150.0f * dim));
    } else if (mood == MOOD_WARM) {
        draw_soft_dot(fb, y0, y1, gx + 30.0f, gy - 34.0f, 4.0f, 225, 248, 255,
                      (int)(180.0f * dim));
    } else if (mood == MOOD_ALERT) {
        draw_soft_dot(fb, y0, y1, gx - 24.0f, gy + 30.0f, 4.2f, 220, 246, 255,
                      (int)(180.0f * dim));
    } else if (mood == MOOD_MELANCHOLY) {
        draw_soft_ellipse(fb, y0, y1, gx + 28.0f, gy + 6.0f,
                          7.0f, 12.0f, -0.35f, 200, 235, 255, (int)(90.0f * dim));
    }
}

/* ---------- pass 5: global brightness (blink fade) ---------- */
static void pass_brightness(uint16_t *fb, int y0, int y1, int bright8)
{
    if (bright8 >= 250) return;
    if (bright8 < 4) bright8 = 4;
    for (int y = y0; y < y1; y++) {
        uint16_t *row = &fb[(y - y0) * EYE_W];
        for (int x = 0; x < EYE_W; x++) {
            uint16_t p = row[x];
            int32_t r = (p >> 11) & 31;
            int32_t g = (p >> 5) & 63;
            int32_t b = p & 31;
            r = (r * bright8) >> 8;
            g = (g * bright8) >> 8;
            b = (b * bright8) >> 8;
            row[x] = (uint16_t)((r << 11) | (g << 5) | b);
        }
    }
}

/* ---------- band entry point ---------- */
void eye_render_band(uint16_t *fb, int y0, int y1, const FrameState *fs,
                     int screen, const RenderPal *rp)
{
    build_tables();
    const EyeState *st = &fs->eye[screen];

    pass_backdrop(fb, y0, y1, rp);
    pass_iris(fb, y0, y1, st, rp);
    pass_pupil(fb, y0, y1, st);
    pass_glints(fb, y0, y1, st);
    int bright8 = (int)(clampf(st->brightness, 0.02f, 1.0f) * 256.0f);
    pass_brightness(fb, y0, y1, bright8);
}

void eye_render_frame(uint16_t *fb_left, uint16_t *fb_right, const FrameState *fs)
{
    RenderPal rp;
    eye_palette_build(&rp, fs);
    eye_render_band(fb_left, 0, EYE_H, fs, 0, &rp);
    eye_render_band(fb_right, 0, EYE_H, fs, 1, &rp);
}
