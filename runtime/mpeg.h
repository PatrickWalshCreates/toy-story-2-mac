/* SPDX-License-Identifier: GPL-3.0-or-later
 * mpeg.c: MPEG-1 films (system stream, video, layer II sound). */
#pragma once
#include <stdint.h>
typedef struct Mpeg Mpeg;
Mpeg *mpeg_open(const char *path);                          /* NULL: not such a file */
void mpeg_close(Mpeg *m);
void mpeg_info(const Mpeg *m, int *w, int *h, double *fps, int *rate);  /* rate: of the sound, 0 without */
void mpeg_rewind(Mpeg *m);
/* the next picture in the order they are shown, R | G << 8 | B << 16, w x h; NULL at the end. seconds: when it is due */
const uint32_t *mpeg_picture(Mpeg *m, double *seconds);
int mpeg_skip(Mpeg *m, double *seconds);                    /* the same, its colours not worked out; 0 at the end */
int mpeg_sound(Mpeg *m, int16_t out[2 * 1152]);             /* the next 1152 stereo samples; 0 at the end */
double mpeg_sound_start(const Mpeg *m);                     /* when the first sample is due */
