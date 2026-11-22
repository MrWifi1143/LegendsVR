// Mega Evolution by touch (Legends Z-A): tap the Mega Ring on your left wrist with your right index fingertip while a
// battle's Mega is ready, and the game gets its own Mega input - a click of the right stick - as if you had pressed it.
//
// What the game does (traced 2026-11-22, Z-A 2.0.2): the battle's Mega gauge (the ring at the bottom right of the battle
// interface) is a component of the player's (vtable 0x7003d81450): +0x1a8 its value, +0x1ac its most (100). Hits fill
// it; the game sets it through 0x7000200454(the component, s0 the value) - 0x7000d654cc fills it to the most. Full, the
// interface shows the right stick's click, and that click makes the partner Mega Evolve (the order 999 its behaviour
// runs: 0x70003aa354 -> 0x70003aa940). While Mega Evolved the gauge drains (about 2.7 a second), so "full" is exactly
// "the click would work now". The component's method 0x70001f9610 runs once a frame for it alone: where it is learnt.
// (The game takes the click whenever the gauge is full and the partner is out - in a battle or not; the battle rule below
// is the mod's, so a ring touched while walking about does nothing.)
//
// The tap (body.c gives the ring as drawn on the posed left hand, and the right index fingertip, each pose):
// - within TAP_R (3 cm) of the ring itself - a band round the wrist (ob0001_00_bangle's mesh: 4.5 cm out from the wrist's
//   middle, 3 cm wide; the fingertip stops at the wrist's skin, about 4 cm from its middle) - having come from at least
//   TAP_FROM (6 cm) off it within the last half second, moving toward it at TAP_V (0.12 m/s) or more and slower than
//   TAP_VMAX (a hand swinging past at speed is a brush);
// - only in a battle (collide.c: the player's wait_int 3, or a Pokemon's - your partner's - within 12 m: the player's own
//   isn't set in a short fight without a lock-on), the gauge full, no menu open, the right hand holding no ball,
//   its grip not squeezed (a pointing finger - the belt and the grabs close the hand), the left hand holding no ball, your
//   partner out (the gauge's layout, btl_app_gauge_00, laid out these last 10 presents - the click needs one);
// - once per Mega moment: not again until the gauge has been below full (or the battle over);
// - then a short click of the right stick through the belt's queue (throw.c: vr_press - added after the height menu
//   has read the controllers, so LegendsVR's own both-sticks combo never sees it; the real right stick still goes to the
//   game as before) and a buzz in both hands.
// A tap that doesn't qualify is logged with why (LEGENDSVR_MEGA_LOG). LEGENDSVR_MEGA=0: off.
// Tests: LEGENDSVR_TEST_MEGA_FILL=<present>[,<every>]: the gauge filled to the most through the game's own setter then
// (and every <every> presents after) - instead of fighting for ten minutes; LEGENDSVR_TEST_MEGA_BATTLE=1: the battle
// rule ignored (a negative test's A/B).
#define _GNU_SOURCE
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

#include "vrmod.h"

#define TITLE_ZA 0x0100F43008C44000ull
#define ZA_MEGA_VT 0x7003d81450ull     // (the player's Mega gauge component)
#define ZA_MEGA_TICK 0x70001f9610ull   // (its once-a-frame method: x0 it)
#define ZA_MEGA_SET 0x7000200454ull    // (the gauge set: x0 it, s0 the value)
#define ZA_LAYOUT_CALC 0x7002634188ull  // (nn::ui2d Layout::Calculate: x0 the layout, its name at [+0x30])
#define MEGA_CUR 0x1a8
#define MEGA_MAX 0x1ac
#define BTN_RSTICK (1ull << 5)
#define TAP_R 0.03f
#define TAP_FROM 0.06f
#define TAP_V 0.12f
#define TAP_VMAX 3.0f
#define RING_R 0.045f  // (meters: the band's radius about the wrist's middle, its half width)
#define RING_W 0.015f

static bool g_on;
static volatile uint64_t g_obj;
static long g_fill_at = -1, g_fill_every;
static bool g_test_battle;
static volatile uint64_t g_ready_at;
static volatile uint64_t g_gauge_shown;  // (the present the battle's Mega gauge was last laid out: the partner is out)  // (the present Mega became ready - camera.c's tap test; 0 not ready)

static bool rd(uint64_t a, void *o, size_t n) {  // (a read that can't fault)
    if (a < 0x10000) return false;
    struct iovec l = {o, n}, r = {(void *)(uintptr_t)a, n};
    return process_vm_readv(getpid(), &l, 1, &r, 1, 0) == (ssize_t)n;
}
static double now_s(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + t.tv_nsec * 1e-9;
}

// the gauge now: value and most (false: not known)
static bool gauge(float *cur, float *max) {
    uint64_t o = g_obj, vt = 0;
    float v[2];
    if (!o || !rd(o, &vt, 8) || vt != ZA_MEGA_VT || !rd(o + MEGA_CUR, v, 8)) return false;
    *cur = v[0], *max = v[1];
    return isfinite(v[0]) && isfinite(v[1]) && v[1] > 0;
}

static int tick_hook(struct Cpu *c, uint64_t addr) {
    (void)addr;
    uint64_t *x = (uint64_t *)c, o = x[0], vt = 0;
    if (o != g_obj && rd(o, &vt, 8) && vt == ZA_MEGA_VT) {
        g_obj = o;
        float cur = 0, max = 0;
        gauge(&cur, &max);
        VLOG("mega: the Mega gauge %llx (%.1f of %.0f)\n", (unsigned long long)o, cur, max);
    }
    if (g_fill_at >= 0 && o == g_obj && (long)vr_present_count >= g_fill_at) {  // (test: filled through the game's own setter)
        g_fill_at = g_fill_every > 0 ? (long)vr_present_count + g_fill_every : -1;
        float cur = 0, max = 0;
        if (gauge(&cur, &max) && cur < max) {
            uint8_t save[1024];
            memcpy(save, c, sizeof save);
            memcpy((uint8_t *)c + 512, &max, 4);  // (s0: v0's first lane)
            x[0] = o;
            vr_api->guest_call(c, ZA_MEGA_SET);
            memcpy(c, save, sizeof save);
            gauge(&cur, &max);
            VLOG("test: the Mega gauge filled (%.1f of %.0f, present %llu)\n", cur, max, (unsigned long long)vr_present_count);
        }
    }
    return 0;
}

// The battle interface's Mega gauge (btl_app_gauge_00) is laid out only while your partner is out - without one the
// click does nothing (no Mega), so neither does the tap
static int layout_hook(struct Cpu *c, uint64_t addr) {
    (void)addr;
    uint64_t l = ((uint64_t *)c)[0], np = 0;
    char nm[17];
    if (l > 0x10000 && rd(l + 0x30, &np, 8) && rd(np, nm, 17) && !memcmp(nm, "btl_app_gauge_00", 17)) g_gauge_shown = vr_present_count;
    return 0;
}

void vr_mega_install(uint64_t title_id) {
    const char *e = getenv("LEGENDSVR_MEGA");
    g_on = title_id == TITLE_ZA && !(e && !atoi(e));
    if (!g_on) return;
    if ((e = getenv("LEGENDSVR_TEST_MEGA_FILL")) && *e) {
        g_fill_at = atol(e);
        const char *k = strchr(e, ',');
        g_fill_every = k ? atol(k + 1) : 0;
    }
    g_test_battle = getenv("LEGENDSVR_TEST_MEGA_BATTLE") && atoi(getenv("LEGENDSVR_TEST_MEGA_BATTLE"));
    vr_api->register_fnhook(ZA_MEGA_TICK, tick_hook);
    vr_api->register_fnhook(ZA_LAYOUT_CALC, layout_hook);
    VLOG("mega: tap the ring on your left wrist with your right index finger when Mega is ready\n");
}

// Mega ready now - why not, if not (NULL: ready)
static const char *not_ready(float *cur, float *max) {
    if (!gauge(cur, max)) return "the gauge not known yet";
    if (!g_test_battle && !vr_collide_in_battle()) return "not in a battle";
    if (*cur < *max) return "the gauge not full";
    if (vr_present_count - g_gauge_shown > 10) return "no partner out (the gauge isn't shown)";
    if (vr_menu_is_open()) return "the menu is open";
    return NULL;
}

// body.c, after each posing of the player (first person): the ring and the fingertip (world), world units per meter
void vr_mega_step(const float ring[3], const float axis[3], const float tip[3], float scale) {
    if (!g_on || scale <= 0) return;
    static double last_t, far_t = -10, last_buzz_ready;
    static float last_d = -1;
    static bool fired, was_ready, inside;
    static int logn = -1;
    static uint64_t last_logged;
    if (logn < 0) logn = getenv("LEGENDSVR_MEGA_LOG") ? atoi(getenv("LEGENDSVR_MEGA_LOG")) : 0;
    double t = now_s();
    // (the fingertip from the band: along the forearm past its half width, and out from it past its radius - meters)
    float rel[3] = {tip[0] - ring[0], tip[1] - ring[1], tip[2] - ring[2]};
    float a = rel[0] * axis[0] + rel[1] * axis[1] + rel[2] * axis[2];
    float rr[3] = {rel[0] - a * axis[0], rel[1] - a * axis[1], rel[2] - a * axis[2]};
    float r = sqrtf(rr[0] * rr[0] + rr[1] * rr[1] + rr[2] * rr[2]) / scale, da = fmaxf(fabsf(a) / scale - RING_W, 0), dr = fmaxf(r - RING_R, 0);
    float d = sqrtf(da * da + dr * dr), dc = sqrtf(rel[0] * rel[0] + rel[1] * rel[1] + rel[2] * rel[2]) / scale;
    // (its speed toward the ring's middle: once a present - body.c poses the player more than once in one)
    static uint64_t last_p;
    static float v;
    if (vr_present_count != last_p) {
        float dt = (float)(t - last_t);
        v = last_d >= 0 && dt > 1e-3f && dt < 0.2f ? (last_d - dc) / dt : 0;
        last_t = t, last_d = dc, last_p = vr_present_count;
    }
    if (d > TAP_FROM) far_t = t;
    float cur = 0, max = 0;
    const char *why = not_ready(&cur, &max);
    bool ready = !why;
    if (!ready && (cur < max || !vr_collide_in_battle())) fired = false;  // (a new Mega moment can come)
    if (ready != was_ready) g_ready_at = ready ? vr_present_count : 0;
    if (ready && !was_ready && !fired) {  // (ready: a light pulse in the left hand - the ring)
        if (t - last_buzz_ready > 5) vr_haptic(0, 0.25f, 0.06f), last_buzz_ready = t;
        VLOG("mega: ready (gauge %.0f of %.0f, in a battle) - tap the ring\n", cur, max);
    }
    was_ready = ready;
    bool in = d < TAP_R;
    if (in && !inside) {  // (the fingertip just came onto the ring)
        const char *no = NULL;
        if (t - far_t > 0.5) no = "it didn't come from away (a hand resting there, sliding along)";
        else if (v < TAP_V) no = "not moving toward the ring";
        else if (v > TAP_VMAX) no = "too fast - a hand swinging past";
        else if (vr_throw_holding(1) || vr_throw_holding(0)) no = "a hand holds a ball";
        else if (vr_collide_grip(1) > 0.6f) no = "the right hand is closed";
        else if (why) no = why;
        else if (fired) no = "already done for this Mega moment";
        if (no) VLOG("mega: a tap on the ring (%.1f cm off it, %.1f from its middle, %.2f m/s) - nothing sent: %s\n", d * 100, dc * 100, v, no);
        else {
            fired = true;
            vr_press(BTN_RSTICK);
            vr_haptic(0, 0.9f, 0.15f), vr_haptic(1, 0.9f, 0.15f);
            VLOG("mega: the ring tapped (%.1f cm off it, %.1f from its middle, %.2f m/s, gauge %.0f of %.0f) - the right stick's click sent: Mega Evolution (present %llu)\n",
                 d * 100, dc * 100, v, cur, max, (unsigned long long)vr_present_count);
        }
    }
    inside = in;
    if (logn > 0 && (vr_present_count % (uint64_t)logn == 0 || (d < 0.10f && vr_present_count != last_logged)))
        last_logged = vr_present_count,
        VLOG("mega: fingertip %.1f cm off the ring (%.1f from its middle), %.2f m/s toward it; %s (gauge %.1f of %.0f)\n", d * 100, dc * 100, v, why ? why : "ready", cur, max);
}

// camera.c (LEGENDSVR_TEST_MEGA_TAP=ready): since when Mega has been ready (0: not now)
uint64_t vr_mega_ready_present(void) { return g_ready_at; }
