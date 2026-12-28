/* SPDX-License-Identifier: GPL-3.0-or-later
 * The game's setjmp and longjmp (DirectX's JPEG and PNG readers leave a bad file that way). The guest's registers and
 * stack come from its own jump buffer; the host's stack is unwound with the host's own pair. */
#pragma once
#include <setjmp.h>
#include <stdint.h>
#ifdef _WIN32
#define _longjmp longjmp
#define _setjmp(b) setjmp(b)
#endif
struct X86;
jmp_buf *x86_jump_place(uint32_t guest_buffer);
void x86_jump_land(struct X86 *c);              /* back at the call of setjmp: the registers as they were then */
void x86_jump(struct X86 *c);                   /* longjmp(buffer, value), as the game calls it */

/* 80-bit numbers in memory, with infinity and "not a number" (the C library's acos gives the latter from such a constant,
 * and the menus' sliding buttons live by it: they come from a rotation's blend that falls back to a straight line) */
#include <math.h>
#include "x86.h"
#include "x87.h"
static inline double x86_rd80(uint32_t a) {
    uint64_t m;
    memcpy(&m, M + a, 8);
    uint16_t se = rd16(a + 8);
    if ((se & 0x7fff) != 0x7fff) return rdf80(a);
    double v = m << 1 ? NAN : INFINITY;
    return se & 0x8000 ? -v : v;
}
static inline void x86_wr80(uint32_t a, double d) {
    if (isfinite(d)) { wrf80(a, d); return; }
    uint64_t m = isnan(d) ? 0xc000000000000000ull : 0x8000000000000000ull;
    memcpy(M + a, &m, 8);
    wr16(a + 8, signbit(d) ? 0xffff : 0x7fff);
}
