/**
 * Manual function overrides and ICALL diagnostics
 *
 * This file provides:
 *   - recomp_lookup_manual()  : intercept specific Xbox VAs with hand-written code
 *   - recomp_icall_fail_log() : log when an indirect call target can't be resolved
 *   - ICALL trace ring buffer  : globals used by the RECOMP_ICALL macro
 *
 * The recomp pipeline generates an auto-dispatch table (recomp_lookup) that
 * resolves most function addresses. recomp_lookup_manual() is called FIRST,
 * giving you a chance to override any function with a custom implementation.
 *
 * Common reasons to add manual overrides:
 *   - Trace a function to understand call flow (wrap the generated version)
 *   - Fix a function the lifter translated incorrectly
 *   - Stub out a function that crashes (return early, set eax to a safe value)
 *   - Redirect a function to a native implementation (e.g., skip CRT init)
 *   - Intercept D3D/audio calls for custom rendering or sound
 */

#include <stdio.h>
#include <stdint.h>
#include <stddef.h>   /* ptrdiff_t: not in stdlib.h off MSVC */
#include <stdlib.h>   /* getenv, exit: the spin verdict below */
#include <string.h>   /* strcmp: RECOMP_ICALL_FATAL */
#include <math.h>

/* One diagnostic report, one piece.
 *
 * Each report below is a dozen fprintf calls and the CRT takes its lock per
 * call, so with more than one guest thread running the lines interleave in
 * the middle of a report. Dino Crisis 3 runs six workers once it is past its
 * menus, and its log came out like this:
 *
 *   callers: 0x004DB424 <- 0x002705B4 <- 0x002705B4[ICALL] unresolved jump
 *   target 0x41B0B870 -- 1 time(s) (total calls: 6930990)
 *
 * -- two threads' reports spliced together, with a caller list that stops
 * mid-sentence and an address that belongs to neither line as read. These
 * diagnostics exist to be read during exactly the multi-threaded bring-up
 * that breaks them.
 *
 * The CRT exposes the lock these calls were already taking one at a time, so
 * hold it across the whole report instead. */
#if defined(_MSC_VER)
#  define RECOMP_DIAG_LOCK()   _lock_file(stderr)
#  define RECOMP_DIAG_UNLOCK() _unlock_file(stderr)
#elif defined(__unix__) || defined(__APPLE__)
#  define RECOMP_DIAG_LOCK()   flockfile(stderr)
#  define RECOMP_DIAG_UNLOCK() funlockfile(stderr)
#else
#  define RECOMP_DIAG_LOCK()   ((void)0)
#  define RECOMP_DIAG_UNLOCK() ((void)0)
#endif

/* ── ICALL trace ring buffer ───────────────────────────────── */

/*
 * These globals are written by the RECOMP_ICALL macro (defined in
 * recomp_types.h) every time an indirect call is dispatched. When a
 * crash occurs, the VEH handler or recomp_icall_fail_log() can dump
 * the last 16 call targets to help you trace what happened.
 *
 * The runtime owns them: xbox_kernel defines all three in
 * src/kernel/xbox_memory_layout.c, and recomp_types.h declares them extern.
 * Declare, do not define -- a definition here as well is a duplicate symbol,
 * and a project copied from this template failed to link on all three:
 *
 *   xbox_memory_layout.obj : error LNK2005: g_icall_count already defined
 *                            in recomp_manual.obj
 */
extern volatile uint32_t g_icall_trace[16];
extern volatile uint32_t g_icall_trace_idx;
extern volatile uint64_t g_icall_count;

typedef void (*recomp_func_t)(void);

/* ── Register state (defined in xbox_memory_layout.c) ──────── */

/* The guest registers (g_eax, g_esp, g_icall_saved_esp, ...) are fields of
 * one thread-local struct, declared once in recomp_cpu.h, which the lifter
 * copies into gen/ beside the code it describes. Take them from there; never
 * redeclare one here. They used to be redeclared by hand, and a declaration
 * without the thread-local storage class linked and silently read other
 * storage, so every read got 0 -- which is why the log below once reported
 * no call site: not because the guest esp was stale, but because this file
 * was not reading the guest esp at all. The names are macros now, so a
 * redeclaration no longer compiles. */
#include "recomp/gen/recomp_cpu.h"

/* g_eax: recomp_cpu.h. */
/* The guest stack pointer. At the moment an indirect call is refused, the
 * caller has already pushed its guest return address, so the top of the
 * guest stack is the call site -- the one thing the old log did not say. */
/* g_esp: recomp_cpu.h. */
extern ptrdiff_t g_xbox_mem_offset;
/* The lifted code sections, so a value on the guest stack can be told
 * apart from data when naming the callers of a refused call. */
extern uint32_t g_xbox_code_lo;
extern uint32_t g_xbox_code_hi;
/* The esp the dispatch macro captured. Not g_esp, which is stale by the time
 * a refused call is reported. Zero when the title's generated header predates
 * this, and the log then says it has no callers rather than inventing them. */
/* g_icall_saved_esp: recomp_cpu.h. */
/* Which dispatch form was refused: 0 unknown, 1 call, 2 jump. Unknown
 * means this title was lifted before the macros published it. */
/* g_icall_dispatch_form: recomp_cpu.h. */

/* ── Manual function overrides ─────────────────────────────── */

/* ── Starting on any mission ───────────────────────────────── */

static uint32_t *jsrf_mem(uint32_t va)
{
    return (uint32_t *)((uintptr_t)va + g_xbox_mem_offset);
}

/* sub_0004ABA0(this in ecx): the mission director's first state, which asks for
 * the files of mission this+0x58, chapter << 16 | number (mssn0210.bin is
 * 0x0002000A). Reason for the override: to check a level without playing up to
 * it. RECOMP_JSRF_MISSION=0210 puts that mission in place of the one a new game
 * starts on (0101); without the switch this only logs each mission once. */
static uint32_t g_jsrf_mission;                   /* chapter << 16 | number */
extern void sub_0004ABA0_gen(void);
void sub_0004ABA0(void)
{
    static int used;
    uint32_t *mission = jsrf_mem(g_ecx + 0x58);

    if (!used && *mission == 0x00010001u) {
        const char *want = getenv("RECOMP_JSRF_MISSION");

        used = 1;
        if (want && *want) {
            int n = atoi(want);
            *mission = (uint32_t)(n / 100) << 16 | (uint32_t)(n % 100);
        }
    }
    if (*mission != g_jsrf_mission) {
        g_jsrf_mission = *mission;
        fprintf(stderr, "[JSRF] mission %02u%02u\n", (unsigned)(g_jsrf_mission >> 16),
                (unsigned)(g_jsrf_mission & 0xFFFF));
    }
    sub_0004ABA0_gen();
}

/* sub_00078B50(player, controller): opens the pause menu. Bit 0 of the game's
 * variable 0x1B3 says it has Change Characters and Save on; the player's update
 * sets that while they stand on the garage's marker. Reason for the override: to
 * check saving from a script, which cannot steer there.
 * RECOMP_JSRF_SAVE_ANYWHERE=1 sets the bit; without it nothing changes. */
extern void sub_00078B50_gen(void);
void sub_00078B50(void)
{
    const char *on = getenv("RECOMP_JSRF_SAVE_ANYWHERE");

    if (on && *on == '1')
        *jsrf_mem(*jsrf_mem(0x0022FCE0u) + 0x7868u + 0x1B3u * 4u) |= 1u;
    sub_00078B50_gen();
}

/* ── The widescreen camera ─────────────────────────────────── */

/*
 * The game has no 16:9 mode: it reads the console's video flags only to choose
 * between 480i, 480p and 60 Hz. So widescreen here widens its camera (Hor+).
 *
 * xboxrecomp src/d3d/d3d8_xbox.h:
 */
extern float xbox_D3D8ClaimHorPlus(void);
extern void  xbox_D3D8SetInterpAuto(int bones_first, int bones_count, float jump);

static float jsrf_memf(uint32_t va)
{
    float f;
    memcpy(&f, jsrf_mem(va), sizeof f);
    return f;
}

static void jsrf_set_memf(uint32_t va, float f)
{
    memcpy(jsrf_mem(va), &f, sizeof f);
}

/* How much wider than 4:3 the picture is: 1 without widescreen. */
static float jsrf_wider(void)
{
    static float wider;

    if (wider == 0.0f) {
        float factor = xbox_D3D8ClaimHorPlus();
        wider = factor > 0.0f ? 1.0f / factor : 1.0f;
        if (wider != 1.0f)
            fprintf(stderr, "[JSRF] camera %.4g times wider (widescreen)\n", (double)wider);
    }
    return wider;
}

/* sub_00153FE0(camera, angle, near, far): the one place a lens is chosen. From
 * the horizontal angle (0x10000 a turn) it works out the projection, the planes
 * the game culls with and the scale it turns world into screen positions with.
 * Reason for the override: to open the angle for a wider screen, which carries
 * all three with it.
 *
 * camera+0x60 is a pixel aspect ratio the game leaves at 1. The projection and
 * the culling take it as "the height counts for this much", so 1/wider keeps
 * the vertical view what it was; the screen scale at 0x00264EF0 multiplies by
 * it where it should divide, so that is put right after. The angle is stored
 * at camera+0x48, which the game reads back to set the same lens again. */
extern void sub_00153FE0_gen(void);
static int g_jsrf_menu;                          /* the frame being drawn is one */
void sub_00153FE0(void)
{
    uint32_t camera = *jsrf_mem(g_esp + 4), angle = *jsrf_mem(g_esp + 8);
    float wider = jsrf_wider();
    static int said;

    /* For frame interpolation: the skinned programs index their bones from
     * c11 (107 as the hardware counts) and every other matrix is read off the
     * program or the draw. Further than 50 units in a frame, a skater being
     * about 13 tall, is a cut. */
    if (!said) {
        said = 1;
        xbox_D3D8SetInterpAuto(107, 84, 50.0f);
    }

    if (wider == 1.0f || g_jsrf_menu) {
        jsrf_set_memf(camera + 0x60, 1.0f);
        sub_00153FE0_gen();
        return;
    }
    {
        double turn = 6.283185307179586 / 65536.0;
        double half = atan(tan((double)(int32_t)angle * 0.5 * turn) * wider);

        *jsrf_mem(g_esp + 8) = (uint32_t)(int32_t)floor(2.0 * half / turn + 0.5);
        jsrf_set_memf(camera + 0x60, 1.0f / wider);
        sub_00153FE0_gen();
        jsrf_set_memf(0x00264EF0u, jsrf_memf(0x00264EF0u) * wider * wider);
        *jsrf_mem(camera + 0x48) = angle;
    }
}

/* sub_001540D0(camera, bias): moves what is drawn next nearer (bias under 0) or
 * further by a constant added to the projection, which is how a speech bubble
 * comes out in front of the letterbox bars. Reason for the override: the game's
 * projection is divided through by the lens, so a wider one makes the rest of
 * it larger and the constant has to grow with it. Left alone, the bubble went
 * behind the bar and lost its text. */
extern void sub_001540D0_gen(void);
void sub_001540D0(void)
{
    uint32_t bias = g_esp + 8;

    if (!g_jsrf_menu)
        jsrf_set_memf(bias, jsrf_memf(bias) * jsrf_wider());
    sub_001540D0_gen();
}

/* sub_0005C990(model, node): draws one piece of a model under the matrix on top
 * of the game's stack (0x00264C04). Reason for the override: the title screen
 * (mission 0090) opens with ten black bars sweeping over the picture, which then
 * stop just outside a 4:3 screen, where a wider one still shows them. Placed
 * that much further from the middle, they sweep the whole width and stop out of
 * sight. A bar is the piece 59 high, more than the screen, and centred on its
 * node: node+0x54 is its centre and node+0x60 its radius. The vertices are in
 * the model's space, so where a bar is comes from both the node's own place in
 * the model (node+0x14) and the matrix it is drawn under. */
extern void sub_0005C990_gen(void);
void sub_0005C990(void)
{
    uint32_t node = *jsrf_mem(g_esp + 8), matrix = *jsrf_mem(*jsrf_mem(0x00264C04u));
    float radius, x, at;

    if (g_jsrf_mission != 90 || jsrf_wider() == 1.0f) {
        sub_0005C990_gen();
        return;
    }
    radius = jsrf_memf(node + 0x60);
    x = jsrf_memf(matrix + 0x30);
    if (radius > 29.4f && radius < 29.7f && fabsf(jsrf_memf(node + 0x54)) < 0.01f)
    {
        at = x + jsrf_memf(node + 0x14) * jsrf_memf(matrix)
               + jsrf_memf(node + 0x18) * jsrf_memf(matrix + 0x10)
               + jsrf_memf(node + 0x1C) * jsrf_memf(matrix + 0x20);
        jsrf_set_memf(matrix + 0x30, x + at * (jsrf_wider() - 1.0f));
    }
    sub_0005C990_gen();
    jsrf_set_memf(matrix + 0x30, x);
}

/* Whether the game's object table (0x0022FCE0) holds object `id`. */
static int jsrf_object(uint32_t id)
{
    uint32_t table = *jsrf_mem(0x0022FCE0u);
    return table && *jsrf_mem(table + 0x98u + id * 4u) != 0;
}

/* sub_0014D090, sub_0014D0D0 and sub_0014D110 show the finished frame. Reason
 * for the overrides: this is the place between frames to say how the next one
 * is shown. The menus are 2D art with models placed over it for a 4:3 screen,
 * and widened the two come apart, so they are shown at 4:3 between bars with
 * the lens the game chose:
 *
 *   0x1167  the pause menu: map, save, characters, notebook
 *   0x128A  the VS mode setup
 *   0x12AD  the models of the character select
 *   0x00EB  the stage: without one it is a logo, a loading or a loading screen
 *
 * xboxrecomp src/d3d/d3d8_xbox.h: xbox_D3D8SetWideFrames. */
extern void xbox_D3D8SetWideFrames(int wide);
static void jsrf_between_frames(void)
{
    int menu;

    if (jsrf_wider() == 1.0f)
        return;
    menu = jsrf_object(0x1167) || jsrf_object(0x128A) || jsrf_object(0x12AD) ||
           !jsrf_object(0x00EB);
    if (menu != g_jsrf_menu) {
        g_jsrf_menu = menu;
        xbox_D3D8SetWideFrames(!menu);
    }
}
extern void sub_0014D090_gen(void);
extern void sub_0014D0D0_gen(void);
extern void sub_0014D110_gen(void);
void sub_0014D090(void) { sub_0014D090_gen(); jsrf_between_frames(); }
void sub_0014D0D0(void) { sub_0014D0D0_gen(); jsrf_between_frames(); }
void sub_0014D110(void) { sub_0014D110_gen(); jsrf_between_frames(); }

/* sub_00151330 and sub_00151840 draw one quad over the whole screen, which
 * darkens what the stencil says is in shadow. Reason for the overrides: the
 * renderer cannot measure a quad drawn vertex by vertex (Begin / End), so in
 * widescreen it kept it at 4:3 with the rest of the 2D, and shadows stopped
 * short of both sides of the picture.
 *
 * And afterwards the vertex format the game believes is set is forgotten.
 * The game keeps that at 0x264C1C and skips setting a format it thinks it
 * already has (sub_00155B40), but these two set 0x1C4 without recording it.
 * When the next object used the format from before the quad, it and every
 * object after it with that format were drawn as 2D: in mission 0250's opening
 * 17 were lost and one became a red shape over the picture.
 *
 * xboxrecomp src/hle/hle_d3d8_record.h: xbox_D3D8SetTwoDPlacement, recorded so
 * that an interpolated frame and a frame capture draw with it too. The values
 * are XBOX_D3D8_2D_* (src/d3d/d3d8_xbox.h). */
enum { JSRF_2D_AUTO = 0, JSRF_2D_STRETCH, JSRF_2D_CENTRE, JSRF_2D_LEFT, JSRF_2D_RIGHT };
extern void host_SetTwoDPlacement(int placement, uint32_t tag);
extern void sub_00151330_gen(void);
extern void sub_00151840_gen(void);
void sub_00151330(void)
{
    host_SetTwoDPlacement(JSRF_2D_STRETCH, 0x00151330u);
    sub_00151330_gen();
    *jsrf_mem(0x00264C1Cu) = 0;
    host_SetTwoDPlacement(JSRF_2D_AUTO, 0);
}
void sub_00151840(void)
{
    host_SetTwoDPlacement(JSRF_2D_STRETCH, 0x00151840u);
    sub_00151840_gen();
    *jsrf_mem(0x00264C1Cu) = 0;
    host_SetTwoDPlacement(JSRF_2D_AUTO, 0);
}

/* ── The HUD at the edges of a wide picture ────────────────── */

/*
 * In widescreen the renderer keeps 2D at 4:3 in the middle, so the HUD sat a
 * sixth of the way in from the sides. Its panels are put back at the edges:
 *
 *   sub_001060B0  the life bar and spray can   right
 *   sub_0010D480  the boost gauge              right
 *   sub_0010DC60  the number of spray cans     right
 *   sub_000FFFD0  a trick's score              left (it slides in from there)
 *   sub_001045D0  a trick's name               left
 *   sub_00101F20                counter under it, such as "0004 TRICKS"    left
 *   sub_00102DB0, sub_00103AE0, sub_001040B0  the column under the life bar,
 *                 in line with its right end   right
 *
 * Each is one class's draw method, so everything it draws belongs to the panel.
 * Dialogue, subtitles and anything not listed stay in the middle. Two players
 * have a panel in each half of the screen, laid out by the table at 0x002204B8;
 * those are left as they were, and so are the menus, which are shown at 4:3.
 *
 * All text is queued as strings (sub_0003D5D0) and drawn later in one go
 * (sub_0003C310), a trick's name in the same draw as the dialogue, so the draw
 * cannot be given a place. Instead a panel's string is queued JSRF_FAR to the
 * side for each place, and the letters are put where they go one by one as they
 * are added to the draw (sub_0015A880), which then spans the picture.
 *
 * RECOMP_JSRF_HUD=centre keeps the whole HUD in the middle. */
#define JSRF_FAR 4096.0f

static int jsrf_ui_sites(void);
static void jsrf_ui_string(void);
static int g_jsrf_place;                      /* the panel being drawn: JSRF_2D_* */
static int g_jsrf_text;                       /* the queued text is being drawn */

/* The game's variable 0xC: how many players the HUD is laid out for. */
static uint32_t jsrf_players(void)
{
    uint32_t table = *jsrf_mem(0x0022FCE0u);
    return table ? *jsrf_mem(table + 0x7868u + 0xCu * 4u) : 0;
}

static int jsrf_hud_wide(void)
{
    static int centre = -1;

    if (centre < 0) {
        const char *v = getenv("RECOMP_JSRF_HUD");
        centre = v && !strncmp(v, "cent", 4);
    }
    return !centre && jsrf_wider() != 1.0f && !g_jsrf_menu;
}

static void jsrf_panel(int place, void (*draw)(void))
{
    static uint32_t said = 0xFFFFFFFFu;
    uint32_t players = jsrf_players();

    if (players != said) {
        said = players;
        fprintf(stderr, "[JSRF] HUD laid out for %u\n", (unsigned)players);
    }
    if (!jsrf_hud_wide() || players > 1u) {
        draw();
        return;
    }
    g_jsrf_place = place;
    host_SetTwoDPlacement(place, 0);
    draw();
    g_jsrf_place = JSRF_2D_AUTO;
    host_SetTwoDPlacement(JSRF_2D_AUTO, 0);
}

extern void sub_001060B0_gen(void);
extern void sub_0010D480_gen(void);
extern void sub_0010DC60_gen(void);
extern void sub_000FFFD0_gen(void);
extern void sub_001045D0_gen(void);
extern void sub_00101F20_gen(void);
extern void sub_00102DB0_gen(void);
extern void sub_00103AE0_gen(void);
extern void sub_001040B0_gen(void);
void sub_001060B0(void) { jsrf_panel(JSRF_2D_RIGHT, sub_001060B0_gen); }
void sub_0010D480(void) { jsrf_panel(JSRF_2D_RIGHT, sub_0010D480_gen); }
void sub_0010DC60(void)
{
    /* The can beside the number is a model with a lens of its own, placed by
     * the position at +0xF4. It is moved as far as the 2D is, which at its depth
     * is this much: 0x00264EF0 is the lens, in pixels of a 4:3 screen for a
     * slope of 1, and negative here. */
    uint32_t at = g_ecx + 0xF4u;
    float x = jsrf_memf(at), lens = fabsf(jsrf_memf(0x00264EF0u));
    int move = jsrf_hud_wide() && jsrf_players() <= 1u && lens > 0.0f;

    if (move)
        jsrf_set_memf(at, x + 320.0f * (jsrf_wider() - 1.0f) * jsrf_memf(at + 8u) / lens);
    jsrf_panel(JSRF_2D_RIGHT, sub_0010DC60_gen);
    if (move)
        jsrf_set_memf(at, x);
}
void sub_000FFFD0(void) { jsrf_panel(JSRF_2D_LEFT, sub_000FFFD0_gen); }
void sub_001045D0(void) { jsrf_panel(JSRF_2D_LEFT, sub_001045D0_gen); }
void sub_00101F20(void) { jsrf_panel(JSRF_2D_LEFT, sub_00101F20_gen); }
void sub_00102DB0(void) { jsrf_panel(JSRF_2D_RIGHT, sub_00102DB0_gen); }
void sub_00103AE0(void) { jsrf_panel(JSRF_2D_RIGHT, sub_00103AE0_gen); }
void sub_001040B0(void) { jsrf_panel(JSRF_2D_RIGHT, sub_001040B0_gen); }

/* sub_00108870(this in ecx, panels, show): shows or hides the HUD panels whose
 * bits are set; this+0x16AC holds the bits the mission allows. Reason for the
 * override: RECOMP_JSRF_HUD_SHOW=<hex bits> adds panels to every show, so one that
 * only some missions use can be seen in any of them. For checking where panels
 * are put: what they show then may be nonsense. Without it this does nothing.
 * 0x00800000 sub_00102DB0, 0x00010000 sub_00103AE0 and sub_001040B0,
 * 0x00100000 sub_00104AB0; the full table is in CLAUDE.md. */
static uint32_t g_jsrf_show_hud, g_jsrf_show;       /* the HUD, and the bits added */
extern void sub_00108870_gen(void);
void sub_00108870(void)
{
    static uint32_t extra;
    static int read;

    if (!read) {
        const char *v = getenv("RECOMP_JSRF_HUD_SHOW");
        extra = v ? (uint32_t)strtoul(v, NULL, 16) : 0;
        read = 1;
    }
    if (extra && *jsrf_mem(g_esp + 8)) {
        *jsrf_mem(g_esp + 4) |= extra;
        *jsrf_mem(g_ecx + 0x16ACu) |= extra;
        g_jsrf_show_hud = g_ecx;
        g_jsrf_show = extra;
    }
    sub_00108870_gen();
}

/* sub_00106E50(player, kind, ...): the game telling the HUD of a trick. Reason
 * for the override: two panels are made by an event and not by a show, so with
 * RECOMP_JSRF_HUD_SHOW each trick also makes them: the counter (kind 3 of
 * sub_001077D0, its number at +0x16C8) and the time (kind 1 of sub_00108280).
 * Without the switch this does nothing. */
extern void sub_00106E50_gen(void);
extern void sub_001077D0(void);
extern void sub_00108280(void);
static void jsrf_hud_event(void (*call)(void), int args, uint32_t kind, uint32_t a, uint32_t b)
{
    uint32_t v[4] = { kind, a, b, 0u };
    int i;

    for (i = args - 1; i >= 0; i--)
        *jsrf_mem(g_esp -= 4u) = v[i];
    *jsrf_mem(g_esp -= 4u) = 0;                  /* the return address */
    g_ecx = g_jsrf_show_hud;
    call();                                      /* takes its arguments off */
}
void sub_00106E50(void)
{
    sub_00106E50_gen();
    if (g_jsrf_show & 0x00100000u) {
        *jsrf_mem(g_jsrf_show_hud + 0x16C8u) = 12u;
        jsrf_hud_event(sub_001077D0, 1, 3u, 0, 0);
    }
    if (g_jsrf_show & 0x00010000u)
        jsrf_hud_event(sub_00108280, 4, 1u, 65u, 30u);
}

/* sub_0003D5D0(x, y, size, colour, scale x, scale y, string): queues a string. */
extern void sub_0003D5D0_gen(void);
void sub_0003D5D0(void)
{
    uint32_t x = g_esp + 4;

    if (jsrf_ui_sites())
        jsrf_ui_string();
    if (g_jsrf_place == JSRF_2D_LEFT)
        jsrf_set_memf(x, jsrf_memf(x) + JSRF_FAR);
    else if (g_jsrf_place == JSRF_2D_RIGHT)
        jsrf_set_memf(x, jsrf_memf(x) + 2.0f * JSRF_FAR);
    sub_0003D5D0_gen();
}

/* sub_0003C310(phase): draws the queued text. */
extern void sub_0003C310_gen(void);
void sub_0003C310(void)
{
    if (!jsrf_hud_wide()) {
        sub_0003C310_gen();
        return;
    }
    g_jsrf_text = 1;
    g_jsrf_place = JSRF_2D_STRETCH;
    host_SetTwoDPlacement(JSRF_2D_STRETCH, 0);
    sub_0003C310_gen();
    g_jsrf_text = 0;
    g_jsrf_place = JSRF_2D_AUTO;
    host_SetTwoDPlacement(JSRF_2D_AUTO, 0);
}

/* sub_0015A880(batch, corners, kind): adds a quad to a batch; four corners of
 * 24 bytes, x first. The text's are made for each letter, so they can be
 * changed in place. */
extern void sub_0015A880_gen(void);
void sub_0015A880(void)
{
    uint32_t corner = *jsrf_mem(g_esp + 8);

    if (g_jsrf_text) {
        float squeeze = 1.0f / jsrf_wider(), from = 0.0f, spare = 640.0f * (1.0f - squeeze);
        float x = jsrf_memf(corner), to = spare * 0.5f;
        int i;

        if (x > 1.5f * JSRF_FAR) {
            from = 2.0f * JSRF_FAR;
            to = spare;
        } else if (x > 0.5f * JSRF_FAR) {
            from = JSRF_FAR;
            to = 0.0f;
        }
        for (i = 0; i < 4; i++, corner += 24u)
            jsrf_set_memf(corner, to + (jsrf_memf(corner) - from) * squeeze);
    }
    sub_0015A880_gen();
}

/* ── Which code draws which piece of 2D ────────────────────── */

/* The engine's own drawing calls, all (device, vertices or first, count).
 * Reason for the overrides: RECOMP_JSRF_UI_SITES=1 tags each draw with the game
 * code that asked for it and prints that code's callers the first time, which is
 * how the HUD's pieces were found. The renderer's RECOMP_D3D8_2D_TAGS=1 then
 * gives each tag's extent, and d3d8_replay --each-tag draws each tag of a frame
 * capture alone. The device is called through a table of functions, so the
 * callers are read off the guest stack: a word there that points just past a
 * call instruction is a return address. Without the switch these do nothing. */
static int jsrf_ui_sites(void)
{
    static int on = -1;

    if (on < 0) {
        const char *v = getenv("RECOMP_JSRF_UI_SITES");
        on = v && *v == '1';
    }
    return on;
}

/* Each place strings are queued from, the first time: where, and what. */
static void jsrf_ui_string(void)
{
    static uint32_t said[128];
    static int count;
    uint32_t from = *jsrf_mem(g_esp), text = *jsrf_mem(g_esp + 28);
    int i;

    for (i = 0; i < count; i++)
        if (said[i] == from)
            return;
    if (count < 128)
        said[count++] = from;
    fprintf(stderr, "[JSRF-UI] string from %08X at %.1f, %.1f: %.60s\n", from,
            (double)jsrf_memf(g_esp + 4), (double)jsrf_memf(g_esp + 8),
            text >= 0x10000u && text < 0x04000000u ? (const char *)jsrf_mem(text) : "");
}

static int jsrf_is_return(uint32_t va)
{
    const uint8_t *c;

    if (va < 0x00011010u || va >= 0x0018C000u)       /* the game's .text */
        return 0;
    c = (const uint8_t *)jsrf_mem(va - 6u);
    return c[1] == 0xE8 || (c[4] == 0xFF && (c[5] & 0xF8) == 0xD0) ||
           (c[3] == 0xFF && (c[4] & 0xF8) == 0x50) || (c[0] == 0xFF && (c[1] & 0xF8) == 0x90) ||
           (c[4] == 0xFF && (c[5] & 0xF8) == 0x10);
}

static void jsrf_ui_tag(void)
{
    static uint32_t said[512];
    static int count;
    uint32_t chain[14], site = 0;
    int n = 0, i;

    for (i = 0; i < 320 && n < 14; i++) {
        uint32_t va = *jsrf_mem(g_esp + (uint32_t)i * 4u);
        if (!jsrf_is_return(va))
            continue;
        chain[n++] = va;
        if (!site && (va < 0x0014C000u || va >= 0x0015D000u))    /* past the engine */
            site = va;
    }
    host_SetTwoDPlacement(g_jsrf_place, site);
    for (i = 0; i < count && said[i] != site; i++)
        ;
    if (i < count || count == 512)
        return;
    said[count++] = site;
    fprintf(stderr, "[JSRF-UI] site %08X format %X:", site, *jsrf_mem(0x00264C1Cu));
    for (i = 0; i < n; i++)
        fprintf(stderr, " %08X", chain[i]);
    fprintf(stderr, "\n");
}

extern void sub_0014D200_gen(void);
extern void sub_0014D230_gen(void);
extern void sub_0014D2B0_gen(void);
extern void sub_0014D2E0_gen(void);
extern void sub_0014D310_gen(void);
extern void sub_00155B80_gen(void);
extern void sub_00155BC0_gen(void);
extern void sub_00155C00_gen(void);
extern void sub_0014D270_gen(void);
extern void sub_00155C30_gen(void);
extern void sub_00155C70_gen(void);
extern void sub_00155CB0_gen(void);
extern void sub_00155CE0_gen(void);
extern void sub_00155D20_gen(void);
extern void sub_00155D60_gen(void);
extern void sub_00155DA0_gen(void);
extern void sub_00155DD0_gen(void);
extern void sub_00155E00_gen(void);
extern void sub_00155EF0_gen(void);
extern void sub_00155F40_gen(void);
extern void sub_00155F90_gen(void);
extern void sub_00155FE0_gen(void);
void sub_0014D200(void) { if (jsrf_ui_sites()) jsrf_ui_tag(); sub_0014D200_gen(); }
void sub_0014D230(void) { if (jsrf_ui_sites()) jsrf_ui_tag(); sub_0014D230_gen(); }
void sub_0014D2B0(void) { if (jsrf_ui_sites()) jsrf_ui_tag(); sub_0014D2B0_gen(); }
void sub_0014D2E0(void) { if (jsrf_ui_sites()) jsrf_ui_tag(); sub_0014D2E0_gen(); }
void sub_0014D310(void) { if (jsrf_ui_sites()) jsrf_ui_tag(); sub_0014D310_gen(); }
void sub_00155B80(void) { if (jsrf_ui_sites()) jsrf_ui_tag(); sub_00155B80_gen(); }
void sub_00155BC0(void) { if (jsrf_ui_sites()) jsrf_ui_tag(); sub_00155BC0_gen(); }
void sub_00155C00(void) { if (jsrf_ui_sites()) jsrf_ui_tag(); sub_00155C00_gen(); }
void sub_0014D270(void) { if (jsrf_ui_sites()) jsrf_ui_tag(); sub_0014D270_gen(); }
void sub_00155C30(void) { if (jsrf_ui_sites()) jsrf_ui_tag(); sub_00155C30_gen(); }
void sub_00155C70(void) { if (jsrf_ui_sites()) jsrf_ui_tag(); sub_00155C70_gen(); }
void sub_00155CB0(void) { if (jsrf_ui_sites()) jsrf_ui_tag(); sub_00155CB0_gen(); }
void sub_00155CE0(void) { if (jsrf_ui_sites()) jsrf_ui_tag(); sub_00155CE0_gen(); }
void sub_00155D20(void) { if (jsrf_ui_sites()) jsrf_ui_tag(); sub_00155D20_gen(); }
void sub_00155D60(void) { if (jsrf_ui_sites()) jsrf_ui_tag(); sub_00155D60_gen(); }
void sub_00155DA0(void) { if (jsrf_ui_sites()) jsrf_ui_tag(); sub_00155DA0_gen(); }
void sub_00155DD0(void) { if (jsrf_ui_sites()) jsrf_ui_tag(); sub_00155DD0_gen(); }
void sub_00155E00(void) { if (jsrf_ui_sites()) jsrf_ui_tag(); sub_00155E00_gen(); }
void sub_00155EF0(void) { if (jsrf_ui_sites()) jsrf_ui_tag(); sub_00155EF0_gen(); }
void sub_00155F40(void) { if (jsrf_ui_sites()) jsrf_ui_tag(); sub_00155F40_gen(); }
void sub_00155F90(void) { if (jsrf_ui_sites()) jsrf_ui_tag(); sub_00155F90_gen(); }
void sub_00155FE0(void) { if (jsrf_ui_sites()) jsrf_ui_tag(); sub_00155FE0_gen(); }

/*
 * Return a function pointer to override the given Xbox VA, or NULL
 * to fall through to the auto-generated dispatch table.
 *
 * This is called on every indirect call (RECOMP_ICALL) and every
 * direct call through the dispatch table, so keep it fast. A chain
 * of if-statements on uint32_t compiles to a simple comparison
 * sequence; for large override tables, consider a sorted array
 * with binary search.
 *
 * Examples of common override patterns:
 *
 *   // Trace wrapper: log entry/exit around the generated function
 *   extern void sub_00012345(void);
 *   static void traced_sub_00012345(void) {
 *       fprintf(stderr, "[TRACE] sub_00012345 entered, eax=0x%08X\n", g_eax);
 *       sub_00012345();
 *       fprintf(stderr, "[TRACE] sub_00012345 returned, eax=0x%08X\n", g_eax);
 *   }
 *
 *   // Stub: skip a function entirely (return 0 in eax)
 *   static void stub_00067890(void) {
 *       g_eax = 0;
 *   }
 *
 *   // Fix: replace a broken lifted function with correct C
 *   static void fixed_sub_000ABCDE(void) {
 *       // Read arguments from stack/registers per calling convention
 *       uint32_t arg1 = g_ecx;
 *       uint32_t arg2 = MEM32(g_esp + 4);
 *       // ... correct implementation ...
 *       g_eax = result;
 *   }
 */
recomp_func_t recomp_lookup_manual(uint32_t xbox_va)
{
    /*
     * TODO: Add your overrides here. Examples:
     *
     * if (xbox_va == 0x00012345) return traced_sub_00012345;
     * if (xbox_va == 0x00067890) return stub_00067890;
     * if (xbox_va == 0x000ABCDE) return fixed_sub_000ABCDE;
     */

    (void)xbox_va;
    return (recomp_func_t)0;
}

/* ── ICALL failure logging ─────────────────────────────────── */

/*
 * Called when RECOMP_ICALL cannot resolve a target address.
 * This usually means one of:
 *   - A vtable dispatch to an address not in the dispatch table
 *   - A function pointer loaded from uninitialized or corrupt memory
 *   - A kernel thunk address that the bridge doesn't handle
 *
 * During early bring-up you will see many of these. Most are harmless
 * (the ICALL macro pops the dummy return address and continues).
 * Focus on the ones that cause crashes or incorrect behavior.
 */
void recomp_icall_fail_log(uint32_t va)
{
    /*
     * Rate-limited per target, reporting at 1, 10, 100 ...
     *
     * An unresolved target inside a loop is the normal case, not the rare
     * one: Mortal Kombat: Deadly Alliance produced 46843 of these for a
     * single address in one 30-second run, seventeen lines each. That buries
     * every other diagnostic in the log and says nothing the first report did
     * not. The progression is the useful part -- one line says a target was
     * never identified, a run of them says the title is stuck on it.
     */
    enum { SLOTS = 16 };
    static uint32_t seen[SLOTS];
    static uint64_t hits[SLOTS];
    static int count;
    int i;

    for (i = 0; i < count; i++)
        if (seen[i] == va)
            break;
    if (i == count) {
        if (count == SLOTS)
            return;
        seen[count] = va;
        hits[count] = 0;
        count++;
    }
    hits[i]++;
    {
        uint64_t n = hits[i];
        while (n >= 10 && n % 10 == 0)
            n /= 10;
        if (n != 1)
            return;
    }

    RECOMP_DIAG_LOCK();
    fprintf(stderr, "[ICALL] unresolved %starget 0x%08X -- %llu time(s) "
                    "(total calls: %llu)\n",
            g_icall_dispatch_form == 1 ? "call " :
            g_icall_dispatch_form == 2 ? "jump " : "",
            va, (unsigned long long)hits[i],
            (unsigned long long)g_icall_count);
    if (g_icall_dispatch_form == 2 && hits[i] == 1)
        fprintf(stderr, "  a jump, not a call: if this address is inside a "
                        "function rather than at its start, the guest is doing "
                        "its own control flow (a coroutine, a longjmp, or a "
                        "switch arm) and seeding it as a function will not "
                        "help\n");

    /*
     * Who called it. The lifted caller pushed its return address on the guest
     * stack, so code-range values above esp name the chain -- the same scan
     * the memory watchpoints use. It is a heuristic: stale return addresses
     * from earlier frames show up too, and the first entry is the reliable
     * one. It is still the difference between an address with no context and
     * a function to open, which is what an unresolved target needs.
     */
    {
        const uint8_t *stack = (const uint8_t *)g_xbox_mem_offset
                             + g_icall_saved_esp;
        int shown = 0;
        fprintf(stderr, "  callers:");
        for (i = 0; g_xbox_mem_offset && g_icall_saved_esp
                    && i < 160 && shown < 6; i++) {
            uint32_t v;
            memcpy(&v, stack + (size_t)i * 4, sizeof v);
            if (v >= g_xbox_code_lo && v < g_xbox_code_hi) {
                fprintf(stderr, "%s 0x%08X", shown ? " <-" : "", v);
                shown++;
            }
        }
        if (!shown)
            fprintf(stderr, " (none on the stack)");
        fprintf(stderr, "\n");
    }

    /* The recent-target ring buffer, once per address. What ran just before
     * an unresolved call is context for the first report and noise after. */
    if (hits[i] == 1) {
        fprintf(stderr, "  Recent ICALL targets:\n");
        for (i = 0; i < 16; i++) {
            int idx = (g_icall_trace_idx - 16 + i) & 15;
            if (g_icall_trace[idx])
                fprintf(stderr, "    [%2d] 0x%08X\n", i, g_icall_trace[idx]);
        }
    }
    RECOMP_DIAG_UNLOCK();
    fflush(stderr);
}
/* An indirect call whose target is not code: a null or wild function pointer.
 *
 * Skipping these is right -- calling a data address is worse -- but skipping
 * them *silently* is not. They almost always arrive inside a loop, so the
 * symptom is a hang with no output rather than a diagnosable null vtable call.
 *
 * Rate-limited per address: a spin can produce millions of these, and the
 * useful information is which addresses occur, not how often.
 */
void recomp_icall_not_code_log(uint32_t va, uint32_t saved_esp)
{
    /* A power of ten, because the rate limiter above only reaches this
     * function body at 1, 10, 100 ... and the verdict has to land on one of
     * those. A hundred thousand skips of one target is unambiguous: no title
     * makes progress through that. */
    enum { SLOTS = 16, SPIN_VERDICT = 100000 };
    static uint32_t seen[SLOTS];
    static uint64_t hits[SLOTS];
    static int count;
    static int said_it;   /* the verdict below is said once, not once per target */
    int i;

    for (i = 0; i < count; i++)
        if (seen[i] == va)
            break;
    if (i == count) {
        if (count == SLOTS)
            return;
        seen[count] = va;
        hits[count] = 0;
        count++;
    }
    hits[i]++;
    /* Report at 1, 10, 100, 1000 ... rather than once. A single line says a
     * wild pointer was skipped; the progression says it is being skipped in a
     * loop, which is the difference between a curiosity and the reason the
     * title is hung. */
    {
        uint64_t n = hits[i];
        while (n >= 10 && n % 10 == 0)
            n /= 10;
        if (n != 1)
            return;
    }
    {
        /* The call site, read off the guest stack. Without it the log
         * says a wild pointer was skipped but not by whom, and the
         * caller is the only thing that leads anywhere.
         *
         * It comes from the esp the dispatch macro captured, not from
         * g_esp. The lifted call site pushes its return address onto the
         * *local* esp and only syncs g_esp at certain points, so g_esp is
         * stale here -- it read 0 exactly when a null target most needed
         * explaining, which sent three rounds of Jet Set Radio Future
         * chasing inferences instead of a call site. saved_esp is the value
         * before that push, so the return address is the dword below it.
         *
         * Only for the call form. A tail jump pushes no return address, so
         * that dword is whatever the frame happened to leave there: Tony
         * Hawk's Pro Skater 2X reported "from 0x00000008" and then "from
         * 0x00000004" for the same million skipped calls, and both are
         * plainly not code. Printing a number that cannot be an address as
         * though it were the caller is worse than printing nothing, because
         * it is the one field a reader goes to next.
         *
         * So: name the form, and where the top of the stack cannot answer,
         * scan for code-range values the way the unresolved-target logger
         * above does. Stale return addresses from earlier frames come back
         * too and the first is the reliable one, but a list of real code
         * addresses is a place to start and 0x00000008 is not. */
        uint32_t caller = 0;
        if (g_icall_dispatch_form != 2 && saved_esp >= 4 && g_xbox_mem_offset)
            caller = *(const uint32_t *)((const uint8_t *)g_xbox_mem_offset
                                         + (saved_esp - 4));
        if (caller < g_xbox_code_lo || caller >= g_xbox_code_hi)
            caller = 0;
        RECOMP_DIAG_LOCK();
    fprintf(stderr, "[ICALL] target 0x%08X is not code -- skipped "
                        "%llu time(s) via a %s",
                va, (unsigned long long)hits[i],
                g_icall_dispatch_form == 2 ? "jump" : "call");
        if (caller)
            fprintf(stderr, " from 0x%08X", caller);
        fprintf(stderr, " (null or wild function pointer, at call #%llu)\n",
                (unsigned long long)g_icall_count);

        /* The stack scan, once per address: the same heuristic the
         * unresolved-target logger uses, and the only thing that names a
         * caller when the return address is not where it should be. */
        if (hits[i] == 1) {
            const uint8_t *stack = (const uint8_t *)g_xbox_mem_offset
                                 + saved_esp;
            int shown = 0, k;
            fprintf(stderr, "  callers:");
            for (k = 0; g_xbox_mem_offset && saved_esp
                        && k < 160 && shown < 6; k++) {
                uint32_t v;
                memcpy(&v, stack + (size_t)k * 4, sizeof v);
                if (v >= g_xbox_code_lo && v < g_xbox_code_hi) {
                    fprintf(stderr, "%s 0x%08X", shown ? " <-" : "", v);
                    shown++;
                }
            }
            if (!shown)
                fprintf(stderr, " (none on the stack)");
            fprintf(stderr, "\n");
        }

        /* RECOMP_ICALL_FATAL=1: fault here instead of skipping, so the crash
         * handler prints the guest call stack that reached this call.
         *
         * The caller printed above is read from the top of the guest stack,
         * which is right only when the lifted call site pushed a return
         * address there and nothing has since moved esp. When it reads 0 --
         * exactly the case where a null target most needs explaining -- the
         * line says a wild pointer was skipped and nothing about by whom. A
         * deliberate fault costs the run and buys the backtrace. */
        {
            static int fatal = -1;
            if (fatal < 0) {
                const char *v = getenv("RECOMP_ICALL_FATAL");
                fatal = v && *v && strcmp(v, "0") != 0;
            }
            if (fatal) {
                fprintf(stderr, "[ICALL] RECOMP_ICALL_FATAL: faulting here for "
                                "a backtrace\n");
                fflush(stderr);
                *(volatile int *)0 = 1;
            }
        }
    }

    /* Past a certain count this stops being a warning and becomes a verdict.
     *
     * A skipped call sets eax to 0 and returns. Zero is a fine answer for a
     * null function pointer in most code -- it reads as NULL, false, or
     * nothing -- but it is also S_OK, so in COM-shaped code a loop that
     * repeats while the result is non-negative can never leave. Panzer
     * Dragoon Orta hung exactly there, three billion skips in forty seconds,
     * with no frame ever presented.
     *
     * The value is deliberately left alone: there is no return value that is
     * right for both conventions, and guessing failure would break the
     * callers for which zero is correct. What can be fixed is the silence.
     * Say plainly that the title is hung, once, and say what to do about it.
     */
    if (hits[i] == SPIN_VERDICT && !said_it) {
        said_it = 1;
        fprintf(stderr,
            "[ICALL] ^^ this is a hang, not slow progress. One target has been\n"
            "        skipped %d times. The skip returns eax = 0, which is also\n"
            "        S_OK, so a loop testing for a non-negative result will\n"
            "        never exit. Try `py -3 -m tools.seed_from_log <log>` to\n"
            "        recover the target as a function, and read\n"
            "        docs/technical/memory-watchpoints.md for who wrote the\n"
            "        pointer. Set RECOMP_ICALL_SPIN_FATAL=1 to stop here\n"
            "        instead of spinning.\n", SPIN_VERDICT);
        fflush(stderr);
        if (getenv("RECOMP_ICALL_SPIN_FATAL")) {
            fprintf(stderr, "[ICALL] RECOMP_ICALL_SPIN_FATAL is set; exiting.\n");
            fflush(stderr);
            exit(3);
        }
    }
    RECOMP_DIAG_UNLOCK();
    fflush(stderr);
}

