/* SPDX-License-Identifier: GPL-3.0-or-later
 * The films. The game plays them through DirectShow's multimedia streams (ole32's CoCreateInstance, a tree of small COM
 * objects); here they lead to mpeg.c. The clock is the host's; the sound is kept to it. */
#include "win32/win32.h"
#include "host/host.h"
#include "video.h"
#include "mpeg.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { MS_S_ENDOFSTREAM = 0x40003, MS_S_NOUPDATE = 0x40002 };
static uint32_t vt_multi, vt_media, vt_sample, multi, media, sample;     /* one film at a time: one object of each */

static struct {
    Mpeg *m;
    int w, h, sh, rate, running, ended, have;       /* sh: the surface's height, for bars above and below */
    double fps, due, base;                          /* due: the decoded picture's time; base: the film's time at `since` */
    uint64_t since;
    uint32_t surface, *px;
    /* the sound thread's */
    int16_t pcm[2 * 1152];
    int n, at;                                      /* samples in pcm, and the next one */
    double spos, sfrac;                             /* the film's time of that sample */
    int over;
} f;

static double now(void) { return f.running ? f.base + (double)(host_ticks_ns() - f.since) / 1e9 : f.base; }

static int next_sound(void) {
    if (f.over) return 0;
    f.n = mpeg_sound(f.m, f.pcm) ? 1152 : 0;
    f.at = 0;
    f.over = !f.n;
    return f.n;
}
static void film_sound(float *sum, int frames, void *user) {
    (void)user;
    if (!f.m || !f.running || !f.rate) return;
    double t = now(), step = f.rate / 44100.0;
    if (f.spos - t > 0.08) return;                  /* too early: silence until its time comes */
    while (t - f.spos > 0.08) {                     /* too late: left out */
        if (f.at >= f.n && !next_sound()) return;
        f.spos += (double)(f.n - f.at) / f.rate;
        f.at = f.n;
    }
    for (int k = 0; k < frames; k++) {
        if (f.at >= f.n && !next_sound()) return;
        sum[2 * k] += f.pcm[2 * f.at];
        sum[2 * k + 1] += f.pcm[2 * f.at + 1];
        for (f.sfrac += step; f.sfrac >= 1; f.sfrac -= 1) { f.at++; f.spos += 1.0 / f.rate; }
    }
}

static void show(void) {
    const uint32_t *p = mpeg_picture(f.m, NULL);
    int top = (f.sh - f.h) / 2;
    for (int y = 0; y < f.h; y++) memcpy(f.px + (y + top) * f.w, p + y * f.w, (size_t)f.w * 4);
    video_surface_put(f.surface, f.px);
}
static void rewind_film(void) {
    sound_film(NULL, NULL);
    mpeg_rewind(f.m);
    f.ended = f.over = f.n = f.at = f.have = 0;
    f.sfrac = 0;
    f.base = 0;
    f.since = host_ticks_ns();
    f.spos = mpeg_sound_start(f.m);
    if (mpeg_skip(f.m, &f.due)) { f.have = 1; show(); }
    sound_film(film_sound, NULL);
}
static void close_film(void) {
    sound_film(NULL, NULL);
    mpeg_close(f.m);
    free(f.px);
    if (f.surface) x86_callback(win32_main_ctx, rd32(rd32(f.surface) + 8), 1, &f.surface);
    memset(&f, 0, sizeof f);
}

static void ok4(X86 *c) { RET(c, 4, 0); }
static void ok5(X86 *c) { RET(c, 5, 0); }
static void nothing(X86 *c) { x86_fatal("the film player was asked for something it does not have"); }
static void same(X86 *c) {                          /* QueryInterface: each object has the one interface that is asked of it */
    uint32_t o = ARG(0);
    wr32(o + 4, rd32(o + 4) + 1);
    wr32(ARG(2), o);
    RET(c, 3, 0);
}

static void Multi_Release(X86 *c) {
    uint32_t o = ARG(0), n = rd32(o + 4);
    if (n) wr32(o + 4, --n);
    if (!n && f.m) close_film();
    RET(c, 1, n);
}
static void Multi_GetInformation(X86 *c) { wr32(ARG(1), 6); if (ARG(2)) wr32(ARG(2), 0); RET(c, 3, 0); }     /* has a clock, seekable */
static void Multi_GetMediaStream(X86 *c) { wr32(media + 4, rd32(media + 4) + 1); wr32(ARG(2), media); RET(c, 3, 0); }
static void Multi_GetState(X86 *c) { wr32(ARG(1), (uint32_t)f.running); RET(c, 2, 0); }
static void Multi_SetState(X86 *c) {
    int run = ARG(1) == 1;
    if (run != f.running) { f.base = now(); f.since = host_ticks_ns(); f.running = run; }
    RET(c, 2, 0);
}
static void Multi_Seek(X86 *c) {                    /* only ever to the start */
    if (rd32(c->r[ESP] + 8) | rd32(c->r[ESP] + 12)) x86_log("[film] a seek, not to the start\n");
    if (f.m) rewind_film();
    RET(c, 3, 0);
}
static void Multi_OpenFile(X86 *c) {                /* this, name (16 bits a letter), flags */
    char name[300], path[1024];
    uint32_t p = ARG(1), k = 0;
    for (; k < 299 && rd16(p + 2 * k); k++) name[k] = (char)rd16(p + 2 * k);
    name[k] = 0;
    if (f.m) close_film();
    /* opened as the game opens files, too: leaving out the opening films works there (win32_skip_intro_movies) */
    uint32_t s = gstrdup(name), a[7] = { s, 0x80000000u, 1, 0, 3, 0, 0 }, h = x86_callback(c, win32_import("kernel32.dll!CreateFileA"), 7, a);
    x86_free(s);
    if (h != 0xffffffffu) {
        x86_callback(c, win32_import("kernel32.dll!CloseHandle"), 1, &h);
        if (!getenv("TOY2_NO_FILMS") && win32_host_path(name, path, sizeof path)) f.m = mpeg_open(path);
    }
    if (!f.m) { x86_log("[film] %s: not played\n", name); RET(c, 3, 0x80070002u); return; }
    mpeg_info(f.m, &f.w, &f.h, &f.fps, &f.rate);
    f.sh = f.w * 3 / 4 > f.h ? f.w * 3 / 4 : f.h;
    f.px = calloc((size_t)(f.w * f.sh), 4);
    f.surface = video_surface(f.w, f.sh);
    x86_log("[film] %s: %d x %d, %.2f pictures a second, sound %d Hz\n", name, f.w, f.h, f.fps, f.rate);
    rewind_film();
    RET(c, 3, 0);
}
static void Media_CreateSample(X86 *c) { wr32(sample + 4, rd32(sample + 4) + 1); wr32(ARG(4), sample); RET(c, 5, 0); }
static void Sample_GetSurface(X86 *c) {
    uint32_t r = ARG(2);
    if (ARG(1)) { wr32(f.surface + 4, rd32(f.surface + 4) + 1); wr32(ARG(1), f.surface); }
    if (r) { wr32(r, 0); wr32(r + 4, 0); wr32(r + 8, (uint32_t)f.w); wr32(r + 12, (uint32_t)f.sh); }
    RET(c, 3, 0);
}
static void Sample_Update(X86 *c) {
    uint32_t r = 0;
    if (!f.m || !f.running) { RET(c, 5, MS_S_NOUPDATE); return; }
    double t = now();
    int fresh = 0, more = 1;
    while (t >= f.due + 1 / f.fps) {
        double due;
        if (!(more = mpeg_skip(f.m, &due))) break;
        f.due = due;
        fresh = 1;
    }
    if (fresh) show();
    if (!more) { r = MS_S_ENDOFSTREAM; if (!f.ended) { f.ended = 1; x86_log("[film] the end, after %.2f s\n", t); } }
    RET(c, 5, r);
}

static void CoInitialize(X86 *c) { RET(c, 1, 0); }
static void CoUninitialize(X86 *c) { RET(c, 0, 0); }
static void CoCreateInstance(X86 *c) {              /* class, 0, context, interface, out */
    if (rd32(ARG(0)) != 0x49c47ce5u) {
        x86_log("[ole32] no class %08x\n", rd32(ARG(0)));
        wr32(ARG(4), 0);
        RET(c, 5, 0x80040154u);
        return;
    }
    wr32(multi + 4, 1);
    wr32(ARG(4), multi);
    RET(c, 5, 0);
}

void movie_init(void) {
    static const ComMethod mm[] = {{"IAMMultiMediaStream::QueryInterface", same}, {"IAMMultiMediaStream::AddRef", com_AddRef},
        {"IAMMultiMediaStream::Release", Multi_Release}, {"IAMMultiMediaStream::GetInformation", Multi_GetInformation},
        {"IAMMultiMediaStream::GetMediaStream", Multi_GetMediaStream}, {"IAMMultiMediaStream::EnumMediaStreams", nothing},
        {"IAMMultiMediaStream::GetState", Multi_GetState}, {"IAMMultiMediaStream::SetState", Multi_SetState},
        {"IAMMultiMediaStream::GetTime", nothing}, {"IAMMultiMediaStream::GetDuration", nothing}, {"IAMMultiMediaStream::Seek", Multi_Seek},
        {"IAMMultiMediaStream::GetEndOfStreamEventHandle", nothing}, {"IAMMultiMediaStream::Initialize", ok4},
        {"IAMMultiMediaStream::GetFilterGraph", nothing}, {"IAMMultiMediaStream::GetFilter", nothing},
        {"IAMMultiMediaStream::AddMediaStream", ok5}, {"IAMMultiMediaStream::OpenFile", Multi_OpenFile},
        {"IAMMultiMediaStream::OpenMoniker", nothing}, {"IAMMultiMediaStream::Render", nothing}};
    ComMethod md[17], sm[10];
    for (int k = 0; k < 17; k++) md[k] = (ComMethod){"IDirectDrawMediaStream", nothing};
    for (int k = 0; k < 10; k++) sm[k] = (ComMethod){"IDirectDrawStreamSample", nothing};
    md[0].fn = same; md[1].fn = com_AddRef; md[2].fn = com_Release; md[13].fn = Media_CreateSample;
    sm[0].fn = same; sm[1].fn = com_AddRef; sm[2].fn = com_Release; sm[6].fn = Sample_Update; sm[8].fn = Sample_GetSurface;
    vt_multi = com_vtable(mm, 19); vt_media = com_vtable(md, 17); vt_sample = com_vtable(sm, 10);
    multi = com_new(vt_multi, 0, NULL); media = com_new(vt_media, 0, NULL); sample = com_new(vt_sample, 0, NULL);
    static const Win32Export list[] = {{"ole32.dll!CoInitialize", CoInitialize}, {"ole32.dll!CoUninitialize", CoUninitialize},
        {"ole32.dll!CoCreateInstance", CoCreateInstance}, {0, 0}};
    win32_register(list);
}
