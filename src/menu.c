// The height menu: your body's measures in the headset, as other VR games have them - a panel you point at with a
// controller's laser and press with the trigger:
//   Calibrate   stand straight, arms out to the sides, pull a trigger: your height (your eyes over the floor) and your
//               arm span (controller to controller) at once - the arm reach then has the character's arm straight
//               where yours is straight, so its hand meets your controller
//   Height      cm, -/+ a centimetre (held: repeats), or Auto (measured from the floor)
//   Floor       the headset's floor nudged -/+ a centimetre, or Touch floor: a controller on the floor, its trigger
//   Arm reach   your hands' reach from your head x this, -/+ 0.01, or Auto (from your arm span: calibrated, else your height)
//   Standing / Seated   seated: your height isn't measured (set it, or Calibrate takes it from your arm span), the view
//               starts where your head is, crouching is off
//   Recenter    your facing becomes ahead, your head the character's (no runtime has a recenter an application can ask
//               for: this is the mod's own); Reset all; Done
// Hold the menu button (+) a second to open or close it - a short press still goes to the game; the Valve Index has no
// menu button: both stick buttons held a second. While it's open the controllers are the menu's: the game gets nothing.
// The sticks work it too: up / down a row, left / right changes it. Changes apply at once (the body follows) and go
// into legendsvr.ini (config.c: in place, every other line kept); a setting an environment variable sets is locked.
//
// The panel: a 1024 x 720 picture drawn here (font_data.h: DejaVu Sans, a few sizes) whenever what it shows changes,
// put 0.75 m ahead of your eyes when it opens and left there (the local space); draw.c draws it into both eyes' images,
// over everything, with the laser - on the cinema screen, flat, while there's no head-tracked view.
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "font_data.h"
#include "vrmod.h"

#define TW VR_MENU_TW
#define TH VR_MENU_TH
#define PANEL_W 0.64f   // (meters; its height in the picture's shape)
#define PANEL_D 0.75f   // (meters ahead of your eyes)
#define PANEL_DROP 0.15f  // (its middle below them)

enum { E_DONE, E_CAL, E_H_DEC, E_H_INC, E_H_AUTO, E_F_DEC, E_F_INC, E_F_TOUCH, E_A_DEC, E_A_INC, E_A_AUTO, E_STAND, E_SEAT,
       E_RECENTER, E_RESET, E_N };
typedef struct { int x0, y0, x1, y1, row; bool rep; const char *lock, *name; } Elem;
#define ROW_Y(r) (104 + (r) * 90)
#define BTN(x0, x1, r) x0, ROW_Y(r) + 14, x1, ROW_Y(r) + 76, r
static const Elem k_el[E_N] = {
    {852, 18, 990, 76, -1, false, NULL, "done"},
    {BTN(270, 520, 0), false, NULL, "cal"},
    {BTN(270, 336, 1), true, "HEIGHT", "h-"}, {BTN(536, 602, 1), true, "HEIGHT", "h+"}, {BTN(622, 772, 1), false, "HEIGHT", "hauto"},
    {BTN(270, 336, 2), true, "FLOOR_OFFSET", "f-"}, {BTN(536, 602, 2), true, "FLOOR_OFFSET", "f+"},
    {BTN(622, 842, 2), false, "FLOOR_OFFSET", "ftouch"},
    {BTN(270, 336, 3), true, "ARM_SCALE", "a-"}, {BTN(536, 602, 3), true, "ARM_SCALE", "a+"}, {BTN(622, 772, 3), false, "ARM_SCALE", "aauto"},
    {BTN(270, 470, 4), false, "SEATED", "stand"}, {BTN(490, 690, 4), false, "SEATED", "seat"},
    {BTN(270, 470, 5), false, NULL, "recenter"}, {BTN(490, 790, 5), false, NULL, "reset"},
};
#define NROWS 6

static pthread_mutex_t g_mlock = PTHREAD_MUTEX_INITIALIZER;
static VrMenuView g_view;                 // (what draw.c draws: g_mlock)
static uint8_t g_front[TW * TH * 4], g_back[TW * TH * 4];
static unsigned g_ver;
static volatile bool g_open;
static char g_shot[96];                   // (a test shot asked for: its file name)
static int g_tview;                       // (the test's outside view: camera.c's SV_*)
static float g_tpitch;                    // (the test's look up / down, degrees)

// the menu's own state (the headset thread only)
static int g_hover = -1, g_row = 1, g_ptr = 1, g_flash = -1;
static bool g_cal, g_ftouch;              // (waiting for the T-pose's trigger / the floor's)
static double g_flash_until, g_msg_until, g_last_change;
static char g_msg[160];
static bool g_dirty, g_need_place;
static bool g_floor_seen;                 // (the headset has a floor - the views' stage space)

static double now_s(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}
bool vr_menu_is_open(void) { return g_open; }

// ---- the picture
static void blend_px(int x, int y, const uint8_t c[3], float a) {
    if (x < 0 || y < 0 || x >= TW || y >= TH || a <= 0) return;
    uint8_t *p = g_back + ((size_t)y * TW + x) * 4;
    for (int i = 0; i < 3; i++) p[i] = (uint8_t)(p[i] + (c[i] - p[i]) * fminf(a, 1.0f) + 0.5f);
}
// a rounded rectangle (anti-aliased edge): blended in, or - bg - the panel's own (its alpha too)
static void rrect(int x0, int y0, int x1, int y1, float rad, const uint8_t c[3], float a, bool bg) {
    for (int y = y0 - 1; y <= y1; y++)
        for (int x = x0 - 1; x <= x1; x++) {
            if (x < 0 || y < 0 || x >= TW || y >= TH) continue;
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            float qx = fabsf(px - (x0 + x1) * 0.5f) - ((x1 - x0) * 0.5f - rad), qy = fabsf(py - (y0 + y1) * 0.5f) - ((y1 - y0) * 0.5f - rad);
            float d = sqrtf(fmaxf(qx, 0) * fmaxf(qx, 0) + fmaxf(qy, 0) * fmaxf(qy, 0)) + fminf(fmaxf(qx, qy), 0) - rad;
            float cov = fminf(fmaxf(0.5f - d, 0), 1);
            if (cov <= 0) continue;
            if (bg) {
                uint8_t *p = g_back + ((size_t)y * TW + x) * 4;
                p[0] = c[0], p[1] = c[1], p[2] = c[2], p[3] = (uint8_t)(255 * a * cov + 0.5f);
            } else blend_px(x, y, c, a * cov);
        }
}
static int text_w(int face, const char *s) {
    const FontFace *f = &k_fonts[face];
    int w = 0;
    for (; *s; s++) if (*s >= 32 && *s < 127) w += f->g[*s - 32].adv;
    return w;
}
// text with its line's top at y; align 0 left of x, 1 centered on x, 2 right of x
static void text(int face, int x, int y, const char *s, const uint8_t c[3], int align) {
    const FontFace *f = &k_fonts[face];
    if (align) x -= text_w(face, s) / (align == 1 ? 2 : 1);
    for (; *s; s++) {
        if (*s < 32 || *s >= 127) continue;
        const FontGlyph *g = &f->g[*s - 32];
        const char *p = f->px + g->at;
        int n = g->w * g->h, i = 0;
        while (i < n) {
            char ch = *p++;
            int v, run = 1;
            if (ch >= 'a' && ch <= 'z') v = 0, run = ch - 'a' + 1;
            else if (ch >= '0' && ch <= '9') v = 15, run = ch - '0' + 2;
            else v = ch - 'A';
            for (int k = 0; k < run && i < n; k++, i++)
                if (v) blend_px(x + g->x + i % g->w, y + g->y + i / g->w, c, (float)v / 15.0f);
        }
        x += g->adv;
    }
}

static const uint8_t C_BG[3] = {20, 24, 32}, C_BAR[3] = {30, 36, 48}, C_TEXT[3] = {236, 239, 245}, C_DIM[3] = {150, 160, 176},
                     C_LOCK[3] = {104, 110, 122}, C_BTN[3] = {50, 60, 78}, C_HOVER[3] = {66, 104, 152}, C_PRESS[3] = {96, 156, 220},
                     C_ON[3] = {34, 112, 190}, C_OFF[3] = {36, 40, 48}, C_ACC[3] = {96, 204, 255}, C_WARN[3] = {226, 150, 40},
                     C_LINE[3] = {56, 64, 80};

// what the picture shows (a new picture when any of it changes)
typedef struct {
    int hover, row, flash, ptr;
    bool cal, ftouch, seated, lock[5];
    int height_cm, height_now, floor_mm, arm_cfg, arm_now, span_cm;
    bool floor_known;
    char msg[160];
} Shown;
static Shown g_shown;
static bool g_have_shown;

static bool locked(int e) { return k_el[e].lock && vr_config_locked(k_el[e].lock); }
static void button(int e, const char *label, bool on, const Shown *sh) {
    const Elem *el = &k_el[e];
    bool dis = locked(e);
    const uint8_t *c = dis ? C_OFF : sh->flash == e ? C_PRESS : sh->hover == e ? C_HOVER : on ? C_ON : C_BTN;
    rrect(el->x0, el->y0, el->x1, el->y1, 12, c, 1.0f, false);
    if (sh->hover == e && !dis) {  // (a light rim on the one pointed at)
        rrect(el->x0, el->y0, el->x1, el->y0 + 3, 2, C_ACC, 0.9f, false);
    }
    int face = 1;
    text(face, (el->x0 + el->x1) / 2, (el->y0 + el->y1) / 2 - k_fonts[face].line / 2 - 1, label, dis ? C_LOCK : C_TEXT, 1);
}
static void render(const Shown *sh) {
    memset(g_back, 0, sizeof g_back);
    rrect(0, 0, TW, TH, 28, C_BG, 0.94f, true);
    rrect(0, 0, TW, 94, 28, C_BAR, 1.0f, false);
    rrect(0, 60, TW, 94, 0, C_BAR, 1.0f, false);
    text(3, 34, 22, "Body & height", C_TEXT, 0);
    text(0, 34 + text_w(3, "Body & height") + 18, 36, "LegendsVR", C_DIM, 0);
    button(E_DONE, "Done", false, sh);
    rrect(24, 95, TW - 24, 97, 1, C_LINE, 1.0f, false);
    static const char *const label[NROWS] = {"Calibrate", "Height", "Floor", "Arm reach", "Posture", "View"};
    for (int r = 0; r < NROWS; r++) {
        int y = ROW_Y(r);
        if (r == sh->row) rrect(14, y + 18, 20, y + 72, 3, C_ACC, 1.0f, false);  // (the row the sticks work)
        static const int lk[NROWS] = {-1, 0, 1, 3, 2, -1};
        text(2, 34, y + 25, label[r], lk[r] >= 0 && sh->lock[lk[r]] ? C_LOCK : C_TEXT, 0);
    }
    char b[96];
    // calibrate
    {
        int y = ROW_Y(0);
        button(E_CAL, sh->cal ? "Cancel" : "Calibrate", sh->cal, sh);
        if (sh->cal) {
            text(0, 540, y + 14, "Arms out to the sides,", C_WARN, 0);
            text(0, 540, y + 46, "then pull a trigger", C_WARN, 0);
        } else {
            text(0, 540, y + 14, sh->seated ? "Sit up, arms out to the sides," : "Stand straight, arms out to the", C_DIM, 0);
            text(0, 540, y + 46, sh->seated ? "pull a trigger: your arm span" : "sides, pull a trigger", C_DIM, 0);
        }
    }
    // height
    {
        int y = ROW_Y(1);
        button(E_H_DEC, "-", false, sh), button(E_H_INC, "+", false, sh);
        snprintf(b, sizeof b, "%d cm", sh->height_cm > 0 ? sh->height_cm : sh->height_now);
        text(2, 436, y + 25, b, sh->lock[0] ? C_LOCK : C_TEXT, 1);
        button(E_H_AUTO, "Auto", sh->height_cm <= 0, sh);
        const char *l1 = sh->lock[0] ? "locked:" : sh->height_cm > 0 ? "set" : sh->seated ? (sh->span_cm > 0 ? "auto: from" : "auto: not") : "auto:";
        const char *l2 = sh->lock[0] ? "LEGENDSVR_HEIGHT" : sh->height_cm > 0 ? "by you" : sh->seated ? (sh->span_cm > 0 ? "your arm span" : "measured seated") : sh->floor_known ? "from the floor" : "no floor";
        text(0, 792, y + 14, l1, C_DIM, 0), text(0, 792, y + 46, l2, C_DIM, 0);
    }
    // floor
    {
        int y = ROW_Y(2);
        button(E_F_DEC, "-", false, sh), button(E_F_INC, "+", false, sh);
        snprintf(b, sizeof b, "%+.1f cm", sh->floor_mm / 10.0);
        if (sh->floor_mm % 10 == 0) snprintf(b, sizeof b, "%+d cm", sh->floor_mm / 10);
        text(2, 436, y + 25, b, sh->lock[1] ? C_LOCK : C_TEXT, 1);
        button(E_F_TOUCH, sh->ftouch ? "Cancel" : "Touch floor", sh->ftouch, sh);
        if (sh->lock[1]) text(0, 860, y + 14, "locked", C_DIM, 0);
        else if (sh->ftouch) text(0, 860, y + 14, "controller", C_WARN, 0), text(0, 860, y + 46, "on the floor", C_WARN, 0);
        else if (!sh->floor_known) text(0, 860, y + 14, "no floor", C_DIM, 0), text(0, 860, y + 46, "here", C_DIM, 0);
    }
    // arm reach
    {
        int y = ROW_Y(3);
        button(E_A_DEC, "-", false, sh), button(E_A_INC, "+", false, sh);
        snprintf(b, sizeof b, "x%.2f", (sh->arm_cfg > 0 ? sh->arm_cfg : sh->arm_now) / 100.0);
        text(2, 436, y + 25, b, sh->lock[3] ? C_LOCK : C_TEXT, 1);
        button(E_A_AUTO, "Auto", sh->arm_cfg <= 0, sh);
        char l2[64];
        snprintf(l2, sizeof l2, "span %d cm", sh->span_cm);
        text(0, 792, y + 14, sh->lock[3] ? "locked:" : sh->arm_cfg > 0 ? "set by you" : "auto: from", C_DIM, 0);
        text(0, 792, y + 46, sh->lock[3] ? "LEGENDSVR_ARM_SCALE" : sh->arm_cfg > 0 ? "(Auto: fits)" : sh->span_cm > 0 ? l2 : "your height", C_DIM, 0);
    }
    // posture
    {
        int y = ROW_Y(4);
        button(E_STAND, "Standing", !sh->seated, sh), button(E_SEAT, "Seated", sh->seated, sh);
        text(0, 710, y + 14, sh->seated ? "height not measured," : "eyes from the floor,", C_DIM, 0);
        text(0, 710, y + 46, sh->seated ? "crouching off" : "crouch to crouch", C_DIM, 0);
    }
    button(E_RECENTER, "Recenter", false, sh), button(E_RESET, "Reset all", false, sh);
    rrect(24, 643, TW - 24, 645, 1, C_LINE, 1.0f, false);
    if (sh->msg[0]) text(0, 34, 662, sh->msg, C_ACC, 0);
    else text(0, 34, 662, "Trigger: press.  Stick: rows, -/+.  Hold the menu button 1 s: close.", C_DIM, 0);
}

static void shown_now(Shown *sh) {
    memset(sh, 0, sizeof *sh);
    sh->hover = g_hover, sh->row = g_row, sh->flash = now_s() < g_flash_until ? g_flash : -1, sh->ptr = g_ptr;
    sh->cal = g_cal, sh->ftouch = g_ftouch, sh->seated = vr_seated();
    static const char *const lk[5] = {"HEIGHT", "FLOOR_OFFSET", "SEATED", "ARM_SCALE", "ARM_SPAN"};
    for (int i = 0; i < 5; i++) sh->lock[i] = vr_config_locked(lk[i]);
    sh->height_cm = (int)lroundf(vr_height_cm());
    sh->height_now = (int)lroundf(vr_user_height() * 100.0f);
    sh->floor_mm = (int)lroundf(vr_floor_offset() * 1000.0f);
    sh->floor_known = g_floor_seen;
    sh->arm_cfg = (int)lroundf(vr_arm_scale_cfg() * 100.0f);
    sh->arm_now = (int)lroundf(vr_arm_scale_now() * 100.0f);
    sh->span_cm = (int)lroundf(vr_arm_span() * 100.0f);
    if (now_s() < g_msg_until) snprintf(sh->msg, sizeof sh->msg, "%s", g_msg);
}
static void refresh(void) {
    Shown sh;
    shown_now(&sh);
    if (g_have_shown && !memcmp(&sh, &g_shown, sizeof sh)) return;
    g_shown = sh, g_have_shown = true;
    render(&sh);
    pthread_mutex_lock(&g_mlock);
    memcpy(g_front, g_back, sizeof g_front);
    g_ver++;
    pthread_mutex_unlock(&g_mlock);
}
unsigned vr_menu_pixels(uint8_t *dst, unsigned have) {
    pthread_mutex_lock(&g_mlock);
    unsigned v = g_ver;
    if (v != have) memcpy(dst, g_front, sizeof g_front);
    pthread_mutex_unlock(&g_mlock);
    return v;
}
bool vr_menu_view(VrMenuView *out) {
    if (!g_open) return false;
    pthread_mutex_lock(&g_mlock);
    *out = g_view;
    out->ver = g_ver;
    pthread_mutex_unlock(&g_mlock);
    out->open = true;
    return true;
}

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_msg, sizeof g_msg, fmt, ap);
    va_end(ap);
    g_msg_until = now_s() + 8.0;
    VLOG("menu: %s\n", g_msg);
}

// ---- the settings: into legendsvr.ini (the ones no environment variable sets)
static void save(void) {
    char v[5][32];
    const char *keys[5], *vals[5];
    int n = 0;
    if (!vr_config_locked("HEIGHT")) {
        if (vr_height_cm() > 0) snprintf(v[n], sizeof v[n], "%.0f", vr_height_cm());
        else snprintf(v[n], sizeof v[n], "auto");
        keys[n] = "height", vals[n] = v[n], n++;
    }
    if (!vr_config_locked("FLOOR_OFFSET")) {
        float fo = roundf(vr_floor_offset() * 1000.0f) / 10.0f;
        snprintf(v[n], sizeof v[n], "%g", fabsf(fo) < 0.05f ? 0.0f : fo);
        keys[n] = "floor_offset", vals[n] = v[n], n++;
    }
    if (!vr_config_locked("SEATED")) snprintf(v[n], sizeof v[n], "%d", vr_seated() ? 1 : 0), keys[n] = "seated", vals[n] = v[n], n++;
    if (!vr_config_locked("ARM_SPAN")) snprintf(v[n], sizeof v[n], "%.0f", vr_arm_span() * 100.0f), keys[n] = "arm_span", vals[n] = v[n], n++;
    if (!vr_config_locked("ARM_SCALE")) {
        if (vr_arm_scale_cfg() > 0) snprintf(v[n], sizeof v[n], "%.2f", vr_arm_scale_cfg());
        else snprintf(v[n], sizeof v[n], "auto");
        keys[n] = "arm_scale", vals[n] = v[n], n++;
    }
    bool ok = vr_config_save(n, keys, vals);
    char line[256] = "";
    for (int i = 0; i < n; i++) snprintf(line + strlen(line), sizeof line - strlen(line), "%s%s = %s", i ? ", " : "", keys[i], vals[i]);
    VLOG("menu: %s legendsvr.ini: %s\n", ok ? "saved to" : "couldn't write", line);
    g_dirty = false;
}
static void changed(void) { g_dirty = true, g_last_change = now_s(); }

// ---- where the panel goes, and what a ray hits on it
static void place(const VrViews *v, bool screen) {
    VrMenuView m = g_view;
    m.screen = screen;
    if (screen) {  // (on the cinema screen: its middle, a bit before it - the screen's own 16:9 size)
        float sw, sh, sd;
        vr_screen_rect(16, 9, &sw, &sh, &sd);
        m.w = fminf(sw * 0.55f, sh * 0.9f * TW / TH), m.h = m.w * TH / TW;
        m.c[0] = 0, m.c[1] = 0, m.c[2] = -sd + 0.002f;
        m.r[0] = 1, m.r[1] = 0, m.r[2] = 0, m.u[0] = 0, m.u[1] = 1, m.u[2] = 0;
    } else {  // (ahead of your eyes, a bit below them, facing you - and left there)
        float f[3] = {0, 0, -1}, q[4];
        memcpy(q, v->head.q, sizeof q);
        float x = q[0], y = q[1], z = q[2], w = q[3];  // (the head's -z, level)
        f[0] = -(2 * (x * z + w * y)), f[2] = -(1 - 2 * (x * x + y * y));
        float l = sqrtf(f[0] * f[0] + f[2] * f[2]);
        if (l < 1e-3f) f[0] = 0, f[2] = -1, l = 1;
        f[0] /= l, f[2] /= l;
        m.w = PANEL_W, m.h = PANEL_W * TH / TW;
        m.c[0] = v->head.p[0] + f[0] * PANEL_D, m.c[1] = v->head.p[1] - PANEL_DROP, m.c[2] = v->head.p[2] + f[2] * PANEL_D;
        m.r[0] = -f[2], m.r[1] = 0, m.r[2] = f[0], m.u[0] = 0, m.u[1] = 1, m.u[2] = 0;
    }
    pthread_mutex_lock(&g_mlock);
    g_view = m;
    pthread_mutex_unlock(&g_mlock);
}
static void qaxis(const float q[4], const float v[3], float o[3]) {
    float x = q[0], y = q[1], z = q[2], w = q[3];
    float tx = 2 * (y * v[2] - z * v[1]), ty = 2 * (z * v[0] - x * v[2]), tz = 2 * (x * v[1] - y * v[0]);
    o[0] = v[0] + w * tx + (y * tz - z * ty), o[1] = v[1] + w * ty + (z * tx - x * tz), o[2] = v[2] + w * tz + (x * ty - y * tx);
}
// a hand's ray: its aim pose (else its grip's -z)
static bool ray_of(const VrViews *v, int h, float o[3], float d[3]) {
    static const float fz[3] = {0, 0, -1};
    const VrPose *p = v->aim_valid[h] ? &v->aim[h] : v->hand_valid[h] ? &v->hand[h] : NULL;
    if (!p) return false;
    memcpy(o, p->p, 12);
    qaxis(p->q, fz, d);
    return true;
}
// the ray on the panel: its place in the picture (pixels) - false: it misses
static bool hit(const VrMenuView *m, const float o[3], const float d[3], float *px, float *py, float p[3]) {
    float n[3] = {m->r[1] * m->u[2] - m->r[2] * m->u[1], m->r[2] * m->u[0] - m->r[0] * m->u[2], m->r[0] * m->u[1] - m->r[1] * m->u[0]};
    float dn = d[0] * n[0] + d[1] * n[1] + d[2] * n[2];
    if (dn > -1e-4f) return false;  // (pointing away, or at its back)
    float t = ((m->c[0] - o[0]) * n[0] + (m->c[1] - o[1]) * n[1] + (m->c[2] - o[2]) * n[2]) / dn;
    if (t <= 0) return false;
    for (int i = 0; i < 3; i++) p[i] = o[i] + d[i] * t;
    float rel[3] = {p[0] - m->c[0], p[1] - m->c[1], p[2] - m->c[2]};
    float lx = (rel[0] * m->r[0] + rel[1] * m->r[1] + rel[2] * m->r[2]) / m->w + 0.5f;
    float ly = 0.5f - (rel[0] * m->u[0] + rel[1] * m->u[1] + rel[2] * m->u[2]) / m->h;
    *px = lx * TW, *py = ly * TH;
    return lx >= 0 && lx <= 1 && ly >= 0 && ly <= 1;
}
static int elem_at(float x, float y) {
    for (int e = 0; e < E_N; e++)
        if (x >= k_el[e].x0 - 4 && x <= k_el[e].x1 + 4 && y >= k_el[e].y0 - 4 && y <= k_el[e].y1 + 4) return locked(e) ? -1 : e;
    return -1;
}
// (tests: an element's middle, local space)
static void elem_point(int e, float out[3]) {
    VrMenuView m = g_view;
    float lx = ((k_el[e].x0 + k_el[e].x1) * 0.5f / TW - 0.5f) * m.w, ly = (0.5f - (k_el[e].y0 + k_el[e].y1) * 0.5f / TH) * m.h;
    for (int i = 0; i < 3; i++) out[i] = m.c[i] + m.r[i] * lx + m.u[i] * ly;
}

// ---- what the controls do
static void set_open(bool on) {
    if (on == g_open) return;
    if (!on) {
        g_cal = g_ftouch = false;
        if (g_dirty) save();
    }
    g_open = on, g_hover = -1, g_need_place = on;
    vr_haptic(0, 0.5f, 0.06f), vr_haptic(1, 0.5f, 0.06f);
    VLOG("menu: %s\n", on ? "open - the controllers are the menu's" : "closed");
}
static void act(int e) {
    if (e < 0 || locked(e)) return;
    g_flash = e, g_flash_until = now_s() + 0.15;
    float cm = vr_height_cm() > 0 ? vr_height_cm() : roundf(vr_user_height() * 100.0f);
    float arm = vr_arm_scale_cfg() > 0 ? vr_arm_scale_cfg() : roundf(vr_arm_scale_now() * 100.0f) / 100.0f;
    switch (e) {
    case E_DONE: set_open(false); return;
    case E_CAL:
        g_cal = !g_cal, g_ftouch = false;
        if (g_cal) say("%s, arms out to the sides, then pull a trigger.", vr_seated() ? "Sit up straight" : "Stand straight");
        else say("Calibration cancelled.");
        return;
    case E_H_DEC: case E_H_INC:
        vr_set_height_cm(fminf(fmaxf(cm + (e == E_H_INC ? 1.0f : -1.0f), 100.0f), 230.0f));
        VLOG("menu: height %.0f cm\n", vr_height_cm());
        break;
    case E_H_AUTO: vr_set_height_cm(0); say("Height: auto (%s).", vr_seated() ? "seated: from your arm span" : "measured from the floor"); break;
    case E_F_DEC: case E_F_INC:
        vr_set_floor_offset(fminf(fmaxf(roundf(vr_floor_offset() * 100.0f) / 100.0f + (e == E_F_INC ? 0.01f : -0.01f), -0.5f), 0.5f));
        VLOG("menu: floor %+.0f cm\n", vr_floor_offset() * 100.0f);
        break;
    case E_F_TOUCH:
        g_ftouch = !g_ftouch, g_cal = false;
        if (g_ftouch) say("Put a controller on the floor and pull its trigger.");
        else say("Floor touch cancelled.");
        return;
    case E_A_DEC: case E_A_INC:
        vr_set_arm_scale(fminf(fmaxf(arm + (e == E_A_INC ? 0.01f : -0.01f), 0.3f), 2.0f));
        VLOG("menu: arm reach x%.2f\n", vr_arm_scale_cfg());
        break;
    case E_A_AUTO: vr_set_arm_scale(0); say("Arm reach: auto (%s).", vr_arm_span() > 0 ? "from your arm span" : "from your height"); break;
    case E_STAND: vr_set_seated(false); break;
    case E_SEAT: vr_set_seated(true); break;
    case E_RECENTER: vr_camera_recenter_here(); say("Recentered: ahead is where you face now."); return;
    case E_RESET:
        if (!vr_config_locked("HEIGHT")) vr_set_height_cm(0);
        if (!vr_config_locked("FLOOR_OFFSET")) vr_set_floor_offset(0);
        if (!vr_config_locked("ARM_SCALE")) vr_set_arm_scale(0);
        if (!vr_config_locked("ARM_SPAN")) vr_set_arm_span(0);
        if (!vr_config_locked("SEATED")) vr_set_seated(false);
        say("Back to the defaults (the calibration forgotten).");
        break;
    }
    changed();
}
static void calibrate(const VrViews *v) {
    if (!v->hand_valid[0] || !v->hand_valid[1]) { say("Calibrate needs both controllers."); return; }
    const float *a = v->hand[0].p, *b = v->hand[1].p, *hd = v->head.p;
    float span = sqrtf((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
    float la = hd[1] - a[1], lb = hd[1] - b[1];
    if (span < 0.9f || span > 2.5f || la > 0.6f || lb > 0.6f || la < -0.3f || lb < -0.3f) {
        say("Arms further out, level with your shoulders - trigger again.");
        vr_haptic(0, 0.3f, 0.05f), vr_haptic(1, 0.3f, 0.05f);
        return;  // (still waiting)
    }
    g_cal = false;
    float eye = v->floor_valid ? v->eye_floor - vr_floor_offset() : 0;  // (your eyes over the real floor)
    char hs[64] = "";
    if (!vr_seated() && !vr_config_locked("HEIGHT")) {
        if (eye > 1.0f && eye < 2.3f) vr_set_height_cm(roundf(eye / 0.00935f)), snprintf(hs, sizeof hs, "height %.0f cm, ", vr_height_cm());
        else snprintf(hs, sizeof hs, "%s", eye > 0 ? "(stand up for your height) " : "(no floor: height kept) ");
    }
    if (!vr_config_locked("ARM_SPAN")) vr_set_arm_span(roundf(span * 100.0f) / 100.0f);
    if (!vr_config_locked("ARM_SCALE")) vr_set_arm_scale(0);
    say("Calibrated: %sarm span %.0f cm.", hs, span * 100.0f);
    VLOG("menu: calibration - your eyes %.3f m over the floor, controllers %.3f m apart (%.3f / %.3f m under your eyes)\n", eye, span, la, lb);
    vr_haptic(0, 0.6f, 0.12f), vr_haptic(1, 0.6f, 0.12f);
    changed();
    save();
}
static void floor_touch(const VrViews *v, int h) {
    if (!v->floor_valid || !v->hand_valid[h]) { say("No floor from the headset here: nudge it with - / +."); g_ftouch = false; return; }
    float floor_y = v->head.p[1] - v->eye_floor;               // (the headset's floor, local space)
    float off = v->hand[h].p[1] - floor_y - 0.04f;             // (the grip's middle ~4 cm over what touches the floor)
    if (fabsf(off) > 0.5f) { say("That's %.0f cm off the headset's floor: put it on the floor.", off * 100.0f); return; }
    g_ftouch = false;
    off = roundf(off * 1000.0f) / 1000.0f;
    vr_set_floor_offset(fabsf(off) < 0.0005f ? 0.0f : off);
    say("Floor set: %+.1f cm from the headset's.", vr_floor_offset() * 100.0f);
    vr_haptic(h, 0.6f, 0.1f);
    changed();
}

int vr_menu_input(const VrViews *v, const VrMenuIn *in) {
    double t = now_s();
    int ret = 0;
    // the gesture: + held a second (a short press: + to the game once let go); both stick buttons held a second
    static bool plus_was, plus_long, sticks_was, sticks_long;
    static double plus_t0, sticks_t0, tap_until;
    if (in->plus && !plus_was) plus_t0 = t, plus_long = false;
    if (in->plus && !plus_long && t - plus_t0 >= 1.0) plus_long = true, set_open(!g_open);
    if (!in->plus && plus_was && !plus_long && !g_open) tap_until = t + 0.12, VLOG("menu button: a short press - + to the game\n");
    plus_was = in->plus;
    if (in->sticks && !sticks_was) sticks_t0 = t, sticks_long = false;
    if (in->sticks && !sticks_long && t - sticks_t0 >= 1.0) sticks_long = true, set_open(!g_open);
    sticks_was = in->sticks;
    if (t < tap_until) ret |= VR_MENU_PLUS;
    if (!g_open) {
        if (g_dirty && t > g_last_change + 1.5) save();
        return ret;
    }
    ret |= VR_MENU_TAKES;
    g_floor_seen = v->floor_valid;
    bool screen = !vr_head_tracked_now();
    if (!v->valid && !screen) return ret;
    if (g_need_place || g_view.screen != screen) place(v, screen), g_need_place = false;
    // the triggers: a pull (past 0.75, let go under 0.35)
    static bool down[2];
    bool edge[2];
    for (int h = 0; h < 2; h++) {
        bool d = down[h] ? in->trigger[h] > 0.35f : in->trigger[h] > 0.75f;
        edge[h] = d && !down[h], down[h] = d;
    }
    // the pointer: the hand whose trigger was pulled last (the right one first)
    for (int h = 0; h < 2; h++) if (edge[h] && h != g_ptr && !g_cal && !g_ftouch) g_ptr = h;
    VrMenuView m = g_view;
    float o[3], d[3], px = 0, py = 0, p[3];
    bool have_ray = ray_of(v, g_ptr, o, d), on = have_ray && hit(&m, o, d, &px, &py, p);
    int hv = on ? elem_at(px, py) : -1;
    if (hv != g_hover) {
        if (hv >= 0) vr_haptic(g_ptr, 0.15f, 0.012f);
        g_hover = hv;
    }
    if (hv >= 0 && k_el[hv].row >= 0) g_row = k_el[hv].row;
    pthread_mutex_lock(&g_mlock);
    g_view.hit = on, g_view.hu = px / TW, g_view.hv = py / TH;
    g_view.ray = have_ray;
    if (have_ray) for (int i = 0; i < 3; i++) g_view.ro[i] = o[i], g_view.re[i] = on ? p[i] : o[i] + d[i] * 1.5f;
    pthread_mutex_unlock(&g_mlock);
    // presses
    static int held = -1;
    static double rep_at;
    for (int h = 0; h < 2; h++) {
        if (!edge[h]) continue;
        if (g_cal && !(h == g_ptr && hv == E_CAL)) { calibrate(v); continue; }
        if (g_ftouch && !(h == g_ptr && hv == E_F_TOUCH)) { floor_touch(v, h); continue; }
        if (h != g_ptr || hv < 0) continue;
        vr_haptic(h, 0.4f, 0.02f);
        act(hv);
        if (!g_open) return ret;
        held = k_el[hv].rep ? hv : -1, rep_at = t + 0.45;
    }
    if (held >= 0 && (!down[g_ptr] || hv != held)) held = -1;
    if (held >= 0 && t >= rep_at) act(held), rep_at = t + 0.09;
    // the sticks: up / down a row (a flick), left / right changes it (held: repeats)
    {
        float sx = fabsf(in->stick[0][0]) > fabsf(in->stick[1][0]) ? in->stick[0][0] : in->stick[1][0];
        float sy = fabsf(in->stick[0][1]) > fabsf(in->stick[1][1]) ? in->stick[0][1] : in->stick[1][1];
        static bool ry = true;
        static int sdir;
        static double srep;
        if (fabsf(sy) < 0.3f) ry = true;
        else if (ry && fabsf(sy) > 0.7f && fabsf(sy) > fabsf(sx)) ry = false, g_row = (g_row + (sy > 0 ? NROWS - 1 : 1)) % NROWS, vr_haptic(g_ptr, 0.15f, 0.012f);
        int dir = sx > 0.7f ? 1 : sx < -0.7f ? -1 : 0;
        if (fabsf(sx) < 0.3f) sdir = 0;
        if (dir && (dir != sdir || t >= srep)) {
            static const int dec[NROWS] = {-1, E_H_DEC, E_F_DEC, E_A_DEC, E_STAND, -1}, inc[NROWS] = {-1, E_H_INC, E_F_INC, E_A_INC, E_SEAT, -1};
            int e = dir > 0 ? inc[g_row] : dec[g_row];
            if (e >= 0) act(e);
            srep = t + (dir != sdir ? 0.45 : 0.09), sdir = dir;
        }
    }
    if (in->b) {  // (B: back - closes it, a waiting calibration first)
        static double bt;
        if (t > bt + 0.4) {
            bt = t;
            if (g_cal || g_ftouch) g_cal = g_ftouch = false, say("Cancelled.");
            else set_open(false);
        }
    }
    if (g_dirty && t > g_last_change + 1.5) save();
    if (g_open) refresh();
    return ret;
}

// ---- LEGENDSVR_TEST_MENU=<script>[@<present>]: tests without a headset or controllers. Once the player's body has been
// posed for 5 s after <present> (default 600) - "@<present>!": at that present, whatever is shown (the title's cinema
// screen) - each line "<presents from then> <command> [args]":
//   menu <presents>           + held that long (a second or more opens / closes the menu; shorter: a press for the game)
//   point <l|r> <element>     that hand ahead at chest height, aiming at the element's middle (done cal h- h+ hauto f- f+
//                             ftouch a- a+ aauto stand seat recenter reset), until the next hand command
//   trigger <l|r> [presents]  that trigger pulled (default 8)
//   stick <l|r> <x> <y> <presents>
//   tpose [span]              arms out to the sides: the controllers <span> m apart (1.55), 0.20 m under the eyes
//   floor <l|r> <m>           that hand down, its grip <m> over the headset's floor (the other ahead)
//   rest                      both hands ahead at chest height, aiming down
//   button <name> <presents>  a game button held (a b x y lstick rstick l r zl zr plus minus): what the game gets is logged
//   view <eye|front|left|right|back|above>   the picture from there (camera.c: the body from outside)
//   pitch <degrees>           the views looking up (+) / down (-) that much (0: as the head is)
//   shot <name>               the headset's eye 0 to legendsvr_menu_<name>.ppm
//   log <text>                the menu's values now
//   end                       "menu test: done"
typedef struct { long at; char cmd[12], a[48]; float f[3]; } TestLine;
static struct {
    int n, next;
    TestLine *l;
    long start, t0;
    bool now;                   // ("@<present>!": from that present, the body or not - the title's cinema screen)
    int mode, hand, elem;       // (hand commands: 0 rest, 1 point, 2 tpose, 3 floor)
    float span, fy;
    long plus_until, trig_until[2], stick_until[2], btn_until;
    float stick[2][2];
    uint64_t btn;
} g_t;
static const char *const k_btn[] = {"a", "b", "x", "y", "lstick", "rstick", "l", "r", "zl", "zr", "plus", "minus"};
static void test_load(void) {
    static bool tried;
    if (tried) return;
    tried = true;
    const char *e = getenv("LEGENDSVR_TEST_MENU");
    if (!e || !*e) return;
    char path[1024];
    snprintf(path, sizeof path, "%s", e);
    char *at = strrchr(path, '@');
    g_t.start = 600;
    if (at) *at = 0, g_t.start = atol(at + 1), g_t.now = strchr(at + 1, '!') != NULL;
    FILE *f = fopen(path, "r");
    if (!f) { VLOG("menu test: can't read %s\n", path); return; }
    g_t.l = calloc(512, sizeof *g_t.l);
    char line[256];
    while (g_t.l && g_t.n < 512 && fgets(line, sizeof line, f)) {
        TestLine *t = &g_t.l[g_t.n];
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (*s == '#' || *s == '\n' || !*s) continue;
        int k = 0;
        if (sscanf(s, "%ld %11s %n", &t->at, t->cmd, &k) < 2) continue;
        s += k;
        for (char *e2 = s + strlen(s); e2 > s && (e2[-1] == '\n' || e2[-1] == '\r' || e2[-1] == ' '); ) *--e2 = 0;
        snprintf(t->a, sizeof t->a, "%s", s);
        char w0[48] = "";
        if (sscanf(s, "%47s %f %f %f", w0, &t->f[0], &t->f[1], &t->f[2]) < 1) w0[0] = 0;
        g_t.n++;
    }
    fclose(f);
    g_t.mode = 0, g_t.span = 1.55f;
    VLOG("menu test: %d lines from %s, from present %ld\n", g_t.n, path, g_t.start);
}
static void look_q(const float d[3], float q[4]) {  // (the turn whose -z is d, its +y up as near as can be)
    float z[3] = {-d[0], -d[1], -d[2]}, up[3] = {0, 1, 0};
    if (fabsf(z[1]) > 0.98f) up[0] = 0, up[1] = 0, up[2] = -1;
    float x[3] = {up[1] * z[2] - up[2] * z[1], up[2] * z[0] - up[0] * z[2], up[0] * z[1] - up[1] * z[0]};
    float l = sqrtf(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
    for (int i = 0; i < 3; i++) x[i] /= l;
    float y[3] = {z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0]};
    float tr = x[0] + y[1] + z[2];
    if (tr > 0) {
        float s = sqrtf(tr + 1) * 2;
        q[3] = s / 4, q[0] = (y[2] - z[1]) / s, q[1] = (z[0] - x[2]) / s, q[2] = (x[1] - y[0]) / s;
    } else if (x[0] > y[1] && x[0] > z[2]) {
        float s = sqrtf(1 + x[0] - y[1] - z[2]) * 2;
        q[3] = (y[2] - z[1]) / s, q[0] = s / 4, q[1] = (y[0] + x[1]) / s, q[2] = (z[0] + x[2]) / s;
    } else if (y[1] > z[2]) {
        float s = sqrtf(1 + y[1] - x[0] - z[2]) * 2;
        q[3] = (z[0] - x[2]) / s, q[0] = (y[0] + x[1]) / s, q[1] = s / 4, q[2] = (z[1] + y[2]) / s;
    } else {
        float s = sqrtf(1 + z[2] - x[0] - y[1]) * 2;
        q[3] = (x[1] - y[0]) / s, q[0] = (z[0] + x[2]) / s, q[1] = (z[1] + y[2]) / s, q[2] = s / 4;
    }
}
static void test_log(const char *what) {
    VLOG("menu test: %s: height %s%.0f cm (in use %.1f cm), floor %+.1f cm, arm reach %s x%.3f, arm span %.0f cm, %s, eyes %.3f m "
         "over the floor, the drawn eye %.3f m over the character's feet\n",
         what, vr_height_cm() > 0 ? "" : "auto, ", vr_height_cm(), vr_user_height() * 100.0f, vr_floor_offset() * 100.0f,
         vr_arm_scale_cfg() > 0 ? "set" : "auto", vr_arm_scale_now(), vr_arm_span() * 100.0f, vr_seated() ? "seated" : "standing",
         vr_eye_over_floor(), vr_test_eye_feet());
}
uint64_t vr_menu_test(VrViews *v, VrMenuIn *in) {
    test_load();
    if (!g_t.n || !v->valid) return 0;
    long pr = (long)vr_present_count;
    if (!g_t.t0) {
        static long since;
        float hp[3], hf[3], hu[3];
        if (g_t.now && pr >= g_t.start) g_t.t0 = pr, VLOG("menu test: started at present %ld\n", pr);
        else if (pr < g_t.start || !vr_body_head(hp, hf, hu)) since = 0;
        else if (!since) since = pr;
        else if (pr > since + 300) g_t.t0 = pr, VLOG("menu test: started at present %ld\n", pr);
        if (!g_t.t0) return 0;
    }
    long k = pr - g_t.t0;
    while (g_t.next < g_t.n && g_t.l[g_t.next].at <= k) {
        TestLine *t = &g_t.l[g_t.next++];
        char w[48] = "";
        sscanf(t->a, "%47s", w);
        int h = w[0] == 'l' ? 0 : 1;
        VLOG("menu test: %ld %s %s\n", t->at, t->cmd, t->a);
        if (!strcmp(t->cmd, "menu")) g_t.plus_until = pr + (long)atof(t->a);
        else if (!strcmp(t->cmd, "point")) {
            char en[32] = "";
            sscanf(t->a, "%*s %31s", en);
            g_t.mode = 1, g_t.hand = h, g_t.elem = -1;
            for (int e = 0; e < E_N; e++) if (!strcmp(en, k_el[e].name)) g_t.elem = e;
            if (g_t.elem < 0) VLOG("menu test: no element %s\n", en);
        } else if (!strcmp(t->cmd, "trigger")) {
            float n = 8;
            sscanf(t->a, "%*s %f", &n);
            g_t.trig_until[h] = pr + (long)n;
        } else if (!strcmp(t->cmd, "stick")) {
            float x = 0, y = 0, n = 10;
            sscanf(t->a, "%*s %f %f %f", &x, &y, &n);
            g_t.stick[h][0] = x, g_t.stick[h][1] = y, g_t.stick_until[h] = pr + (long)n;
        } else if (!strcmp(t->cmd, "tpose")) {
            g_t.mode = 2;
            if (atof(t->a) > 0.5) g_t.span = (float)atof(t->a);
        } else if (!strcmp(t->cmd, "floor")) {
            float m = 0.04f;
            sscanf(t->a, "%*s %f", &m);
            g_t.mode = 3, g_t.hand = h, g_t.fy = m;
        } else if (!strcmp(t->cmd, "rest")) g_t.mode = 0;
        else if (!strcmp(t->cmd, "button")) {
            char bn[16] = "";
            float n = 10;
            sscanf(t->a, "%15s %f", bn, &n);
            g_t.btn = 0;
            for (size_t i = 0; i < sizeof k_btn / sizeof *k_btn; i++) if (!strcmp(bn, k_btn[i])) g_t.btn = 1ull << i;
            g_t.btn_until = pr + (long)n;
        } else if (!strcmp(t->cmd, "view")) {
            static const char *const vn[6] = {"eye", "front", "left", "right", "back", "above"};
            for (int i = 0; i < 6; i++) if (!strcmp(w, vn[i])) g_tview = i;
        } else if (!strcmp(t->cmd, "pitch")) g_tpitch = (float)atof(w);
        else if (!strcmp(t->cmd, "shot")) {
            pthread_mutex_lock(&g_mlock);
            snprintf(g_shot, sizeof g_shot, "legendsvr_menu_%s.ppm", w);
            pthread_mutex_unlock(&g_mlock);
        } else if (!strcmp(t->cmd, "log")) test_log(t->a);
        else if (!strcmp(t->cmd, "end")) VLOG("menu test: done\n");
    }
    // the made-up controllers, from where your head is now (local space: +x right, +y up, -z ahead)
    const float *hp = v->head.p;
    for (int h = 0; h < 2; h++) {
        float side = h ? 1.0f : -1.0f, pos[3], dir[3] = {0, -0.7f, -0.7f};
        pos[0] = hp[0] + side * 0.2f, pos[1] = hp[1] - 0.45f, pos[2] = hp[2] - 0.3f;  // (rest: ahead at the chest, aiming down)
        if (g_t.mode == 1 && h == g_t.hand) {
            pos[0] = hp[0] + side * 0.18f, pos[1] = hp[1] - 0.38f, pos[2] = hp[2] - 0.32f;
            if (g_t.elem >= 0 && g_open) {
                float tgt[3];
                elem_point(g_t.elem, tgt);
                for (int i = 0; i < 3; i++) dir[i] = tgt[i] - pos[i];
            } else dir[0] = 0, dir[1] = 0, dir[2] = -1;
        } else if (g_t.mode == 2) {
            pos[0] = hp[0] + side * g_t.span * 0.5f, pos[1] = hp[1] - 0.20f, pos[2] = hp[2] + 0.03f;
            dir[0] = 0, dir[1] = 0, dir[2] = -1;
        } else if (g_t.mode == 3 && h == g_t.hand && v->floor_valid) {
            pos[0] = hp[0] + side * 0.2f, pos[1] = hp[1] - v->eye_floor + g_t.fy, pos[2] = hp[2] - 0.25f;
            dir[0] = 0, dir[1] = -1, dir[2] = -0.05f;
        }
        float l = sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
        for (int i = 0; i < 3; i++) dir[i] /= l;
        VrPose p;
        look_q(dir, p.q);
        memcpy(p.p, pos, 12);
        v->hand_valid[h] = v->aim_valid[h] = true;
        v->hand[h] = p, v->aim[h] = p;
        v->vel_valid[h] = v->avel_valid[h] = false;
        float tr = pr < g_t.trig_until[h] ? 1.0f : 0.0f;
        in->trigger[h] = tr, v->fingers[h].trigger = tr;
        if (pr < g_t.stick_until[h]) in->stick[h][0] = g_t.stick[h][0], in->stick[h][1] = g_t.stick[h][1];
    }
    if (pr < g_t.plus_until) in->plus = true;
    return pr < g_t.btn_until ? g_t.btn : 0;
}
int vr_menu_test_view(void) { return g_tview; }
float vr_menu_test_pitch(void) { return g_tpitch; }
bool vr_menu_shot(uint64_t present, char *name, size_t n) {
    (void)present;
    if (!g_shot[0]) return false;
    pthread_mutex_lock(&g_mlock);
    snprintf(name, n, "%s", g_shot);
    g_shot[0] = 0;
    pthread_mutex_unlock(&g_mlock);
    return name[0] != 0;
}
