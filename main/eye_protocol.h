#pragma once

#include <stdint.h>
#include "eye_core.h"

/*
 * Minimal line protocol for the eyes.
 *
 * External control surface: emotion switching, brightness, state query and
 * command replies only.  Everything else (gaze, pupil shape, blinking, light) is
 * owned by the expression engine for each emotion.
 *
 * License: MIT Non-Commercial (MIT-NC), see LICENSE at the project root.
 * The protocol definition below is covered by the same license.
 *
 * USB-Serial/JTAG 115200 8N1, one command per line terminated by '\n'
 * ('\r' is ignored), one response line per command:
 *     OK ...        command accepted
 *     ERR <n> <why> command rejected (n: 1 unknown, 2 bad arg, 3 range, 4 long)
 *
 * Commands (case-insensitive):
 *   PING                     -> OK PONG
 *   VER                      -> OK VER 1 PROTO 1 EYES 10
 *   HELP (or ?)              -> OK HELP |...
 *   STATE (or S)             -> OK STATE EMO=.. NAME=.. AUTO=.. BL=.. FPS=..
 *   EMO <0-9|NAME>           -> switch emotion, auto-cycle off
 *   NEXT                     -> next emotion
 *   AUTO [0|1]               -> query/set auto-cycle (part of emotion switching)
 *   BL [0-100]               -> query/set backlight brightness
 *
 * Legacy single-character commands are accepted as a one-character line:
 * '0'-'9', 'n' (next), 'h'/'?' (help).  A bare digit also reads as EMO.
 */

#define EYE_PROTO_MAX_LINE 128
#define EYE_PROTO_MAX_RESP 256

typedef struct {
    EmotionEngine *eng;
    int (*set_backlight)(int pct);  /* NULL on host builds */
    int backlight;
    float fps;
    char line[EYE_PROTO_MAX_LINE];
    int line_len;
    int overflow;
} EyeProtocol;

void eye_proto_init(EyeProtocol *p, EmotionEngine *eng,
                    int (*set_backlight)(int pct), int backlight);

/* Feed one received byte.  Returns 1 when a response was produced in `out`. */
int eye_proto_feed(EyeProtocol *p, char c, char *out, int out_sz);

/* Execute one already-complete command line.  Returns 1 when a response was
 * produced in `out` (always, for a non-empty line). */
int eye_proto_exec(EyeProtocol *p, const char *line, char *out, int out_sz);
