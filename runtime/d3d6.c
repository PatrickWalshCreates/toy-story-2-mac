/* SPDX-License-Identifier: GPL-3.0-or-later
 * DirectDraw 4 and Direct3D 6 as Toy Story 2 uses them, drawn by the kit's GPU display list (its Glide layer, whose list,
 * textures and frame hand-over are used from here without the Glide API). Screen-space and untransformed vertices, one
 * texture stage, 2D copies between surfaces (backdrops and films, drawn as textured rectangles so that they are smoothed
 * when enlarged). The older interfaces (IDirectDraw2, IDirect3D2) share the tables: their methods are the newer ones' first.
 * Written from the DirectX 6 SDK's public documentation. */
#include "glide/glide_int.h"
#include "glide/glide.c"
#include "video.h"
#include <stddef.h>

#define D3D_OK 0u
#define DDERR_NOTFOUND 0x887600ffu
#define DDERR_UNSUPPORTED 0x80004001u
#define DDERR_INVALIDPARAMS 0x80070057u
enum { DDSD_CAPS = 1, DDSD_HEIGHT = 2, DDSD_WIDTH = 4, DDSD_PITCH = 8, DDSD_BACKBUFFERCOUNT = 0x20, DDSD_LPSURFACE = 0x800,
       DDSD_PIXELFORMAT = 0x1000 };
enum { CAPS_BACK = 4, CAPS_OFFSCREEN = 0x40, CAPS_PRIMARY = 0x200, CAPS_TEXTURE = 0x1000, CAPS_Z = 0x20000, CAPS_MIPMAP = 0x400000 };
enum { FVF_XYZ = 2, FVF_XYZRHW = 4, FVF_NORMAL = 0x10, FVF_DIFFUSE = 0x40, FVF_SPECULAR = 0x80, FVF_TEX = 0xf00 };

typedef struct Surf {
    uint32_t obj, tobj, mem, caps;      /* tobj: its IDirect3DTexture2 */
    int w, h, pitch, bpp;
    uint32_t mr, mg, mb, ma;            /* pixel format masks */
    int keyed; uint32_t key;            /* source colour key */
    int dirty;                          /* its pixels changed since tex was made */
    GTex *tex;
    uint8_t *seams;                     /* of a texture sheet: find_seams */
    struct Surf *back;                  /* of the primary */
} Surf;

static uint32_t vt_dd, vt_surf, vt_tex, vt_d3d, vt_dev, vt_vp, vt_mat, vt_light, vt_clip, vt_pal, vt_vb;
static Surf *primary, *back, *depth;
static uint32_t the_window;
static int vtrace;
static int video_bpp = 16;
int video_smooth = 1;                       /* textures smoothed, whatever the game asked for */
#define VTRACE(...) do { if (vtrace) x86_log("[d3d] " __VA_ARGS__); } while (0)

static void unimpl(X86 *c) {
    x86_fatal("DirectX method %s is not implemented (return address %08x)", x86_current_thunk, rd32(c->r[ESP]));
}
static void once(const char *what, uint32_t a, uint32_t b) {
    static struct { const char *w; uint32_t a, b; } seen[64];
    static int n;
    for (int k = 0; k < n; k++) if (seen[k].w == what && seen[k].a == a && seen[k].b == b) return;
    if (n < 64) { seen[n].w = what; seen[n].a = a; seen[n++].b = b; }
    x86_log("[video] not supported: %s %x, %x\n", what, a, b);
}

static uint32_t widen_bits(uint32_t v, uint32_t mask) {
    if (!mask) return 255;
    int sh = __builtin_ctz(mask);
    return ((v & mask) >> sh) * 255 / (mask >> sh);
}
static uint32_t narrow_bits(uint32_t v, uint32_t mask) {
    if (!mask) return 0;
    int sh = __builtin_ctz(mask);
    return ((v * (mask >> sh) + 127) / 255) << sh;
}
static uint32_t get_px(const Surf *s, int x, int y) {           /* R | G << 8 | B << 16 | A << 24 */
    uint32_t a = s->mem + (uint32_t)(y * s->pitch + x * (s->bpp / 8)), v = s->bpp == 16 ? rd16(a) : s->bpp == 24 ? rd32(a) & 0xffffff : rd32(a);
    return widen_bits(v, s->mr) | widen_bits(v, s->mg) << 8 | widen_bits(v, s->mb) << 16 | widen_bits(v, s->ma) << 24;
}
static uint32_t raw_px(const Surf *s, int x, int y) {
    uint32_t a = s->mem + (uint32_t)(y * s->pitch + x * (s->bpp / 8));
    return s->bpp == 16 ? rd16(a) : s->bpp == 24 ? rd32(a) & 0xffffff : rd32(a);
}
static uint32_t pack_px(const Surf *s, uint32_t c) {
    return narrow_bits(c & 255, s->mr) | narrow_bits(c >> 8 & 255, s->mg) | narrow_bits(c >> 16 & 255, s->mb) | narrow_bits(c >> 24, s->ma);
}
static void put_raw(const Surf *s, int x, int y, uint32_t v) {
    uint32_t a = s->mem + (uint32_t)(y * s->pitch + x * (s->bpp / 8));
    if (s->bpp == 16) wr16(a, (uint16_t)v);
    else if (s->bpp == 24) { wr16(a, (uint16_t)v); wr8(a + 2, (uint8_t)(v >> 16)); }
    else wr32(a, v);
}

/* ---- surfaces. The kit keeps a COM object's number for good, so ours are used again. */
typedef struct Slot6 { uint32_t obj; Surf *is; } Slot6;
static Slot6 *slots6[2][4096];
static uint32_t object(int kind, uint32_t vt, Surf *is) {
    for (int k = 0; k < 4096; k++) {
        Slot6 *t = slots6[kind][k];
        if (!t) { t = slots6[kind][k] = calloc(1, sizeof *t); t->obj = com_new(vt, 0, t); }
        else if (t->is) continue;
        t->is = is;
        wr32(t->obj + 4, 1);
        return t->obj;
    }
    x86_fatal("too many surfaces");
    return 0;
}
static Surf *S(uint32_t obj) { return obj ? ((Slot6 *)com_host(obj))->is : NULL; }
static void add_ref(uint32_t obj) { wr32(obj + 4, rd32(obj + 4) + 1); }

static Surf *new_surf(int w, int h, int bpp, uint32_t caps) {
    Surf *s = calloc(1, sizeof *s);
    s->w = w; s->h = h; s->bpp = bpp; s->caps = caps;
    s->pitch = (w * bpp / 8 + 7) & ~7;
    if (bpp == 16) { s->mr = 0xf800; s->mg = 0x7e0; s->mb = 0x1f; }
    else { s->mr = 0xff0000; s->mg = 0xff00; s->mb = 0xff; }
    if (!(caps & CAPS_Z)) s->mem = x86_alloc((uint32_t)(s->pitch * h), 4096);
    s->obj = object(0, vt_surf, s);
    s->dirty = 1;
    return s;
}

static void put_desc(uint32_t p, const Surf *s, int mem) {      /* DDSURFACEDESC or, 16 bytes longer, DDSURFACEDESC2 */
    uint32_t size = rd32(p);
    if (size != 108) size = 124;
    memset(M + p, 0, size);
    wr32(p, size);
    wr32(p + 4, DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PITCH | DDSD_PIXELFORMAT | (mem ? DDSD_LPSURFACE : 0));
    wr32(p + 8, (uint32_t)s->h); wr32(p + 12, (uint32_t)s->w); wr32(p + 16, (uint32_t)s->pitch);
    if (mem) wr32(p + 36, s->mem);
    wr32(p + 72, 32);
    wr32(p + 76, s->caps & CAPS_Z ? 0x400 : 0x40 | (s->ma ? 1 : 0));
    wr32(p + 84, (uint32_t)s->bpp);
    wr32(p + 88, s->mr); wr32(p + 92, s->mg); wr32(p + 96, s->mb); wr32(p + 100, s->ma);
    wr32(p + 104, s->caps);
}

static void drop_gpu(Surf *t) {
    if (!t->tex) return;
    if (cur.tex == t->tex) { cur.tex = NULL; dirty = 1; }
    t->tex->next = retired; retired = t->tex; t->tex = NULL;
}

/* The game's textures are sheets of small pictures side by side, and its surfaces reach to the very edge of theirs: a
 * smooth filter mixes in the neighbour, a thin line of another colour along every tile. So where two pictures meet is
 * looked for (a step in colour between two columns or rows that is larger than those next to it, in runs of SEAM texels),
 * and a triangle that ends on such a line keeps half a texel away from it (off_seams). */
enum { SEAM = 16 };
static int apart(uint32_t a, uint32_t b) {
    int d = 0;
    for (int sh = 0; sh < 32; sh += 8) d += abs((int)(a >> sh & 255) - (int)(b >> sh & 255));
    return d;
}
static void find_seams(Surf *s, const uint32_t *p) {
    int w = s->w, h = s->h;
    free(s->seams);
    s->seams = NULL;
    if (w != h || w < 64 || w > 256) return;
    int runs = w / SEAM;
    s->seams = calloc(2, (size_t)(w * runs));
    for (int axis = 0; axis < 2; axis++) for (int line = 0; line < w; line++) for (int r = 0; r < runs; r++) {
        int step = 0, near = 0;
        for (int k = r * SEAM; k < (r + 1) * SEAM; k++) {
            uint32_t v[4];
            for (int j = 0; j < 4; j++) {
                int at = (line + j - 2) & (w - 1);
                v[j] = axis ? p[at * w + k] : p[k * w + at];
            }
            step += apart(v[1], v[2]); near += apart(v[0], v[1]) + apart(v[2], v[3]);
        }
        s->seams[(axis * w + line) * runs + r] = step > near + 4 * SEAM;
    }
}

static GTex *make_tex(Surf *s) {
    int w = s->w, h = s->h, cut = 0, w0 = w;
    GTex *t = calloc(1, sizeof *t);
    t->scale = 1;
    uint32_t *p = t->lev[0] = malloc((size_t)w * (size_t)h * 4);
    for (int y = 0; y < h; y++) for (int i = 0; i < w; i++) {
        uint32_t v = get_px(s, i, y);
        if (s->keyed && raw_px(s, i, y) == s->key) v &= 0xffffffu;
        cut |= v >> 24 < 255;
        p[y * w + i] = v;
    }
    t->w[0] = w; t->h[0] = h; t->nlev = 1;
    if (!(s->caps & CAPS_TEXTURE)) return t;                    /* a picture: always whole, no smaller levels */
    if (cut) {
        /* fully clear texels take their neighbours' colour: the smooth filter would mix their own into the edge */
        uint32_t *q = malloc((size_t)w * (size_t)h * 4);
        memcpy(q, p, (size_t)w * (size_t)h * 4);
        for (int y = 0; y < h; y++) for (int i = 0; i < w; i++) {
            if (p[y * w + i] >> 24) continue;
            unsigned r = 0, g = 0, b = 0, n = 0;
            for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
                int xx = i + dx, yy = y + dy;
                if (xx < 0 || yy < 0 || xx >= w || yy >= h || !(p[yy * w + xx] >> 24)) continue;
                uint32_t v = p[yy * w + xx];
                r += v & 255; g += v >> 8 & 255; b += v >> 16 & 255; n++;
            }
            if (n) q[y * w + i] = r / n | g / n << 8 | b / n << 16;
        }
        free(p);
        p = t->lev[0] = q;
    }
    find_seams(s, p);
    /* a sheet of many small pictures: no levels so small that they run into each other */
    while (t->nlev < (w0 >= 256 ? 5 : 9) && (w > 1 || h > 1)) {
        int k = t->nlev, nw = w > 1 ? w / 2 : 1, nh = h > 1 ? h / 2 : 1;
        const uint32_t *u = t->lev[k - 1];
        uint32_t *q = t->lev[k] = malloc((size_t)nw * (size_t)nh * 4);
        for (int y = 0; y < nh; y++) for (int i = 0; i < nw; i++) {
            int xa = w > 1 ? 2 * i : 0, xb = w > 1 ? xa + 1 : 0, ya = h > 1 ? 2 * y : 0, yb = h > 1 ? ya + 1 : 0;
            uint32_t v[4] = { u[ya * w + xa], u[ya * w + xb], u[yb * w + xa], u[yb * w + xb] }, o = 0;
            for (int sh = 0; sh < 32; sh += 8) o |= (((v[0] >> sh & 255) + (v[1] >> sh & 255) + (v[2] >> sh & 255) + (v[3] >> sh & 255) + 2) / 4) << sh;
            q[y * nw + i] = o;
        }
        t->w[k] = w = nw; t->h[k] = h = nh;
        t->nlev++;
    }
    glide_stats.tex_decodes++;
    return t;
}
static GTex *tex_of(Surf *t) {
    if (t->dirty || !t->tex) { drop_gpu(t); t->tex = make_tex(t); t->dirty = 0; }
    return t->tex;
}

static uint32_t rs[256], tss[2][40];
static float world[16], view[16], proj[16], vp[6];

static void set_mode(int w, int h, int bpp) {
    game_w = w; game_h = h;
    color_fmt = 0;
    host_set_mode(w, h, bpp);
    setup_target();
    memset(&cur, 0, sizeof cur);
    cur.cc_fn = 1; cur.ac_fn = 1; cur.tc_fn = 1; cur.tc_afn = 1;
    cur.bl_s = 4; cur.bl_as = 4;
    cur.at_fn = 7;
    cur.depth_fn = 3; cur.depth_mask = 1;
    cur.rgb_mask = 1; cur.a_mask = 1;
    cur.filt_min = cur.filt_mag = 1; cur.mip_mode = 1;
    set_clip_full();
    vp[0] = vp[1] = 0; vp[2] = (float)w; vp[3] = (float)h; vp[4] = 0; vp[5] = 1;
    dirty = 1;
}

/* ---- the picture's 2D parts */
static void full_box(GOp *o) { o->bb[0] = o->bb[1] = 0; o->bb[2] = tgt.w; o->bb[3] = tgt.h; }
static void add_clear(int color, int depth_too, uint32_t rgba, float z) {
    GState keep = cur;
    cur.rgb_mask = (uint8_t)color; cur.depth_mask = (uint8_t)depth_too;
    set_clip_full();
    dirty = 1;
    GOp *o = new_op(OP_CLEAR);
    o->state = state_index();
    o->color = rgba;
    o->depth = z;
    full_box(o);
    cur = keep;
    dirty = 1;
}
static void begin_picture(void) { if (!list.nops) add_clear(1, 1, 0xff000000u, 65535.0f); }

/* part of a surface into a rectangle of the back buffer; without one (src NULL) a plain colour */
static void add_quad(Surf *src, const int *s, const int *d, uint32_t rgba) {
    begin_picture();
    GState keep = cur;
    set_clip_full();
    cur.tex = src ? tex_of(src) : NULL;
    cur.cc_fn = src ? 3 : 1; cur.cc_fac = 8; cur.cc_loc = 0; cur.cc_oth = src ? 1 : 0;
    cur.ac_fn = src ? 3 : 1; cur.ac_fac = 8; cur.ac_loc = 0; cur.ac_oth = src ? 1 : 0;
    cur.clamp_s = cur.clamp_t = 1; cur.filt_mag = cur.filt_min = 1; cur.mip_mode = 0;
    cur.depth_mode = 0; cur.depth_mask = 0; cur.fog_mode = 0; cur.cull = 0;
    cur.at_fn = src && src->keyed ? 4 : 7; cur.at_ref = 127;
    cur.bl_s = 4; cur.bl_d = 0; cur.rgb_mask = 1;
    dirty = 1;
    GVtx v[4];
    memset(v, 0, sizeof v);
    for (int k = 0; k < 4; k++) {
        v[k].x = (float)d[k & 1 ? 2 : 0] * tgt.sx + tgt.ox;
        v[k].y = (float)d[k & 2 ? 3 : 1] * tgt.sy;
        v[k].oow = 1;
        v[k].r = (float)(rgba & 255); v[k].g = (float)(rgba >> 8 & 255); v[k].b = (float)(rgba >> 16 & 255); v[k].a = 255;
        if (src) { v[k].sow = (float)s[k & 1 ? 2 : 0]; v[k].tow = (float)s[k & 2 ? 3 : 1]; }
    }
    add_tri(&v[0], &v[1], &v[2]);
    add_tri(&v[1], &v[3], &v[2]);
    cur = keep;
    dirty = 1;
}

/* the back buffer's memory, when the game draws into it itself: what it leaves there other than this mark is new */
enum { MARK32 = 0x00010203, MARK16 = 0x0821 };
static int locked;
static void mark(Surf *s) {
    for (int y = 0; y < s->h; y++) for (int x = 0; x < s->w; x++) put_raw(s, x, y, s->bpp == 16 ? MARK16 : MARK32);
}
static void take_pixels(Surf *s) {
    int x0 = s->w, y0 = s->h, x1 = 0, y1 = 0;
    uint32_t m = s->bpp == 16 ? MARK16 : MARK32;
    for (int y = 0; y < s->h; y++) for (int x = 0; x < s->w; x++) if (raw_px(s, x, y) != m) {
        if (x < x0) x0 = x;
        if (x >= x1) x1 = x + 1;
        if (y < y0) y0 = y;
        y1 = y + 1;
    }
    if (x0 >= x1) return;
    begin_picture();
    uint32_t *px = malloc((size_t)(x1 - x0) * (size_t)(y1 - y0) * 4);
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++)
        px[(y - y0) * (x1 - x0) + x - x0] = raw_px(s, x, y) == m ? 0 : get_px(s, x, y) | 0xff000000u;
    GState keep = cur;
    cur.rgb_mask = 1; set_clip_full(); dirty = 1;
    GOp *o = new_op(OP_LFB);
    o->state = state_index();
    o->lx = x0; o->ly = y0; o->lw = x1 - x0; o->lh = y1 - y0; o->lfb = px;
    full_box(o);
    cur = keep; dirty = 1;
}

static void present(void) {
    static unsigned frames, tris;
    static uint64_t since;
    static int stats = -1;
    if (stats < 0) stats = getenv("NFSPC_VIDEO_STATS") != NULL;
    begin_picture();
    if (stats) {
        for (unsigned k = 0; k < list.nops; k++) tris += list.ops[k].kind == OP_TRI;
        frames++;
        uint64_t now = host_ticks_ns();
        if (!since) since = now;
        if (now - since >= 2000000000ull) {
            x86_log("[video] %.1f pictures a second, %.0f triangles each\n", frames * 1e9 / (double)(now - since), (double)tris / frames);
            frames = tris = 0; since = now;
        }
    }
    video_frame();
    VTRACE("present\n");
    hand_over();
    setup_target();
    set_clip_full();
    dirty = 1;
}

/* ---- IDirectDrawSurface4 */
static void Surf_QueryInterface(X86 *c) {
    Surf *s = S(ARG(0));
    uint32_t id = rd32(ARG(1));
    if (id == 0x93281502u || id == 0x2cdcd9e0u) {               /* IDirect3DTexture2, IDirect3DTexture */
        if (!s->tobj) s->tobj = object(1, vt_tex, s); else add_ref(s->tobj);
        wr32(ARG(2), s->tobj);
        RET(c, 3, D3D_OK);
        return;
    }
    if (id == 0x69c11c3eu) { wr32(ARG(2), 0); RET(c, 3, E_NOINTERFACE); return; }       /* gamma */
    add_ref(ARG(0));
    wr32(ARG(2), ARG(0));
    RET(c, 3, D3D_OK);
}
static void Surf_gone(Surf *s) {
    if (s->obj || s->tobj || s == primary || s == back || s == depth) return;
    drop_gpu(s);
    if (s->mem) x86_free(s->mem);
    free(s->seams);
    free(s);
}
static void Surf_Release(X86 *c) {
    uint32_t o = ARG(0), n = rd32(o + 4);
    Slot6 *t = com_host(o);
    Surf *s = t->is;
    com_Release(c);
    if (n > 1 || !s) return;
    if (s == back || s == depth) { wr32(o + 4, 1); return; }    /* they go with the primary surface or stay for good */
    if (s == primary) {
        Surf *b = back;
        primary = back = NULL;
        if (b) { ((Slot6 *)com_host(b->obj))->is = NULL; b->obj = 0; Surf_gone(b); }
    }
    t->is = NULL;
    if (o == s->obj) s->obj = 0; else s->tobj = 0;
    Surf_gone(s);
}

static void Surf_Lock(X86 *c) {
    Surf *s = S(ARG(0));
    uint32_t rect = ARG(1), d = ARG(2);
    if (!s->mem) { RET(c, 5, DDERR_UNSUPPORTED); return; }
    if ((s == back || s == primary) && !locked) {
        locked = 1;
        mark(s);
        once("the picture is locked: flags, from", ARG(3), rd32(c->r[ESP]));
    }
    put_desc(d, s, 1);
    if (rect) wr32(d + 36, s->mem + rd32(rect + 4) * (uint32_t)s->pitch + rd32(rect) * (uint32_t)(s->bpp / 8));
    RET(c, 5, D3D_OK);
}
static void Surf_GetDC(X86 *c) { wr32(ARG(1), gdi_paper()); RET(c, 2, D3D_OK); }     /* only for text: see gdi.c */
static void Surf_Unlock(X86 *c) {
    Surf *s = S(ARG(0));
    if ((s == back || s == primary) && locked) { locked = 0; take_pixels(s); if (s == primary) present(); }
    else s->dirty = 1;
    RET(c, 2, D3D_OK);
}

static void rect_of(uint32_t p, const Surf *s, int *r) {
    if (p) for (int k = 0; k < 4; k++) r[k] = (int)rd32(p + 4 * (uint32_t)k);
    else { r[0] = r[1] = 0; r[2] = s->w; r[3] = s->h; }
}
static void copy(Surf *d, const int *dr, Surf *s, const int *sr, int keyed) {
    int dw = dr[2] - dr[0], dh = dr[3] - dr[1], sw = sr[2] - sr[0], sh = sr[3] - sr[1];
    if (dw < 1 || dh < 1 || sw < 1 || sh < 1) return;
    int same = s->bpp == d->bpp && s->mr == d->mr && s->mg == d->mg && s->mb == d->mb && s->ma == d->ma;
    for (int y = 0; y < dh; y++) {
        int yy = dr[1] + y, sy = sr[1] + y * sh / dh;
        if (yy < 0 || yy >= d->h || sy < 0 || sy >= s->h) continue;
        for (int x = 0; x < dw; x++) {
            int xx = dr[0] + x, sx = sr[0] + x * sw / dw;
            if (xx < 0 || xx >= d->w || sx < 0 || sx >= s->w) continue;
            uint32_t v = raw_px(s, sx, sy);
            if (keyed && v == s->key) continue;
            put_raw(d, xx, yy, same ? v : pack_px(d, get_px(s, sx, sy)));
        }
    }
    d->dirty = 1;
}
static uint32_t blit(X86 *c, Surf *d, const int *dr, Surf *s, const int *sr, uint32_t keyed) {
    if (d == primary && s == back) { present(); return D3D_OK; }       /* in a window: shown without an exchange */
    if (d == back || d == primary) {
        if (s == back || s == primary) { once("a copy within the picture, from", rd32(c->r[ESP]), 0); return D3D_OK; }
        add_quad(s, sr, dr, 0);
        if (d == primary) present();
        return D3D_OK;
    }
    if (s == back || s == primary) { once("a copy of the picture, from", rd32(c->r[ESP]), 0); return D3D_OK; }
    copy(d, dr, s, sr, keyed && s->keyed);
    return D3D_OK;
}
static void Surf_Blt(X86 *c) {                  /* this, to, from surface, from, flags, effects */
    Surf *d = S(ARG(0)), *s = S(ARG(2));
    uint32_t flags = ARG(4), fx = ARG(5);
    int dr[4], sr[4];
    rect_of(ARG(1), d, dr);
    if (flags & 0x400) {                        /* a colour fill */
        uint32_t v = rd32(fx + 80);
        if (d == back || d == primary) {
            uint32_t rgba = widen_bits(v, d->mr) | widen_bits(v, d->mg) << 8 | widen_bits(v, d->mb) << 16 | 0xff000000u;
            if (dr[0] <= 0 && dr[1] <= 0 && dr[2] >= d->w && dr[3] >= d->h) add_clear(1, !list.nops, rgba, 65535.0f);
            else add_quad(NULL, NULL, dr, rgba);
        } else {
            for (int y = dr[1]; y < dr[3] && y < d->h; y++) for (int x = dr[0]; x < dr[2] && x < d->w; x++) put_raw(d, x, y, v);
            d->dirty = 1;
        }
        RET(c, 6, D3D_OK);
        return;
    }
    if (flags & 0x02000000) { begin_picture(); add_clear(0, 1, 0, 65535.0f); RET(c, 6, D3D_OK); return; }       /* a depth fill */
    if (!s) { once("Blt with flags, from", flags, rd32(c->r[ESP])); RET(c, 6, D3D_OK); return; }
    rect_of(ARG(3), s, sr);
    uint32_t r = blit(c, d, dr, s, sr, flags & 0x8000);
    RET(c, 6, r);
}
static void Surf_BltFast(X86 *c) {              /* this, x, y, from surface, from, flags */
    Surf *d = S(ARG(0)), *s = S(ARG(3));
    int sr[4], dr[4];
    rect_of(ARG(4), s, sr);
    dr[0] = (int)ARG(1); dr[1] = (int)ARG(2); dr[2] = dr[0] + sr[2] - sr[0]; dr[3] = dr[1] + sr[3] - sr[1];
    uint32_t r = blit(c, d, dr, s, sr, ARG(5) & 1);
    RET(c, 6, r);
}
static void Surf_Flip(X86 *c) { present(); RET(c, 3, D3D_OK); }

static void Surf_GetAttached(X86 *c) {
    Surf *s = S(ARG(0));
    uint32_t caps = rd32(ARG(1));
    Surf *a = caps & CAPS_Z ? depth : s == primary && caps & (CAPS_BACK | 8 | 0x10) ? back : NULL;
    if (!a) { wr32(ARG(2), 0); RET(c, 3, DDERR_NOTFOUND); return; }
    add_ref(a->obj);
    wr32(ARG(2), a->obj);
    RET(c, 3, D3D_OK);
}
static void Surf_GetDesc(X86 *c) { put_desc(ARG(1), S(ARG(0)), 0); RET(c, 2, D3D_OK); }
static void Surf_GetCaps(X86 *c) { wr32(ARG(1), S(ARG(0))->caps); RET(c, 2, D3D_OK); }
static void Surf_GetPF(X86 *c) {
    uint32_t t = x86_alloc(124, 16);
    wr32(t, 124);
    put_desc(t, S(ARG(0)), 0);
    memmove(M + ARG(1), M + t + 72, 32);
    x86_free(t);
    RET(c, 2, D3D_OK);
}
static void Surf_SetColorKey(X86 *c) {
    Surf *s = S(ARG(0));
    uint32_t k = ARG(2);
    s->keyed = k != 0;
    if (k) s->key = rd32(k);
    s->dirty = 1;
    RET(c, 3, D3D_OK);
}
static void zero1(X86 *c) { RET(c, 1, 0); }
static void ok1(X86 *c) { RET(c, 1, D3D_OK); }
static void ok2(X86 *c) { RET(c, 2, D3D_OK); }
static void ok3(X86 *c) { RET(c, 3, D3D_OK); }
static void ok4(X86 *c) { RET(c, 4, D3D_OK); }

/* ---- IDirect3DTexture2 */
static void Tex_QueryInterface(X86 *c) {
    Surf *s = S(ARG(0));
    if (s->obj) add_ref(s->obj);
    wr32(ARG(2), s->obj);
    RET(c, 3, s->obj ? D3D_OK : E_NOINTERFACE);
}
static void Tex_GetHandle(X86 *c) { wr32(ARG(2), ARG(0)); RET(c, 3, D3D_OK); }
static void Tex_Load(X86 *c) {
    Surf *d = S(ARG(0)), *s = S(ARG(1));
    int sr[4] = { 0, 0, s->w, s->h }, dr[4] = { 0, 0, d->w, d->h };
    copy(d, dr, s, sr, 0);
    if (s->keyed) { d->keyed = 1; d->key = s->key; }
    RET(c, 2, D3D_OK);
}

/* for the film player (movie.c) */
uint32_t video_surface(int w, int h) { return new_surf(w, h, 32, CAPS_OFFSCREEN)->obj; }
void video_surface_put(uint32_t obj, const uint32_t *rgba) {
    Surf *s = S(obj);
    if (!s) return;
    for (int y = 0; y < s->h; y++) for (int x = 0; x < s->w; x++) {
        uint32_t v = rgba[y * s->w + x];
        wr32(s->mem + (uint32_t)(y * s->pitch + x * 4), (v & 255) << 16 | (v & 0xff00) | (v >> 16 & 255));
    }
    s->dirty = 1;
}

/* ---- IDirectDraw4 */
static void DD_CreateSurface(X86 *c) {
    uint32_t d = ARG(1), caps = rd32(d + 104), flags = rd32(d + 4);
    int w = flags & DDSD_WIDTH ? (int)rd32(d + 12) : game_w, h = flags & DDSD_HEIGHT ? (int)rd32(d + 8) : game_h;
    if (!game_w) set_mode(640, 480, 16);
    Surf *s;
    if (caps & CAPS_PRIMARY) {
        s = primary = new_surf(game_w, game_h, video_bpp, caps);
        if (flags & DDSD_BACKBUFFERCOUNT) s->back = back = new_surf(game_w, game_h, video_bpp, (caps & ~(uint32_t)CAPS_PRIMARY) | CAPS_BACK);
    } else {
        int bpp = flags & DDSD_PIXELFORMAT ? (int)rd32(d + 84) : video_bpp;
        if (!bpp) bpp = 16;
        s = new_surf(w, h, bpp, caps);
        if (flags & DDSD_PIXELFORMAT && !(caps & CAPS_Z)) {
            s->mr = rd32(d + 88); s->mg = rd32(d + 92); s->mb = rd32(d + 96);
            s->ma = rd32(d + 76) & 1 ? rd32(d + 100) : 0;
        }
        if (caps & CAPS_Z) { s->mr = s->mb = 0; s->mg = 0xffff; depth = s; }
        else if (caps & 0x2000) back = s;       /* a render target of its own: a windowed game's back buffer */
    }
    if (flags & 0x10000 && !(caps & CAPS_Z)) { s->keyed = 1; s->key = rd32(d + 64); }
    VTRACE("CreateSurface %dx%d %d bits caps %x masks %x %x %x %x -> %08x\n", s->w, s->h, s->bpp, caps, s->mr, s->mg, s->mb, s->ma, s->obj);
    wr32(ARG(2), s->obj);
    RET(c, 4, D3D_OK);
}

static void DD_QueryInterface(X86 *c) {
    uint32_t id = rd32(ARG(1)), out = 0;
    if (id == 0x9c59509au || id == 0xb3a6f3e0u || id == 0x6c14db80u) out = com_new(vt_dd, 0, (void *)(uintptr_t)(id == 0x9c59509au ? 4 : 2));
    if (id == 0xbb223240u || id == 0x6aae1ec1u || id == 0x3bba0080u) out = com_new(vt_d3d, 0, (void *)(uintptr_t)(id == 0xbb223240u ? 3 : 2));
    wr32(ARG(2), out);
    RET(c, 3, out ? D3D_OK : E_NOINTERFACE);
}

static void DD_EnumDisplayModes(X86 *c) {       /* this, flags, description, context, callback */
    static const short modes[][2] = {{640, 480}, {800, 600}, {1024, 768}};
    uint32_t ctx = ARG(3), cb = ARG(4), d = x86_alloc(124, 16), size = (uintptr_t)com_host(ARG(0)) == 4 ? 124 : 108;
    int more = 1;
    for (int deep = 0; deep < 2 && more; deep++) for (unsigned k = 0; k < sizeof modes / sizeof modes[0] && more; k++) {
        Surf s = { .bpp = deep ? 32 : 16, .mr = deep ? 0xff0000 : 0xf800, .mg = deep ? 0xff00 : 0x7e0, .mb = deep ? 0xff : 0x1f };
        s.w = modes[k][0]; s.h = modes[k][1]; s.pitch = s.w * s.bpp / 8;
        wr32(d, size);
        put_desc(d, &s, 0);
        wr32(d + 4, 0x4100e);                    /* size, pitch, format, refresh rate */
        uint32_t a[2] = { d, ctx };
        more = x86_callback(c, cb, 2, a) != 0;
    }
    x86_free(d);
    RET(c, 5, D3D_OK);
}
static void DD_GetCaps(X86 *c) {
    for (int k = 1; k < 3; k++) {
        uint32_t p = ARG(k);
        if (!p) continue;
        uint32_t n = rd32(p);
        if (n < 64 || n > 380) n = 380;
        memset(M + p, 0, n);
        wr32(p, n);
        wr32(p + 4, 0x04000000u | 0x40 | 1 | 0x80000000u | 0x200 | 0x400000);   /* colour fill, copies, 3D, stretching, colour keys */
        wr32(p + 8, 0x80000);                                                   /* may draw in a window */
        wr32(p + 60, 64u << 20); wr32(p + 64, 60u << 20);                       /* video memory */
    }
    RET(c, 3, D3D_OK);
}
static void DD_GetDisplayMode(X86 *c) {         /* the desktop's, or the game's once set */
    Surf s = { .w = game_w ? game_w : 1024, .h = game_h ? game_h : 768, .bpp = video_bpp };
    s.pitch = s.w * s.bpp / 8;
    if (s.bpp == 16) { s.mr = 0xf800; s.mg = 0x7e0; s.mb = 0x1f; } else { s.mr = 0xff0000; s.mg = 0xff00; s.mb = 0xff; }
    put_desc(ARG(1), &s, 0);
    RET(c, 2, D3D_OK);
}
static void DD_SetDisplayMode(X86 *c) {
    x86_log("[video] the game's mode: %u x %u, %u bits\n", ARG(1), ARG(2), ARG(3));
    video_bpp = ARG(3) == 32 ? 32 : 16;
    set_mode((int)ARG(1), (int)ARG(2), video_bpp);
    RET(c, 6, D3D_OK);
}
static void DD_SetCooperativeLevel(X86 *c) { the_window = ARG(1); RET(c, 3, D3D_OK); }
static void DD_GetAvailableVidMem(X86 *c) {
    if (ARG(2)) wr32(ARG(2), 64u << 20);
    if (ARG(3)) wr32(ARG(3), 60u << 20);
    RET(c, 4, D3D_OK);
}
/* small objects, used again once released: the kit has room for so many, ever. Their host side stays theirs, cleared. */
typedef struct Used { struct Used *next; uint32_t obj, vt; } Used;
static Used *unused;
static uint32_t obj_new(uint32_t vt, size_t size) {
    for (Used **u = &unused; *u; u = &(*u)->next) if ((*u)->vt == vt) {
        Used *t = *u;
        uint32_t o = t->obj;
        *u = t->next;
        free(t);
        if (size) memset(com_host(o), 0, size);
        wr32(o + 4, 1);
        return o;
    }
    return com_new(vt, 0, size ? calloc(1, size) : NULL);
}
static void Obj_Release(X86 *c) {
    uint32_t o = ARG(0), n = rd32(o + 4);
    if (n == 1) { Used *t = malloc(sizeof *t); *t = (Used){ unused, o, rd32(o) }; unused = t; }
    if (n) wr32(o + 4, n - 1);
    RET(c, 1, n ? n - 1 : 0);
}
static void DD_CreateClipper(X86 *c) { wr32(ARG(2), obj_new(vt_clip, 0)); RET(c, 4, D3D_OK); }
static void DD_CreatePalette(X86 *c) { wr32(ARG(3), obj_new(vt_pal, 0)); RET(c, 5, D3D_OK); }
static void DD_GetDeviceIdentifier(X86 *c) {
    uint32_t p = ARG(1);
    memset(M + p, 0, 1068);
    snprintf((char *)M + p, 512, "display.drv");
    snprintf((char *)M + p + 512, 512, "3D graphics");
    RET(c, 3, D3D_OK);
}

/* ---- IDirect3D3 */
static const uint32_t hal_guid[4] = {0x84e63de0u, 0x11cf46aau, 0x00006f81u, 0x6e1520c0u};
static void device_desc(uint32_t p) {           /* D3DDEVICEDESC of DirectX 6 */
    memset(M + p, 0, 252);
    wr32(p, 252);
    wr32(p + 4, 0x7ff);                         /* everything below is valid */
    wr32(p + 8, 2);                             /* RGB */
    wr32(p + 12, 0x10 | 0x40 | 0x100 | 0x200 | 0x400 | 0x800 | 0x1000);  /* vertices and textures from any memory, DrawPrimitive */
    wr32(p + 16, 8); wr32(p + 20, 1);
    wr32(p + 24, 1);
    wr32(p + 28, 16); wr32(p + 32, 7); wr32(p + 36, 1); wr32(p + 40, 8);
    for (int k = 0; k < 2; k++) {               /* D3DPRIMCAPS for lines and triangles */
        uint32_t q = p + 44 + 56u * (uint32_t)k;
        wr32(q, 56);
        wr32(q + 4, 0x2 | 0x10 | 0x20 | 0x40);  /* masks, culling */
        wr32(q + 8, 0x1 | 0x10 | 0x80 | 0x100 | 0x2000);        /* dither, depth test, fog, levels of detail */
        wr32(q + 12, 0xff); wr32(q + 16, 0x1fff); wr32(q + 20, 0x1fff); wr32(q + 24, 0xff);
        wr32(q + 28, 0x2 | 0x8 | 0x40 | 0x200 | 0x1000 | 0x4000 | 0x80000);
        wr32(q + 32, 0x1 | 0x4 | 0x8 | 0x2 );   /* textures: perspective, alpha, colour keys, powers of 2 */
        wr32(q + 36, 0x3f | 0x3000000 | 0x30000); wr32(q + 40, 0xff); wr32(q + 44, 0x1f);
    }
    wr32(p + 156, 0x400 | 0x100); wr32(p + 160, 0x400);          /* 16- and 32-bit picture, 16-bit depth */
    wr32(p + 168, 65535);
    wr32(p + 172, 1); wr32(p + 176, 1); wr32(p + 180, 1024); wr32(p + 184, 1024);
    wr32(p + 204, 256); wr32(p + 208, 1024); wr32(p + 212, 1);
    wr32(p + 240, 8); wr32(p + 244, 0x3ffff);
    wr16(p + 248, 1); wr16(p + 250, 1);
}
static void D3D_EnumDevices(X86 *c) {           /* callback(guid, description, name, hardware's, software's, context) */
    uint32_t cb = ARG(1), ctx = ARG(2), m = x86_alloc(1024, 16);
    memcpy(M + m, hal_guid, 16);
    snprintf((char *)M + m + 16, 64, "Direct3D HAL");
    snprintf((char *)M + m + 80, 64, "Direct3D HAL");
    device_desc(m + 160);
    wr32(m + 512, 252);
    uint32_t a[6] = { m, m + 16, m + 80, m + 160, m + 512, ctx };
    x86_callback(c, cb, 6, a);
    x86_free(m);
    RET(c, 3, D3D_OK);
}
static void D3D_FindDevice(X86 *c) {
    uint32_t p = ARG(2);
    wr32(p, 524);
    memcpy(M + p + 4, hal_guid, 16);
    device_desc(p + 20);
    memset(M + p + 272, 0, 252);
    wr32(p + 272, 252);
    RET(c, 3, D3D_OK);
}
static void put_pf(uint32_t p, uint32_t flags, uint32_t bits, const uint32_t *m) {
    memset(M + p, 0, 32);
    wr32(p, 32); wr32(p + 4, flags); wr32(p + 12, bits);
    for (uint32_t k = 0; k < 4; k++) wr32(p + 16 + 4 * k, m[k]);
}
static void D3D_EnumZ(X86 *c) {
    static const uint32_t m[4] = {0, 0xffff, 0, 0};
    uint32_t p = x86_alloc(32, 16), a[2] = { p, ARG(3) };
    put_pf(p, 0x400, 16, m);                    /* a 16-bit z buffer (the kit's is a float) */
    x86_callback(c, ARG(2), 2, a);
    x86_free(p);
    RET(c, 4, D3D_OK);
}
static uint32_t dev_obj;
static void D3D_CreateDevice(X86 *c) {
    int n = (uintptr_t)com_host(ARG(0)) == 3 ? 5 : 4;
    dev_obj = com_new(vt_dev, 0, NULL);
    wr32(ARG(3), dev_obj);
    Surf *s = S(ARG(2));
    if (s && s != back) { x86_log("[video] the device draws into %dx%d, caps %x\n", s->w, s->h, s->caps); back = s; }
    RET(c, n, D3D_OK);
}
typedef struct { uint32_t type; float col[4], pos[3], dir[3], range, falloff, att[3], theta, phi; uint32_t flags; } Light;    /* D3DLIGHT2 without its size */
static Light *lights[32];                       /* the viewport's */
static void D3D_CreateLight(X86 *c) { wr32(ARG(1), obj_new(vt_light, sizeof(Light))); RET(c, 3, D3D_OK); }
static void Light_Set(X86 *c) {                 /* D3DLIGHT is 4 bytes shorter: it has no flags and always shines */
    Light *l = com_host(ARG(0));
    uint32_t n = rd32(ARG(1)) >= 80 ? 76 : 72;
    memcpy(l, M + ARG(1) + 4, n);
    if (n == 72) l->flags = 1;
    VTRACE("SetLight type %u colour %g %g %g at %g %g %g to %g %g %g range %g att %g %g %g flags %u\n", l->type, l->col[0], l->col[1], l->col[2],
        l->pos[0], l->pos[1], l->pos[2], l->dir[0], l->dir[1], l->dir[2], l->range, l->att[0], l->att[1], l->att[2], l->flags);
    RET(c, 2, D3D_OK);
}
static void Vp_AddLight(X86 *c) {
    Light *l = com_host(ARG(1));
    int k = 0;
    while (k < 32 && lights[k] && lights[k] != l) k++;
    if (k < 32) lights[k] = l; else once("so many lights", 32, 0);
    RET(c, 2, D3D_OK);
}
static void Vp_DeleteLight(X86 *c) {
    Light *l = com_host(ARG(1));
    int n = 0;
    for (int k = 0; k < 32; k++) if (lights[k] && lights[k] != l) lights[n++] = lights[k];
    while (n < 32) lights[n++] = NULL;
    RET(c, 2, D3D_OK);
}
typedef struct { float d[4], a[4], s[4], e[4], power; } Material;
static void D3D_CreateMaterial(X86 *c) { wr32(ARG(1), obj_new(vt_mat, sizeof(Material))); RET(c, 3, D3D_OK); }
static void D3D_CreateViewport(X86 *c) { wr32(ARG(1), obj_new(vt_vp, 64)); RET(c, 3, D3D_OK); }

/* ---- vertex buffers: plain memory */
typedef struct { float x, y, z, w, r, g, b, a, u, v; uint32_t spec; } Vert;        /* clip space, or the screen's */
enum { NF = 10 };                               /* the floats a clipped edge mixes */
typedef struct { uint32_t mem, caps, fvf, n;     Vert *clip;                                     /* what ProcessVertices worked out: the places before the division, */
    float *seen;                                    /* and the screen's, to tell that the game has not written others */
} VBuf;
static uint32_t fvf_size(uint32_t f) {
    uint32_t o = (f & 0xe) == FVF_XYZRHW ? 16 : 12;
    if (f & FVF_NORMAL) o += 12;
    if (f & 0x20) o += 4;
    if (f & FVF_DIFFUSE) o += 4;
    if (f & FVF_SPECULAR) o += 4;
    return o + 8 * ((f & FVF_TEX) >> 8);
}
static void D3D_CreateVertexBuffer(X86 *c) {    /* this, description, out, flags, 0 */
    uint32_t d = ARG(1);
    uint32_t o = obj_new(vt_vb, sizeof(VBuf));
    VBuf *b = com_host(o);
    b->caps = rd32(d + 4); b->fvf = rd32(d + 8); b->n = rd32(d + 12);
    b->mem = x86_alloc(b->n * fvf_size(b->fvf), 32);
    VTRACE("CreateVertexBuffer format %x, %u\n", b->fvf, b->n);
    wr32(ARG(2), o);
    RET(c, 5, D3D_OK);
}
static void VB_Release(X86 *c) {
    uint32_t o = ARG(0), n = rd32(o + 4);
    VBuf *b = com_host(o);
    Obj_Release(c);
    if (n <= 1 && b->mem) { x86_free(b->mem); b->mem = 0; free(b->clip); free(b->seen); b->clip = NULL; b->seen = NULL; }
}
static void VB_Lock(X86 *c) {
    VBuf *b = com_host(ARG(0));
    wr32(ARG(2), b->mem);
    if (ARG(3)) wr32(ARG(3), b->n * fvf_size(b->fvf));
    RET(c, 4, D3D_OK);
}
static void VB_GetDesc(X86 *c) {
    VBuf *b = com_host(ARG(0));
    wr32(ARG(1), 16); wr32(ARG(1) + 4, b->caps); wr32(ARG(1) + 8, b->fvf); wr32(ARG(1) + 12, b->n);
    RET(c, 2, D3D_OK);
}

/* ---- IDirect3DDevice3: what it is asked */
static void Dev_GetCaps(X86 *c) {
    for (int k = 1; k < 3; k++) if (ARG(k)) {
        uint32_t p = ARG(k), n = rd32(p), t = x86_alloc(256, 16);
        if (n < 8 || n > 252) n = 252;
        device_desc(t);
        memcpy(M + p, M + t, n);
        if (k == 2) memset(M + p, 0, n);
        wr32(p, n);
        x86_free(t);
    }
    RET(c, 3, D3D_OK);
}
static void Dev_EnumTextureFormats(X86 *c) {
    static const struct { uint32_t flags, bits, m[4]; } f[] = {{0x40, 16, {0xf800, 0x7e0, 0x1f, 0}}, {0x41, 16, {0x7c00, 0x3e0, 0x1f, 0x8000}},
        {0x41, 16, {0xf00, 0xf0, 0xf, 0xf000}}, {0x41, 32, {0xff0000, 0xff00, 0xff, 0xff000000u}}};
    uint32_t p = x86_alloc(32, 16);
    for (unsigned k = 0; k < sizeof f / sizeof *f; k++) {
        put_pf(p, f[k].flags, f[k].bits, f[k].m);
        uint32_t a[2] = { p, ARG(2) };
        if (!x86_callback(c, ARG(1), 2, a)) break;
    }
    x86_free(p);
    RET(c, 3, D3D_OK);
}
static uint32_t cur_vp;
static void Dev_SetCurrentViewport(X86 *c) { cur_vp = ARG(1); RET(c, 2, D3D_OK); }
static void Dev_GetCurrentViewport(X86 *c) { if (cur_vp) add_ref(cur_vp); wr32(ARG(1), cur_vp); RET(c, 2, D3D_OK); }

static float as_f(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }
static float *matrix(uint32_t t) { return t == 1 ? world : t == 2 ? view : t == 3 ? proj : NULL; }     /* DirectX 6's numbers */
static void Dev_SetTransform(X86 *c) {
    float *m = matrix(ARG(1));
    if (m) memcpy(m, M + ARG(2), 64);
    if (m == proj) VTRACE("projection %g %g %g %g\n", m[0], m[5], m[10], m[14]);
    RET(c, 3, D3D_OK);
}
static void Dev_GetTransform(X86 *c) {
    const float *m = matrix(ARG(1));
    if (m) memcpy(M + ARG(2), m, 64);
    RET(c, 3, D3D_OK);
}

/* ---- viewports and materials */
static uint32_t background;                     /* R | G << 8 | B << 16 */
static void Vp_Set(X86 *c) {                    /* D3DVIEWPORT2: size, x, y, w, h, clip x, y, w, h, z from, to */
    uint32_t p = ARG(1);
    for (int k = 0; k < 4; k++) vp[k] = (float)rd32(p + 4 + 4 * (uint32_t)k);
    vp[4] = as_f(rd32(p + 36)); vp[5] = as_f(rd32(p + 40));
    memcpy(com_host(ARG(0)), M + p, 44);
    VTRACE("SetViewport %g,%g %gx%g clip %g,%g %gx%g z %g-%g\n", vp[0], vp[1], vp[2], vp[3], as_f(rd32(p + 20)), as_f(rd32(p + 24)),
           as_f(rd32(p + 28)), as_f(rd32(p + 32)), vp[4], vp[5]);
    RET(c, 2, D3D_OK);
}
static void Vp_Get(X86 *c) { memcpy(M + ARG(1), com_host(ARG(0)), 44); RET(c, 2, D3D_OK); }
static void Vp_SetBackground(X86 *c) {
    Material *m = ARG(1) ? com_host(ARG(1)) : NULL;
    background = 0;
    for (int k = 0; m && k < 3; k++) background |= (uint32_t)(m->d[k] < 0 ? 0 : m->d[k] > 1 ? 255 : m->d[k] * 255.0f) << 8 * k;
    RET(c, 2, D3D_OK);
}
static void clear_now(uint32_t n, uint32_t rects, uint32_t f, uint32_t rgb, float z) {
    if (n && rects) {
        int r[4];
        rect_of(rects, back, r);
        if (r[0] > 0 || r[1] > 0 || r[2] < game_w || r[3] < game_h) {
            if (f & 1) add_quad(NULL, NULL, r, rgb | 0xff000000u);
            if (f & 2) { begin_picture(); add_clear(0, 1, 0, z * 65535.0f); }
            VTRACE("Clear %d,%d-%d,%d flags %x\n", r[0], r[1], r[2], r[3], f);
            return;
        }
    }
    if (!(f & 1)) begin_picture();
    add_clear(f & 1, (f & 2) != 0, rgb | 0xff000000u, z * 65535.0f);
}
static void Vp_Clear(X86 *c) { clear_now(ARG(1), ARG(2), ARG(3), background, 1); RET(c, 4, D3D_OK); }
static void Vp_Clear2(X86 *c) {                 /* this, count, rects, flags, colour, z, stencil */
    uint32_t v = ARG(4);
    clear_now(ARG(1), ARG(2), ARG(3), (v >> 16 & 255) | (v & 0xff00) | (v & 255) << 16, as_f(ARG(5)));
    RET(c, 7, D3D_OK);
}
static void Mat_Set(X86 *c) { memcpy(com_host(ARG(0)), M + ARG(1) + 4, sizeof(Material)); RET(c, 2, D3D_OK); }
static void Mat_GetHandle(X86 *c) { wr32(ARG(2), ARG(0)); RET(c, 3, D3D_OK); }

/* ---- state */
static Surf *stage_tex;
static void Dev_SetRenderState(X86 *c) {
    uint32_t s = ARG(1), v = ARG(2);
    if (s < 256) {
        if (vtrace && rs[s] != v) VTRACE("render state %u = %u (%08x)\n", s, v, v);
        rs[s] = v;
    }
    switch (s) {                                /* the old single-texture states, in terms of the stage */
    case 1: stage_tex = S(v); break;
    case 3: tss[0][13] = tss[0][14] = v; break;
    case 44: tss[0][13] = v; break;
    case 45: tss[0][14] = v; break;
    case 17: tss[0][16] = v == 1 ? 1 : 2; break;
    case 18: tss[0][17] = v == 1 || v == 3 || v == 5 ? 1 : 2; tss[0][18] = v < 3 ? 1 : v < 5 ? 2 : 3; break;
    case 21:
        tss[0][2] = tss[0][5] = 2; tss[0][3] = tss[0][6] = 0;
        tss[0][1] = v == 1 || v == 7 ? 2 : v == 3 ? 13 : v == 8 ? 7 : 4;
        tss[0][4] = v == 2 || v == 1 || v == 7 ? 2 : v == 3 ? 3 : 4;
        if (v == 3) { tss[0][5] = 2; tss[0][6] = 0; }
        break;
    }
    RET(c, 3, D3D_OK);
}
static void Dev_GetRenderState(X86 *c) { wr32(ARG(2), ARG(1) < 256 ? rs[ARG(1)] : 0); RET(c, 3, D3D_OK); }
static void Dev_SetTSS(X86 *c) {
    uint32_t t = ARG(1), s = ARG(2), v = ARG(3);
    if (t < 2 && s < 40) {
        if (vtrace && tss[t][s] != v) VTRACE("texture state %u.%u = %u\n", t, s, v);
        tss[t][s] = v;
        if (s == 12) tss[t][13] = tss[t][14] = v;
    }
    RET(c, 4, D3D_OK);
}
static void Dev_GetTSS(X86 *c) { wr32(ARG(3), ARG(1) < 2 && ARG(2) < 40 ? tss[ARG(1)][ARG(2)] : 0); RET(c, 4, D3D_OK); }
static void Dev_SetTexture(X86 *c) { if (!ARG(1)) stage_tex = S(ARG(2)); RET(c, 3, D3D_OK); }
static uint32_t light_state[16];
static void Dev_SetLightState(X86 *c) { if (ARG(1) < 16) light_state[ARG(1)] = ARG(2); RET(c, 3, D3D_OK); }
static uint8_t blend_of(uint32_t v) {           /* D3DBLEND to the kit's (Glide's) factors */
    static const uint8_t m[] = {4, 0, 4, 2, 6, 1, 5, 3, 7, 2, 6, 15};
    return v < sizeof m ? m[v] : 4;
}
/* one stage's operation: 2 the texture, 3 the vertex colour, 4 both multiplied */
static uint32_t stage_op(uint32_t op, uint32_t a1, uint32_t a2, const char *what) {
    if (op == 2) return (a1 & 15) == 2 ? 2 : 3;
    if (op == 3) return (a2 & 15) == 2 ? 2 : 3;
    if (op == 4) return 4;
    if (op != 1) once(what, op, a1 << 8 | a2);
    return op == 1 ? 3 : 4;
}
/* Direct3D's linear fog by depth, as the fog table the display list has (64 steps of w) */
static const float *fog_for(float from, float to) {
    static float have_from, have_to;
    static float *t;
    if (t && nfog > 1 && have_from == from && have_to == to) return t;
    if (nfog < 1) nfog = 1;
    if (nfog == 256) nfog = 1;
    t = fog_tables[nfog++];
    for (int i = 0; i < 64; i++) {
        float w = powf(2.0f, 3.0f + (float)(i >> 2)) / (float)(8 - (i & 3)), f = to > from ? (w - from) / (to - from) : 0;
        t[i] = f < 0 ? 0 : f > 1 ? 1 : f;
    }
    have_from = from; have_to = to;
    return t;
}

static int vertex_fog;                          /* the fog comes with the vertices (specular alpha) */
static void apply_state(int screen) {
    GState n = cur;
    const uint32_t *t = tss[0];
    n.tex = stage_tex && t[1] != 1 ? tex_of(stage_tex) : NULL;
    uint32_t co = n.tex ? stage_op(t[1], t[2], t[3], "colour operation") : 3;
    uint32_t ao = n.tex ? stage_op(t[4], t[5], t[6], "alpha operation") : 3;
    n.cc_fn = co == 3 ? 1 : 3; n.cc_fac = co == 2 ? 8 : 1; n.cc_loc = 0; n.cc_oth = co == 3 ? 0 : 1;
    n.ac_fn = ao == 3 ? 1 : 3; n.ac_fac = ao == 2 ? 8 : 1; n.ac_loc = 0; n.ac_oth = ao == 3 ? 0 : 1;
    n.clamp_s = t[13] == 3; n.clamp_t = t[14] == 3;
    n.filt_mag = video_smooth || t[16] != 1; n.filt_min = video_smooth || t[17] != 1; n.mip_mode = video_smooth || t[18] > 1;
    n.depth_mode = rs[7] ? 1 : 0;
    n.depth_fn = (uint8_t)(rs[23] ? rs[23] - 1 : 3);
    n.depth_mask = rs[14] != 0;
    n.at_fn = rs[15] && rs[25] ? (uint8_t)(rs[25] - 1) : 7;
    n.at_ref = (uint8_t)rs[24];
    if (rs[41] && stage_tex && stage_tex->keyed && n.at_fn == 7) { n.at_fn = 4; n.at_ref = 127; }       /* a colour key */
    uint32_t s = rs[19], d = rs[20];
    if (s == 12) { s = 5; d = 6; } else if (s == 13) { s = 6; d = 5; }
    n.bl_s = rs[27] ? blend_of(s) : 4;
    n.bl_d = rs[27] ? blend_of(d) : 0;
    n.bl_as = 4; n.bl_ad = 0;
    n.cull = 0;
    n.fog_mode = 0;
    vertex_fog = 0;
    if (rs[28]) {
        if (rs[35] == 3) {
            n.fog_mode = 2;
            n.fog_table = fog_for(as_f(rs[36]), as_f(rs[37]));
        } else if (screen) vertex_fog = 1;
        else once("fog mode", rs[35], 0);
        for (int k = 0; k < 3; k++) n.fog_rgb[k] = (float)(rs[34] >> (16 - 8 * k) & 255) / 255.0f;
    }
    float x0 = vp[0], x1 = vp[0] + vp[2];
    n.clip[0] = x0 <= 0 ? 0 : (int)floorf(x0 * tgt.sx + tgt.ox); n.clip[1] = (int)floorf(vp[1] * tgt.sy);
    n.clip[2] = x1 >= (float)game_w ? tgt.w : (int)ceilf(x1 * tgt.sx + tgt.ox); n.clip[3] = (int)ceilf((vp[1] + vp[3]) * tgt.sy);
    for (int k = 0; k < 4; k++) {
        int hi = k & 1 ? tgt.h : tgt.w;
        n.clip[k] = n.clip[k] < 0 ? 0 : n.clip[k] > hi ? hi : n.clip[k];
    }
    if (memcmp(&n, &cur, sizeof n)) { cur = n; dirty = 1; }
}

/* ---- drawing */

static void emit(const Vert *p) {                                   /* a clipped triangle */
    GVtx o[3];
    for (int k = 0; k < 3; k++) {
        float q = 1.0f / p[k].w;
        o[k].x = (vp[0] + (1.0f + p[k].x * q) * vp[2] * 0.5f) * tgt.sx + tgt.ox;
        o[k].y = (vp[1] + (1.0f - p[k].y * q) * vp[3] * 0.5f) * tgt.sy;
        o[k].ooz = ((vp[4] + p[k].z * q * (vp[5] - vp[4])) * 65535.0f) - (float)rs[47] * 2.0f + video_depth_push * q;
        o[k].oow = q;
        o[k].r = p[k].r; o[k].g = p[k].g; o[k].b = p[k].b; o[k].a = p[k].a;
        o[k].sow = cur.tex ? p[k].u * (float)cur.tex->w[0] * q : 0;
        o[k].tow = cur.tex ? p[k].v * (float)cur.tex->h[0] * q : 0;
        if (!isfinite(o[k].x) || !isfinite(o[k].y)) return;
    }
    add_tri(&o[0], &o[1], &o[2]);
}
float video_depth_push;
float video_wide = 1;                           /* how much wider than the game's 4:3 the picture is */
static float dist(const Vert *p, int plane) {
    switch (plane) {
    case 0: return p->z;                /* the near plane, then the others: whole triangles outside are dropped */
    case 1: return p->w - p->z;
    case 2: return p->w * video_wide + p->x;
    case 3: return p->w * video_wide - p->x;
    case 4: return p->w + p->y;
    }
    return p->w - p->y;
}
static void mesh_triangle(const Vert *a, const Vert *b, const Vert *d) {
    const Vert *t[3] = { a, b, d };
    int cut = 0;
    for (int pl = 0; pl < 6; pl++) {
        int out = 0;
        for (int k = 0; k < 3; k++) out += dist(t[k], pl) < 0;
        if (out == 3) return;
        if (out && pl < 2) cut |= 1 << pl;
    }
    /* which way it faces, from the homogeneous coordinates: right even for one that reaches behind the eye */
    if (rs[22] > 1) {
        float det = a->x * (b->y * d->w - d->y * b->w) - a->y * (b->x * d->w - d->x * b->w) + a->w * (b->x * d->y - d->x * b->y);
        if (rs[22] == 2 ? det < 0 : det > 0) return;                /* 2: clockwise ones go, 3: the others */
    }
    Vert in[8], tmp[8];
    int n = 3;
    in[0] = *a; in[1] = *b; in[2] = *d;
    for (int pl = 0; pl < 2; pl++) {
        if (!(cut >> pl & 1)) continue;
        int m = 0;
        for (int k = 0; k < n; k++) {
            const Vert *p = &in[k], *q = &in[(k + 1) % n];
            float dp = dist(p, pl), dq = dist(q, pl);
            if (dp >= 0) tmp[m++] = *p;
            if ((dp < 0) != (dq < 0)) {
                float f = dp / (dp - dq), *o = (float *)&tmp[m];
                tmp[m++] = *p;
                for (int j = 0; j < NF; j++) o[j] = ((const float *)p)[j] + (((const float *)q)[j] - ((const float *)p)[j]) * f;
            }
        }
        n = m;
        memcpy(in, tmp, sizeof in);
    }
    for (int k = 0; k < n; k++) if (in[k].w < 1e-6f) in[k].w = 1e-6f;
    for (int k = 2; k < n; k++) { Vert v[3] = { in[0], in[k - 1], in[k] }; emit(v); }
}
static void screen_triangle(const Vert *a, const Vert *b, const Vert *d) {      /* x, y, z as they are; w is 1/w */
    const Vert *t[3] = { a, b, d };
    if (a->w <= 0 || b->w <= 0 || d->w <= 0 || a->z < 0 || b->z < 0 || d->z < 0) {
        /* one that reaches behind the eye or the near plane: Direct3D cuts these too, so back to before the division */
        Vert v[3];
        for (int k = 0; k < 3; k++) {
            v[k] = *t[k];
            float w = fabsf(v[k].w) > 1e-9f ? 1 / v[k].w : 1e9f;
            v[k].x = ((v[k].x - vp[0]) / vp[2] * 2 - 1) * w;
            v[k].y = (1 - (v[k].y - vp[1]) / vp[3] * 2) * w;
            v[k].z = (v[k].z - vp[4]) / (vp[5] - vp[4]) * w;
            v[k].w = w;
        }
        mesh_triangle(&v[0], &v[1], &v[2]);
        return;
    }
    if (rs[22] > 1) {
        float area = (b->x - a->x) * (d->y - a->y) - (d->x - a->x) * (b->y - a->y);
        if (rs[22] == 2 ? area > 0 : area < 0) return;
    }
    GVtx o[3];
    for (int k = 0; k < 3; k++) {
        const Vert *p = t[k];
        if (!isfinite(p->x) || !isfinite(p->y)) return;
        float q = p->w > 0 ? p->w : 1.0f;
        o[k].x = p->x * tgt.sx + tgt.ox; o[k].y = p->y * tgt.sy;          /* whole pixels meet at their edges, at any size */
        o[k].ooz = p->z * 65535.0f - (float)rs[47] * 2.0f + video_depth_push * q; o[k].oow = q;
        o[k].r = p->r; o[k].g = p->g; o[k].b = p->b; o[k].a = p->a;
        o[k].sow = cur.tex ? p->u * (float)cur.tex->w[0] * q : 0;
        o[k].tow = cur.tex ? p->v * (float)cur.tex->h[0] * q : 0;
    }
    add_tri(&o[0], &o[1], &o[2]);
}

static Vert *verts;
static uint32_t nverts;
static void read_verts(uint32_t p, uint32_t fvf, uint32_t first, uint32_t n) {
    if (first + n > nverts) { nverts = first + n + 1024; verts = realloc(verts, nverts * sizeof *verts); }
    int screen = (fvf & 0xe) == FVF_XYZRHW;
    if (!screen && (fvf & 0xe) != FVF_XYZ) x86_fatal("Direct3D vertex format %x", fvf);
    uint32_t stride = fvf_size(fvf), o = screen ? 16 : 12;
    if (fvf & FVF_NORMAL) o += 12;
    if (fvf & 0x20) o += 4;
    uint32_t at_col = fvf & FVF_DIFFUSE ? o : 0;
    if (at_col) o += 4;
    uint32_t at_spec = fvf & FVF_SPECULAR ? o : 0;
    if (at_spec) o += 4;
    uint32_t at_tex = fvf & FVF_TEX ? o : 0;
    float m[16], wv[16];
    if (!screen) for (int pass = 0; pass < 2; pass++) for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) {
        const float *a = pass ? wv : world, *b = pass ? proj : view;
        float t = 0;
        for (int k = 0; k < 4; k++) t += a[4 * i + k] * b[4 * k + j];
        (pass ? m : wv)[4 * i + j] = t;
    }
    for (uint32_t k = first; k < first + n; k++) {
        uint32_t q = p + k * stride;
        Vert *v = &verts[k];
        float f[4];
        memcpy(f, M + q, screen ? 16 : 12);
        if (screen) { v->x = f[0]; v->y = f[1]; v->z = f[2]; v->w = f[3]; }
        else {
            v->x = f[0] * m[0] + f[1] * m[4] + f[2] * m[8] + m[12];
            v->y = f[0] * m[1] + f[1] * m[5] + f[2] * m[9] + m[13];
            v->z = f[0] * m[2] + f[1] * m[6] + f[2] * m[10] + m[14];
            v->w = f[0] * m[3] + f[1] * m[7] + f[2] * m[11] + m[15];
        }
        uint32_t col = at_col ? rd32(q + at_col) : 0xffffffffu;
        v->a = (float)(col >> 24); v->r = (float)(col >> 16 & 255); v->g = (float)(col >> 8 & 255); v->b = (float)(col & 255);
        v->spec = at_spec ? rd32(q + at_spec) : 0xff000000u;
        v->u = at_tex ? rdf(q + at_tex) : 0; v->v = at_tex ? rdf(q + at_tex + 4) : 0;
    }
}
/* Direct3D's own lighting of vertices with normals, in the world */
static void light_vertex(const float at[3], const float nw[3], uint32_t diffuse, float out[4], float hi[3]) {
    static const Material plain = { .d = {1, 1, 1, 1}, .a = {0, 0, 0, 0} };
    const Material *mt = light_state[1] ? com_host(light_state[1]) : &plain;
    float d[4], l = sqrtf(nw[0] * nw[0] + nw[1] * nw[1] + nw[2] * nw[2]), n[3];
    memcpy(d, mt->d, sizeof d);
    if (light_state[8] && diffuse) for (int k = 0; k < 4; k++) d[k] = (float)(diffuse >> (k == 3 ? 24 : 16 - 8 * k) & 255) / 255.0f;
    for (int k = 0; k < 3; k++) {
        n[k] = l > 0 ? nw[k] / l : 0;
        out[k] = mt->e[k] + mt->a[k] * (float)(light_state[2] >> (16 - 8 * k) & 255) / 255.0f;
        hi[k] = 0;
    }
    for (int j = 0; j < 32 && lights[j]; j++) {
        const Light *g = lights[j];
        if (!(g->flags & 1)) continue;
        float to[3], r = 0, f = 1;
        for (int k = 0; k < 3; k++) { to[k] = g->type == 3 ? -g->dir[k] : g->pos[k] - at[k]; r += to[k] * to[k]; }
        r = sqrtf(r);
        if (r <= 0) continue;
        for (int k = 0; k < 3; k++) to[k] /= r;
        if (g->type != 3) {
            if (r > g->range) continue;
            f = g->att[0] + r * (g->att[1] + r * g->att[2]);
            f = f > 0 ? 1 / f : 1;
            if (g->type == 2) {                 /* a spot */
                float dl = sqrtf(g->dir[0] * g->dir[0] + g->dir[1] * g->dir[1] + g->dir[2] * g->dir[2]);
                float co = dl > 0 ? -(to[0] * g->dir[0] + to[1] * g->dir[1] + to[2] * g->dir[2]) / dl : 0, in = cosf(g->theta / 2), rim = cosf(g->phi / 2);
                if (co <= rim) continue;
                if (co < in) f *= powf((co - rim) / (in - rim), g->falloff);
            }
        }
        float dot = n[0] * to[0] + n[1] * to[1] + n[2] * to[2];
        if (dot <= 0) continue;
        for (int k = 0; k < 3; k++) out[k] += d[k] * g->col[k] * dot * f;
        if (rs[29] && !(g->flags & 2) && mt->power > 0) {
            float eye[3], h[3], hl = 0, el = 0;
            for (int k = 0; k < 3; k++) { eye[k] = -(view[12] * view[4 * k] + view[13] * view[4 * k + 1] + view[14] * view[4 * k + 2]) - at[k]; el += eye[k] * eye[k]; }
            el = sqrtf(el);
            for (int k = 0; k < 3; k++) { h[k] = to[k] + (el > 0 ? eye[k] / el : 0); hl += h[k] * h[k]; }
            hl = sqrtf(hl);
            float nh = hl > 0 ? (n[0] * h[0] + n[1] * h[1] + n[2] * h[2]) / hl : 0;
            if (nh > 0) { nh = powf(nh, mt->power); for (int k = 0; k < 3; k++) hi[k] += mt->s[k] * g->col[k] * nh * f; }
        }
    }
    out[3] = d[3];
}
static uint32_t rgba_of(const float *f, float alpha) {
    uint32_t v = (uint32_t)((alpha < 0 ? 0 : alpha > 1 ? 1 : alpha) * 255.0f + 0.5f) << 24;
    for (int k = 0; k < 3; k++) v |= (uint32_t)((f[k] < 0 ? 0 : f[k] > 1 ? 1 : f[k]) * 255.0f + 0.5f) << (16 - 8 * k);
    return v;
}
static void VB_Process(X86 *c) {                /* this, what, first, count, from, its first, device, flags */
    VBuf *to = com_host(ARG(0)), *from = com_host(ARG(4));
    uint32_t what = ARG(1), first = ARG(2), n = ARG(3), src = ARG(5), ss = fvf_size(from->fvf), ds = fvf_size(to->fvf);
    if ((to->fvf & 0xe) != FVF_XYZRHW) x86_fatal("vertices processed into format %x", to->fvf);
    if (first + n > to->n || src + n > from->n) { once("vertices past the end of a buffer", n, to->n); RET(c, 8, DDERR_INVALIDPARAMS); return; }
    if (!to->clip) { to->clip = calloc(to->n, sizeof(Vert)); to->seen = malloc(to->n * 16); memset(to->seen, 255, to->n * 16); }
    read_verts(from->mem + src * ss, from->fvf, 0, n);
    int lit = what & 0x400 && from->fvf & FVF_NORMAL, all_out = 63;
    uint32_t to_tex = 16 + (to->fvf & FVF_DIFFUSE ? 4 : 0) + (to->fvf & FVF_SPECULAR ? 4 : 0), tex_bytes = (to->fvf & FVF_TEX) >> 5;
    uint32_t from_tex = ss - ((from->fvf & FVF_TEX) >> 5);
    if (ss - from_tex < tex_bytes) tex_bytes = ss - from_tex;
    for (uint32_t k = 0; k < n; k++) {
        Vert *v = &verts[k], *keep = &to->clip[first + k];
        uint32_t p = from->mem + (src + k) * ss, q = to->mem + (first + k) * ds;
        uint32_t col = rgba_of((float[3]){ v->r / 255.0f, v->g / 255.0f, v->b / 255.0f }, v->a / 255.0f), spec = v->spec;
        if (lit) {
            float f[6], at[3], nw[3], out[4], hi[3];
            memcpy(f, M + p, 24);
            for (int j = 0; j < 3; j++) {
                at[j] = f[0] * world[j] + f[1] * world[4 + j] + f[2] * world[8 + j] + world[12 + j];
                nw[j] = f[3] * world[j] + f[4] * world[4 + j] + f[5] * world[8 + j];
            }
            light_vertex(at, nw, from->fvf & FVF_DIFFUSE ? col : 0, out, hi);
            col = rgba_of(out, out[3]); spec = rgba_of(hi, 1);
        }
        *keep = *v;
        float w = fabsf(v->w) > 1e-6f ? 1 / v->w : 1e6f, *s = &to->seen[4 * (first + k)];
        s[0] = vp[0] + (1 + v->x * w) * vp[2] * 0.5f; s[1] = vp[1] + (1 - v->y * w) * vp[3] * 0.5f;
        s[2] = vp[4] + v->z * w * (vp[5] - vp[4]); s[3] = w;
        memcpy(M + q, s, 16);
        if (to->fvf & FVF_DIFFUSE) wr32(q + 16, col);
        if (to->fvf & FVF_SPECULAR) wr32(q + to_tex - 4, spec);
        memcpy(M + q + to_tex, M + p + from_tex, tex_bytes);
        for (int pl = 0; pl < 6; pl++) if (dist(v, pl) >= 0) all_out &= ~(1 << pl);
    }
    (void)all_out;
    RET(c, 8, D3D_OK);
}
/* a buffer that ProcessVertices filled, about to be drawn: its places before the division, unless the game wrote others */
static int recall(const VBuf *b, uint32_t first, uint32_t n) {
    if (!b->clip || first + n > b->n) return 0;
    uint32_t size = fvf_size(b->fvf);
    for (uint32_t k = first; k < first + n; k++) if (memcmp(M + b->mem + k * size, &b->seen[4 * k], 16)) return 0;
    for (uint32_t k = first; k < first + n; k++) memcpy(&verts[k], &b->clip[k], 16);
    return 1;
}
static const VBuf *drawn;                       /* the buffer that draw() is given */
static uint32_t idx_at(uint32_t ip, uint32_t k) { return ip ? rd16(ip + 2 * k) : k; }

static int on_seam(const Surf *s, int axis, float at, float from, float to) {
    int line = (int)lroundf(at), runs = s->w / SEAM, n = 0, hit = 0;
    if (fabsf(at - (float)line) > 0.05f) return 0;
    for (int r = (int)floorf(from / SEAM); r * SEAM < (int)to || !n; r++, n++) hit += s->seams[(axis * s->w + (line & (s->w - 1))) * runs + (r & (runs - 1))];
    return 4 * hit >= n;
}
static void off_seams(const Surf *s, Vert *t) {
    float lo[2], hi[2], size = (float)s->w, keep[2][2];
    for (int k = 0; k < 2; k++) {
        const float a = k ? t[0].v : t[0].u, b = k ? t[1].v : t[1].u, d = k ? t[2].v : t[2].u;
        lo[k] = fminf(a, fminf(b, d)) * size; hi[k] = fmaxf(a, fmaxf(b, d)) * size;
        if (!(hi[k] - lo[k] <= 4 * size)) return;
    }
    for (int k = 0; k < 2; k++) {
        int o = !k, wide = hi[k] - lo[k] > 1.5f;
        keep[k][0] = lo[k] + (wide && on_seam(s, k, lo[k], lo[o], hi[o]) ? 0.5f : 0);
        keep[k][1] = hi[k] - (wide && on_seam(s, k, hi[k], lo[o], hi[o]) ? 0.5f : 0);
    }
    for (int j = 0; j < 3; j++) for (int k = 0; k < 2; k++) {
        float *c = k ? &t[j].v : &t[j].u;
        if (hi[k] > lo[k]) *c = (keep[k][0] + (*c * size - lo[k]) * (keep[k][1] - keep[k][0]) / (hi[k] - lo[k])) / size;
    }
}

/* count: of the vertices or, with indices, of the indices */
static void each_triangle(uint32_t type, uint32_t count, uint32_t ip, uint32_t n, void (*tri)(const Vert *, const Vert *, const Vert *), int extra) {
    uint32_t prims = type == 4 ? count / 3 : count > 2 ? count - 2 : 0;
    for (uint32_t k = 0; k < prims; k++) {
        uint32_t a, b, d;
        if (type == 4) { a = 3 * k; b = a + 1; d = a + 2; }
        else if (type == 6) { a = 0; b = k + 1; d = k + 2; }
        else { a = k; b = k + 1 + (k & 1); d = k + 2 - (k & 1); }
        a = idx_at(ip, a); b = idx_at(ip, b); d = idx_at(ip, d);
        if (a >= n || b >= n || d >= n) continue;
        Vert mine[3] = { verts[a], verts[b], verts[d] };
        if (cur.tex && stage_tex->seams && !extra) off_seams(stage_tex, mine);
        if (extra || vertex_fog || (rs[29] && (verts[a].spec | verts[b].spec | verts[d].spec) & 0xffffff)) {
            /* the vertices' own fog (specular alpha: 255 none) and highlights: first the picture without its fogged part,
             * then what the fog and the highlights add */
            Vert *t = mine;
            int any = 0;
            for (int j = 0; j < 3; j++) {
                float f = vertex_fog ? (float)(t[j].spec >> 24) / 255.0f : 1.0f, *rgb = &t[j].r;
                for (int i = 0; i < 3; i++) {
                    float more = (rs[29] ? (float)(t[j].spec >> (16 - 8 * i) & 255) * f : 0) + (1 - f) * cur.fog_rgb[i] * 255.0f;
                    if (!extra) rgb[i] *= f;
                    else { rgb[i] = more > 255 ? 255 : more; any |= more >= 0.5f; }
                }
            }
            if (!extra || any) tri(&t[0], &t[1], &t[2]);
        } else tri(&mine[0], &mine[1], &mine[2]);
    }
}

static void draw(uint32_t type, uint32_t fvf, uint32_t p, uint32_t first, uint32_t n, uint32_t ip, uint32_t count) {
    static const char *const names[] = {"", "points", "lines", "a line strip", "triangles", "a strip", "a fan"};
    int screen = (fvf & 0xe) == FVF_XYZRHW;
    if (type < 4 || type > 6) { once("drawing", type, count); return; }
    if (!n) return;
    if (fvf & FVF_NORMAL) once("lit vertices", fvf, 0);
    begin_picture();
    read_verts(p, fvf, first, n);
    int fogged = screen;                        /* its fog comes with it, however it is drawn */
    if (drawn && screen && recall(drawn, first, n)) screen = 0;
    apply_state(fogged);
    if (rs[9] == 1) once("flat shading", type, 0);
    if (vtrace > 1) VTRACE("%u of %s, format %x, texture %08x %dx%d; blend %u %u/%u, test %u %u %u, cull %u, z %u/%u, fog %u %u %08x, spec %u, op %u %u %u, alpha %u; first %g %g %g %g colour %g %g %g %g %08x uv %g %g\n",
        count, names[type], fvf, stage_tex ? stage_tex->obj : 0, stage_tex ? stage_tex->w : 0, stage_tex ? stage_tex->h : 0, rs[27], rs[19], rs[20],
        rs[15], rs[24], rs[25], rs[22], rs[7], rs[14], rs[28], rs[35], rs[34], rs[29], tss[0][1], tss[0][2], tss[0][3], tss[0][4], verts[first].x, verts[first].y,
        verts[first].z, verts[first].w, verts[first].r, verts[first].g, verts[first].b, verts[first].a, verts[first].spec, verts[first].u, verts[first].v);
    void (*tri)(const Vert *, const Vert *, const Vert *) = screen ? screen_triangle : mesh_triangle;
    if (first) { memmove(verts, verts + first, n * sizeof *verts); }
    each_triangle(type, count, ip, n, tri, 0);
    int more = 0;
    if (vertex_fog || rs[29]) for (uint32_t k = 0; k < n && !more; k++)
        more = (vertex_fog && verts[k].spec >> 24 < 255) || (rs[29] && verts[k].spec & 0xffffff);
    if (more && !(rs[27] && rs[20] == 2 && !(rs[29]))) {        /* light that is added is only dimmed by the fog */
        GState keep = cur;
        cur.cc_fn = 1; cur.cc_loc = 0; cur.cc_oth = 0;
        cur.bl_s = rs[27] ? 1 : 4; cur.bl_d = 4;
        cur.depth_mask = 0; cur.depth_fn = 3;
        dirty = 1;
        each_triangle(type, count, ip, n, tri, 1);
        cur = keep; dirty = 1;
    }
}
static void Dev_DrawPrimitive(X86 *c) {         /* this, type, format, vertices, count, flags */
    draw(ARG(1), ARG(2), ARG(3), 0, ARG(4), 0, ARG(4));
    RET(c, 6, D3D_OK);
}
static void Dev_DrawIndexedPrimitive(X86 *c) {  /* this, type, format, vertices, count, indices, count, flags */
    draw(ARG(1), ARG(2), ARG(3), 0, ARG(4), ARG(5), ARG(6));
    RET(c, 8, D3D_OK);
}
static void Dev_DrawPrimitiveVB(X86 *c) {       /* this, type, buffer, first, count, flags */
    VBuf *b = com_host(ARG(2));
    drawn = b;
    draw(ARG(1), b->fvf, b->mem, ARG(3), ARG(4), 0, ARG(4));
    drawn = NULL;
    RET(c, 6, D3D_OK);
}
static void Dev_DrawIndexedPrimitiveVB(X86 *c) {        /* this, type, buffer, indices, count, flags */
    VBuf *b = com_host(ARG(2));
    uint32_t top = 0, ip = ARG(3), count = ARG(4);
    for (uint32_t k = 0; k < count; k++) { uint32_t v = rd16(ip + 2 * k); if (v + 1 > top) top = v + 1; }
    drawn = b;
    draw(ARG(1), b->fvf, b->mem, 0, top < b->n ? top : b->n, ip, count);
    drawn = NULL;
    RET(c, 6, D3D_OK);
}
static void Dev_GetDirect3D(X86 *c) {
    static uint32_t o;
    if (!o) o = com_new(vt_d3d, 0, (void *)3); else wr32(o + 4, rd32(o + 4) + 1);
    wr32(ARG(1), o);
    RET(c, 2, D3D_OK);
}
static void Dev_GetRenderTarget(X86 *c) { add_ref(back->obj); wr32(ARG(1), back->obj); RET(c, 2, D3D_OK); }

/* ---- ddraw.dll */
static void DirectDrawCreate(X86 *c) { wr32(ARG(1), com_new(vt_dd, 0, (void *)2)); RET(c, 3, D3D_OK); }
static uint32_t display_names(void) {
    static uint32_t m;
    if (!m) {
        m = x86_alloc(256, 16);
        snprintf((char *)M + m, 128, "Primary Display Driver");
        snprintf((char *)M + m + 128, 128, "display");
    }
    return m;
}
static void DirectDrawEnumerateA(X86 *c) {      /* callback(guid, description, name, context) */
    uint32_t m = display_names(), a[4] = { 0, m, m + 128, ARG(1) };
    x86_callback(c, ARG(0), 4, a);
    RET(c, 2, D3D_OK);
}
static void DirectDrawEnumerateExA(X86 *c) {    /* ... and the monitor */
    uint32_t m = display_names(), a[5] = { 0, m, m + 128, ARG(1), 0 };
    x86_callback(c, ARG(0), 5, a);
    RET(c, 3, D3D_OK);
}

/* ---- tables */
#define N(a) (int)(sizeof a / sizeof a[0])
static uint32_t table(const char *iface, const char *names, const ComMethod *have, int nhave) {     /* names: in order, blanks between */
    ComMethod m[128];
    int n = 0;
    char *all = strdup(names), *save;
    for (char *w = strtok_r(all, " ", &save); w; w = strtok_r(NULL, " ", &save)) {
        char b[96];
        snprintf(b, sizeof b, "%s::%s", iface, w);
        m[n].name = strdup(b);
        m[n].fn = unimpl;
        for (int j = 0; j < nhave; j++) if (!strcmp(have[j].name, w)) m[n].fn = have[j].fn;
        n++;
    }
    free(all);
    return com_vtable(m, n);
}
#define REFS {"AddRef", com_AddRef}, {"Release", com_Release}

void video_init(void) {
    vtrace = getenv("NFSPC_D3D_TRACE") ? atoi(getenv("NFSPC_D3D_TRACE")) : 0;
    for (int t = 0; t < 2; t++) {               /* the defaults */
        tss[t][1] = t ? 1 : 4; tss[t][2] = 2; tss[t][3] = 1; tss[t][4] = t ? 1 : 2; tss[t][5] = 2; tss[t][6] = 1;
        tss[t][12] = tss[t][13] = tss[t][14] = 1; tss[t][16] = tss[t][17] = tss[t][18] = 1;
    }
    rs[7] = 0; rs[9] = 2; rs[14] = 1; rs[19] = 2; rs[20] = 1; rs[22] = 3; rs[23] = 4; rs[25] = 8; rs[37] = 0x3f800000;
    for (int k = 0; k < 4; k++) world[5 * k] = view[5 * k] = proj[5 * k] = 1;
    static const ComMethod ddm[] = {{"QueryInterface", DD_QueryInterface}, REFS, {"CreateClipper", DD_CreateClipper}, {"CreatePalette", DD_CreatePalette},
        {"CreateSurface", DD_CreateSurface}, {"EnumDisplayModes", DD_EnumDisplayModes}, {"FlipToGDISurface", ok1}, {"GetCaps", DD_GetCaps},
        {"GetDisplayMode", DD_GetDisplayMode}, {"RestoreDisplayMode", ok1}, {"SetCooperativeLevel", DD_SetCooperativeLevel},
        {"SetDisplayMode", DD_SetDisplayMode}, {"WaitForVerticalBlank", ok3}, {"GetAvailableVidMem", DD_GetAvailableVidMem},
        {"RestoreAllSurfaces", ok1}, {"TestCooperativeLevel", ok1}, {"GetDeviceIdentifier", DD_GetDeviceIdentifier}};
    vt_dd = table("IDirectDraw4", "QueryInterface AddRef Release Compact CreateClipper CreatePalette CreateSurface DuplicateSurface EnumDisplayModes "
        "EnumSurfaces FlipToGDISurface GetCaps GetDisplayMode GetFourCCCodes GetGDISurface GetMonitorFrequency GetScanLine GetVerticalBlankStatus "
        "Initialize RestoreDisplayMode SetCooperativeLevel SetDisplayMode WaitForVerticalBlank GetAvailableVidMem GetSurfaceFromDC "
        "RestoreAllSurfaces TestCooperativeLevel GetDeviceIdentifier", ddm, N(ddm));
    static const ComMethod sfm[] = {{"QueryInterface", Surf_QueryInterface}, {"AddRef", com_AddRef}, {"Release", Surf_Release}, {"AddAttachedSurface", ok2},
        {"DeleteAttachedSurface", ok3}, {"Blt", Surf_Blt}, {"BltFast", Surf_BltFast}, {"Flip", Surf_Flip}, {"GetAttachedSurface", Surf_GetAttached},
        {"GetBltStatus", ok2}, {"GetFlipStatus", ok2}, {"GetCaps", Surf_GetCaps}, {"GetPixelFormat", Surf_GetPF}, {"GetSurfaceDesc", Surf_GetDesc}, {"IsLost", ok1},
        {"Lock", Surf_Lock}, {"GetDC", Surf_GetDC}, {"ReleaseDC", ok2}, {"Restore", ok1}, {"Unlock", Surf_Unlock}, {"SetClipper", ok2}, {"SetColorKey", Surf_SetColorKey}, {"SetPalette", ok2},
        {"PageLock", ok2}, {"PageUnlock", ok2}};
    vt_surf = table("IDirectDrawSurface4", "QueryInterface AddRef Release AddAttachedSurface AddOverlayDirtyRect Blt BltBatch BltFast "
        "DeleteAttachedSurface EnumAttachedSurfaces EnumOverlayZOrders Flip GetAttachedSurface GetBltStatus GetCaps GetClipper GetColorKey GetDC "
        "GetFlipStatus GetOverlayPosition GetPalette GetPixelFormat GetSurfaceDesc Initialize IsLost Lock ReleaseDC Restore SetClipper SetColorKey "
        "SetOverlayPosition SetPalette Unlock UpdateOverlay UpdateOverlayDisplay UpdateOverlayZOrder GetDDInterface PageLock PageUnlock "
        "SetSurfaceDesc SetPrivateData GetPrivateData FreePrivateData GetUniquenessValue ChangeUniquenessValue", sfm, N(sfm));
    static const ComMethod txm[] = {{"QueryInterface", Tex_QueryInterface}, {"AddRef", com_AddRef}, {"Release", Surf_Release}, {"GetHandle", Tex_GetHandle},
        {"PaletteChanged", ok3}, {"Load", Tex_Load}};
    vt_tex = table("IDirect3DTexture2", "QueryInterface AddRef Release GetHandle PaletteChanged Load", txm, N(txm));
    static const ComMethod d3m[] = {REFS, {"EnumDevices", D3D_EnumDevices}, {"CreateLight", D3D_CreateLight}, {"CreateMaterial", D3D_CreateMaterial},
        {"CreateViewport", D3D_CreateViewport}, {"FindDevice", D3D_FindDevice}, {"CreateDevice", D3D_CreateDevice},
        {"CreateVertexBuffer", D3D_CreateVertexBuffer}, {"EnumZBufferFormats", D3D_EnumZ}, {"EvictManagedTextures", ok1}};
    vt_d3d = table("IDirect3D3", "QueryInterface AddRef Release EnumDevices CreateLight CreateMaterial CreateViewport FindDevice CreateDevice "
        "CreateVertexBuffer EnumZBufferFormats EvictManagedTextures", d3m, N(d3m));
    static const ComMethod dvm[] = {REFS, {"GetCaps", Dev_GetCaps}, {"AddViewport", ok2}, {"DeleteViewport", ok2}, {"EnumTextureFormats", Dev_EnumTextureFormats},
        {"BeginScene", ok1}, {"EndScene", ok1}, {"GetDirect3D", Dev_GetDirect3D}, {"SetCurrentViewport", Dev_SetCurrentViewport},
        {"GetCurrentViewport", Dev_GetCurrentViewport}, {"SetRenderTarget", ok3}, {"GetRenderTarget", Dev_GetRenderTarget}, {"GetRenderState", Dev_GetRenderState}, {"SetRenderState", Dev_SetRenderState},
        {"SetLightState", Dev_SetLightState}, {"SetTransform", Dev_SetTransform}, {"GetTransform", Dev_GetTransform}, {"DrawPrimitive", Dev_DrawPrimitive},
        {"DrawIndexedPrimitive", Dev_DrawIndexedPrimitive}, {"SetClipStatus", ok2}, {"DrawPrimitiveVB", Dev_DrawPrimitiveVB},
        {"DrawIndexedPrimitiveVB", Dev_DrawIndexedPrimitiveVB}, {"SetTexture", Dev_SetTexture}, {"GetTextureStageState", Dev_GetTSS},
        {"SetTextureStageState", Dev_SetTSS}};
    vt_dev = table("IDirect3DDevice3", "QueryInterface AddRef Release GetCaps GetStats AddViewport DeleteViewport NextViewport EnumTextureFormats "
        "BeginScene EndScene GetDirect3D SetCurrentViewport GetCurrentViewport SetRenderTarget GetRenderTarget Begin BeginIndexed Vertex Index End "
        "GetRenderState SetRenderState GetLightState SetLightState SetTransform GetTransform MultiplyTransform DrawPrimitive DrawIndexedPrimitive "
        "SetClipStatus GetClipStatus DrawPrimitiveStrided DrawIndexedPrimitiveStrided DrawPrimitiveVB DrawIndexedPrimitiveVB "
        "ComputeSphereVisibility GetTexture SetTexture GetTextureStageState SetTextureStageState ValidateDevice", dvm, N(dvm));
    static const ComMethod vpm[] = {{"AddRef", com_AddRef}, {"Release", Obj_Release}, {"Initialize", ok2}, {"GetViewport", Vp_Get}, {"SetViewport", Vp_Set}, {"SetBackground", Vp_SetBackground},
        {"Clear", Vp_Clear}, {"AddLight", Vp_AddLight}, {"DeleteLight", Vp_DeleteLight}, {"GetViewport2", Vp_Get}, {"SetViewport2", Vp_Set}, {"Clear2", Vp_Clear2}};
    vt_vp = table("IDirect3DViewport3", "QueryInterface AddRef Release Initialize GetViewport SetViewport TransformVertices LightElements "
        "SetBackground GetBackground SetBackgroundDepth GetBackgroundDepth Clear AddLight DeleteLight NextLight GetViewport2 SetViewport2 "
        "SetBackgroundDepth2 GetBackgroundDepth2 Clear2", vpm, N(vpm));
    static const ComMethod mtm[] = {{"AddRef", com_AddRef}, {"Release", Obj_Release}, {"SetMaterial", Mat_Set}, {"GetHandle", Mat_GetHandle}};
    vt_mat = table("IDirect3DMaterial3", "QueryInterface AddRef Release SetMaterial GetMaterial GetHandle", mtm, N(mtm));
    static const ComMethod ltm[] = {{"AddRef", com_AddRef}, {"Release", Obj_Release}, {"SetLight", Light_Set}};
    vt_light = table("IDirect3DLight", "QueryInterface AddRef Release Initialize SetLight GetLight", ltm, N(ltm));
    static const ComMethod clm[] = {{"AddRef", com_AddRef}, {"Release", Obj_Release}, {"SetClipList", ok3}, {"SetHWnd", ok3}};
    vt_clip = table("IDirectDrawClipper", "QueryInterface AddRef Release GetClipList GetHWnd Initialize IsClipListChanged SetClipList SetHWnd", clm, N(clm));
    static const ComMethod plm[] = {{"AddRef", com_AddRef}, {"Release", Obj_Release}, {"SetEntries", ok4}};
    vt_pal = table("IDirectDrawPalette", "QueryInterface AddRef Release GetCaps GetEntries Initialize SetEntries", plm, N(plm));
    static const ComMethod vbm[] = {{"AddRef", com_AddRef}, {"Release", VB_Release}, {"Lock", VB_Lock}, {"Unlock", ok1}, {"ProcessVertices", VB_Process}, {"GetVertexBufferDesc", VB_GetDesc},
        {"Optimize", ok3}};
    vt_vb = table("IDirect3DVertexBuffer", "QueryInterface AddRef Release Lock Unlock ProcessVertices GetVertexBufferDesc Optimize", vbm, N(vbm));
    static const Win32Export exp[] = {{"ddraw.dll!DirectDrawCreate", DirectDrawCreate}, {"ddraw.dll!DirectDrawEnumerateA", DirectDrawEnumerateA},
        {"ddraw.dll!DirectDrawEnumerateExA", DirectDrawEnumerateExA}, {0, 0}};
    win32_register(exp);
}

/* in place of the kit's own ddraw (DirectDraw 1 to 2, 8-bit screens): the first to register a name keeps it */
int (*ddraw_present_hook)(const uint8_t *, int, const uint32_t *);
void ddraw_frame_begin(void) {}
void ddraw_frame_end(void) {}
void ddraw_frame_end_discard(void) {}
void win32_init_ddraw(void) { video_init(); }
