// legendsvr.ini in the game folder: the mod's settings without environment variables. "key = value" lines (the
// LEGENDSVR_ prefix optional, any case; "#" starts a comment); an environment variable that is set wins. Written with
// every setting commented out (the defaults) when there is none. The height menu (menu.c) writes its settings back into
// it (vr_config_save): their lines changed in place, every other line - comments too - kept.
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "plat.h"
#include "vrmod.h"

static const char k_template[] =
    "# LegendsVR " LEGENDSVR_VERSION " settings (https://github.com/MrWifi1143/LegendsVR - README.md says more about each).\n"
    "# Take the # off a line to change it; the values shown are the defaults. LegendsVR = 0 turns the mod off.\n"
    "\n"
    "# 0: cinema mode only, even in Legends: Arceus\n"
    "# camera = 1\n"
    "# 0: mono, one view for both eyes (smoother at 30 fps, no depth)\n"
    "# stereo = 1\n"
    "# 1: keep the game camera's pitch (your head adds to it)\n"
    "# keep_pitch = 0\n"
    "# game units per meter of head movement\n"
    "# world_scale = 1\n"
    "# Your body (the height menu sets these - hold the menu button a second in the headset):\n"
    "# your height (cm), for matching it to the character's: your reach becomes its reach (auto: measured from the floor)\n"
    "# height = auto\n"
    "# cm the headset's floor is off (+: the real floor is higher than it says)\n"
    "# floor_offset = 0\n"
    "# 1: you play seated - your height isn't measured (set it, or the calibration takes it from your arm span), no crouching\n"
    "# seated = 0\n"
    "# your arm span, cm from controller to controller with your arms out to the sides (0: from your height)\n"
    "# arm_span = 0\n"
    "# your hands' reach x this (auto: the character's arm straight where yours is - from your arm span; 1: your hands' real reach)\n"
    "# arm_scale = auto\n"
    "# 0: your movement 1:1 in meters, whatever your height and the character's\n"
    "# match_height = 1\n"
    "# how far ahead the head pose is predicted (default: the measured delay from a camera update to its image -...\n"
    "# predict_ms = \n"
    "# cinema screen width and distance, meters\n"
    "# screen_m = 3.2\n"
    "# distance_m = 2.2\n"
    "# 0: the game's third-person camera (head-tracked around it)\n"
    "# first_person = 1\n"
    "# the eyes above / in front of the head joint, meters\n"
    "# eye_up = 0.08\n"
    "# eye_forward = 0.10\n"
    "# seconds the eyes take to follow the character's head (a running stride's bob stays out: 12 cm of it...\n"
    "# head_settle = 0.5\n"
    "# before the head is known: eyes this high above the feet, this far ahead\n"
    "# eye_height = 1.45\n"
    "# face_offset = 0.12\n"
    "# the near plane in first person, meters\n"
    "# near = 0.03\n"
    "# first person: hands (just them, at the controllers), arms (the body, arms reaching for the controllers), game\n"
    "# body = hands\n"
    "# controller: from the grip / trigger / touch even with hand tracking; off: the hands open\n"
    "# fingers = tracking\n"
    "# arms: 0 keeps the game's animation on the upper body (the run's lean and twist)\n"
    "# still_upper = 1\n"
    "# 0: the arms as the game animates them\n"
    "# ik = 1\n"
    "# 0: keep the character's head in first person\n"
    "# hide_head = 1\n"
    "# degrees the chest may turn toward your view (0: never)\n"
    "# body_turn = 70\n"
    "# the game's interface in first person, x the eye's width (1: edge to edge - its corners at the lenses' rim)\n"
    "# hud_scale = 0.6\n"
    "# 0: your crouching doesn't crouch your character (1: crouch for real - Arceus' B, Z-A's left stick click pressed for you)\n"
    "# crouch = 1\n"
    "# 1: an eye's image goes to SteamVR only once drawn (default with SteamVR: 2.19.1 reads it unfinished - a blurry,\n"
    "# old gaze region on a Steam Frame); 0: at once\n"
    "# wait_gpu = 1\n"
    "# ms the game may wait for SteamVR to give an eye's image back (2: a frame not free in time is skipped, the game\n"
    "# not held up - try it if the log's \"swapchain waits\" are large)\n"
    "# swap_wait_ms = 100\n"
    "# body = arms: 0 keeps the body where the game has it when you lean or step (1: it leans and steps under your head)\n"
    "# body_follow = 1\n"
    "# the render height x this of the headset's recommended eye height (0: the game's own setting)\n"
    "# resolution = 1\n"
    "# 0: the game's image 16:9 (the desktop window normal; about half of it drawn for nothing)\n"
    "# eye_shaped = 1\n"
    "# meters from where the controller is held back to the wrist\n"
    "# wrist_offset = 0.07\n"
    "# meters from the handle's middle (the grip pose) to the hand, toward its back\n"
    "# palm_offset = 0.025\n"
    "# 0: one eye per frame, alternating (as with a recomp before plugin interface 6)\n"
    "# pairs = 1\n"
    "# 0: no Poké Ball belt\n"
    "# belt = 1\n"
    "# the hand that reaches over its shoulder for an empty ball: left / right\n"
    "# dominant_hand = right\n"
    "# a party ball's mark: paint (a streak of its Pokemon's color), icon, both, none\n"
    "# belt_marks = paint\n"
    "# the belt's balls: real (the game's own balls in the world; let go, the game's physics flies them - Arceus), or drawn\n"
    "# belt_balls = real\n"
    "# a let-go ball's velocity x this (your hand's speed in the game's world)\n"
    "# throw_gain = 2.5\n"
    "# battles: follow (first person, from your trainer's eyes) or screen (the game's battle camera on the virtual screen)\n"
    "# battle = follow\n"
    "# cutscenes and talks: follow (first person) or screen (the game's own camera on the virtual screen)\n"
    "# cutscene = follow\n"
    "# first person in a cutscene or talk: the view's heading held where it began unless your character turns this many\n"
    "# degrees away for a second (then once, as a cut); 0: it follows the character as it turns\n"
    "# event_turn = 60\n"
    "# smooth: the right stick turns the view as on a gamepad. Snap: a flick of it turns at once\n"
    "# turn = snap\n"
    "# degrees a snap turn turns\n"
    "# snap_deg = 30\n"
    "# snap turning: the game camera's own turns (a pan, a gamepad's stick) reach your view in steps of this many degrees (0: as they come)\n"
    "# yaw_step = 20\n"
    "# 0: no Mega Evolution by touching the Mega Ring on your wrist (Legends Z-A)\n"
    "# mega = 1\n"
    "# 0: the belt's balls over the picture, not drawn into the game's scene (Legends Z-A 1.4.0+)\n"
    "# scene_draw = 1\n"
    "# 0: the scene's depth not handed to the VR runtime (with it, runtimes that reproject by depth - Meta's ASW over Link,\n"
    "# WMR, some SteamVR headsets - fill in frames between the game's with near and far things moving apart)\n"
    "# depth_layer = 1\n";

static char g_path[1100];
// The height menu's settings an environment variable set (before the file was read): locked in the menu
static const char *const k_menu_keys[] = {"HEIGHT", "FLOOR_OFFSET", "SEATED", "ARM_SPAN", "ARM_SCALE"};
static bool g_locked[sizeof k_menu_keys / sizeof *k_menu_keys];
bool vr_config_locked(const char *key) {
    for (size_t i = 0; i < sizeof k_menu_keys / sizeof *k_menu_keys; i++)
        if (!strcasecmp(key, k_menu_keys[i])) return g_locked[i];
    return false;
}

// "key" (no prefix, any case) is the setting at the start of s (after the LEGENDSVR_ prefix, if any) - followed by "="
static bool line_sets(const char *s, const char *key) {
    while (isspace((unsigned char)*s)) s++;
    if (!strncasecmp(s, "LEGENDSVR_", 10)) s += 10;
    size_t n = strlen(key);
    if (strncasecmp(s, key, n)) return false;
    s += n;
    while (*s == ' ' || *s == '\t') s++;
    return *s == '=';
}
bool vr_config_save(int n, const char *const *keys, const char *const *values) {
    if (!g_path[0]) return false;
    char *lines[600];
    int nl = 0;
    FILE *f = fopen(g_path, "r");
    char buf[1024];
    while (f && nl < 600 && fgets(buf, sizeof buf, f)) lines[nl++] = strdup(buf);
    if (f) fclose(f);
    for (int k = 0; k < n; k++) {
        char want[300];
        snprintf(want, sizeof want, "%s = %s\n", keys[k], values[k]);
        int on = -1, commented = -1;
        for (int i = 0; i < nl; i++) {
            const char *s = lines[i];
            while (isspace((unsigned char)*s)) s++;
            if (*s == '#') {  // ("# key = <default>": the template's line for it - taken in if there's no other)
                s++;
                if (commented < 0 && line_sets(s, keys[k])) commented = i;
            } else if (line_sets(s, keys[k])) on = i;  // (the last one wins when read)
        }
        int at = on >= 0 ? on : commented;
        if (at >= 0) {
            const char *hash = on >= 0 ? strchr(lines[at], '#') : NULL;  // (a comment after its value stays)
            char line[1100];
            if (hash) snprintf(line, sizeof line, "%s = %s  %s", keys[k], values[k], hash);
            else snprintf(line, sizeof line, "%s", want);
            free(lines[at]), lines[at] = strdup(line);
        } else if (nl < 600) {
            if (nl && lines[nl - 1][strlen(lines[nl - 1]) - 1] != '\n') {  // (a last line without its newline)
                char line[1100];
                snprintf(line, sizeof line, "%s\n", lines[nl - 1]);
                free(lines[nl - 1]), lines[nl - 1] = strdup(line);
            }
            lines[nl++] = strdup(want);
        }
    }
    char tmp[1200];
    snprintf(tmp, sizeof tmp, "%s.new", g_path);
    bool ok = (f = fopen(tmp, "w")) != NULL;
    for (int i = 0; ok && i < nl; i++) ok = fputs(lines[i], f) >= 0;
    if (f) ok = fclose(f) == 0 && ok;
    for (int i = 0; i < nl; i++) free(lines[i]);
    if (ok) ok = vr_replace_file(tmp, g_path) == 0;
    if (!ok) remove(tmp);
    return ok;
}

void vr_config_load(const LarecompPluginApi *api) {
    const char *root = api->abi >= 4 && api->data_root ? api->data_root() : NULL;
    char *path = g_path;
    snprintf(g_path, sizeof g_path, "%s/legendsvr.ini", root && *root ? root : ".");
    for (size_t i = 0; i < sizeof k_menu_keys / sizeof *k_menu_keys; i++) {
        char k[64];
        snprintf(k, sizeof k, "LEGENDSVR_%s", k_menu_keys[i]);
        g_locked[i] = getenv(k) != NULL;
    }
    FILE *f = fopen(path, "r");
    if (!f) {
        if ((f = fopen(path, "w"))) fputs(k_template, f), fclose(f), api->log("[vr] wrote %s (the settings, all at their defaults)\n", path);
        return;
    }
    char line[512];
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        char *s = line, *eq, *hash = strchr(line, '#');
        if (hash) *hash = 0;
        while (isspace((unsigned char)*s)) s++;
        if (!*s || !(eq = strchr(s, '='))) continue;
        char *v = eq + 1, *ke = eq;
        while (ke > s && isspace((unsigned char)ke[-1])) ke--;
        *ke = 0;
        while (isspace((unsigned char)*v)) v++;
        for (char *e = v + strlen(v); e > v && isspace((unsigned char)e[-1]);) *--e = 0;
        char key[600];
        snprintf(key, sizeof key, "%s%s", strncasecmp(s, "LEGENDSVR", 9) ? "LEGENDSVR_" : "", s);
        for (char *k = key; *k; k++) *k = (char)toupper((unsigned char)*k);
        if (*key && *v && !getenv(key)) vr_setenv(key, v), n++;
    }
    fclose(f);
    if (n) api->log("[vr] %s: %d settings\n", path, n);
}
