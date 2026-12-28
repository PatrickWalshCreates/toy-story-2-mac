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

/* ---- what the settings menu (F1) changes. Its rows are called on the window's thread; the game's own thread takes the
 * choices over between two pictures. */
enum { LIVES = 0x52f39a, ENERGY = 0x52f396, PAUSED = 0x52b818 };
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
static void apply_levels(int k, int start) { (void)start; all_levels = k; }
static void apply_lives(int k, int start) { (void)start; keep_lives = k; }
static void apply_energy(int k, int start) { (void)start; keep_energy = k; }

static void add_rows(void) {
    static const char *const k_shape[] = {"4:3 (Original)", "16:10", "16:9", "21:9"}, *const v_shape[] = {"4:3", "16:10", "16:9", "21:9"};
    static const char *const k_lines[] = {"480 lines (Original)", "960 lines", "1440 lines", "2160 lines"}, *const v_lines[] = {"480", "960", "1440", "2160"};
    static const char *const k_off[] = {"Off", "On"}, *const v_off[] = {"0", "1"};
    static const OverlayOption rows[] = {
        {.page = "Display", .label = "Picture Shape", .help = "How wide the picture is. The wide ones show more of the world to the left and right, "
         "with the counters out in the corners. Menus, loading pages and films keep their 4:3 shape.",
         .where = "The levels: at once.", .choices = k_shape, .n = 4, .def = 2, .key = "shape", .values = v_shape, .apply = apply_shape},
        {.page = "Graphics", .label = "Resolution", .help = "How finely the picture is drawn, whatever the size of the window. Lower it if the "
         "game does not run smoothly.",
         .where = "The whole picture: at once.", .choices = k_lines, .n = 4, .def = 2, .key = "lines", .values = v_lines, .apply = apply_lines},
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
    glide_pace = 1;
    dinput_joy_profile = pad;
    add_rows();
    want_shape = 2;
    if (getenv("TOY2_EXTRAS")) all_levels = keep_lives = keep_energy = 1;                              /* tests */
    set_picture();
}
