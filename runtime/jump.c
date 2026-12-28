/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "win32/win32.h"
#include "jump.h"

enum { PLACES = 16 };
static __thread struct { uint32_t buffer; jmp_buf at; } places[PLACES];
static __thread unsigned turn;
static __thread uint32_t land_buffer, land_value;

jmp_buf *x86_jump_place(uint32_t b) {
    for (int k = 0; k < PLACES; k++) if (places[k].buffer == b) return &places[k].at;
    unsigned k = turn++ % PLACES;               /* the oldest: its function has long returned */
    places[k].buffer = b;
    return &places[k].at;
}

/* Microsoft's buffer: ebp, ebx, edi, esi, esp, eip, the exception record, its try level */
void x86_jump_land(X86 *c) {
    uint32_t b = land_buffer, frame = rd32(b + 24);
    c->r[EBP] = rd32(b); c->r[EBX] = rd32(b + 4); c->r[EDI] = rd32(b + 8); c->r[ESI] = rd32(b + 12);
    c->r[ESP] = rd32(b + 16) + 4;
    c->r[EAX] = land_value;
    c->df = 0;
    wr32(x86_fs_base, frame);
    if (frame != 0xffffffffu) wr32(frame + 12, rd32(b + 28));
}

void x86_jump(X86 *c) {
    uint32_t b = ARG(0), v = ARG(1);
    for (int k = 0; k < PLACES; k++) if (places[k].buffer == b) {
        land_buffer = b;
        land_value = v ? v : 1;
        _longjmp(places[k].at, 1);
    }
    x86_fatal("longjmp to %08x, which setjmp never saw", b);
}
