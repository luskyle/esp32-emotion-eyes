/*
 * Eyes serial control protocol (portable C, no ESP-IDF dependency).
 *
 * License: MIT Non-Commercial (MIT-NC), see LICENSE at the project root.
 * Deliberately small: emotion switching, brightness, state query and replies.
 * Eye parameters stay internal to the emotion engine.
 */

#include "eye_protocol.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    RC_UNKNOWN = 1,
    RC_BAD_ARG = 2,
    RC_RANGE = 3,
    RC_TOO_LONG = 4
};

static void to_upper(char *s)
{
    for (; *s; s++) *s = (char)toupper((unsigned char)*s);
}

static int parse_i(const char *s, int *out)
{
    if (!s || !*s) return 0;
    const char *q = s;
    if (*q == '+' || *q == '-') q++;
    if (!*q) return 0;
    for (; *q; q++) if (*q < '0' || *q > '9') return 0;
    long v = strtol(s, NULL, 10);
    if (v < -100000 || v > 100000) return 0;
    *out = (int)v;
    return 1;
}

static int emotion_from_name(const char *s)
{
    for (int i = 0; i < EMO_COUNT; i++) {
        if (!strcmp(s, EMO_NAMES[i])) return i;
    }
    return -1;
}

static int err(char *out, int sz, int code, const char *msg)
{
    snprintf(out, (size_t)sz, "ERR %d %s", code, msg);
    return 1;
}

static int cmd_help(char *out, int sz)
{
    snprintf(out, (size_t)sz,
             "OK HELP PING|VER|STATE|HELP|EMO <0-9|NAME>|NEXT|AUTO [0|1]|BL [0-100]");
    return 1;
}

static int cmd_emo(EyeProtocol *p, char **tok, int ntok, char *out, int sz)
{
    int emo = -1;
    if (ntok < 1) return err(out, sz, RC_BAD_ARG, "EMO_VALUE");
    if (ntok > 1) return err(out, sz, RC_BAD_ARG, "EMO_ONE_ARG");
    if (!parse_i(tok[0], &emo)) emo = emotion_from_name(tok[0]);
    if (emo < 0 || emo >= EMO_COUNT) return err(out, sz, RC_RANGE, "EMO_0_9");
    p->eng->auto_mode = 0;
    emotion_set(p->eng, emo);
    snprintf(out, (size_t)sz, "OK EMO %d %s", emo, EMO_NAMES[emo]);
    return 1;
}

static int cmd_auto(EyeProtocol *p, char **tok, int ntok, char *out, int sz)
{
    if (ntok > 1) return err(out, sz, RC_BAD_ARG, "AUTO_ONE_ARG");
    if (ntok == 1) {
        int v;
        if (!parse_i(tok[0], &v) || (v != 0 && v != 1))
            return err(out, sz, RC_RANGE, "AUTO_0_1");
        p->eng->auto_mode = v;
    }
    snprintf(out, (size_t)sz, "OK AUTO %d", p->eng->auto_mode);
    return 1;
}

static int cmd_bl(EyeProtocol *p, char **tok, int ntok, char *out, int sz)
{
    if (ntok > 1) return err(out, sz, RC_BAD_ARG, "BL_ONE_ARG");
    if (ntok == 1) {
        int v;
        if (!parse_i(tok[0], &v)) return err(out, sz, RC_BAD_ARG, "BL_VALUE");
        if (v < 0 || v > 100) return err(out, sz, RC_RANGE, "BL_0_100");
        p->backlight = v;
        if (p->set_backlight) p->set_backlight(v);
    }
    snprintf(out, (size_t)sz, "OK BL %d", p->backlight);
    return 1;
}

static int cmd_state(EyeProtocol *p, char *out, int sz)
{
    EmotionEngine *e = p->eng;
    snprintf(out, (size_t)sz,
             "OK STATE EMO=%d NAME=%s AUTO=%d BL=%d FPS=%.1f",
             e->emotion, EMO_NAMES[e->emotion], e->auto_mode,
             p->backlight, (double)p->fps);
    return 1;
}

static int legacy_cmd(EyeProtocol *p, char c, char *out, int sz)
{
    EmotionEngine *e = p->eng;
    if (c >= '0' && c <= '9') {
        int emo = c - '0';
        if (emo >= EMO_COUNT) return err(out, sz, RC_RANGE, "EMO_0_9");
        e->auto_mode = 0;
        emotion_set(e, emo);
        snprintf(out, (size_t)sz, "OK EMO %d %s", emo, EMO_NAMES[emo]);
        return 1;
    }
    if (c == 'N') {
        emotion_next(e);
        snprintf(out, (size_t)sz, "OK EMO %d %s", e->emotion, EMO_NAMES[e->emotion]);
        return 1;
    }
    if (c == 'H' || c == '?') return cmd_help(out, sz);
    return 0;
}

static int dispatch(EyeProtocol *p, char *line, char *out, int sz)
{
    char *tok[4];
    int ntok = 0;
    char *save = NULL;
    for (char *t = strtok_r(line, " \t\r\n", &save);
         t && ntok < 4;
         t = strtok_r(NULL, " \t\r\n", &save)) {
        to_upper(t);
        tok[ntok++] = t;
    }
    if (ntok == 0) return 0;

    const char *cmd = tok[0];
    char **arg = tok + 1;
    int narg = ntok - 1;

    if (cmd[0] && !cmd[1]) {
        int r = legacy_cmd(p, cmd[0], out, sz);
        if (r) return r;
    }
    if (!strcmp(cmd, "PING") || !strcmp(cmd, "?")) {
        if (narg > 0) return err(out, sz, RC_BAD_ARG, "NO_ARG");
        if (cmd[0] == '?') return cmd_help(out, sz);
        snprintf(out, (size_t)sz, "OK PONG");
        return 1;
    }
    if (!strcmp(cmd, "VER")) {
        if (narg > 0) return err(out, sz, RC_BAD_ARG, "NO_ARG");
        snprintf(out, (size_t)sz, "OK VER 1 PROTO 1 EYES %d", EMO_COUNT);
        return 1;
    }
    if (!strcmp(cmd, "HELP")) {
        if (narg > 0) return err(out, sz, RC_BAD_ARG, "NO_ARG");
        return cmd_help(out, sz);
    }
    if (!strcmp(cmd, "STATE") || !strcmp(cmd, "S")) {
        if (narg > 0) return err(out, sz, RC_BAD_ARG, "NO_ARG");
        return cmd_state(p, out, sz);
    }
    if (!strcmp(cmd, "EMO")) return cmd_emo(p, arg, narg, out, sz);
    if (!strcmp(cmd, "NEXT")) {
        if (narg > 0) return err(out, sz, RC_BAD_ARG, "NO_ARG");
        emotion_next(p->eng);
        snprintf(out, (size_t)sz, "OK EMO %d %s", p->eng->emotion, EMO_NAMES[p->eng->emotion]);
        return 1;
    }
    if (!strcmp(cmd, "AUTO")) return cmd_auto(p, arg, narg, out, sz);
    if (!strcmp(cmd, "BL")) return cmd_bl(p, arg, narg, out, sz);
    return err(out, sz, RC_UNKNOWN, "UNKNOWN_CMD");
}

void eye_proto_init(EyeProtocol *p, EmotionEngine *eng,
                    int (*set_backlight)(int pct), int backlight)
{
    memset(p, 0, sizeof(*p));
    p->eng = eng;
    p->set_backlight = set_backlight;
    p->backlight = backlight;
    p->fps = 0.0f;
}

int eye_proto_exec(EyeProtocol *p, const char *line, char *out, int out_sz)
{
    char copy[EYE_PROTO_MAX_LINE];
    if (!p || !p->eng || !line || !out || out_sz <= 0) return 0;
    snprintf(copy, sizeof(copy), "%s", line);
    return dispatch(p, copy, out, out_sz);
}

int eye_proto_feed(EyeProtocol *p, char c, char *out, int out_sz)
{
    if (!p || !out || out_sz <= 0) return 0;
    if (c == '\r') return 0;
    if (c == '\n') {
        p->line[p->line_len] = '\0';
        int overflow = p->overflow;
        p->line_len = 0;
        p->overflow = 0;
        if (overflow) return err(out, out_sz, RC_TOO_LONG, "LINE_TOO_LONG");
        return dispatch(p, p->line, out, out_sz);
    }
    if (p->line_len < EYE_PROTO_MAX_LINE - 1) {
        p->line[p->line_len++] = c;
    } else {
        p->overflow = 1;
    }
    return 0;
}
