/* SPDX-License-Identifier: GPL-3.0-or-later
 * What the kit lacks of gdi32, winmm, user32 and kernel32: pictures in memory (DIB sections, .bmp files, one text), sound
 * files read piece by piece (mmio), menus and dialogs that a full-screen game never shows, and small string calls. */
#include "win32/win32.h"
#include "host/host.h"
#include "video.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define SAYS(name, n, v) static void name(X86 *c) { RET(c, n, v); }

/* ---- gdi32: handles from 0x5000 on */
enum { G_FREE, G_BITMAP, G_DC, G_FONT };
typedef struct {
    int type;
    int w, h, bpp, pitch, top_down;                  /* a bitmap */
    uint32_t bits;
    uint32_t pal[256];                               /* as RGBQUADs */
    uint32_t sel_bmp, sel_font, fg, bg;              /* a device context */
    int size;                                        /* a font: pixels high */
} Gdi;
static Gdi *gdi[1024];
static uint32_t gdi_new(int type) {
    for (uint32_t k = 1; k < 1024; k++) if (!gdi[k]) {
        gdi[k] = calloc(1, sizeof(Gdi));
        gdi[k]->type = type;
        return 0x5000 + k;
    }
    return 0;
}
static Gdi *gdi_get(uint32_t h, int type) {
    Gdi *g = h > 0x5000 && h < 0x5400 ? gdi[h - 0x5000] : NULL;
    return g && g->type == type ? g : NULL;
}
static uint32_t bitmap_new(int w, int h, int bpp) {
    uint32_t b = gdi_new(G_BITMAP);
    Gdi *g = gdi_get(b, G_BITMAP);
    if (!g) return 0;
    g->w = w; g->h = h < 0 ? -h : h; g->top_down = h < 0; g->bpp = bpp;
    g->pitch = (w * bpp + 31) / 32 * 4;
    g->bits = x86_alloc((uint32_t)(g->pitch * g->h) + 16, 16);
    memset(M + g->bits, 0, (size_t)(g->pitch * g->h));
    return b;
}
static void CreateDIBSection(X86 *c) {               /* dc, info, use, out: bits, section, offset */
    uint32_t bi = ARG(1), out = ARG(3);
    int bpp = rd16(bi + 14);
    uint32_t b = bitmap_new((int)rd32(bi + 4), (int)rd32(bi + 8), bpp);
    Gdi *g = gdi_get(b, G_BITMAP);
    if (g && bpp <= 8) memcpy(g->pal, M + bi + rd32(bi), 4u << bpp);
    if (out) wr32(out, g ? g->bits : 0);
    RET(c, 6, b);
}
static void CreateCompatibleBitmap(X86 *c) { RET(c, 3, bitmap_new((int)ARG(1), (int)ARG(2), 32)); }
static void LoadImageA(X86 *c) {                     /* instance, name, type, w, h, flags: only a .bmp file */
    uint32_t name = ARG(1), flags = ARG(5), r = 0;
    char path[1024];
    if (name > 0xffff && flags & 0x10 && !ARG(2) && win32_host_path(gstr(name), path, sizeof path)) {
        FILE *f = fopen(path, "rb");
        uint8_t h[54 + 1024];
        size_t got = f ? fread(h, 1, sizeof h, f) : 0;
        if (got > 54 && h[0] == 'B' && h[1] == 'M') {
            uint32_t at = *(uint32_t *)(h + 10), hs = *(uint32_t *)(h + 14);
            int w = *(int *)(h + 18), n = *(int *)(h + 22), bpp = *(uint16_t *)(h + 28);
            if (w > 0 && w < 8192 && n > -8192 && n < 8192 && !*(uint32_t *)(h + 30) && (r = bitmap_new(w, n, bpp))) {
                Gdi *g = gdi_get(r, G_BITMAP);
                if (bpp <= 8 && 14 + hs + (4u << bpp) <= got) memcpy(g->pal, h + 14 + hs, 4u << bpp);
                fseek(f, (long)at, SEEK_SET);
                if (!fread(M + g->bits, 1, (size_t)(g->pitch * g->h), f)) r = 0;
            }
        }
        if (f) fclose(f);
    }
    if (!r) x86_log("[gdi] no picture for LoadImage %s\n", name > 0xffff ? gstr(name) : "(resource)");
    RET(c, 6, r);
}
static void GetObjectA(X86 *c) {                     /* object, size, out: BITMAP, or DIBSECTION if there is room */
    Gdi *g = gdi_get(ARG(0), G_BITMAP);
    uint32_t n = ARG(1), p = ARG(2);
    if (!g || !p || n < 24) { RET(c, 3, 0); return; }
    if (n > 84) n = 84;
    memset(M + p, 0, n);
    wr32(p + 4, (uint32_t)g->w); wr32(p + 8, (uint32_t)g->h); wr32(p + 12, (uint32_t)g->pitch);
    wr16(p + 16, 1); wr16(p + 18, (uint16_t)g->bpp); wr32(p + 20, g->bits);
    if (n == 84) {                                   /* BITMAPINFOHEADER, three masks, section, offset */
        wr32(p + 24, 40); wr32(p + 28, (uint32_t)g->w); wr32(p + 32, (uint32_t)g->h);
        wr16(p + 36, 1); wr16(p + 38, (uint16_t)g->bpp); wr32(p + 44, (uint32_t)(g->pitch * g->h));
        if (g->bpp <= 8) wr32(p + 56, 1u << g->bpp);
    }
    RET(c, 3, n);
}
static void GetDIBColorTable(X86 *c) {               /* dc, first, count, out */
    Gdi *d = gdi_get(ARG(0), G_DC), *g = d ? gdi_get(d->sel_bmp, G_BITMAP) : NULL;
    uint32_t a = ARG(1), n = ARG(2);
    if (!g || g->bpp > 8 || a >= 256) { RET(c, 4, 0); return; }
    if (a + n > 256) n = 256 - a;
    memcpy(M + ARG(3), g->pal + a, 4 * n);
    RET(c, 4, n);
}
static void CreateCompatibleDC(X86 *c) {
    uint32_t d = gdi_new(G_DC);
    if (d) { gdi_get(d, G_DC)->fg = 0; gdi_get(d, G_DC)->bg = 0xffffff; }
    RET(c, 1, d);
}
uint32_t gdi_paper(void) { static uint32_t d; if (!d) d = gdi_new(G_DC); return d; }       /* a surface's: see TextOutA */
static void SelectObject(X86 *c) {
    Gdi *d = gdi_get(ARG(0), G_DC);
    uint32_t o = ARG(1), was = 0x4000;
    if (d && gdi_get(o, G_BITMAP)) { was = d->sel_bmp; d->sel_bmp = o; }
    else if (d && gdi_get(o, G_FONT)) { was = d->sel_font; d->sel_font = o; }
    else if (d) { if (o == d->sel_bmp) d->sel_bmp = 0; }
    RET(c, 2, was ? was : 0x4000);
}
static void forget(X86 *c) {                         /* DeleteObject, DeleteDC */
    uint32_t h = ARG(0);
    Gdi *g = h > 0x5000 && h < 0x5400 ? gdi[h - 0x5000] : NULL;
    if (g) {
        if (g->bits) x86_free(g->bits);
        free(g);
        gdi[h - 0x5000] = NULL;
    }
    RET(c, 1, 1);
}
static void SetTextColor(X86 *c) { Gdi *d = gdi_get(ARG(0), G_DC); uint32_t v = d ? d->fg : 0; if (d) d->fg = ARG(1); RET(c, 2, v); }
static void SetBkColor(X86 *c) { Gdi *d = gdi_get(ARG(0), G_DC); uint32_t v = d ? d->bg : 0; if (d) d->bg = ARG(1); RET(c, 2, v); }
static void SetPixel(X86 *c) { RET(c, 4, ARG(3)); }
static void GetPixel(X86 *c) {
    Gdi *d = gdi_get(ARG(0), G_DC), *g = d ? gdi_get(d->sel_bmp, G_BITMAP) : NULL;
    int x = (int)ARG(1), y = (int)ARG(2);
    uint32_t v = 0xffffffffu;
    if (g && x >= 0 && y >= 0 && x < g->w && y < g->h) {
        const uint8_t *q = M + g->bits + (uint32_t)((g->top_down ? y : g->h - 1 - y) * g->pitch);
        uint32_t p = 0;
        if (g->bpp == 8) p = g->pal[q[x]];
        else if (g->bpp >= 24) memcpy(&p, q + x * g->bpp / 8, 3);
        v = (p & 255) << 16 | (p & 0xff00) | (p >> 16 & 255);
    }
    RET(c, 3, v);
}

/* Text: letters of a fixed width from a small built-in face. The game makes one font for its programmers' notes. */
static void font_new(X86 *c, int n, int h) {
    uint32_t f = gdi_new(G_FONT);
    Gdi *g = gdi_get(f, G_FONT);
    if (g) { g->size = h < 0 ? -h : h; if (!g->size) g->size = 16; }
    x86_log("[gdi] a font, %d high\n", h);
    RET(c, n, f);
}
static void CreateFontA(X86 *c) { font_new(c, 14, (int)ARG(0)); }
static void CreateFontIndirectA(X86 *c) { font_new(c, 1, (int)rd32(ARG(0))); }
static int font_size(uint32_t dc) {
    Gdi *d = gdi_get(dc, G_DC), *f = d ? gdi_get(d->sel_font, G_FONT) : NULL;
    return f ? f->size : 16;
}
static void GetTextMetricsA(X86 *c) {
    int s = font_size(ARG(0));
    uint32_t p = ARG(1);
    memset(M + p, 0, 56);
    wr32(p, (uint32_t)s); wr32(p + 4, (uint32_t)(s * 4 / 5)); wr32(p + 8, (uint32_t)(s - s * 4 / 5));
    wr32(p + 20, (uint32_t)(s / 2)); wr32(p + 24, (uint32_t)(s / 2)); wr32(p + 28, 400);
    RET(c, 2, 1);
}
static void GetTextExtentPoint32A(X86 *c) {
    int s = font_size(ARG(0));
    wr32(ARG(3), ARG(2) * (uint32_t)(s / 2)); wr32(ARG(3) + 4, (uint32_t)s);
    RET(c, 4, 1);
}
static void text_out(uint32_t dc, uint32_t s, uint32_t n) {
    (void)dc;
    static int said;
    if (said++ < 40) x86_log("[gdi] text: %.*s\n", (int)n, gstr(s));
}
static void TextOutA(X86 *c) { text_out(ARG(0), ARG(3), ARG(4)); RET(c, 5, 1); }
static void ExtTextOutA(X86 *c) { text_out(ARG(0), ARG(5), ARG(6)); RET(c, 8, 1); }
static void GetSystemPaletteEntries(X86 *c) {
    if (ARG(3)) memset(M + ARG(3), 0, 4 * ARG(2));
    RET(c, 4, ARG(2));
}
SAYS(BitBlt, 9, 1) SAYS(CreateDIBitmap, 6, 0) SAYS(SetBkMode, 2, 1) SAYS(SetDIBits, 7, 0)

/* ---- winmm: RIFF files */
enum { IO_RIFF = 0x46464952, IO_LIST = 0x5453494c, IO_NOTFOUND = 265, IO_BAD = 257, IO_BUF = 20, IO_PBUF = 24, IO_NEXT = 28,
       IO_ENDREAD = 32, IO_ENDWRITE = 36, IO_BUFOFF = 40, IO_DISKOFF = 44, IO_SIZE = 72 };
typedef struct { FILE *f; uint32_t buf, cap, next, end; long at, size; } Mmio;      /* at: the file offset of the buffer */
static Mmio io[64];
static Mmio *io_get(uint32_t h) { return h > 0x6000 && h <= 0x6040 && io[h - 0x6001].f ? &io[h - 0x6001] : NULL; }
static long io_tell(const Mmio *m) { return m->at + (long)m->next; }
static void io_seek(Mmio *m, long to) {
    if (to < 0) to = 0;
    if (to > m->size) to = m->size;
    if (to >= m->at && to <= m->at + (long)m->end) { m->next = (uint32_t)(to - m->at); return; }
    m->at = to; m->next = m->end = 0;
}
static void io_fill(Mmio *m) {                       /* the next buffer's worth, from where the reading is */
    m->at = io_tell(m);
    m->next = 0;
    fseek(m->f, m->at, SEEK_SET);
    m->end = (uint32_t)fread(M + m->buf, 1, m->cap, m->f);
}
static uint32_t io_read(Mmio *m, void *to, uint32_t n) {
    uint32_t got = 0;
    while (got < n) {
        if (m->next == m->end) { io_fill(m); if (!m->end) break; }
        uint32_t k = m->end - m->next < n - got ? m->end - m->next : n - got;
        memcpy((uint8_t *)to + got, M + m->buf + m->next, k);
        m->next += k; got += k;
    }
    return got;
}
static void mmioOpenA(X86 *c) {                      /* name, info, flags */
    uint32_t name = ARG(0), r = 0;
    char path[1024];
    if (name && !(ARG(2) & 0x1003) && win32_host_path(gstr(name), path, sizeof path)) {
        FILE *f = fopen(path, "rb");
        for (uint32_t k = 0; f && k < 64; k++) if (!io[k].f) {
            Mmio *m = &io[k];
            memset(m, 0, sizeof *m);
            m->f = f; m->cap = 32768; m->buf = x86_alloc(m->cap, 16);
            fseek(f, 0, SEEK_END); m->size = ftell(f);
            r = 0x6001 + k;
            break;
        }
        if (f && !r) fclose(f);
    }
    TRACE("mmioOpenA %s -> %x", name ? gstr(name) : "", r);
    if (!r) x86_log("[mmio] not opened: %s\n", name ? gstr(name) : "(memory)");
    RET(c, 3, r);
}
static void mmioClose(X86 *c) {
    Mmio *m = io_get(ARG(0));
    if (m) { fclose(m->f); x86_free(m->buf); m->f = NULL; }
    RET(c, 2, m ? 0 : 5);
}
static void mmioRead(X86 *c) {
    Mmio *m = io_get(ARG(0));
    RET(c, 3, m ? io_read(m, M + ARG(1), ARG(2)) : 0xffffffffu);
}
static void mmioSeek(X86 *c) {
    Mmio *m = io_get(ARG(0));
    if (!m) { RET(c, 3, 0xffffffffu); return; }
    long by = (int32_t)ARG(1);
    io_seek(m, ARG(2) == 0 ? by : ARG(2) == 1 ? io_tell(m) + by : m->size + by);
    RET(c, 3, (uint32_t)io_tell(m));
}
static void mmioDescend(X86 *c) {                    /* file, chunk, parent, flags */
    Mmio *m = io_get(ARG(0));
    uint32_t ck = ARG(1), parent = ARG(2), how = ARG(3), want = rd32(ck), form = rd32(ck + 8), r = IO_NOTFOUND;
    if (!m) { RET(c, 4, 5); return; }
    if (how & 0x20) want = IO_RIFF; else if (how & 0x40) want = IO_LIST;
    long end = parent ? (long)rd32(parent + 12) + (long)rd32(parent + 4) : m->size;
    while (io_tell(m) + 8 <= end) {
        uint32_t h[3] = { 0, 0, 0 };
        long at = io_tell(m);
        if (io_read(m, h, 8) != 8) break;
        int list = h[0] == IO_RIFF || h[0] == IO_LIST;
        if (list) io_read(m, h + 2, 4);
        if (!(how & 0x70) || (h[0] == want && (!(how & 0x60) || h[2] == form))) {
            wr32(ck, h[0]); wr32(ck + 4, h[1]); wr32(ck + 8, h[2]); wr32(ck + 12, (uint32_t)at + 8); wr32(ck + 16, 0);
            r = 0;
            break;
        }
        io_seek(m, at + 8 + (long)h[1] + (long)(h[1] & 1));
        if (io_tell(m) <= at) break;
    }
    RET(c, 4, r);
}
static void mmioAscend(X86 *c) {
    Mmio *m = io_get(ARG(0));
    uint32_t ck = ARG(1);
    if (m) io_seek(m, (long)rd32(ck + 12) + (long)rd32(ck + 4) + (long)(rd32(ck + 4) & 1));
    RET(c, 3, m ? 0 : 5);
}
static void io_tell_game(const Mmio *m, uint32_t p) {
    wr32(p + IO_BUF, m->cap); wr32(p + IO_PBUF, m->buf); wr32(p + IO_NEXT, m->buf + m->next); wr32(p + IO_ENDREAD, m->buf + m->end);
    wr32(p + IO_ENDWRITE, m->buf + m->cap); wr32(p + IO_BUFOFF, (uint32_t)m->at); wr32(p + IO_DISKOFF, (uint32_t)(m->at + (long)m->end));
}
static void mmioGetInfo(X86 *c) {
    Mmio *m = io_get(ARG(0));
    if (m) { memset(M + ARG(1), 0, IO_SIZE); io_tell_game(m, ARG(1)); }
    RET(c, 3, m ? 0 : 5);
}
static void mmioSetInfo(X86 *c) {
    Mmio *m = io_get(ARG(0));
    if (m) { uint32_t n = rd32(ARG(1) + IO_NEXT) - m->buf; if (n <= m->end) m->next = n; }
    RET(c, 3, m ? 0 : 5);
}
static void mmioAdvance(X86 *c) {                    /* the game took what was in the buffer: the next */
    Mmio *m = io_get(ARG(0));
    uint32_t p = ARG(1);
    if (m) {
        if (p) { uint32_t n = rd32(p + IO_NEXT) - m->buf; if (n <= m->end) m->next = n; }
        io_fill(m);
        if (p) io_tell_game(m, p);
    }
    RET(c, 3, m ? 0 : 5);
}
SAYS(mmioCreateChunk, 3, 261) SAYS(mmioWrite, 3, 0xffffffffu)

/* ---- user32, kernel32: small things */
SAYS(AppendMenuA, 4, 1) SAYS(DrawMenuBar, 1, 1) SAYS(EndDialog, 2, 1) SAYS(GetMenu, 1, 0) SAYS(GetMenuItemCount, 1, 0)
SAYS(InvalidateRect, 3, 1) SAYS(RedrawWindow, 4, 1) SAYS(LoadAcceleratorsA, 2, 0) SAYS(TranslateAcceleratorA, 3, 0)
SAYS(SendDlgItemMessageA, 5, 0) SAYS(SetWindowTextA, 2, 1) SAYS(GetDC, 1, 0x4dc)
SAYS(DeviceIoControl, 8, 0) SAYS(IsBadPtr, 2, 0)
static void DialogBoxParamA(X86 *c) { x86_log("[user32] a dialog was asked for\n"); RET(c, 5, 0xffffffffu); }
static void SetRect(X86 *c) { for (uint32_t k = 0; k < 4; k++) wr32(ARG(0) + 4 * k, ARG(1 + k)); RET(c, 5, 1); }
static void GlobalHandle(X86 *c) { RET(c, 1, ARG(0)); }
static void MulDiv(X86 *c) {
    int64_t a = (int32_t)ARG(0), b = (int32_t)ARG(1), d = (int32_t)ARG(2), p = a * b;
    RET(c, 3, d ? (uint32_t)(int32_t)((p + ((p < 0) == (d < 0) ? d / 2 : -(d / 2))) / d) : 0xffffffffu);
}
static void lstrlenA(X86 *c) { RET(c, 1, ARG(0) ? (uint32_t)strlen(gstr(ARG(0))) : 0); }
static void lstrcpyA(X86 *c) { uint32_t d = ARG(0); memmove(M + d, M + ARG(1), strlen(gstr(ARG(1))) + 1); RET(c, 2, d); }
static void lstrcatA(X86 *c) { uint32_t d = ARG(0); strcat(gstr(d), gstr(ARG(1))); RET(c, 2, d); }
static void lstrcmpA(X86 *c) { RET(c, 2, (uint32_t)strcmp(gstr(ARG(0)), gstr(ARG(1)))); }
static void lstrcmpiA(X86 *c) { RET(c, 2, (uint32_t)strcasecmp(gstr(ARG(0)), gstr(ARG(1)))); }

/* ---- dsound: the one device */
static void DirectSoundEnumerateA(X86 *c) {
    uint32_t n = gstrdup("Primary Sound Driver"), a[4] = { 0, n, n + 20, ARG(1) };
    x86_callback(c, ARG(0), 4, a);
    RET(c, 2, 0);
}

#define E(dll, f) {dll "!" #f, f}
static const Win32Export list[] = {
    E("gdi32.dll", BitBlt), E("gdi32.dll", CreateCompatibleBitmap), E("gdi32.dll", CreateCompatibleDC), E("gdi32.dll", CreateDIBSection),
    E("gdi32.dll", CreateDIBitmap), E("gdi32.dll", CreateFontA), E("gdi32.dll", CreateFontIndirectA), {"gdi32.dll!DeleteDC", forget},
    {"gdi32.dll!DeleteObject", forget}, E("gdi32.dll", ExtTextOutA), E("gdi32.dll", GetDIBColorTable), E("gdi32.dll", GetObjectA),
    E("gdi32.dll", GetPixel), E("gdi32.dll", GetSystemPaletteEntries), E("gdi32.dll", GetTextExtentPoint32A),
    {"gdi32.dll!GetTextExtentPointA", GetTextExtentPoint32A}, E("gdi32.dll", GetTextMetricsA), E("gdi32.dll", SelectObject),
    E("gdi32.dll", SetBkColor), E("gdi32.dll", SetBkMode), E("gdi32.dll", SetDIBits), E("gdi32.dll", SetPixel), E("gdi32.dll", SetTextColor),
    E("gdi32.dll", TextOutA),
    E("winmm.dll", mmioAdvance), E("winmm.dll", mmioAscend), E("winmm.dll", mmioClose), E("winmm.dll", mmioCreateChunk),
    E("winmm.dll", mmioDescend), E("winmm.dll", mmioGetInfo), E("winmm.dll", mmioOpenA), E("winmm.dll", mmioRead), E("winmm.dll", mmioSeek),
    E("winmm.dll", mmioSetInfo), E("winmm.dll", mmioWrite),
    E("user32.dll", AppendMenuA), E("user32.dll", DrawMenuBar), E("user32.dll", EndDialog), E("user32.dll", GetMenu),
    E("user32.dll", GetMenuItemCount), E("user32.dll", InvalidateRect), E("user32.dll", RedrawWindow), E("user32.dll", LoadAcceleratorsA),
    E("user32.dll", TranslateAcceleratorA), E("user32.dll", SendDlgItemMessageA), E("user32.dll", SetWindowTextA), E("user32.dll", GetDC),
    E("user32.dll", DialogBoxParamA), {"user32.dll!DialogBoxIndirectParamA", DialogBoxParamA}, E("user32.dll", LoadImageA), E("user32.dll", SetRect),
    E("kernel32.dll", DeviceIoControl), E("kernel32.dll", GlobalHandle), E("kernel32.dll", MulDiv), E("kernel32.dll", lstrlenA),
    E("kernel32.dll", lstrcpyA), E("kernel32.dll", lstrcatA), E("kernel32.dll", lstrcmpA), E("kernel32.dll", lstrcmpiA),
    {"kernel32.dll!IsBadReadPtr", IsBadPtr}, {"kernel32.dll!IsBadWritePtr", IsBadPtr},
    {"dsound.dll!#2", DirectSoundEnumerateA}, {0, 0}};
void gdi_init(void) { win32_register(list); }
