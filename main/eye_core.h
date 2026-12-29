#pragma once

#include <stdint.h>

/* 240x240 GC9A01 round panels, y grows downward. */
#define EYE_W 240
#define EYE_H 240
#define EYE_CX 120.0f
#define EYE_CY 120.0f
#define EYE_R  100.0f
#define EYE_PUPIL_R 24.0f
#define EYE_BRIGHTNESS_DEFAULT 70

enum {
    EMO_NEUTRAL = 0,
    EMO_HAPPY,
    EMO_LOVE,
    EMO_EXCITED,
    EMO_SURPRISED,
    EMO_ANGRY,
    EMO_SAD,
    EMO_SLEEPY,
    EMO_CONFUSED,
    EMO_DIZZY,
    EMO_COUNT
};

/* Pupil shapes, one per emotion (all in the same electric-blue language). */
enum {
    PUPIL_CIRCLE = 0,   /* neutral   */
    PUPIL_SMILE,        /* happy     : smiling crescent */
    PUPIL_HEART,        /* love      */
    PUPIL_STAR5,        /* excited   : five-point star */
    PUPIL_RING,         /* surprised : small ring / O */
    PUPIL_SLIT_V,       /* angry     : vertical slit */
    PUPIL_DROP,         /* sad       : teardrop */
    PUPIL_SLIT_H,       /* sleepy    : horizontal slit */
    PUPIL_DIAMOND,      /* confused  : diamond */
    PUPIL_SPIRAL,       /* dizzy     : spinning spiral */
    PUPIL_COUNT
};

/* Whole-eye expression mood: drives not only the pupil but also the iris
 * texture, the working ring, the orbital halo, the gloss and the breathing. */
enum {
    MOOD_CALM = 0,
    MOOD_WARM,
    MOOD_AFFECTION,
    MOOD_HYPER,
    MOOD_ALERT,
    MOOD_SHARP,
    MOOD_MELANCHOLY,
    MOOD_DROWSY,
    MOOD_ODD,
    MOOD_HYPNOTIC,
    MOOD_COUNT
};

/* Continuous state of one eyeball. Expression comes from the whole eyeball:
 * pupil shape, gaze, brightness, iris rings, halo speed and highlight. */
typedef struct {
    float gaze_x;        /* px iris drift from eye centre */
    float gaze_y;
    float pupil;         /* pupil size multiplier, 1.0 = EYE_PUPIL_R */
    float shake;         /* 0..1 micro tremor */
    float dim;           /* 0.35..1 overall iris brightness */
    float brightness;    /* 0.05..1 frame-wide brightness (blink fade) */
    float twinkle;       /* 0..1 secondary glint modulation */
    float phase;         /* free running seconds (drives slow light sweeps) */
    float spiral;        /* 0..1 spiral rotation phase */
    int pupil_shape;     /* PUPIL_* */
    int mood;            /* MOOD_* */
} EyeState;

typedef struct {
    EyeState eye[2];     /* 0 left, 1 right */
    float halo;          /* 0..1 outer glow strength */
} FrameState;

/* Per-frame palette tables. Single blue family. */
typedef struct {
    uint8_t glow[3];
    uint8_t core[3];
    uint8_t bg_lut[256][3];
    uint8_t sweep_lut[256];   /* rotating glint on the inner light ring */
    uint8_t halo_seg1[256];   /* outer halo arc group 1 */
    uint8_t halo_seg2[256];   /* outer halo arc group 2 */
} RenderPal;

void eye_render_init(void);
void eye_palette_build(RenderPal *rp, const FrameState *fs);
void eye_render_band(uint16_t *fb, int y0, int y1, const FrameState *fs,
                     int screen, const RenderPal *rp);
void eye_render_frame(uint16_t *fb_left, uint16_t *fb_right, const FrameState *fs);

/* ---------- expression engine ---------- */

typedef struct {
    float t;
    float t_emotion;
    int emotion;
    int auto_mode;
    float hold_dur;
    float blink_wait;
    float blink_t;
    float blink_dur;
    int blink_active;
    int blink_twice;
    float saccade_wait;
    float gaze_tx, gaze_ty;
    float gaze_x, gaze_y;
    float halo;
    uint32_t rng;
    EyeState cur[2];
    int started;
    int applied;          /* expression currently drawn (switches at fade bottom) */
    int pending;          /* 1 while a new expression waits for the fade bottom */
} EmotionEngine;

extern const char *const EMO_NAMES[EMO_COUNT];

void emotion_init(EmotionEngine *e);
void emotion_set(EmotionEngine *e, int emotion);
void emotion_next(EmotionEngine *e);
void emotion_tick(EmotionEngine *e, float dt);
void emotion_frame(EmotionEngine *e, FrameState *fs);
