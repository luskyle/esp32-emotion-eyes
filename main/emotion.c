/*
 * Eye expression engine for the blue tech-anime orb.
 *
 * No eyelids: blinking and expression transitions are done by fading the
 * whole eye's brightness.  Each emotion selects a mood (iris design) and a
 * pupil shape, then drives gaze, pupil scale, tremble and glint phase.
 * Portable C, no ESP-IDF dependency.
 */

#include "eye_core.h"
#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979f
#endif

typedef struct {
    float pupil, shake, dim;
    int shape, mood;
} EmoTarget;

const char *const EMO_NAMES[EMO_COUNT] = {
    "NEUTRAL", "HAPPY", "LOVE", "EXCITED", "SURPRISED",
    "ANGRY", "SAD", "SLEEPY", "CONFUSED", "DIZZY"
};

static const float EMO_HOLD[EMO_COUNT] = {
    7.0f, 7.0f, 7.0f, 7.0f, 5.0f, 6.5f, 7.0f, 8.0f, 7.0f, 7.0f
};

/* Emotion -> pupil shape + whole-eye mood. */
static const int EMO_SHAPE[EMO_COUNT] = {
    PUPIL_CIRCLE, PUPIL_SMILE, PUPIL_HEART, PUPIL_STAR5, PUPIL_RING,
    PUPIL_SLIT_V, PUPIL_DROP, PUPIL_SLIT_H, PUPIL_DIAMOND, PUPIL_SPIRAL
};
static const int EMO_MOOD[EMO_COUNT] = {
    MOOD_CALM, MOOD_WARM, MOOD_AFFECTION, MOOD_HYPER, MOOD_ALERT,
    MOOD_SHARP, MOOD_MELANCHOLY, MOOD_DROWSY, MOOD_ODD, MOOD_HYPNOTIC
};

static float frand(EmotionEngine *e)
{
    uint32_t x = e->rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    e->rng = x ? x : 0x1234567u;
    return (float)((e->rng >> 8) & 0xFFFF) / 65535.0f;
}

static float frange(EmotionEngine *e, float a, float b)
{
    return a + (b - a) * frand(e);
}

static inline float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static void emo_base(int emo, EmoTarget *t)
{
    memset(t, 0, sizeof(*t));
    t->pupil = 1.0f;
    t->dim = 1.0f;
    t->shape = EMO_SHAPE[emo];
    t->mood = EMO_MOOD[emo];

    switch (emo) {
    case EMO_HAPPY:     t->pupil = 1.10f; break;
    case EMO_LOVE:      t->pupil = 1.14f; break;
    case EMO_EXCITED:   t->pupil = 1.20f; t->dim = 1.0f; break;
    case EMO_SURPRISED: t->pupil = 0.72f; break;
    case EMO_ANGRY:     t->pupil = 0.86f; t->shake = 0.50f; t->dim = 0.98f; break;
    case EMO_SAD:       t->pupil = 1.05f; t->dim = 0.78f; break;
    case EMO_SLEEPY:    t->pupil = 0.95f; t->dim = 0.78f; break;
    case EMO_CONFUSED:  t->pupil = 0.90f; t->dim = 0.94f; break;
    case EMO_DIZZY:     t->pupil = 1.06f; t->shake = 0.14f; t->dim = 0.98f; break;
    default: break;
    }
}

void emotion_init(EmotionEngine *e)
{
    memset(e, 0, sizeof(*e));
    e->rng = 0x9E3779B9u;
    e->auto_mode = 1;
    e->blink_wait = 2.2f;
    e->saccade_wait = 1.3f;
    e->halo = 1.0f;
    e->emotion = EMO_NEUTRAL;
    e->applied = EMO_NEUTRAL;
    e->hold_dur = EMO_HOLD[EMO_NEUTRAL];
    e->pending = 0;
    e->started = 0;
}

/* Request an expression.  The visible eyeball switches at the bottom of the
 * brightness fade so the change is hidden (cross-fade through black). */
void emotion_set(EmotionEngine *e, int emotion)
{
    if (emotion < 0) emotion = EMO_COUNT - 1;
    if (emotion >= EMO_COUNT) emotion = 0;
    e->emotion = emotion;
    e->t_emotion = 0.0f;
    e->hold_dur = EMO_HOLD[emotion];
    e->pending = 1;
    e->blink_active = 1;
    e->blink_t = 0.0f;
    e->blink_dur = 0.28f;
    e->blink_twice = 0;
    e->blink_wait = 1.9f;
    e->saccade_wait = 0.9f;
    if (!e->started) {
        e->applied = emotion;
        e->pending = 0;
    }
}

void emotion_next(EmotionEngine *e)
{
    emotion_set(e, (e->emotion + 1) % EMO_COUNT);
}

void emotion_tick(EmotionEngine *e, float dt)
{
    if (dt > 0.1f) dt = 0.1f;
    e->t += dt;
    e->t_emotion += dt;

    if (e->auto_mode && e->t_emotion > e->hold_dur) {
        emotion_next(e);
    }

    /* brightness-blink state machine */
    if (e->blink_active) {
        e->blink_t += dt;
        float u = e->blink_t / e->blink_dur;
        /* apply the new expression at the darkest point */
        if (e->pending && u >= 0.52f) {
            e->applied = e->emotion;
            e->pending = 0;
        }
        if (e->blink_t >= e->blink_dur) {
            e->blink_active = 0;
            if (e->pending) {
                e->applied = e->emotion;
                e->pending = 0;
            }
            if (e->blink_twice) {
                e->blink_twice = 0;
                e->blink_wait = 0.14f;
            } else {
                e->blink_wait = (e->applied == EMO_SLEEPY) ? frange(e, 1.8f, 3.2f)
                                                            : frange(e, 2.4f, 5.5f);
            }
        }
    } else {
        e->blink_wait -= dt;
        if (e->blink_wait <= 0.0f) {
            e->blink_active = 1;
            e->blink_t = 0.0f;
            e->blink_dur = (e->applied == EMO_SLEEPY) ? 0.85f : 0.22f;
            e->blink_twice = (frand(e) < 0.22f) ? 1 : 0;
        }
    }

    /* saccades: small natural gaze shifts */
    e->saccade_wait -= dt;
    if (e->saccade_wait <= 0.0f) {
        int emo = e->applied;
        float rx = 11.0f, ry = 8.0f;
        if (emo == EMO_CONFUSED) { rx = 24.0f; ry = 10.0f; }
        if (emo == EMO_EXCITED) { rx = 16.0f; ry = 11.0f; }
        if (emo == EMO_ANGRY) { rx = 3.0f; ry = 2.0f; }
        if (emo == EMO_SAD) { ry = 7.0f; }
        e->gaze_tx = frange(e, -rx, rx);
        e->gaze_ty = frange(e, -ry, ry);
        float wait = frange(e, 1.0f, 2.8f);
        if (emo == EMO_EXCITED) wait = frange(e, 0.45f, 1.0f);
        if (emo == EMO_SURPRISED) wait = frange(e, 2.0f, 3.2f);
        if (emo == EMO_SLEEPY) wait = frange(e, 2.2f, 4.0f);
        e->saccade_wait = wait;
    }
    float k = 1.0f - expf(-dt * 7.0f);
    e->gaze_x += (e->gaze_tx - e->gaze_x) * k;
    e->gaze_y += (e->gaze_ty - e->gaze_y) * k;
}

void emotion_frame(EmotionEngine *e, FrameState *fs)
{
    int emo = e->applied;
    EmoTarget tg;
    emo_base(emo, &tg);

    /* brightness dip: quick close (to near-black) and slightly slower open */
    float bright = 1.0f;
    if (e->blink_active) {
        float u = e->blink_t / e->blink_dur;
        if (u < 0.42f) {
            float q = u / 0.42f;
            bright = 1.0f - 0.97f * (q * q * (3.0f - 2.0f * q));
        } else if (u < 0.56f) {
            bright = 0.03f;
        } else {
            float q = (u - 0.56f) / 0.44f;
            bright = 0.03f + 0.97f * (q * q * (3.0f - 2.0f * q));
        }
        bright = clampf(bright, 0.02f, 1.0f);
    }

    float breath = sinf(e->t * 2.0f);
    EyeState target[2];
    for (int i = 0; i < 2; i++) {
        memset(&target[i], 0, sizeof(EyeState));
        target[i].pupil = tg.pupil * (1.0f + 0.015f * breath);
        target[i].shake = tg.shake;
        target[i].dim = tg.dim;
        target[i].brightness = bright;
        target[i].phase = e->t;
        target[i].twinkle = e->t / 1.0f;
        target[i].pupil_shape = tg.shape;
        target[i].mood = tg.mood;
        target[i].gaze_x = e->gaze_x;
        target[i].gaze_y = e->gaze_y;
    }

    switch (emo) {
    case EMO_HAPPY: {
        /* bright, bouncy pupil with a periodic happy pulse */
        float b = 0.5f + 0.5f * sinf(e->t * 3.4f);
        for (int i = 0; i < 2; i++) {
            target[i].pupil *= 0.94f + 0.12f * b;
            target[i].twinkle = e->t * 1.6f;
        }
        break;
    }
    case EMO_LOVE: {
        /* heartbeat: pupillary pulse, both eyes in sync */
        float bt = e->t_emotion * 1.45f;
        float beat = expf(-fmodf(bt, 1.0f) * 9.0f) +
                     0.55f * expf(-fmodf(bt + 0.78f, 1.0f) * 11.0f);
        for (int i = 0; i < 2; i++) {
            target[i].pupil *= 0.90f + 0.26f * beat;
            target[i].twinkle = e->t * 1.2f;
        }
        break;
    }
    case EMO_EXCITED: {
        float b = 0.5f + 0.5f * sinf(e->t * 6.0f);
        for (int i = 0; i < 2; i++) {
            target[i].pupil *= 0.92f + 0.16f * b;
            target[i].twinkle = e->t * 2.2f;
        }
        break;
    }
    case EMO_SURPRISED: {
        /* pop-in settle right after entering */
        float u = clampf(e->t_emotion / 0.4f, 0.0f, 1.0f);
        float over = (1.0f - u) * 0.35f;
        for (int i = 0; i < 2; i++) {
            target[i].pupil = clampf(target[i].pupil * (1.0f + over), 0.5f, 1.2f);
            target[i].twinkle = e->t * 0.7f;
        }
        break;
    }
    case EMO_ANGRY: {
        float j = 0.35f + 0.65f * fabsf(sinf(e->t * 17.0f));
        for (int i = 0; i < 2; i++) {
            target[i].pupil *= 0.96f + 0.08f * j;
            target[i].shake = 0.45f + 0.25f * j;
        }
        break;
    }
    case EMO_SAD: {
        float pl = 0.5f + 0.5f * sinf(e->t * 1.2f);
        for (int i = 0; i < 2; i++) {
            target[i].dim = 0.76f + 0.06f * pl;
            target[i].twinkle = e->t * 0.3f;
        }
        break;
    }
    case EMO_SLEEPY: {
        /* long drowsy blink, then a slow tired look */
        float pl = 0.5f + 0.5f * sinf(e->t * 0.9f);
        for (int i = 0; i < 2; i++) {
            target[i].dim = 0.68f + 0.10f * pl;
            target[i].twinkle = e->t * 0.2f;
        }
        break;
    }
    case EMO_CONFUSED: {
        /* left and right eye look in opposite directions */
        float sq = 0.5f + 0.5f * sinf(e->t * 1.6f);
        target[0].gaze_x = 22.0f;
        target[1].gaze_x = -22.0f;
        target[0].gaze_y = 4.0f;
        target[1].gaze_y = -4.0f;
        for (int i = 0; i < 2; i++) target[i].pupil *= 0.92f + 0.10f * sq;
        break;
    }
    case EMO_DIZZY: {
        /* both eyes roll around, opposite phases; the spiral iris spins */
        float a = e->t * 2.0f;
        target[0].gaze_x = cosf(a) * 15.0f;
        target[0].gaze_y = sinf(a) * 9.0f;
        target[1].gaze_x = cosf(a + (float)M_PI) * 15.0f;
        target[1].gaze_y = sinf(a + (float)M_PI) * 9.0f;
        target[0].phase = e->t * 1.2f;
        target[1].phase = e->t * 1.2f + 0.5f;
        target[0].spiral = e->t * 0.22f;
        target[1].spiral = -e->t * 0.22f;
        for (int i = 0; i < 2; i++) target[i].shake = 0.14f;
        break;
    }
    default:
        break;
    }

    /* blend targets gently; brightness is immediate so blinks stay crisp */
    if (!e->started) {
        e->started = 1;
        e->cur[0] = target[0];
        e->cur[1] = target[1];
    }
    float k = 1.0f - expf(-0.05f * 9.0f);
    float kp = 1.0f - expf(-0.05f * 8.0f);
    for (int i = 0; i < 2; i++) {
        EyeState *c = &e->cur[i];
        const EyeState *t = &target[i];
        c->pupil += (t->pupil - c->pupil) * kp;
        c->shake += (t->shake - c->shake) * kp;
        c->dim += (t->dim - c->dim) * k;
        c->gaze_x = c->gaze_x * 0.5f + t->gaze_x * 0.5f;
        c->gaze_y = c->gaze_y * 0.5f + t->gaze_y * 0.5f;
        c->phase = t->phase;
        c->twinkle = t->twinkle;
        c->pupil_shape = t->pupil_shape;
        c->mood = t->mood;
        c->spiral = t->spiral;
        c->brightness = t->brightness;
        fs->eye[i] = *c;
    }
    fs->halo = e->halo;
}
