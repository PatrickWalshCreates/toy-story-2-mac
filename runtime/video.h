/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <stdint.h>
void video_init(void);                          /* d3d6.c: registers ddraw.dll */
void video_frame(void);                         /* game.c: before each picture is shown */
extern int video_smooth;
/* a picture of its own (32 bits, off screen), and new pixels for it: R | G << 8 | B << 16 */
uint32_t video_surface(int w, int h);
void video_surface_put(uint32_t surface, const uint32_t *rgba);
void movie_init(void);                          /* movie.c: registers ole32.dll */
void gdi_init(void);                            /* gdi.c */
uint32_t gdi_paper(void);
void sound_film(void (*fn)(float *sum, int frames, void *user), void *user);     /* dsound.c: a film's sound; NULL: none */
extern float video_wide;                        /* the 3D's width in 4:3 pictures (1: as the game has it) */
extern float video_depth_push;                  /* what is drawn lies further back, by this over its distance (0: where it is) */
