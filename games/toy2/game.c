/* SPDX-License-Identifier: GPL-3.0-or-later
 * Toy Story 2: Buzz Lightyear to the Rescue (1999): toy2.exe, DirectDraw 4 and Direct3D 6. */
#include "win32/win32.h"
#include "host/host.h"
#include "glide/glide.h"
#include "overlay_options.h"
#include "video.h"

#include <stdlib.h>
#include <string.h>

const char game_title[] = "Toy Story 2";
const char game_exe[] = "toy2.exe";

/* ---- the game opens with a window of its own to choose the graphics card, the renderer and the screen mode in. Here is one
 * of each: what that window would have chosen by itself is taken, and it never shows. */
enum { S_DRIVERS = 0x53c57c, S_DRIVER = 0x53c580, S_DEVICE = 0x53c588, S_DRIVER_N = 0x53c58c, S_DEVICE_N = 0x53c590, S_MODE_N = 0x53c594,
       G_DRIVERS = 0x884028, G_DRIVER = 0x884030, G_DRIVER_N = 0x508d7c, G_DEVICE_N = 0x508d80, G_MODE_N = 0x508d84 };
void f_00432020(X86 *c) {
    uint32_t first = 0;
    wr32(S_DRIVERS, rd32(G_DRIVERS));
    wr32(S_DRIVER_N, x86_callback(c, 0x431ca0, 1, &first));
    wr32(S_DEVICE_N, x86_callback(c, 0x431d40, 0, NULL));
    wr32(S_MODE_N, x86_callback(c, 0x431e00, 0, NULL));
    wr32(G_DRIVER, rd32(S_DRIVER));
    wr32(G_DRIVER_N, rd32(S_DRIVER_N));
    wr32(G_DEVICE_N, rd32(S_DEVICE_N));
    wr32(G_MODE_N, rd32(S_MODE_N));
    wr32(rd32(S_DEVICE) + 0x140, 0);
    RET(c, 0, 0);
}

/* ---- how many 60ths of a second a picture stands for. The game counts them from whole milliseconds and rounds up: a
 * picture that took 17 ms, as every other one does on a 60 Hz screen, counts as two, and is then held for two. Here they
 * are counted exactly, and the picture's own pace (glide_pace) does the waiting. Demos keep their fixed 30 a second. */
enum { STEPS = 0x52f2d4, DEMO = 0x52ad94, LAST_MS = 0x830c54, MAX_STEPS = 0x500aa4 };
void orig_f_00490860(X86 *c);
static void between_pictures(void);
void f_00490860(X86 *c) {
    between_pictures();
    static uint64_t last;
    static const double unit = 1e9 / 60;
    uint64_t now = host_ticks_ns();
    if (rd32(DEMO)) { last = now; orig_f_00490860(c); return; }
    double units = (double)(now - last) / unit;
    int n = (int)(units + 0.5), most = (int)rd32(MAX_STEPS);
    if (n < 1) n = 1;
    if (n > most) { n = most; last = now; }
    else last = units < n - 0.9 ? now : last + (uint64_t)(n * unit);    /* in step with the clock, so that nothing is lost */
    wr32(STEPS, (uint32_t)n);
    wr32(LAST_MS, x86_callback(c, 0x4ab850, 0, NULL));
    RET(c, 0, 0);
}

/* ---- a wide picture: the game's 4:3 one is in the middle, and its 3D goes on to both sides. What lies outside the view is
 * left out by planes made from the camera's height over width: they are made for the wider one. */
void orig_f_004ba420(X86 *c);
void f_004ba420(X86 *c) {
    uint32_t aspect = ARG(0) + 0x44, was = rd32(aspect);
    float a;
    memcpy(&a, &was, 4);
    a /= video_wide;
    memcpy(M + aspect, &a, 4);
    orig_f_004ba420(c);
    wr32(aspect, was);
}

/* Its 2D parts are pictures at x, y, w, h, counted in the 4:3 picture's width and height (corners of the texture, texture,
 * colour, kind). On a wide one: what covers the whole width covers the wide one too (fades, the bars of a cut scene), the
 * sky's row of tiles goes on to both sides, and the counters and gauges in the corners stay in the corners. */
enum { K_BACKGROUND = 0x80000000u };
void orig_f_004b8cc0(X86 *c); void orig_f_0049fd40(X86 *c);
static int counters;
void f_0049fd40(X86 *c) { counters = 1; orig_f_0049fd40(c); counters = 0; }
/* a line of text and a box: the pause menu's, which stays in the middle */
void orig_f_00401fb0(X86 *c); void orig_f_00401b60(X86 *c);
void f_00401fb0(X86 *c) { int was = counters; counters = 0; orig_f_00401fb0(c); counters = was; }
void f_00401b60(X86 *c) { int was = counters; counters = 0; orig_f_00401b60(c); counters = was; }
void f_004b8cc0(X86 *c) {
    static int inside;
    float side = (video_wide - 1) * 0.5f, at[4];
    uint32_t p = c->r[ESP] + 4, tex = ARG(6), kind = ARG(8);
    if (inside || side < 0.001f) { orig_f_004b8cc0(c); return; }
    memcpy(at, M + p, 16);
    int all = at[0] <= 0.001f && at[0] + at[2] >= 0.999f;
    if (kind == K_BACKGROUND && tex) {
        uint32_t a[9];
        inside = 1;
        for (int way = -1; way <= 1; way += 2) {
            if (!(way < 0 ? at[0] <= 0 : at[0] + at[2] >= 1) || at[2] < 0.05f) continue;
            for (int k = 1; k < 40; k++) {
                float x = at[0] + (float)(way * k) * at[2];
                if (way < 0 ? x + at[2] <= -side : x >= 1 + side) break;
                for (uint32_t j = 0; j < 9; j++) a[j] = ARG(j);
                memcpy(&a[0], &x, 4);
                x86_callback(c, 0x4b8cc0, 9, a);
            }
        }
        inside = 0;
    } else if (all) { at[0] -= side; at[2] += 2 * side; }
    else if (counters) {
        if (at[0] + at[2] < 0.36f) at[0] -= side;
        else if (at[0] > 0.64f) at[0] += side;
    }
    if (getenv("TOY2_2D")) x86_log("[2d] %d: %.3f %.3f %.3f %.3f texture %x colour %08x kind %x\n", counters, at[0], at[1], at[2], at[3], tex, ARG(7), kind);
    memcpy(M + p, at, 16);
    orig_f_004b8cc0(c);
}

/* ---- how far things are drawn. The level is drawn in two layers: a coarse one all the way, and the detailed one only so far
 * (by the game's own detail setting); characters, props and coins have shorter distances of their own. */
enum { FAR_ORIGINAL, FAR_DOUBLE, FAR_FULL };
enum { NEAR_END = 0x508d18, DETAIL_END2 = 0x5088b0, SCENE = 0xb62410, COINS_END = 0x54bef0 };
static volatile int want_far = FAR_FULL;
static float rdf(uint32_t a) { float f; memcpy(&f, M + a, 4); return f; }
static void wrf(uint32_t a, float f) { memcpy(M + a, &f, 4); }
void orig_f_004cdd10(X86 *c);
void f_004cdd10(X86 *c) {                                   /* the distances for a level of detail */
    orig_f_004cdd10(c);
    if (want_far == FAR_DOUBLE) { wrf(NEAR_END, rdf(NEAR_END) * 2); wrf(DETAIL_END2, rdf(DETAIL_END2) * 4); }
    if (want_far == FAR_FULL) { wrf(NEAR_END, 3.4e38f); wrf(DETAIL_END2, 3.4e38f); }
}
static void which_layer(uint32_t layer);
void orig_f_004bc720(X86 *c);
void f_004bc720(X86 *c) {                                   /* a layer by the squares of the ground: so many to each side */
    uint32_t at = c->r[ESP] + 4, was = rd32(at), scene = ARG(2);
    if (want_far == FAR_DOUBLE) wr32(at, was * 2);
    if (want_far == FAR_FULL) wr32(at, rd32(scene + 0x34) > rd32(scene + 0x38) ? rd32(scene + 0x34) : rd32(scene + 0x38));
    which_layer(ARG(1));
    orig_f_004bc720(c);
}
void orig_f_00440f70(X86 *c);
void f_00440f70(X86 *c) {                                   /* the 3D picture; the coins fade out at their distance */
    uint32_t was = rd32(COINS_END);
    if (want_far) wr32(COINS_END, want_far == FAR_DOUBLE ? was * 2 : 0x4000);
    orig_f_00440f70(c);
    wr32(COINS_END, was);
}

/* The game lets a character rest beyond 5.7 times its own distance (or, out of view, much nearer), and draws it up to 4 times.
 * Those in view live on further away: the distances are longer while it picks them, and its own again before they act. */
enum { REACH = 0x42, REACH_MOST = 0x7fff, AWAKE_MOST = 42000 };   /* from 46000 on a character's distance overflows: it would touch Buzz */
static uint16_t reach_was[64];
static int reach_set;
static uint8_t may_shoot[64];                               /* the game itself would have it awake */
static float rest_at[64][3];                                /* if not, where the game would have left it */
static uint32_t rest_of[64];
static void set_reach(int on) {
    if (on == reach_set) return;
    for (uint32_t k = 0; k < 64; k++) {
        uint32_t at = 0x52c840 + k * 0x9c + REACH;
        if (!on) { wr16(at, reach_was[k]); continue; }
        int was = (int16_t)(reach_was[k] = rd16(at)), now = want_far == FAR_DOUBLE ? was * 2 : REACH_MOST;
        if (was > 0 && now > was) wr16(at, (uint16_t)(now > REACH_MOST ? REACH_MOST : now));
    }
    reach_set = on;
}
void orig_f_004086f0(X86 *c); void orig_f_00447bd0(X86 *c);
void f_004086f0(X86 *c) { if (want_far) set_reach(1); orig_f_004086f0(c); set_reach(0); }        /* the characters' turn */
void f_00447bd0(X86 *c) {                                   /* which of them are in view, from a place */
    if (!reach_set) { orig_f_00447bd0(c); return; }
    uint32_t from = ARG(0), sp = c->r[ESP], at = (sp - 64) & ~15u;                              /* as the game does it, but its own squares */
    c->r[ESP] = at;                                                                             /* overflow in the large levels */
    for (uint32_t k = 0, a; (a = rd32(0x52f1d0 + 4 * k)); k++) {
        uint32_t flags = rd16(a + 0x40), room = (uint32_t)(int8_t)M[a + 0x6c];
        float reach = (float)(int16_t)rd16(a + REACH) * 4, most = reach * reach + (flags & 1 ? 250000 : 0), d = 0;
        wr16(a + 0x40, (uint16_t)(flags &= ~0x2001u));
        if (!rd16(rd32(0x547cd4 + 4 * rd16(a + 0x14)))) continue;
        if ((int32_t)room < 0 || !x86_callback(c, 0x4bc160, 1, &room)) { wr16(a + 0x40, (uint16_t)(flags | 0x2000)); continue; }
        for (uint32_t i = 0; i < 12; i += 4) {
            float v = (float)(int32_t)rd32(a + i) / 32, w = (float)(int32_t)rd32(from + i) / 32 - v;
            wrf(at + i, v);
            d += w * w;
        }
        uint32_t slot = (a - 0x52c840) / 0x9c, start = rd32(a + 0x98);
        float own = (float)(int16_t)reach_was[slot] * 4, *rest = rest_at[slot], there = 0;
        own *= own;
        if (rest_of[slot] != start) {
            rest_of[slot] = start; may_shoot[slot] = 0;
            for (uint32_t i = 0; i < 3; i++) rest[i] = (float)(int32_t)rd32(start + 4 * i);
        }
        for (uint32_t i = 0; i < 3; i++) { float w = (float)(int32_t)rd32(from + 4 * i) / 32 - rest[i]; there += w * w; }
        if (may_shoot[slot] && d >= own + 250000) {
            may_shoot[slot] = 0;
            for (uint32_t i = 0; i < 3; i++) rest[i] = rdf(at + 4 * i);
        } else if (!may_shoot[slot] && d < own && there < own) may_shoot[slot] = 1;             /* not one that strayed near meanwhile */
        uint32_t seen[2] = {at};
        float r = (float)(int16_t)rd16(a + 0x3e);
        memcpy(&seen[1], &r, 4);
        if (d < most && d < (float)AWAKE_MOST * AWAKE_MOST && !(x86_callback(c, 0x4ba1f0, 2, seen) & 0x55555555)) wr16(a + 0x40, (uint16_t)(flags | 1));
    }
    c->r[ESP] = sp;
    set_reach(0);
    RET(c, 0, 0);
}

/* One awake only because of the longer distance walks about, but does not shoot: Buzz would be hit from where the game never had anyone. */
void orig_f_00406a90(X86 *c);
void f_00406a90(X86 *c) {
    uint32_t a = rd32(ARG(0));
    if (!want_far || may_shoot[(a - 0x52c840) / 0x9c]) { orig_f_00406a90(c); return; }
    wr16(a + 0x8a, 0);                                      /* the shot it was about to fire */
    RET(c, 0, 0);
}

/* One that rests all the same is drawn where it stands: each has a place among the matrices of the 64 there can be, which are the game's again afterwards. */
enum { ENERGY = 0x52f396, ACTORS = 0x52c840, ACTOR_SIZE = 0x9c, ACTOR_N = 64, ACTIVE = 0x52f1d0, MODELS = 0x547cd4,
       BONES = 0xb423f0, BONES_SIZE = 0x800, DRAWN = 0xb223c0, IS_LAST = 0xe4d98c };
void orig_f_004cdc20(X86 *c);
void f_004cdc20(X86 *c) {
    orig_f_004cdc20(c);
    if (!want_far) {
        static int had; if (getenv("TOY2_SURVEY") && had != rd16(ENERGY)) x86_log("[far] energy %d\n", had = rd16(ENERGY));
        return;
    }
    uint32_t sp = c->r[ESP], n = 0, active[ACTOR_N + 1], na = 0;
    while (na < ACTOR_N && (active[na] = rd32(ACTIVE + 4 * na))) na++;
    uint32_t list = (sp - 1024) & ~15u, at = list - 16;
    c->r[ESP] = at;
    for (uint32_t k = 0; k < ACTOR_N && n < ACTOR_N - 1; k++) {
        uint32_t a = ACTORS + k * ACTOR_SIZE, j = 0;
        if ((int16_t)rd16(a + 0x14) <= 0 || (int16_t)rd16(a + 0x7e) <= 0 || (int16_t)rd16(a + 0x70) < 0) continue;
        while (j < na && active[j] != a) j++;
        if (j < na && M[a + 0x40] & 1) continue;                                                /* the game drew it */
        uint32_t model = rd32(MODELS + 4 * rd16(a + 0x14)), room = M[a + 0x6c];
        if (!model || !rd16(model) || room & 0x80 || !x86_callback(c, 0x4bc160, 1, &room)) continue;
        float d = 0, r = (float)(int16_t)rd16(a + 0x3e);
        for (uint32_t i = 0; i < 3; i++) {
            float v = (float)(int32_t)rd32(a + 4 * i) / 32, w = v - rdf(0xe4d980 + 4 * i);
            wrf(at + 4 * i, v);
            d += w * w;
        }
        if (want_far == FAR_DOUBLE) { float most = (float)(int16_t)rd16(a + 0x42) * 8; if (d > most * most) continue; }
        uint32_t seen[2] = {at}; memcpy(&seen[1], &r, 4);
        if (x86_callback(c, 0x4ba1f0, 2, seen) & 0x55555555) continue;
        wr32(list + 4 * n++, a);
    }
    if (getenv("TOY2_SURVEY")) {                           /* tests: how many are awake, and where */
        static int pictures;
        if (++pictures % 120 == 0) {
            x86_log("[far] energy %d, %u characters awake, %u in view resting:", (int16_t)rd16(ENERGY), na, n);
            for (uint32_t k = 0; k < na; k++) if (M[active[k] + 0x40] & 1) x86_log(" %u@%d,%d,%d", rd16(active[k] + 0x14), (int)rd32(active[k]) >> 5, (int)rd32(active[k] + 4) >> 5, (int)rd32(active[k] + 8) >> 5);
            for (uint32_t k = 0; k < n; k++) { uint32_t a = rd32(list + 4 * k); x86_log(" [%u at %d,%d,%d reach %d flags %x]", rd16(a + 0x14), (int)rd32(a) >> 5, (int)rd32(a + 4) >> 5, (int)rd32(a + 8) >> 5, rd16(a + REACH), rd16(a + 0x40)); }
            x86_log("\n");
        }
    }
    if (n) {
        static uint8_t keep[ACTOR_N * BONES_SIZE];
        uint32_t drawn = rd32(DRAWN), last = rd32(IS_LAST);
        memcpy(keep, M + BONES, (n + 1) * BONES_SIZE);
        wr32(list + 4 * n, rd32(list + 4 * n - 4)); wr32(list + 4 * n + 4, 0);                  /* the last is taken for Buzz */
        x86_callback(c, 0x4cd880, 1, &list);
        wr32(list + 4 * n, 0);
        uint16_t flags[ACTOR_N];
        for (uint32_t k = 0; k < n; k++) {
            uint32_t a = rd32(list + 4 * k) + 0x40;
            flags[k] = rd16(a);
            wr16(a, flags[k] | 1);
        }
        wr32(at - 4, list); c->r[ESP] = at - 4;                                                 /* its argument, and where it returns to */
        c->r[ESP] -= 4; wr32(c->r[ESP], 0);
        orig_f_004cdc20(c);
        c->r[ESP] = at;
        for (uint32_t k = 0; k < n; k++) wr16(rd32(list + 4 * k) + 0x40, flags[k]);
        memcpy(M + BONES, keep, (n + 1) * BONES_SIZE);
        wr32(DRAWN, drawn); wr32(IS_LAST, last);
    }
    c->r[ESP] = sp;
}

/* Most coarse pieces stand for a detailed one in the same place, which is now there itself. They are left out while it is shown,
 * and what is left of the coarse layer lies a little behind the detailed one. */
enum { TWINS = 4096 };
static struct { uint32_t coarse, fine; } twins[TWINS];
static uint32_t twins_of;
static int coarse_pass;
static float piece_size(uint32_t scene, uint32_t o) { return rdf(rd32(rd32(scene) + 4 * rd32(o + 0x70)) + 0x44); }
static void find_twins(uint32_t scene) {
    uint32_t squares = rd32(scene + 0x34) * rd32(scene + 0x38), fine = rd32(scene + 0x1c), coarse = rd32(scene + 0x20);
    int n = 0;
    memset(twins, 0, sizeof twins);
    if (!fine || !coarse) return;
    for (uint32_t i = 0; i < squares; i++) for (uint32_t o = rd32(coarse + 4 * i); o; o = rd32(o)) {
        float r = piece_size(scene, o), near2 = r * 0.1f > 30 ? r * r * 0.01f : 900, best = near2;
        uint32_t twin = 0;
        for (uint32_t j = 0; j < squares; j++) for (uint32_t f = rd32(fine + 4 * j); f; f = rd32(f)) {
            float d = 0, r2 = piece_size(scene, f);
            for (uint32_t k = 0; k < 12; k += 4) { float w = rdf(f + 12 + k) - rdf(o + 12 + k); d += w * w; }
            if (d < best && r2 > r * 0.6f && r2 < r * 1.6f) { best = d; twin = f; }
        }
        if (!twin || n == TWINS / 2) continue;
        uint32_t at = (o >> 4) % TWINS;
        while (twins[at].coarse) at = (at + 1) % TWINS;
        twins[at].coarse = o; twins[at].fine = twin; n++;
    }
    if (getenv("TOY2_SURVEY")) x86_log("[far] %d coarse pieces have a detailed one\n", n);
}
void orig_f_004ceae0(X86 *c);
void f_004ceae0(X86 *c) { twins_of = 0; orig_f_004ceae0(c); }                                    /* a level is loaded */
void orig_f_004bc460(X86 *c);
static void which_layer(uint32_t layer) {
    coarse_pass = want_far && layer == 1;
    video_depth_push = coarse_pass ? 32768 : 0;             /* 1% of the distance */
}
void f_004bc460(X86 *c) { which_layer(ARG(2)); orig_f_004bc460(c); }                             /* a layer by its rooms */
void orig_f_004b8490(X86 *c);
void f_004b8490(X86 *c) {                                   /* a model at a matrix, which for a piece of the level lies in it */
    if (coarse_pass && want_far == FAR_FULL) {
        uint32_t o = ARG(1) - 0x30, at = (o >> 4) % TWINS;
        while (twins[at].coarse && twins[at].coarse != o) at = (at + 1) % TWINS;
        if (twins[at].coarse && !(rd32(twins[at].fine + 0x8c) & 1)) { RET(c, 0, 0); return; }
    }
    orig_f_004b8490(c);
}
void orig_f_004cddd0(X86 *c);
void f_004cddd0(X86 *c) {                                   /* the level's two layers */
    uint32_t scene = rd32(SCENE);
    if (want_far == FAR_FULL && scene && twins_of != scene) { find_twins(scene); twins_of = scene; }
    orig_f_004cddd0(c);
    which_layer(0);
}

/* ---- what the settings menu (F1) changes. Its rows are called on the window's thread; the game's own thread takes the
 * choices over between two pictures. */
enum { LIVES = 0x52f39a, PAUSED = 0x52b818 };
static volatile int want_shape, want_lines = 1440, all_levels, keep_lives, keep_energy;
static const float shapes[] = {4.0f / 3, 16.0f / 10, 16.0f / 9, 64.0f / 27};
static uint64_t played;                                     /* when the last picture of play was made */

static int narrow;                                          /* the map: an Etch A Sketch that frames a 4:3 picture */
static void set_picture(void) {
    static int had_w, had_h;
    float shape = shapes[want_shape];
    if (getenv("TOY2_WIDE")) shape = (float)atof(getenv("TOY2_WIDE"));
    if (narrow) shape = shapes[0];
    int h = getenv("TOY2_SMALL") ? 480 : want_lines, w = (int)((float)h * shape + 0.5f) & ~1;       /* tests: small */
    if (w == had_w && h == had_h) return;
    had_w = w; had_h = h;
    video_wide = (float)w * 3 / (float)(h * 4);
    if (video_wide < 1.001f) video_wide = 1;
    glide_set_size(w, h);
}
void orig_f_0049dfe0(X86 *c);
void f_0049dfe0(X86 *c) {                                   /* one picture of play */
    if (!rd32(DEMO)) {
        if (keep_lives && rd16(LIVES) < 9) wr16(LIVES, 9);
        if (keep_energy && (int16_t)rd16(ENERGY) > 0) wr16(ENERGY, 14);
    }
    if (getenv("TOY2_END")) {                               /* tests: the level ends so (1: done, 2: a life lost) after a while */
        static int n;
        if (++n == 600) wr16(0x52b7dc, (uint16_t)atoi(getenv("TOY2_END")));
    }
    __atomic_store_n(&played, host_ticks_ns(), __ATOMIC_RELAXED);
    orig_f_0049dfe0(c);
}
static void between_pictures(void) { set_picture(); }

/* The map opens as many levels as have a token, and one more; a boss waits for a number of tokens. The answer is the levels
 * done, the tokens the next boss wants << 8, the tokens found << 16. */
void orig_f_0049eb50(X86 *c);
void f_0049eb50(X86 *c) {
    uint32_t from = rd32(c->r[ESP]);
    orig_f_0049eb50(c);
    if (all_levels && from == 0x438b6f) c->r[EAX] = (c->r[EAX] & 0xffff0000u) | 14;
}

static void apply_shape(int k, int start) { (void)start; want_shape = k; }
static void apply_lines(int k, int start) { static const int n[] = {480, 960, 1440, 2160}; (void)start; want_lines = n[k]; }
static void apply_far(int k, int start) { (void)start; want_far = k; }
static void apply_levels(int k, int start) { (void)start; all_levels = k; }
static void apply_lives(int k, int start) { (void)start; keep_lives = k; }
static void apply_energy(int k, int start) { (void)start; keep_energy = k; }

static void add_rows(void) {
    static const char *const k_shape[] = {"4:3 (Original)", "16:10", "16:9", "21:9"}, *const v_shape[] = {"4:3", "16:10", "16:9", "21:9"};
    static const char *const k_lines[] = {"480 lines (Original)", "960 lines", "1440 lines", "2160 lines"}, *const v_lines[] = {"480", "960", "1440", "2160"};
    static const char *const k_far[] = {"Original", "Double", "Full"}, *const v_far[] = {"original", "double", "full"};
    static const char *const k_off[] = {"Off", "On"}, *const v_off[] = {"0", "1"};
    static const OverlayOption rows[] = {
        {.page = "Display", .label = "Picture Shape", .help = "How wide the picture is. The wide ones show more of the world to the left and right, "
         "with the counters out in the corners. Menus, loading pages and films keep their 4:3 shape.",
         .where = "The levels: at once.", .choices = k_shape, .n = 4, .def = 2, .key = "shape", .values = v_shape, .apply = apply_shape},
        {.page = "Graphics", .label = "Resolution", .help = "How finely the picture is drawn, whatever the size of the window. Lower it if the "
         "game does not run smoothly.",
         .where = "The whole picture: at once.", .choices = k_lines, .n = 4, .def = 2, .key = "lines", .values = v_lines, .apply = apply_lines},
        {.page = "Graphics", .label = "Draw Distance", .help = "How far away characters, coins and the details of a level are drawn. Full shows all "
         "that is in view, so that nothing appears or vanishes as you walk.",
         .where = "The levels: at once.", .choices = k_far, .n = 3, .def = 2, .key = "draw_distance", .values = v_far, .apply = apply_far},
        {.page = "Extras", .label = "All Levels Open", .help = "Every level can be chosen on the map, with no need for the ones before it or for Pizza Planet "
         "tokens. Your own progress is not changed.",
         .where = "The next time the map is shown.", .choices = k_off, .n = 2, .key = "all_levels", .values = v_off, .apply = apply_levels},
        {.page = "Extras", .label = "Endless Lives", .help = "Buzz always has nine lives.", .where = "The levels: at once.",
         .choices = k_off, .n = 2, .key = "endless_lives", .values = v_off, .apply = apply_lives},
        {.page = "Extras", .label = "Endless Energy", .help = "Buzz's battery stays full. Falling out of a level still costs a life.",
         .where = "The levels: at once.", .choices = k_off, .n = 2, .key = "endless_energy", .values = v_off, .apply = apply_energy},
    };
    for (unsigned k = 0; k < sizeof rows / sizeof *rows; k++) host_add_option(&rows[k]);
    glide_add_rows();
    static const char *const films[] = {"acti.dll", "dlogo.dll", "tt.dll", NULL};
    win32_skip_intro_movies(films);
    static const char *const controls[][3] = {
        {"Move", "Arrow keys / Left stick, D-pad", "The left stick walks as well as runs. All the keys can be changed in the game: Options, Controls."},
        {"Jump", "Space / A", "Press again in the air for the second jump."},
        {"Laser", "Left Ctrl / X, Right trigger", "Hold it to charge the shot."},
        {"Spin Attack", "Left Shift / B", "Hold it to charge the spin. In menus B goes back."},
        {"Look Around", "Tab / Y", "Through Buzz's visor: aim with the movement controls."},
        {"Target Lock", "Q / Left trigger", ""},
        {"Turn the Camera", "Delete, Page Down / Right stick, LB, RB", ""},
        {"Pause", "Return / Start", ""},
        {"Back", "Esc / Back, B", "In menus."},
    };
    host_controls_info(controls, sizeof controls / sizeof *controls);
}

/* ---- the gamepad as the joystick the game knows: its buttons in the game's own order (jump, laser, spin, visor, target lock,
 * -, camera left, camera right, menu, back) */
static void pad(const HostJoy *j, DIJoy *out) {
    enum { JUMP, LASER, SPIN, VISOR, LOCK, CAM_LEFT = 6, CAM_RIGHT, MENU, BACK };
    if (!j->present) return;
    uint32_t b = j->buttons;
    int on = host_ticks_ns() - __atomic_load_n(&played, __ATOMIC_RELAXED) < 150000000 && !rd16(PAUSED);
    out->axis[0] = j->lx; out->axis[1] = j->ly;
    if (b >> HOST_PAD_LEFT & 1) out->axis[0] = 0;
    if (b >> HOST_PAD_RIGHT & 1) out->axis[0] = 65535;
    if (b >> HOST_PAD_UP & 1) out->axis[1] = 0;
    if (b >> HOST_PAD_DOWN & 1) out->axis[1] = 65535;
    out->buttons[JUMP] = b >> HOST_PAD_A & 1;
    out->buttons[LASER] = (b >> HOST_PAD_X & 1) || j->rt > 20000;
    static int went_back;                                   /* B left a menu and is still held: not a spin yet */
    if (!(b >> HOST_PAD_B & 1)) went_back = 0;
    else if (!on) went_back = 1;
    out->buttons[SPIN] = !went_back && b >> HOST_PAD_B & 1;
    out->buttons[VISOR] = b >> HOST_PAD_Y & 1;
    out->buttons[LOCK] = j->lt > 20000;
    out->buttons[CAM_LEFT] = (b >> HOST_PAD_LB & 1) || j->rx < 16000;
    out->buttons[CAM_RIGHT] = (b >> HOST_PAD_RB & 1) || j->rx > 49500;
    out->buttons[MENU] = b >> HOST_PAD_START & 1;
    out->buttons[BACK] = (b >> HOST_PAD_BACK & 1) || went_back;
}

/* ---- tests: TOY2_LEVEL=1..15 goes straight into that level, past the opening screens, the films, the title and the map;
 * -1 to the map */
void orig_f_0049ab90(X86 *c); void orig_f_004381f0(X86 *c); void orig_f_00453cf0(X86 *c); void orig_f_0049eb20(X86 *c);
static int test_level;
enum { LEVEL_INDEX = 0x52ad8a };
static int leave_out(X86 *c, uint32_t from, uint32_t to) {   /* Skip Intro Movies: all that is called from there */
    uint32_t back = rd32(c->r[ESP]);
    const char *skip = getenv("NFSPC_SKIP_INTRO");
    return test_level || (skip && atoi(skip) && back > from && back <= to);
}
void f_0049ab90(X86 *c) { if (leave_out(c, 0x49d9c4, 0x49d9ed)) RET(c, 0, 1); else orig_f_0049ab90(c); }     /* a film */
void f_004381f0(X86 *c) {                                   /* a page: the opening ones, the title, the menus */
    if (leave_out(c, 0x49d9bf, 0x49d9c4)) { if (test_level) wr32(0x830c88, 5); RET(c, 0, 0); }
    else orig_f_004381f0(c);
}
void f_0049eb20(X86 *c) { if (test_level) RET(c, 0, 0); else orig_f_0049eb20(c); }                 /* a story film */
void f_00453cf0(X86 *c) {                                                                           /* the map */
    if (test_level < 0) test_level = 0;                 /* -1: to the map */
    if (!test_level) { narrow = 1; set_picture(); orig_f_00453cf0(c); narrow = 0; return; }
    wr16(LEVEL_INDEX, (uint16_t)(test_level - 1));
    wr32(0x52f2d4, 2);                                  /* steps a frame, which the map leaves set */
    test_level = 0;
    RET(c, 0, 0);
}

void video_frame(void) {
}

void game_setup(void) {
    gdi_init();
    movie_init();
    /* what the installer wrote: where the game's files and the disc's lie */
    static const char key[] = "Software\\TravellersTalesToyStory2";
    win32_reg_set_string(key, "path", "C:\\data\\");
    win32_reg_set_string(key, "cdpath", "C:\\cd\\");
    const char *level = getenv("TOY2_LEVEL");
    if (level) test_level = atoi(level);
    if (getenv("TOY2_FAR")) want_far = atoi(getenv("TOY2_FAR"));
    glide_pace = 1;
    dinput_joy_profile = pad;
    add_rows();
    want_shape = 2;
    if (getenv("TOY2_EXTRAS")) all_levels = keep_lives = keep_energy = 1;                              /* tests */
    set_picture();
}
