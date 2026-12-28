/* SPDX-License-Identifier: GPL-3.0-or-later
 * dsound.dll in place of the kit's: as many buffers as the game likes (it keeps four copies of every sound), and the
 * notifications its music is streamed by. All playing buffers are mixed at 44.1 kHz, between samples along a curve. */
#include "win32/win32.h"
#include "host/host.h"

#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

enum { RATE = 44100, DSERR_BAD = (int)0x80070057 };
typedef struct Data { uint32_t mem, bytes; int refs; } Data;             /* copies share it */
typedef struct Sound {
    struct Sound *next;
    Data *d;
    int bits, ch, primary, playing, loop;
    uint32_t rate, freq, flags;
    int volume, pan;
    double pos, gl, gr;                          /* pos in whole samples (of all channels) */
    uint32_t notes, note_at[64], note_ev[64];
    uint8_t fmt[18];
} Sound;
static Sound *all;
static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static uint32_t vt_ds, vt_buf, vt_note;
uint32_t (*dsound_fill_interval_ms)(void);
void win32_event_set(uint32_t h);                /* kernel32.c */

static uint32_t frames_of(const Sound *s) { return s->d ? s->d->bytes / (uint32_t)(s->bits / 8 * s->ch) : 0; }
static inline float at(const Sound *s, const uint8_t *p, long k, long n, int c) {
    if (k < 0) k = s->loop ? k + n : 0;
    if (k >= n) { if (!s->loop) return 0; k -= n; }
    k = k * s->ch + c;
    return s->bits == 8 ? (float)(p[k] - 128) * 256.0f : (float)((const int16_t *)p)[k];
}
static void levels(Sound *s) {
    double v = s->volume <= -10000 ? 0 : pow(10, s->volume / 2000.0);
    s->gl = v * (s->pan > 0 ? s->pan >= 10000 ? 0 : pow(10, -s->pan / 2000.0) : 1);
    s->gr = v * (s->pan < 0 ? s->pan <= -10000 ? 0 : pow(10, s->pan / 2000.0) : 1);
}
/* signals the places between a and b (samples, b may lie past the end) */
static void notes(Sound *s, double a, double b, long n) {
    uint32_t size = (uint32_t)(s->bits / 8 * s->ch);
    for (uint32_t k = 0; k < s->notes; k++) {
        if (s->note_at[k] == 0xffffffffu) continue;
        double w = s->note_at[k] / size;
        if ((w >= a && w < b) || (w + (double)n >= a && w + (double)n < b)) win32_event_set(s->note_ev[k]);
    }
}
static void stop(Sound *s) {
    if (!s->playing) return;
    s->playing = 0;
    for (uint32_t k = 0; k < s->notes; k++) if (s->note_at[k] == 0xffffffffu) win32_event_set(s->note_ev[k]);
}
/* a film's sound: adds so many stereo samples at 44.1 kHz to sum */
static void (*film)(float *sum, int frames, void *user);
static void *film_user;
void sound_film(void (*fn)(float *, int, void *), void *user) {
    pthread_mutex_lock(&m);
    film = fn; film_user = user;
    pthread_mutex_unlock(&m);
}
static FILE *wav;
static void mix(int16_t *out, int frames, void *user) {
    (void)user;
    static float sum[2 * 8192];
    while (frames > 0) {
        int nf = frames > 8192 ? 8192 : frames;
        memset(sum, 0, sizeof(float) * 2 * (size_t)nf);
        pthread_mutex_lock(&m);
        for (Sound *s = all; s; s = s->next) {
            long n = (long)frames_of(s);
            if (!s->playing || !n) continue;
            const uint8_t *p = M + s->d->mem;
            double step = (double)s->freq / RATE, from = s->pos;
            int done = 0, two = s->ch > 1;
            float gl = (float)s->gl, gr = (float)s->gr;
            for (int k = 0; k < nf; k++) {
                long i = (long)s->pos;
                float t = (float)(s->pos - (double)i), v[2];
                for (int c = 0; c <= two; c++) {
                    float a = at(s, p, i - 1, n, c), b = at(s, p, i, n, c), d = at(s, p, i + 1, n, c), e = at(s, p, i + 2, n, c);
                    v[c] = b + 0.5f * t * (d - a + t * (2 * a - 5 * b + 4 * d - e + t * (3 * (b - d) + e - a)));
                }
                sum[2 * k] += v[0] * gl;
                sum[2 * k + 1] += v[two] * gr;
                s->pos += step;
                if (s->pos >= (double)n) {
                    if (!s->loop) { done = 1; break; }
                    s->pos = fmod(s->pos, (double)n);
                    if (s->notes) notes(s, from, (double)n + s->pos, n);
                    from = s->pos;
                }
            }
            if (s->notes && !done) notes(s, from, s->pos, n);
            if (done) { s->pos = 0; stop(s); }
        }
        if (film) film(sum, nf, film_user);
        pthread_mutex_unlock(&m);
        for (int k = 0; k < 2 * nf; k++) out[k] = (int16_t)(sum[k] > 32767 ? 32767 : sum[k] < -32768 ? -32768 : lrintf(sum[k]));
        if (wav) fwrite(out, 4, (size_t)nf, wav);
        out += 2 * nf;
        frames -= nf;
    }
}

/* ---- buffers */
/* The kit keeps a COM object's number for good, so ours are used again. */
typedef struct Slot { uint32_t obj, note; Sound *is; struct Slot *next; } Slot;
static Slot *spare;
static Sound gone = { .bits = 16, .ch = 2, .primary = 1, .rate = 22050 };
static Sound *sound_of(uint32_t obj) { Slot *t = com_host(obj); return t && t->is ? t->is : &gone; }
#define B(k) sound_of(ARG(k))
static void Buf_Release(X86 *c) {
    uint32_t o = ARG(0), refs = rd32(o + 4);
    if (refs) wr32(o + 4, --refs);
    if (!refs) {
        Slot *t = com_host(o);
        Sound *s = t->is;
        pthread_mutex_lock(&m);
        for (Sound **p = &all; *p; p = &(*p)->next) if (*p == s) {      /* released once too often: nothing to do */
            *p = s->next;
            if (s->d && !--s->d->refs) { x86_free(s->d->mem); free(s->d); }
            free(s);
            t->is = NULL;
            t->next = spare;
            spare = t;
            break;
        }
        pthread_mutex_unlock(&m);
    }
    RET(c, 1, refs);
}
static void Buf_QueryInterface(X86 *c) {
    uint32_t id = rd32(ARG(1)), o = 0;
    if (id == 0xb0210783u) {
        Slot *t = com_host(ARG(0));
        if (!t->note) t->note = com_new(vt_note, 0, t);
        o = t->note;
    }
    else if (id == 0x279afa85u) { o = ARG(0); wr32(o + 4, rd32(o + 4) + 1); }
    else x86_log("[dsound] no interface %08x\n", id);
    wr32(ARG(2), o);
    RET(c, 3, o ? 0 : E_NOINTERFACE);
}
static void Note_Set(X86 *c) {                   /* this, count, positions */
    Sound *s = B(0);
    uint32_t n = ARG(1), p = ARG(2);
    if (n > 64) { x86_log("[dsound] %u notifications\n", n); n = 64; }
    pthread_mutex_lock(&m);
    for (uint32_t k = 0; k < n; k++) { s->note_at[k] = rd32(p + 8 * k); s->note_ev[k] = rd32(p + 8 * k + 4); }
    s->notes = n;
    pthread_mutex_unlock(&m);
    RET(c, 3, 0);
}
static void Buf_GetCaps(X86 *c) {
    Sound *s = B(0);
    wr32(ARG(1) + 4, s->flags); wr32(ARG(1) + 8, s->d ? s->d->bytes : 0);
    RET(c, 2, 0);
}
static void Buf_GetCurrentPosition(X86 *c) {
    Sound *s = B(0);
    uint32_t size = (uint32_t)(s->bits / 8 * s->ch), n = frames_of(s);
    pthread_mutex_lock(&m);
    uint32_t p = (uint32_t)s->pos, w = p + (s->playing ? s->freq / 66 : 0);
    pthread_mutex_unlock(&m);
    if (n) w %= n;
    if (ARG(1)) wr32(ARG(1), p * size);
    if (ARG(2)) wr32(ARG(2), w * size);
    RET(c, 3, 0);
}
static void Buf_GetFormat(X86 *c) {
    uint32_t n = ARG(2) < 18 ? ARG(2) : 18;
    if (ARG(1)) memcpy(M + ARG(1), B(0)->fmt, n);
    if (ARG(3)) wr32(ARG(3), 18);
    RET(c, 4, 0);
}
static void Buf_GetVolume(X86 *c) { wr32(ARG(1), (uint32_t)B(0)->volume); RET(c, 2, 0); }
static void Buf_GetPan(X86 *c) { wr32(ARG(1), (uint32_t)B(0)->pan); RET(c, 2, 0); }
static void Buf_GetFrequency(X86 *c) { wr32(ARG(1), B(0)->freq); RET(c, 2, 0); }
static void Buf_GetStatus(X86 *c) { Sound *s = B(0); wr32(ARG(1), s->playing ? s->loop ? 5 : 1 : 0); RET(c, 2, 0); }
static void Buf_Lock(X86 *c) {                   /* this, offset, bytes, out: at, bytes, at, bytes, flags */
    Sound *s = B(0);
    uint32_t off = ARG(1), n = ARG(2), size = s->d ? s->d->bytes : 0, how = ARG(7);
    if (how & 1) { uint32_t z = (uint32_t)(s->bits / 8 * s->ch); off = ((uint32_t)s->pos + s->freq / 66) * z % (size ? size : 1); }
    if (how & 2) n = size;
    if (!size || off >= size || n > size) { RET(c, 8, (uint32_t)DSERR_BAD); return; }
    uint32_t a = n < size - off ? n : size - off;
    wr32(ARG(3), s->d->mem + off); wr32(ARG(4), a);
    if (ARG(5)) wr32(ARG(5), n > a ? s->d->mem : 0);
    if (ARG(6)) wr32(ARG(6), n - a);
    RET(c, 8, 0);
}
static void Buf_Play(X86 *c) {                   /* this, 0, 0, flags */
    Sound *s = B(0);
    pthread_mutex_lock(&m);
    s->loop = ARG(3) & 1;
    s->playing = !s->primary;
    pthread_mutex_unlock(&m);
    RET(c, 4, 0);
}
static void Buf_Stop(X86 *c) { pthread_mutex_lock(&m); stop(B(0)); pthread_mutex_unlock(&m); RET(c, 1, 0); }
static void Buf_SetCurrentPosition(X86 *c) {
    Sound *s = B(0);
    uint32_t p = ARG(1) / (uint32_t)(s->bits / 8 * s->ch);
    pthread_mutex_lock(&m);
    s->pos = p < frames_of(s) ? p : 0;
    pthread_mutex_unlock(&m);
    RET(c, 2, 0);
}
static void Buf_SetVolume(X86 *c) { Sound *s = B(0); pthread_mutex_lock(&m); s->volume = (int)ARG(1); levels(s); pthread_mutex_unlock(&m); RET(c, 2, 0); }
static void Buf_SetPan(X86 *c) { Sound *s = B(0); pthread_mutex_lock(&m); s->pan = (int)ARG(1); levels(s); pthread_mutex_unlock(&m); RET(c, 2, 0); }
static void Buf_SetFrequency(X86 *c) { Sound *s = B(0); s->freq = ARG(1) ? ARG(1) : s->rate; RET(c, 2, 0); }
static void Buf_SetFormat(X86 *c) { memcpy(B(0)->fmt, M + ARG(1), 16); RET(c, 2, 0); }
static void ok1(X86 *c) { RET(c, 1, 0); }
static void ok2(X86 *c) { RET(c, 2, 0); }
static void ok3(X86 *c) { RET(c, 3, 0); }
static void ok5(X86 *c) { RET(c, 5, 0); }

static uint32_t add(Sound *s) {
    pthread_mutex_lock(&m);
    s->next = all;
    all = s;
    pthread_mutex_unlock(&m);
    Slot *t = spare;
    if (t) spare = t->next;
    else { t = calloc(1, sizeof *t); t->obj = com_new(vt_buf, 0, t); }
    t->is = s;
    wr32(t->obj + 4, 1);
    return t->obj;
}
static void DS_CreateSoundBuffer(X86 *c) {       /* this, description, out, 0 */
    uint32_t p = ARG(1), f = rd32(p + 16);
    Sound *s = calloc(1, sizeof *s);
    s->flags = rd32(p + 4); s->primary = s->flags & 1;
    s->bits = 16; s->ch = 2; s->rate = 22050;
    if (f) {
        memcpy(s->fmt, M + f, 16);
        s->ch = rd16(f + 2); s->rate = rd32(f + 4); s->bits = rd16(f + 14);
        if (rd16(f) != 1 || (s->bits != 8 && s->bits != 16) || s->ch < 1 || s->ch > 2) x86_fatal("DirectSound format %u, %d bits, %d channels", rd16(f), s->bits, s->ch);
    }
    s->freq = s->rate;
    if (!s->primary) {
        s->d = calloc(1, sizeof *s->d);
        s->d->refs = 1;
        s->d->bytes = rd32(p + 8);
        s->d->mem = x86_alloc(s->d->bytes + 16, 16);
        memset(M + s->d->mem, s->bits == 8 ? 128 : 0, s->d->bytes);
    }
    levels(s);
    wr32(ARG(2), add(s));
    RET(c, 4, 0);
}
static void DS_DuplicateSoundBuffer(X86 *c) {
    Sound *a = B(1), *s = malloc(sizeof *s);
    *s = *a;
    s->playing = s->loop = 0; s->pos = 0; s->notes = 0;
    pthread_mutex_lock(&m);
    if (s->d) s->d->refs++;
    pthread_mutex_unlock(&m);
    wr32(ARG(2), add(s));
    RET(c, 3, 0);
}
static void DS_GetCaps(X86 *c) {
    uint32_t p = ARG(1), n = rd32(p);
    memset(M + p + 4, 0, n > 96 ? 92 : n - 4);
    wr32(p + 4, 0xf5f);                          /* every format, a certified driver */
    RET(c, 2, 0);
}
static void DS_GetSpeakerConfig(X86 *c) { wr32(ARG(1), 4); RET(c, 2, 0); }
static void DS_QueryInterface(X86 *c) { wr32(ARG(2), 0); RET(c, 3, E_NOINTERFACE); }

static void DirectSoundCreate(X86 *c) {
    static int on;
    if (!on) {
        on = 1;
        if (getenv("TOY2_WAV")) wav = fopen(getenv("TOY2_WAV"), "wb");      /* tests: 44.1 kHz, stereo, 16 bits, bare */
        host_audio_start(mix, NULL);
    }
    wr32(ARG(1), com_new(vt_ds, 0, NULL));
    RET(c, 3, 0);
}
void win32_audio_add_source(void *fn, void *user) { (void)fn; (void)user; }     /* the kit's MIDI and discs: not used here */

void win32_init_dsound(void) {
    static const ComMethod ds[] = {{"IDirectSound::QueryInterface", DS_QueryInterface}, {"IDirectSound::AddRef", com_AddRef},
        {"IDirectSound::Release", com_Release}, {"IDirectSound::CreateSoundBuffer", DS_CreateSoundBuffer}, {"IDirectSound::GetCaps", DS_GetCaps},
        {"IDirectSound::DuplicateSoundBuffer", DS_DuplicateSoundBuffer}, {"IDirectSound::SetCooperativeLevel", ok3},
        {"IDirectSound::Compact", ok1}, {"IDirectSound::GetSpeakerConfig", DS_GetSpeakerConfig}, {"IDirectSound::SetSpeakerConfig", ok2},
        {"IDirectSound::Initialize", ok2}};
    static const ComMethod buf[] = {{"IDirectSoundBuffer::QueryInterface", Buf_QueryInterface}, {"IDirectSoundBuffer::AddRef", com_AddRef},
        {"IDirectSoundBuffer::Release", Buf_Release}, {"IDirectSoundBuffer::GetCaps", Buf_GetCaps},
        {"IDirectSoundBuffer::GetCurrentPosition", Buf_GetCurrentPosition}, {"IDirectSoundBuffer::GetFormat", Buf_GetFormat},
        {"IDirectSoundBuffer::GetVolume", Buf_GetVolume}, {"IDirectSoundBuffer::GetPan", Buf_GetPan},
        {"IDirectSoundBuffer::GetFrequency", Buf_GetFrequency}, {"IDirectSoundBuffer::GetStatus", Buf_GetStatus},
        {"IDirectSoundBuffer::Initialize", ok3}, {"IDirectSoundBuffer::Lock", Buf_Lock}, {"IDirectSoundBuffer::Play", Buf_Play},
        {"IDirectSoundBuffer::SetCurrentPosition", Buf_SetCurrentPosition}, {"IDirectSoundBuffer::SetFormat", Buf_SetFormat},
        {"IDirectSoundBuffer::SetVolume", Buf_SetVolume}, {"IDirectSoundBuffer::SetPan", Buf_SetPan},
        {"IDirectSoundBuffer::SetFrequency", Buf_SetFrequency}, {"IDirectSoundBuffer::Stop", Buf_Stop}, {"IDirectSoundBuffer::Unlock", ok5},
        {"IDirectSoundBuffer::Restore", ok1}};
    static const ComMethod note[] = {{"IDirectSoundNotify::QueryInterface", DS_QueryInterface}, {"IDirectSoundNotify::AddRef", com_AddRef},
        {"IDirectSoundNotify::Release", com_Release}, {"IDirectSoundNotify::SetNotificationPositions", Note_Set}};
    vt_ds = com_vtable(ds, 11);
    vt_buf = com_vtable(buf, 21);
    vt_note = com_vtable(note, 4);
    static const Win32Export list[] = {{"dsound.dll!DirectSoundCreate", DirectSoundCreate}, {"dsound.dll!#1", DirectSoundCreate}, {0, 0}};
    win32_register(list);
}
