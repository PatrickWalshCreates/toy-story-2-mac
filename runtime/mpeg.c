/* SPDX-License-Identifier: GPL-3.0-or-later
 * MPEG-1 films, written from the standard (ISO/IEC 11172-1, -2 and -3): the system stream, I, P and B pictures, and
 * layer II sound. The film is read whole; its two streams are taken apart at the start. */
#include "mpeg.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { const uint8_t *p; size_t n, bit; } Bits;
static uint32_t peek(const Bits *b, int n) {                /* n <= 24; zeros after the end */
    size_t k = b->bit >> 3;
    uint32_t v = 0;
    for (size_t j = 0; j < 4; j++) v = v << 8 | (k + j < b->n ? b->p[k + j] : 0);
    return v << (b->bit & 7) >> (32 - n);
}
static uint32_t bits(Bits *b, int n) {
    if (!n) return 0;
    uint32_t v = peek(b, n);
    b->bit += (size_t)n;
    return v;
}

/* ---- codes of varying length: written as in the standard's tables, unfolded to one look-up of up to 16 bits */
typedef struct { const char *code; int v; } Code;
typedef struct { int16_t v; uint8_t len; } Look;
static Look look_mba[1 << 11], look_type[4][1 << 6], look_cbp[1 << 9], look_mv[1 << 10], look_dc[2][1 << 8], look_coef[1 << 16];
#define ESCAPE 0x7fff
#define END 0x7ffe
static const Code mba[] = {{"1", 1}, {"011", 2}, {"010", 3}, {"0011", 4}, {"0010", 5}, {"00011", 6}, {"00010", 7}, {"0000111", 8}, {"0000110", 9},
    {"00001011", 10}, {"00001010", 11}, {"00001001", 12}, {"00001000", 13}, {"00000111", 14}, {"00000110", 15}, {"0000010111", 16},
    {"0000010110", 17}, {"0000010101", 18}, {"0000010100", 19}, {"0000010011", 20}, {"0000010010", 21}, {"00000100011", 22},
    {"00000100010", 23}, {"00000100001", 24}, {"00000100000", 25}, {"00000011111", 26}, {"00000011110", 27}, {"00000011101", 28},
    {"00000011100", 29}, {"00000011011", 30}, {"00000011010", 31}, {"00000011001", 32}, {"00000011000", 33}, {"00000001000", 34},
    {"00000001111", 35}, {0, 0}};
enum { INTRA = 1, CODED = 2, BACK = 4, FORW = 8, QUANT = 16 };
static const Code type_i[] = {{"1", INTRA}, {"01", INTRA | QUANT}, {0, 0}};
static const Code type_p[] = {{"1", FORW | CODED}, {"01", CODED}, {"001", FORW}, {"00011", INTRA}, {"00010", FORW | CODED | QUANT},
    {"00001", CODED | QUANT}, {"000001", INTRA | QUANT}, {0, 0}};
static const Code type_b[] = {{"10", FORW | BACK}, {"11", FORW | BACK | CODED}, {"010", BACK}, {"011", BACK | CODED}, {"0010", FORW},
    {"0011", FORW | CODED}, {"00011", INTRA}, {"00010", FORW | BACK | CODED | QUANT}, {"000011", FORW | CODED | QUANT},
    {"000010", BACK | CODED | QUANT}, {"000001", INTRA | QUANT}, {0, 0}};
static const Code cbp[] = {{"111", 60}, {"1101", 4}, {"1100", 8}, {"1011", 16}, {"1010", 32}, {"10011", 12}, {"10010", 48}, {"10001", 20},
    {"10000", 40}, {"01111", 28}, {"01110", 44}, {"01101", 52}, {"01100", 56}, {"01011", 1}, {"01010", 61}, {"01001", 2}, {"01000", 62},
    {"001111", 24}, {"001110", 36}, {"001101", 3}, {"001100", 63}, {"0010111", 5}, {"0010110", 9}, {"0010101", 17}, {"0010100", 33},
    {"0010011", 6}, {"0010010", 10}, {"0010001", 18}, {"0010000", 34}, {"00011111", 7}, {"00011110", 11}, {"00011101", 19},
    {"00011100", 35}, {"00011011", 13}, {"00011010", 49}, {"00011001", 21}, {"00011000", 41}, {"00010111", 14}, {"00010110", 50},
    {"00010101", 22}, {"00010100", 42}, {"00010011", 15}, {"00010010", 51}, {"00010001", 23}, {"00010000", 43}, {"00001111", 25},
    {"00001110", 37}, {"00001101", 26}, {"00001100", 38}, {"00001011", 29}, {"00001010", 45}, {"00001001", 53}, {"00001000", 57},
    {"00000111", 30}, {"00000110", 46}, {"00000101", 54}, {"00000100", 58}, {"000000111", 31}, {"000000110", 47}, {"000000101", 55},
    {"000000100", 59}, {"000000011", 27}, {"000000010", 39}, {0, 0}};
static const Code mv[] = {{"1", 0}, {"01", 1}, {"001", 2}, {"0001", 3}, {"000011", 4}, {"0000101", 5}, {"0000100", 6}, {"0000011", 7},
    {"000001011", 8}, {"000001010", 9}, {"000001001", 10}, {"0000010001", 11}, {"0000010000", 12}, {"0000001111", 13}, {"0000001110", 14},
    {"0000001101", 15}, {"0000001100", 16}, {0, 0}};
static const Code dc_y[] = {{"100", 0}, {"00", 1}, {"01", 2}, {"101", 3}, {"110", 4}, {"1110", 5}, {"11110", 6}, {"111110", 7}, {"1111110", 8}, {0, 0}};
static const Code dc_c[] = {{"00", 0}, {"01", 1}, {"10", 2}, {"110", 3}, {"1110", 4}, {"11110", 5}, {"111110", 6}, {"1111110", 7}, {"11111110", 8}, {0, 0}};
#define R(run, level) ((run) << 8 | (level))
static const Code coef[] = {{"10", END}, {"000001", ESCAPE}, {"11", R(0, 1)}, {"011", R(1, 1)}, {"0100", R(0, 2)}, {"0101", R(2, 1)}, {"00101", R(0, 3)},
    {"00111", R(3, 1)}, {"00110", R(4, 1)}, {"000110", R(1, 2)}, {"000111", R(5, 1)}, {"000101", R(6, 1)}, {"000100", R(7, 1)}, {"0000110", R(0, 4)},
    {"0000100", R(2, 2)}, {"0000111", R(8, 1)}, {"0000101", R(9, 1)}, {"00100110", R(0, 5)}, {"00100001", R(0, 6)}, {"00100101", R(1, 3)},
    {"00100100", R(3, 2)}, {"00100111", R(10, 1)}, {"00100011", R(11, 1)}, {"00100010", R(12, 1)}, {"00100000", R(13, 1)}, {"0000001010", R(0, 7)},
    {"0000001100", R(1, 4)}, {"0000001011", R(2, 3)}, {"0000001111", R(4, 2)}, {"0000001001", R(5, 2)}, {"0000001110", R(14, 1)},
    {"0000001101", R(15, 1)}, {"0000001000", R(16, 1)}, {"000000011101", R(0, 8)}, {"000000011000", R(0, 9)}, {"000000010011", R(0, 10)},
    {"000000010000", R(0, 11)}, {"000000011011", R(1, 5)}, {"000000010100", R(2, 4)}, {"000000011100", R(3, 3)}, {"000000010010", R(4, 3)},
    {"000000011110", R(6, 2)}, {"000000010101", R(7, 2)}, {"000000010001", R(8, 2)}, {"000000011111", R(17, 1)}, {"000000011010", R(18, 1)},
    {"000000011001", R(19, 1)}, {"000000010111", R(20, 1)}, {"000000010110", R(21, 1)}, {"0000000011010", R(0, 12)}, {"0000000011001", R(0, 13)},
    {"0000000011000", R(0, 14)}, {"0000000010111", R(0, 15)}, {"0000000010110", R(1, 6)}, {"0000000010101", R(1, 7)}, {"0000000010100", R(2, 5)},
    {"0000000010011", R(3, 4)}, {"0000000010010", R(5, 3)}, {"0000000010001", R(9, 2)}, {"0000000010000", R(10, 2)}, {"0000000011111", R(22, 1)},
    {"0000000011110", R(23, 1)}, {"0000000011101", R(24, 1)}, {"0000000011100", R(25, 1)}, {"0000000011011", R(26, 1)}, {"00000000011111", R(0, 16)},
    {"00000000011110", R(0, 17)}, {"00000000011101", R(0, 18)}, {"00000000011100", R(0, 19)}, {"00000000011011", R(0, 20)}, {"00000000011010", R(0, 21)},
    {"00000000011001", R(0, 22)}, {"00000000011000", R(0, 23)}, {"00000000010111", R(0, 24)}, {"00000000010110", R(0, 25)}, {"00000000010101", R(0, 26)},
    {"00000000010100", R(0, 27)}, {"00000000010011", R(0, 28)}, {"00000000010010", R(0, 29)}, {"00000000010001", R(0, 30)}, {"00000000010000", R(0, 31)},
    {"000000000011000", R(0, 32)}, {"000000000010111", R(0, 33)}, {"000000000010110", R(0, 34)}, {"000000000010101", R(0, 35)},
    {"000000000010100", R(0, 36)}, {"000000000010011", R(0, 37)}, {"000000000010010", R(0, 38)}, {"000000000010001", R(0, 39)},
    {"000000000010000", R(0, 40)}, {"000000000011111", R(1, 8)}, {"000000000011110", R(1, 9)}, {"000000000011101", R(1, 10)},
    {"000000000011100", R(1, 11)}, {"000000000011011", R(1, 12)}, {"000000000011010", R(1, 13)}, {"000000000011001", R(1, 14)},
    {"0000000000010011", R(1, 15)}, {"0000000000010010", R(1, 16)}, {"0000000000010001", R(1, 17)}, {"0000000000010000", R(1, 18)},
    {"0000000000010100", R(6, 3)}, {"0000000000011010", R(11, 2)}, {"0000000000011001", R(12, 2)}, {"0000000000011000", R(13, 2)},
    {"0000000000010111", R(14, 2)}, {"0000000000010110", R(15, 2)}, {"0000000000010101", R(16, 2)}, {"0000000000011111", R(27, 1)},
    {"0000000000011110", R(28, 1)}, {"0000000000011101", R(29, 1)}, {"0000000000011100", R(30, 1)}, {"0000000000011011", R(31, 1)}, {0, 0}};
static int unfold(Look *t, int n, const Code *c) {          /* the number of codes that clash: none */
    int bad = 0;
    for (; c->code; c++) {
        int len = (int)strlen(c->code), v = 0;
        for (int k = 0; k < len; k++) v = v << 1 | (c->code[k] - '0');
        for (int k = v << (n - len); k < (v + 1) << (n - len); k++) {
            bad += t[k].len != 0;
            t[k] = (Look){(int16_t)c->v, (uint8_t)len};
        }
    }
    return bad;
}
static int code(Bits *b, const Look *t, int n) {            /* -1: no such code */
    Look k = t[peek(b, n)];
    if (!k.len) return -1;
    b->bit += k.len;
    return k.v;
}

static const uint8_t zigzag[64] = {0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
static const uint8_t intra_matrix[64] = {8, 16, 19, 22, 26, 27, 29, 34, 16, 16, 22, 24, 27, 29, 34, 37, 19, 22, 26, 27, 29, 34, 34, 38,
    22, 22, 26, 27, 29, 34, 37, 40, 22, 26, 27, 29, 32, 35, 40, 48, 26, 27, 29, 32, 35, 40, 48, 58, 26, 27, 29, 34, 38, 46, 56, 69,
    27, 29, 35, 38, 46, 56, 69, 83};

/* ---- sound tables */
static const int32_t window[257] = {0, -1, -1, -1, -1, -1, -1, -2, -2, -2, -2, -3, -3, -4, -4, -5, -5, -6, -7, -7, -8, -9, -10, -11, -13, -14, -16, -17, -19,
    -21, -24, -26, -29, -31, -35, -38, -41, -45, -49, -53, -58, -63, -68, -73, -79, -85, -91, -97, -104, -111, -117, -125, -132, -139, -147,
    -154, -161, -169, -176, -183, -190, -196, -202, -208, 213, 218, 222, 225, 227, 228, 228, 227, 224, 221, 215, 208, 200, 189, 177, 163, 146,
    127, 106, 83, 57, 29, -2, -36, -72, -111, -153, -197, -244, -294, -347, -401, -459, -519, -581, -645, -711, -779, -848, -919, -991, -1064,
    -1137, -1210, -1283, -1356, -1428, -1498, -1567, -1634, -1698, -1759, -1817, -1870, -1919, -1962, -2001, -2032, -2057, -2075, -2085, -2087,
    -2080, -2063, 2037, 2000, 1952, 1893, 1822, 1739, 1644, 1535, 1414, 1280, 1131, 970, 794, 605, 402, 185, -45, -288, -545, -814, -1095,
    -1388, -1692, -2006, -2330, -2663, -3004, -3351, -3705, -4063, -4425, -4788, -5153, -5517, -5879, -6237, -6589, -6935, -7271, -7597, -7910,
    -8209, -8491, -8755, -8998, -9219, -9416, -9585, -9727, -9838, -9916, -9959, -9966, -9935, -9863, -9750, -9592, -9389, -9139, -8840, -8492,
    -8092, -7640, -7134, 6574, 5959, 5288, 4561, 3776, 2935, 2037, 1082, 70, -998, -2122, -3300, -4533, -5818, -7154, -8540, -9975, -11455,
    -12980, -14548, -16155, -17799, -19478, -21189, -22929, -24694, -26482, -28289, -30112, -31947, -33791, -35640, -37489, -39336, -41176,
    -43006, -44821, -46617, -48390, -50137, -51853, -53534, -55178, -56778, -58333, -59838, -61289, -62684, -64019, -65290, -66494, -67629,
    -68692, -69679, -70590, -71420, -72169, -72835, -73415, -73908, -74313, -74630, -74856, -74992, 75038};
static float win[512], turn[64][32], scale[64], cosines[8][8];
static const int rates[15] = {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384};
/* the kinds of samples by their number of steps */
static const int lots_a[16] = {0, 3, 7, 15, 31, 63, 127, 255, 511, 1023, 2047, 4095, 8191, 16383, 32767, 65535};
static const int lots_b[16] = {0, 3, 5, 7, 9, 15, 31, 63, 127, 255, 511, 1023, 2047, 4095, 8191, 65535};
static const int lots_c[8] = {0, 3, 5, 7, 9, 15, 31, 65535};
static const int lots_d[4] = {0, 3, 5, 65535};
static const int few_a[16] = {0, 3, 5, 9, 15, 31, 63, 127, 255, 511, 1023, 2047, 4095, 8191, 16383, 32767};
static const int few_b[8] = {0, 3, 5, 9, 15, 31, 63, 127};

int mpeg_tables_bad;                                        /* tests: must be 0 */
static void tables(void) {
    mpeg_tables_bad = unfold(look_mba, 11, mba) + unfold(look_type[1], 6, type_i) + unfold(look_type[2], 6, type_p) + unfold(look_type[3], 6, type_b)
        + unfold(look_cbp, 9, cbp) + unfold(look_mv, 10, mv) + unfold(look_dc[0], 8, dc_y) + unfold(look_dc[1], 8, dc_c) + unfold(look_coef, 16, coef);
    for (int i = 0; i < 512; i++) win[i] = (float)(i <= 256 ? window[i] : (i & 63) ? -window[512 - i] : window[512 - i]) / 65536.0f;
    for (int i = 0; i < 64; i++) for (int k = 0; k < 32; k++) turn[i][k] = (float)cos((16 + i) * (2 * k + 1) * M_PI / 64);
    for (int i = 0; i < 64; i++) scale[i] = (float)pow(2, 1 - i / 3.0);
    for (int x = 0; x < 8; x++) for (int u = 0; u < 8; u++) cosines[x][u] = (float)(cos((2 * x + 1) * u * M_PI / 16) * (u ? 0.5 : sqrt(0.125)));
}

/* ---- the film */
typedef struct { uint8_t *y, *c[2]; double due; } Pic;
struct Mpeg {
    uint8_t *video, *sound;
    size_t nvideo, nsound;
    double video_start, sound_start;
    /* video */
    Bits b;
    int w, h, mw, mh;                                       /* mw, mh: in macroblocks */
    double fps;
    uint8_t qi[64], qn[64];
    Pic pic[3];
    int past, next, shown;                                  /* which picture is which; next: waits to be shown */
    int waiting, frame;
    int type, full[2], fbits[2];
    int mvp[2][2], dc[3], q;
    uint32_t *rgba;
    /* sound */
    size_t at;
    int rate, vpos;
    float v[2][1024];
};

static void take(uint8_t **to, size_t *n, size_t *cap, const uint8_t *p, size_t len) {
    if (*n + len > *cap) { *cap = (*n + len) * 2; *to = realloc(*to, *cap); }
    memcpy(*to + *n, p, len);
    *n += len;
}
static int sequence(Mpeg *m) {                              /* after its start code */
    static const double rate[16] = {0, 24000 / 1001.0, 24, 25, 30000 / 1001.0, 30, 50, 60000 / 1001.0, 60};
    int w = (int)bits(&m->b, 12), h = (int)bits(&m->b, 12);
    bits(&m->b, 4);
    double fps = rate[bits(&m->b, 4)];
    bits(&m->b, 18); bits(&m->b, 1); bits(&m->b, 10); bits(&m->b, 1);
    if (bits(&m->b, 1)) for (int k = 0; k < 64; k++) m->qi[zigzag[k]] = (uint8_t)bits(&m->b, 8);
    else memcpy(m->qi, intra_matrix, 64);
    if (bits(&m->b, 1)) for (int k = 0; k < 64; k++) m->qn[zigzag[k]] = (uint8_t)bits(&m->b, 8);
    else memset(m->qn, 16, 64);
    if (m->w) return m->w == w && m->h == h;
    if (!w || !h || !fps) return 0;
    m->w = w; m->h = h; m->fps = fps;
    m->mw = (w + 15) / 16; m->mh = (h + 15) / 16;
    size_t n = (size_t)(m->mw * m->mh);
    for (int k = 0; k < 3; k++) {
        m->pic[k].y = calloc(n, 384);
        m->pic[k].c[0] = m->pic[k].y + 256 * n;
        m->pic[k].c[1] = m->pic[k].c[0] + 64 * n;
        memset(m->pic[k].c[0], 128, 128 * n);
    }
    m->rgba = malloc((size_t)(w * h) * 4);
    return 1;
}
static int start_code(Bits *b) {                            /* goes past the next one: its number, or -1 */
    size_t k = (b->bit + 7) >> 3;
    for (; k + 4 <= b->n; k++) if (!b->p[k] && !b->p[k + 1] && b->p[k + 2] == 1) { b->bit = 8 * (k + 4); return b->p[k + 3]; }
    b->bit = 8 * b->n;
    return -1;
}

Mpeg *mpeg_open(const char *path) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, tables);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    rewind(f);
    uint8_t *p = malloc((size_t)size + 1);
    size_t n = fread(p, 1, (size_t)size, f), cv = 0, cs = 0;
    fclose(f);
    Mpeg *m = calloc(1, sizeof *m);
    m->video_start = m->sound_start = -1;
    for (size_t k = 0; k + 6 <= n;) {
        if (p[k] || p[k + 1] || p[k + 2] != 1) { k++; continue; }
        int id = p[k + 3];
        if (id == 0xba) { k += 12; continue; }
        if (id < 0xbb) { k += 4; continue; }
        size_t len = (size_t)p[k + 4] << 8 | p[k + 5], q = k + 6, end = q + len < n ? q + len : n;
        k = end;
        int sound = id == 0xc0;
        if (!sound && id != 0xe0) continue;
        while (q < end && p[q] == 0xff) q++;
        if (q < end && p[q] >> 6 == 1) q += 2;
        if (q >= end) continue;
        double *first = sound ? &m->sound_start : &m->video_start;
        int has = p[q] >> 4;
        if ((has == 2 || has == 3) && q + 5 <= end) {
            if (*first < 0) *first = (double)((uint64_t)(p[q] >> 1 & 7) << 30 | (uint64_t)p[q + 1] << 22 | (uint64_t)(p[q + 2] >> 1) << 15
                | (uint64_t)p[q + 3] << 7 | p[q + 4] >> 1) / 90000.0;
            q += has == 2 ? 5 : 10;
        } else q++;
        if (q >= end) continue;
        if (sound) take(&m->sound, &m->nsound, &cs, p + q, end - q);
        else take(&m->video, &m->nvideo, &cv, p + q, end - q);
    }
    free(p);
    if (m->video_start < 0) m->video_start = 0;
    if (m->sound_start < 0) m->sound_start = m->video_start;
    m->b = (Bits){m->video, m->nvideo, 0};
    int c;
    while ((c = start_code(&m->b)) >= 0 && c != 0xb3) {}
    if (c < 0 || !sequence(m)) { mpeg_close(m); return NULL; }
    mpeg_rewind(m);
    if (m->nsound > 4) {
        static const int hz[4] = {44100, 48000, 32000, 0};
        for (size_t k = 0; k + 4 < m->nsound; k++) if (m->sound[k] == 0xff && (m->sound[k + 1] & 0xfe) == 0xfc) { m->rate = hz[m->sound[k + 2] >> 2 & 3]; break; }
    }
    return m;
}
void mpeg_close(Mpeg *m) {
    if (!m) return;
    for (int k = 0; k < 3; k++) free(m->pic[k].y);
    free(m->video); free(m->sound); free(m->rgba); free(m);
}
void mpeg_info(const Mpeg *m, int *w, int *h, double *fps, int *rate) { *w = m->w; *h = m->h; *fps = m->fps; *rate = m->rate; }
double mpeg_sound_start(const Mpeg *m) { return m->sound_start - m->video_start; }
void mpeg_rewind(Mpeg *m) {
    m->b.bit = 0;
    m->past = 0; m->next = 1; m->waiting = 0; m->frame = 0;
    m->at = 0; m->vpos = 0;
    memset(m->v, 0, sizeof m->v);
}

/* ---- pictures */
static void transform(const int in[64], int only_dc, uint8_t *to, int pitch, int add) {
    float t[64], o[64];
    if (only_dc) { for (int k = 0; k < 64; k++) o[k] = (float)in[0] / 8; }
    else {
        for (int v = 0; v < 8; v++) for (int x = 0; x < 8; x++) {
            float s = 0;
            for (int u = 0; u < 8; u++) s += (float)in[8 * v + u] * cosines[x][u];
            t[8 * v + x] = s;
        }
        for (int x = 0; x < 8; x++) for (int y = 0; y < 8; y++) {
            float s = 0;
            for (int v = 0; v < 8; v++) s += t[8 * v + x] * cosines[y][v];
            o[8 * y + x] = s;
        }
    }
    for (int y = 0; y < 8; y++, to += pitch) for (int x = 0; x < 8; x++) {
        int v = (int)lrintf(o[8 * y + x]) + (add ? to[x] : 0);
        to[x] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
    }
}
static int block(Mpeg *m, int n, int intra, uint8_t *to, int pitch) {
    int d[64] = {0}, k = -1, last = 0;
    Bits *b = &m->b;
    if (intra) {
        int c = n < 4 ? 0 : n - 3, len = code(b, look_dc[c > 0], 8);
        if (len < 0) return 0;
        if (len) {
            int v = (int)bits(b, len);
            m->dc[c] += v >> (len - 1) ? v : v - (1 << len) + 1;
        }
        d[0] = m->dc[c] * 8;
        k = 0;
    }
    for (int first = !intra;; first = 0) {
        int run, level;
        if (first && peek(b, 1)) { b->bit++; run = 0; level = 1; if (bits(b, 1)) level = -1; }
        else {
            int v = code(b, look_coef, 16);
            if (v < 0) return 0;
            if (v == END) break;
            if (v == ESCAPE) {
                run = (int)bits(b, 6);
                level = (int)(int8_t)bits(b, 8);
                if (!level) level = (int)bits(b, 8);
                else if (level == -128) level = (int)bits(b, 8) - 256;
            } else { run = v >> 8; level = v & 255; if (bits(b, 1)) level = -level; }
        }
        if ((k += run + 1) > 63) return 0;
        int z = zigzag[k], v = intra ? 2 * level * m->q * m->qi[z] / 16 : (2 * level + (level > 0 ? 1 : -1)) * m->q * m->qn[z] / 16;
        if (!(v & 1) && v) v -= v > 0 ? 1 : -1;
        d[z] = v > 2047 ? 2047 : v < -2048 ? -2048 : v;
        last |= z;
    }
    transform(d, !last, to, pitch, !intra);
    return 1;
}
/* one square from another picture, moved by half points; mean: with what is there already */
static void fetch(const uint8_t *from, uint8_t *to, int pitch, int rows, int x, int y, int dx, int dy, int n, int mean) {
    int sx = x + (dx >> 1), sy = y + (dy >> 1), hx = dx & 1, hy = dy & 1;
    int mx = pitch - n - hx, my = rows - n - hy;
    sx = sx < 0 ? 0 : sx > mx ? mx : sx;                    /* a sound film never points outside */
    sy = sy < 0 ? 0 : sy > my ? my : sy;
    from += sy * pitch + sx;
    to += y * pitch + x;
    for (int j = 0; j < n; j++, from += pitch, to += pitch) for (int i = 0; i < n; i++) {
        int v = hx ? hy ? (from[i] + from[i + 1] + from[i + pitch] + from[i + pitch + 1] + 2) >> 2 : (from[i] + from[i + 1] + 1) >> 1
                   : hy ? (from[i] + from[i + pitch] + 1) >> 1 : from[i];
        to[i] = (uint8_t)(mean ? (to[i] + v + 1) >> 1 : v);
    }
}
static void predict(Mpeg *m, Pic *to, int mx, int my, int how) {
    int pw = m->mw * 16, ph = m->mh * 16, mean = 0;
    for (int d = 0; d < 2; d++) {
        if (!(how & (d ? BACK : FORW))) continue;
        /* a P picture and a B picture's first look back; a B picture's second looks ahead */
        const Pic *from = &m->pic[d ? m->next : m->type == 2 ? m->next : m->past];
        int dx = m->mvp[d][0] << m->full[d], dy = m->mvp[d][1] << m->full[d];
        fetch(from->y, to->y, pw, ph, 16 * mx, 16 * my, dx, dy, 16, mean);
        for (int c = 0; c < 2; c++) fetch(from->c[c], to->c[c], pw / 2, ph / 2, 8 * mx, 8 * my, dx / 2, dy / 2, 8, mean);
        mean = 1;
    }
}
static int vector(Mpeg *m, int d) {
    for (int k = 0; k < 2; k++) {
        int r = m->fbits[d], v = code(&m->b, look_mv, 10);
        if (v < 0) return 0;
        if (v) {
            int neg = (int)bits(&m->b, 1);
            v = ((v - 1) << r) + (int)bits(&m->b, r) + 1;
            if (neg) v = -v;
        }
        v += m->mvp[d][k];
        m->mvp[d][k] = v > (16 << r) - 1 ? v - (32 << r) : v < -(16 << r) ? v + (32 << r) : v;
    }
    return 1;
}
static void slice(Mpeg *m, Pic *to, int row) {
    Bits *b = &m->b;
    int at = row * m->mw - 1, all = m->mw * m->mh, first = 1, how = 0;
    memset(m->mvp, 0, sizeof m->mvp);
    m->dc[0] = m->dc[1] = m->dc[2] = 128;
    m->q = (int)bits(b, 5);
    while (bits(b, 1)) bits(b, 8);
    while (peek(b, 23) && b->bit < 8 * b->n) {
        int step = 0, v;
        do {
            v = code(b, look_mba, 11);
            if (v < 0) return;
            if (v == 34) step += 33;
        } while (v >= 34);
        step += v;
        if (at + step >= all) return;
        if (first) at += step;
        else for (; step > 1; step--) {                     /* left out: as in the picture before, or as the one before it */
            at++;
            m->dc[0] = m->dc[1] = m->dc[2] = 128;
            if (m->type == 2) { m->mvp[0][0] = m->mvp[0][1] = 0; predict(m, to, at % m->mw, at / m->mw, FORW); }
            else predict(m, to, at % m->mw, at / m->mw, how);
        }
        if (!first) at++;
        first = 0;
        int t = code(b, look_type[m->type], 6), mx = at % m->mw, my = at / m->mw, pw = 16 * m->mw, cb = 63;
        if (t < 0) return;
        if (t & QUANT) m->q = (int)bits(b, 5);
        if (t & INTRA) memset(m->mvp, 0, sizeof m->mvp);
        else {
            m->dc[0] = m->dc[1] = m->dc[2] = 128;
            if (t & FORW) { if (!vector(m, 0)) return; }
            else if (m->type == 2) m->mvp[0][0] = m->mvp[0][1] = 0;
            if (t & BACK && !vector(m, 1)) return;
            how = m->type == 2 ? FORW : t & (FORW | BACK);
            predict(m, to, mx, my, how);
            cb = t & CODED ? code(b, look_cbp, 9) : 0;
            if (cb < 0) return;
        }
        for (int n = 0; n < 6; n++) if (cb >> (5 - n) & 1) {
            uint8_t *p = n < 4 ? to->y + (16 * my + 8 * (n >> 1)) * pw + 16 * mx + 8 * (n & 1) : to->c[n - 4] + 8 * my * (pw / 2) + 8 * mx;
            if (!block(m, n, t & INTRA, p, n < 4 ? pw : pw / 2)) return;
        }
    }
}
/* decodes until a picture can be shown */
static Pic *advance(Mpeg *m) {
    Bits *b = &m->b;
    for (;;) {
        int c = start_code(b);
        if (c < 0) {
            if (!m->waiting) return NULL;
            m->waiting = 0;
            return &m->pic[m->next];
        }
        if (c == 0xb3) { sequence(m); continue; }
        if (c) continue;
        bits(b, 10);
        m->type = (int)bits(b, 3);
        bits(b, 16);
        if (m->type < 1 || m->type > 3) continue;
        for (int d = 0; d < m->type - 1; d++) { m->full[d] = (int)bits(b, 1); int f = (int)bits(b, 3); m->fbits[d] = f ? f - 1 : 0; }
        Pic *show = NULL;
        int to = 2;
        if (m->type != 3) {                                 /* the picture that waited is now the past one */
            to = m->past;
            if (m->waiting) show = &m->pic[m->next];
        }
        for (;;) {
            size_t was = b->bit;
            c = start_code(b);
            if (c < 0) break;
            if (c == 0xb2 || c == 0xb5) continue;
            if (c < 1 || c > 0xaf) { b->bit = was; break; }
            if (c <= m->mh) slice(m, &m->pic[to], c - 1);
        }
        if (m->type == 3) return &m->pic[2];
        m->past = m->next;
        m->next = to;
        m->waiting = 1;
        if (show) return show;
    }
}
int mpeg_skip(Mpeg *m, double *seconds) {
    Pic *p = advance(m);
    if (!p) return 0;
    m->shown = (int)(p - m->pic);
    *seconds = m->frame++ / m->fps;
    return 1;
}
const uint32_t *mpeg_picture(Mpeg *m, double *seconds) {
    if (seconds && !mpeg_skip(m, seconds)) return NULL;     /* seconds NULL: the one that mpeg_skip passed last */
    const Pic *p = &m->pic[m->shown];
    int pw = m->mw * 16, cw = pw / 2, mcx = (m->w + 1) / 2 - 1, mcy = (m->h + 1) / 2 - 1;
    for (int y = 0; y < m->h; y++) {
        /* the colours lie in the middle of each four points: between them, a blend */
        int y0 = y >> 1, y1 = y & 1 ? y0 + 1 : y0 - 1;
        y1 = y1 < 0 ? 0 : y1 > mcy ? mcy : y1;
        for (int x = 0; x < m->w; x++) {
            int x0 = x >> 1, x1 = x & 1 ? x0 + 1 : x0 - 1, c[2];
            x1 = x1 < 0 ? 0 : x1 > mcx ? mcx : x1;
            for (int k = 0; k < 2; k++) {
                const uint8_t *a = p->c[k] + y0 * cw, *d = p->c[k] + y1 * cw;
                c[k] = 9 * a[x0] + 3 * a[x1] + 3 * d[x0] + d[x1] - 128 * 16;
            }
            float l = 1.164384f * (float)(p->y[y * pw + x] - 16), u = (float)c[0] / 16, v = (float)c[1] / 16;
            int r = (int)lrintf(l + 1.596027f * v), g = (int)lrintf(l - 0.391762f * u - 0.812968f * v), bl = (int)lrintf(l + 2.017232f * u);
            r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; bl = bl < 0 ? 0 : bl > 255 ? 255 : bl;
            m->rgba[y * m->w + x] = (uint32_t)(r | g << 8 | bl << 16) | 0xff000000u;
        }
    }
    return m->rgba;
}

/* ---- sound */
static void synth(Mpeg *m, int ch, const float s[32], float *out) {
    float *v = m->v[ch];
    int at = m->vpos;
    for (int i = 0; i < 64; i++) {
        float t = 0;
        for (int k = 0; k < 32; k++) t += turn[i][k] * s[k];
        v[at + i] = t;
    }
    for (int j = 0; j < 32; j++) {
        float t = 0;
        for (int i = 0; i < 8; i++)
            t += v[(at + 128 * i + j) & 1023] * win[64 * i + j] + v[(at + 128 * i + 96 + j) & 1023] * win[64 * i + 32 + j];
        out[2 * j] = t;
    }
}
int mpeg_sound(Mpeg *m, int16_t out[2 * 1152]) {
    const uint8_t *p = m->sound;
    size_t k = m->at;
    while (k + 4 < m->nsound && !(p[k] == 0xff && (p[k + 1] & 0xfe) == 0xfc && p[k + 2] >> 4 && p[k + 2] >> 4 < 15 && (p[k + 2] >> 2 & 3) < 3)) k++;
    if (k + 4 >= m->nsound) return 0;
    static const int hz[3] = {44100, 48000, 32000};
    int kbps = rates[p[k + 2] >> 4], fs = p[k + 2] >> 2 & 3, mode = p[k + 3] >> 6, chans = mode == 3 ? 1 : 2, each = kbps / chans;
    size_t len = (size_t)(144000 * kbps / hz[fs] + (p[k + 2] >> 1 & 1));
    m->at = k + len;
    Bits b = {p + k, m->nsound - k < len ? m->nsound - k : len, p[k + 1] & 1 ? 32 : 48};
    int few = each < 56, limit = few ? fs == 2 ? 12 : 8 : each < 96 || fs == 1 ? 27 : 30;
    int bound = mode == 1 ? 4 * ((p[k + 3] >> 4 & 3) + 1) : limit;
    if (bound > limit) bound = limit;
    int steps[2][32] = {{0}}, pick[2][32], sf[2][32][3];
    for (int sb = 0; sb < limit; sb++) for (int c = 0; c < (sb < bound ? chans : 1); c++) {
        const int *t = few ? sb < 2 ? few_a : few_b : sb < 3 ? lots_a : sb < 11 ? lots_b : sb < 23 ? lots_c : lots_d;
        steps[c][sb] = t[bits(&b, few ? sb < 2 ? 4 : 3 : sb < 11 ? 4 : sb < 23 ? 3 : 2)];
        if (sb >= bound) steps[1][sb] = steps[0][sb];
    }
    for (int sb = 0; sb < limit; sb++) for (int c = 0; c < chans; c++) if (steps[c][sb]) pick[c][sb] = (int)bits(&b, 2);
    for (int sb = 0; sb < limit; sb++) for (int c = 0; c < chans; c++) if (steps[c][sb]) {
        int *s = sf[c][sb], how = pick[c][sb];
        s[0] = (int)bits(&b, 6);
        s[1] = how == 0 || how == 3 ? (int)bits(&b, 6) : s[0];
        s[2] = how == 0 || how == 1 ? (int)bits(&b, 6) : s[1];
    }
    float x[2 * 1152];
    for (int g = 0; g < 12; g++) {
        float s[2][3][32] = {{{0}}};
        for (int sb = 0; sb < limit; sb++) for (int c = 0; c < (sb < bound ? chans : 1); c++) {
            int n = steps[c][sb], v[3];
            if (!n) continue;
            if (n == 3 || n == 5 || n == 9) {               /* three in one */
                int t = (int)bits(&b, n == 3 ? 5 : n == 5 ? 7 : 10);
                v[0] = t % n; v[1] = t / n % n; v[2] = t / n / n % n;
            } else for (int j = 0; j < 3; j++) v[j] = (int)bits(&b, 32 - __builtin_clz((unsigned)n));
            for (int j = 0; j < 3; j++) {
                float f = (float)(2 * v[j] + 1 - n) / (float)n;
                s[c][j][sb] = f * scale[sf[c][sb][g / 4]];
                if (sb >= bound && chans == 2) s[1][j][sb] = f * scale[sf[1][sb][g / 4]];
            }
        }
        for (int j = 0; j < 3; j++) {
            m->vpos = (m->vpos - 64) & 1023;
            for (int c = 0; c < chans; c++) synth(m, c, s[c][j], x + 2 * 32 * (3 * g + j) + c);
        }
    }
    for (int j = 0; j < 1152; j++) for (int c = 0; c < 2; c++) {
        float f = x[2 * j + (chans == 2 ? c : 0)] * 32768;
        out[2 * j + c] = (int16_t)(f > 32767 ? 32767 : f < -32768 ? -32768 : lrintf(f));
    }
    return 1;
}
