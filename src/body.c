// The upper body's IK (milestone 3): the player character's arms reach for the controllers, its chest turns toward
// where you look, and in first person its head (with the hair, hat, face) is folded away so the eyes can sit in it.
//
// Legends: Arceus 1.1.1 poses a character in 0x7002a6ba60(Skeleton *sk): it brings the bones' matrices up to date
// and has its skinning write the palette the vertex shaders read, through 0x70029c983c(x0 the skinning, x1 the
// inverse binds, x2 the bones' matrices, x3 each bone's palette slot (s16, -1 none), w4 how many bones), which
// writes slot = bone x inverse bind for each. The skeleton holds
//     +0x100  each bone's parent (s16, -1 the root)       +0x2a8  the bones' matrices (4x4 column-major, model space)
//     +0x410  the model's place in the world: its x, y, z axes (+0x410, +0x420, +0x430) and position (+0x440) - the
//             one drawn (the body object's matrix, +0x60 of it, turns later than what's seen)
// Its bones are the body's (palette slots 0..73, the same for every human of the game: waist, spine, neck, head, the
// arms; the trskl's joints) and those of the parts put on it (hair, clothes...), parented into it. The mod hands the
// palette's maker a copy of the bones posed by the IK instead of the game's: the game's own pose stays as it is (the
// next frame's animation, the attachments, the physics see nothing), only what's drawn changes - the shadow too.
//
// Legends Z-A (main build id B1F12FD919EAE86A) the same: 0x700188e920(Skeleton *sk), its palette's maker 0x7000e79680
// (the same arguments); the skeleton's parents at +0xb0, bones at +0x1b0, world matrix at +0x280 (position +0x2b0); its
// humans' joints in another order (Game.slot below: neck 4, head 6, the left arm 8, 9, 10, the right 36, 37, 38).
//
// The player's skeleton: the one whose world position is the player body's (camera.c's vr_player_body()).
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "vrmod.h"

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static VrBody g_body;
static bool g_ik = true;          // LEGENDSVR_IK=0: the arms as the game animates them
// LEGENDSVR_BODY: in first person, what of the player's body is drawn - "hands" (the default): just the hands, where
// the controllers are, the rest folded away and the drawn pose still (its walk and idle animation would bob them);
// "arms": the whole body as the game animates it, the arms reaching for the controllers (IK); "game": as the game has it
enum { BODY_HANDS, BODY_ARMS, BODY_GAME };
static int g_mode = BODY_HANDS;
static bool g_hide_head = true;   // LEGENDSVR_HIDE_HEAD=0: the head stays (in first person it's in the way)
static float g_turn = 70.0f;      // LEGENDSVR_BODY_TURN: degrees the chest may turn toward the view (0: never)
// LEGENDSVR_ARM_SCALE: your hands' reach from your head x this (1: the hands where yours are); auto (the default; 0 too):
// the character's arm straight where yours is straight (arm_auto) - from your arm span (LEGENDSVR_ARM_SPAN, cm: the
// height menu's calibration measures it), else from your height
static volatile float g_arm_scale = 0;
static volatile float g_span;     // (meters, controller to controller; 0: not measured)
static volatile float g_arm_now = 1.0f;  // (the reach in use)
static float g_wrist = 0.07f;     // LEGENDSVR_WRIST_OFFSET: meters from where the controller is held back to the wrist
static float g_palm = 0.025f;     // LEGENDSVR_PALM_OFFSET: meters from the handle's middle (the grip pose) to the hand's, toward its back

// The arms' measures (pose_head, from the bind pose: world units, in the model's frame - +y up, +z ahead): each shoulder
// from the head joint, each arm's length from the shoulder to the wrist
static struct { bool valid; struct { float x, y, z; } sh[2]; float len[2]; } g_ag;
float vr_arm_scale_cfg(void) { return g_arm_scale; }
void vr_set_arm_scale(float s) { g_arm_scale = s > 0 ? s : 0; }
float vr_arm_scale_now(void) { return g_arm_now; }
float vr_arm_span(void) { return g_span; }
void vr_set_arm_span(float m) { g_span = m > 0 ? m : 0; }

// the player's head as last posed (camera.c puts the eyes there)
static struct { bool valid; float p[3], fwd[3], up[3], facing[3]; uint64_t present; } g_head;  // (facing: the body's, level - its model's -z)
static volatile float g_char_eye;  // (the character's head joint over its feet in the bind pose - standing - world units)
// The ball's socket in each hand: the hand's attach joint as drawn (posed to your controller), relative to the controller
// (its grip pose's axes, meters) - throw.c puts a held ball there, so it sits in the drawn fingers even where the arm
// can't reach your hand. Both games' player bodies have one under each hand, where the game itself puts what the
// character holds (a ball while aiming: the balls' models have a loc_attach at their middle): Legends: Arceus'
// left/right_attach_on (and _off, at the same place) 9.7 cm out along the hand and 7 cm off the palm, Legends Z-A's
// left/right_attach 4.4 cm out and 5.6 cm off it (the trskl's, p2_base0001_00_default / p0_base).
static struct { bool valid; uint64_t present; float rel[3], k; } g_sock[2];  // (k: your meters per model unit)
static bool g_sock_on = true;  // (LEGENDSVR_TEST_BALL_AT_GRIP=1: the held ball at the controller as before - a test's A/B)
float vr_body_eye_height(void) { return g_char_eye; }
static volatile float g_game_head;
float vr_body_game_head(void) { return g_game_head; }
// LEGENDSVR_BODY_FOLLOW=0: the body stays where the game has it when you lean or step (body = arms; the default
// follows: the chest leans toward your head, up to 25 degrees, and the body steps under it for the rest)
static bool g_follow = true;
static bool g_ground = true;  // (LEGENDSVR_GROUND=0: the standing feet on the model's flat ground, as before - a test's A/B)

void vr_body_set(const VrBody *b) {
    pthread_mutex_lock(&g_lock);
    g_body = *b;
    pthread_mutex_unlock(&g_lock);
}

bool vr_body_facing(float f[3]) {  // (where the player's body faces, level, world: cutscenes look from it)
    pthread_mutex_lock(&g_lock);
    bool ok = g_head.valid && vr_present_count - g_head.present < 30;
    if (ok) memcpy(f, g_head.facing, 12);
    pthread_mutex_unlock(&g_lock);
    return ok;
}

bool vr_body_socket(int h, float rel[3], float *k) {
    if (h < 0 || h > 1 || !g_sock_on) return false;
    pthread_mutex_lock(&g_lock);
    bool ok = g_sock[h].valid && vr_present_count - g_sock[h].present < 30;
    if (ok) memcpy(rel, g_sock[h].rel, 12);
    if (ok && k) *k = g_sock[h].k;
    pthread_mutex_unlock(&g_lock);
    return ok;
}

bool vr_body_head(float p[3], float fwd[3], float up[3]) {
    pthread_mutex_lock(&g_lock);
    bool ok = g_head.valid && vr_present_count - g_head.present < 30;
    if (ok) memcpy(p, g_head.p, 12), memcpy(fwd, g_head.fwd, 12), memcpy(up, g_head.up, 12);
    pthread_mutex_unlock(&g_lock);
    return ok;
}

typedef struct { float x, y, z; } V3;
static V3 v3(float x, float y, float z) { return (V3){x, y, z}; }
static V3 add(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static V3 sub(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static V3 mul(V3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
static float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 cross(V3 a, V3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static float len(V3 a) { return sqrtf(dot(a, a)); }
static V3 norm(V3 a) {
    float l = len(a);
    return l > 1e-6f ? mul(a, 1.0f / l) : a;
}
static V3 at3(const float *f) { return v3(f[0], f[1], f[2]); }

// 3x3 rotations, column-major: m[c * 3 + k] is column c's k
typedef struct { float m[9]; } M3;
static V3 m3v(const M3 *r, V3 v) {
    return v3(r->m[0] * v.x + r->m[3] * v.y + r->m[6] * v.z, r->m[1] * v.x + r->m[4] * v.y + r->m[7] * v.z,
              r->m[2] * v.x + r->m[5] * v.y + r->m[8] * v.z);
}
static M3 m3_cols(V3 a, V3 b, V3 c) { return (M3){{a.x, a.y, a.z, b.x, b.y, b.z, c.x, c.y, c.z}}; }
static M3 m3_mul(const M3 *a, const M3 *b) {
    M3 o;
    for (int c = 0; c < 3; c++) {
        V3 col = m3v(a, v3(b->m[c * 3], b->m[c * 3 + 1], b->m[c * 3 + 2]));
        o.m[c * 3] = col.x, o.m[c * 3 + 1] = col.y, o.m[c * 3 + 2] = col.z;
    }
    return o;
}
static M3 m3_t(const M3 *a) {
    M3 o;
    for (int c = 0; c < 3; c++) for (int k = 0; k < 3; k++) o.m[c * 3 + k] = a->m[k * 3 + c];
    return o;
}
// about a unit axis by an angle
static M3 m3_axis(V3 u, float ang) {
    float c = cosf(ang), s = sinf(ang), t = 1 - c;
    return m3_cols(v3(t * u.x * u.x + c, t * u.x * u.y + s * u.z, t * u.x * u.z - s * u.y),
                   v3(t * u.x * u.y - s * u.z, t * u.y * u.y + c, t * u.y * u.z + s * u.x),
                   v3(t * u.x * u.z + s * u.y, t * u.y * u.z - s * u.x, t * u.z * u.z + c));
}
// the smallest rotation taking direction a to direction b
static M3 m3_between(V3 a, V3 b) {
    a = norm(a), b = norm(b);
    V3 ax = cross(a, b);
    float s = len(ax), c = dot(a, b);
    if (s < 1e-6f) {
        if (c > 0) return m3_cols(v3(1, 0, 0), v3(0, 1, 0), v3(0, 0, 1));
        V3 p = fabsf(a.x) < 0.9f ? v3(1, 0, 0) : v3(0, 1, 0);  // (opposite: half a turn about any perpendicular)
        return m3_axis(norm(cross(a, p)), 3.14159265f);
    }
    return m3_axis(mul(ax, 1.0f / s), atan2f(s, c));
}
// the rotation taking the frame (fwd a, up b) to the frame (fwd c, up d) (each pair orthonormalized)
static M3 m3_frames(V3 a, V3 b, V3 c, V3 d) {
    a = norm(a), b = norm(sub(b, mul(a, dot(b, a))));
    c = norm(c), d = norm(sub(d, mul(c, dot(d, c))));
    M3 f0 = m3_cols(a, b, cross(a, b)), f1 = m3_cols(c, d, cross(c, d));
    M3 f0t = m3_t(&f0);
    return m3_mul(&f1, &f0t);
}

// r's quaternion (x, y, z, w; w >= 0) and back; r turned from a toward b by the share t of the turn between them
typedef struct { float x, y, z, w; } Q4;
static Q4 q_of(const M3 *r) {
    const float *m = r->m;
    float tr = m[0] + m[4] + m[8];
    Q4 q;
    if (tr > 0) {
        float s = sqrtf(tr + 1) * 2;
        q = (Q4){(m[5] - m[7]) / s, (m[6] - m[2]) / s, (m[1] - m[3]) / s, s / 4};
    } else if (m[0] > m[4] && m[0] > m[8]) {
        float s = sqrtf(1 + m[0] - m[4] - m[8]) * 2;
        q = (Q4){s / 4, (m[3] + m[1]) / s, (m[6] + m[2]) / s, (m[5] - m[7]) / s};
    } else if (m[4] > m[8]) {
        float s = sqrtf(1 + m[4] - m[0] - m[8]) * 2;
        q = (Q4){(m[3] + m[1]) / s, s / 4, (m[7] + m[5]) / s, (m[6] - m[2]) / s};
    } else {
        float s = sqrtf(1 + m[8] - m[0] - m[4]) * 2;
        q = (Q4){(m[6] + m[2]) / s, (m[7] + m[5]) / s, s / 4, (m[1] - m[3]) / s};
    }
    if (q.w < 0) q = (Q4){-q.x, -q.y, -q.z, -q.w};
    return q;
}
static M3 m3_toward(const M3 *a, const M3 *b, float t) {
    M3 at = m3_t(a), d = m3_mul(b, &at);
    Q4 q = q_of(&d);
    float s = sqrtf(q.x * q.x + q.y * q.y + q.z * q.z);
    if (s < 1e-6f || t <= 0) return t >= 1 ? *b : *a;
    if (t >= 1) return *b;
    M3 r = m3_axis(v3(q.x / s, q.y / s, q.z / s), 2 * atan2f(s, q.w) * t);
    return m3_mul(&r, a);
}

// A bone's matrix (4x4 column-major) turned by r about the point p (model space)
static void turn_bone(float *b, const M3 *r, V3 p) {
    for (int c = 0; c < 3; c++) {
        V3 col = m3v(r, at3(b + c * 4));
        b[c * 4] = col.x, b[c * 4 + 1] = col.y, b[c * 4 + 2] = col.z;
    }
    V3 t = add(p, m3v(r, sub(at3(b + 12), p)));
    b[12] = t.x, b[13] = t.y, b[14] = t.z;
}

// The posing of one call: the bones (a copy), their parents, which bone has each body slot
#define MAXB 512
#define MAXS 128  // (palette slots looked at: the body's - 0..73 - and what follows)
typedef struct {
    int n;
    float *b;                 // n x 16
    const int16_t *parent;
    const float *inv;         // the inverse binds (n x 16)
    int slot_bone[MAXS];      // (-1: the skeleton has no such joint)
    const int16_t *slots;     // (each bone's palette slot, the game's: -1 none)
    uint8_t under[MAXB];      // (scratch: which bones are under a given one)
} Pose;

static V3 bpos(const Pose *ps, int bone) { return at3(ps->b + bone * 16 + 12); }

static M3 bone_rot(const void *ps, int bone);
// which bones are under (and including) bone `root`: ps->under[i] == 1
static void mark_tree(Pose *ps, int root) {
    // (parents may come after their children in the list: each bone's chain walked up, results kept)
    memset(ps->under, 0, (size_t)ps->n);  // 0 unknown, 1 under, 2 not
    for (int i = 0; i < ps->n; i++) {
        int chain[96], nc = 0, j = i, verdict = 2;
        while (j >= 0 && j < ps->n && nc < 96) {
            if (j == root) { verdict = 1; break; }
            if (ps->under[j]) { verdict = ps->under[j]; break; }
            chain[nc++] = j;
            j = ps->parent[j];
        }
        for (int k = 0; k < nc; k++) ps->under[chain[k]] = (uint8_t)verdict;
        if (i == root) ps->under[i] = 1;
    }
}

// every bone under (and including) bone `root` turned by r about p
static void turn_tree(Pose *ps, int root, const M3 *r, V3 p) {
    if (root < 0) return;
    mark_tree(ps, root);
    for (int i = 0; i < ps->n; i++) if (ps->under[i] == 1) turn_bone(ps->b + i * 16, r, p);
}

// Bones that copy another's place rather than hang from it (Legends Z-A's clothes: each part's bones take the body's
// same-named bones' matrices): one the posing left alone that stood exactly where a moved one stood follows it - it and
// what hangs from it, by that bone's move (`orig`: the bones before the posing)
static void follow_copies(Pose *ps, const float *orig) {
    static uint8_t moved[MAXB];
    for (int i = 0; i < ps->n; i++) moved[i] = memcmp(ps->b + i * 16, orig + i * 16, 64) != 0;
    for (int i = 0; i < ps->n; i++) {
        if (moved[i]) continue;
        const float *o = orig + i * 16;
        int j = -1;
        for (int k = 0; k < ps->n && j < 0; k++) {
            if (!moved[k] || k == i) continue;
            const float *q = orig + k * 16;
            float d = 0;
            for (int e = 0; e < 16; e++) d += fabsf(o[e] - q[e]);
            if (d < 1e-4f) j = k;
        }
        if (j < 0) continue;
        // bone j's move: new = M * old, M = new_j * old_j^-1 (rigid): rotation, then the pivot carried along
        M3 rn = bone_rot(ps, j), ro = m3_cols(norm(at3(orig + j * 16)), norm(at3(orig + j * 16 + 4)), norm(at3(orig + j * 16 + 8)));
        M3 rot = m3_t(&ro);
        rot = m3_mul(&rn, &rot);
        V3 po = at3(orig + j * 16 + 12), pn = bpos(ps, j);
        mark_tree(ps, i);
        for (int k = 0; k < ps->n; k++) {
            if (ps->under[k] != 1 || moved[k]) continue;
            float *b = ps->b + k * 16;
            turn_bone(b, &rot, po);
            b[12] += pn.x - po.x, b[13] += pn.y - po.y, b[14] += pn.z - po.z;
            moved[k] = 2;
        }
    }
}

// -z, model space: the view's direction in the model while the player walks ahead was measured as (0, 0, -1) from a
// view vector that pointed back - the model faces +z (its toes, its thumbs in the bind pose; its left is +x). The facing
// code (pose, pose_head) is written around this -z, negated where it means ahead. The arms don't use it: arm_ik's hinge
// and elbow take the bind's forward from the thumbs (skel_cache) - with -z the elbow's hinge was the wrong way round.
#define FWD v3(0, 0, -1)
// (first person: how far the folded neck goes from its base joint toward the shoulder joints' middle - the end of pose:
// 0.5 left a stub over an Arceus T-shirt's collar, 0.8 lies flush in both games)
#define NECK_DROP 0.8f

// The joints (palette slots) the posing needs, per game
enum { S_SPINE, S_NECK, S_HEAD, S_ARM_01, S_ARM_02 = S_ARM_01 + 2, S_HAND = S_ARM_02 + 2, S_HAND_ROLL = S_HAND + 2,
       S_ARM_02_ROLL = S_HAND_ROLL + 2, S_COUNT = S_ARM_02_ROLL + 2 };  // (the arms' as [left, right])
// ... and the legs': the waist (the hips: the legs and the spine hang from it), the spine's first joint, then thigh, knee
// (the shin), foot (the ankle), toe (the ball of the foot) - left, right
enum { G_WAIST, G_SPINE1, G_THIGH, G_KNEE = G_THIGH + 2, G_FOOT = G_KNEE + 2, G_TOE = G_FOOT + 2, G_COUNT = G_TOE + 2 };
typedef struct {
    uint64_t title, skel_update, maker;
    uint32_t parents_off, bones_off, world_off;  // (in the skeleton)
    int slot[S_COUNT];
    int attach[2];  // (the hands' attach joints' palette slots, left, right: what the character holds sits there)
    int uroll[2];   // (the upper arms' twist joints, arm_01_roll, left, right)
    int esub[2];    // (the elbows' helper joints, arm_02_sub, left, right: at the elbow, on the forearm)
    float uroll_k;  // (how much of the upper arm's twist (relative to the shoulder) its roll joint takes: arm_helpers)
    int leg[G_COUNT];
} Game;
static const Game k_games[] = {
    // Legends: Arceus: spine_02, neck, head; arm_01, arm_02, hand, hand_roll, arm_02_roll (left, right) - the trskl's
    {0x01001F5010DFA000ull, 0x7002a6ba60ull, 0x70029c983cull, 0x100, 0x2a8, 0x410,
     {3, 5, 7, 10, 36, 11, 37, 12, 38, 30, 56, 32, 58}, {29, 55}, {33, 59},  // (left/right_attach_on; _off 28 / 54 at the same place)
     {31, 57}, 0.40f,  // (the game's own walk: the roll joint's twist 0.40 x the upper arm's + 1.5 degrees, within 0.7)
     // (the legs: the waist 1 (the spine 2, 3 and the hips 62, 63 hang from it), thigh 64 / 69, knee 65 / 70, foot 66 / 71,
     // toe 67 / 72 - by where each sits in the bind pose; 68 / 73 sit on the knees, children of them)
     {1, 2, 64, 69, 65, 70, 66, 71, 67, 72}},
    // Legends Z-A: the right arm's are one further than the left's (35 is its collarbone, as 7 the left's): checked by
    // where each sits in the bind pose (the right arm had been posed a joint too high: collarbone, upper arm, forearm
    // as upper arm, forearm, hand)
    {0x0100F43008C44000ull, 0x700188e920ull, 0x7000e79680ull, 0xb0, 0x1b0, 0x280,
     {2, 4, 6, 8, 36, 9, 37, 10, 38, 31, 59, 30, 58}, {28, 56}, {34, 61},  // (left/right_attach)
     {29, 57}, 0.0f,  // (the game's own walk: the roll joint's twist stays within 9 degrees while the upper arm's goes -10..46)
     // (the legs: the waist 0 (the spine 1, 2 and the hips 62 hang from it), thigh 63 / 69, knee 64 / 70, foot 65 / 71, toe
     // 66 / 72; 67 / 73 on the knees, 68 / 74 on the thighs)
     {0, 1, 63, 69, 64, 70, 65, 71, 66, 72}},
};
static const Game *g_game;

// A bone's rotation in the bind pose (model space): its inverse bind's rotation, transposed
static M3 bind_rot(const Pose *ps, int bone) {
    const float *a = ps->inv + bone * 16;
    M3 r = m3_cols(at3(a), at3(a + 4), at3(a + 8));
    return m3_t(&r);
}
static M3 bone_rot(const void *pv, int bone) {
    const Pose *ps = pv;
    const float *b = ps->b + bone * 16;
    return m3_cols(norm(at3(b)), norm(at3(b + 4)), norm(at3(b + 8)));
}

// ... and its place: -R^T t of the inverse bind
static V3 bind_pos(const Pose *ps, int bone) {
    const float *a = ps->inv + bone * 16;
    V3 t = at3(a + 12);
    return mul(v3(dot(at3(a), t), dot(at3(a + 4), t), dot(at3(a + 8), t)), -1.0f);
}

static int bone_at(const Pose *ps, int s) { return ps->slot_bone[g_game->slot[s]]; }  // (-1: none)
static int leg_at(const Pose *ps, int s) { int k = g_game->leg[s]; return k >= 0 && k < MAXS ? ps->slot_bone[k] : -1; }

// The angle r turns about the unit axis u (the twist of a swing-twist split: r's quaternion's part along u)
static float twist_about(const M3 *r, V3 u) {
    const float *m = r->m;  // (column-major: m[c * 3 + k] is row k of column c)
    float tr = m[0] + m[4] + m[8], w, x, y, z;
    if (tr > 0) {
        float s = sqrtf(tr + 1) * 2;
        w = s / 4, x = (m[5] - m[7]) / s, y = (m[6] - m[2]) / s, z = (m[1] - m[3]) / s;
    } else if (m[0] > m[4] && m[0] > m[8]) {
        float s = sqrtf(1 + m[0] - m[4] - m[8]) * 2;
        w = (m[5] - m[7]) / s, x = s / 4, y = (m[3] + m[1]) / s, z = (m[6] + m[2]) / s;
    } else if (m[4] > m[8]) {
        float s = sqrtf(1 + m[4] - m[0] - m[8]) * 2;
        w = (m[6] - m[2]) / s, x = (m[3] + m[1]) / s, y = s / 4, z = (m[7] + m[5]) / s;
    } else {
        float s = sqrtf(1 + m[8] - m[0] - m[4]) * 2;
        w = (m[1] - m[3]) / s, x = (m[6] + m[2]) / s, y = (m[7] + m[5]) / s, z = s / 4;
    }
    float p = x * u.x + y * u.y + z * u.z;
    float ang = 2 * atan2f(p, w);
    return ang > 3.14159265f ? ang - 6.2831853f : ang < -3.14159265f ? ang + 6.2831853f : ang;
}

// One arm: the shoulder, elbow and wrist bend so the wrist is at `wrist` (model space), the hand held with its fingers
// toward `fingers` and its palm facing `palm`; side +1 left (the character's +x), -1 right. As a human arm:
// - The elbow is a hinge that bends the way an elbow does: the forearm folds toward the front of the bind pose's upper
//   arm (the bind's forward found from the thumbs - skel_cache; the code's FWD is the bind's back: taken for the hinge,
//   it rolled the upper arm half a turn and the forearm with it, the hand twisted ~150 degrees back on it - candy-wrapped
//   forearms, elbows bending backwards). It bends 145 degrees at most (a target nearer the shoulder: the wrist stops short).
// - Where the elbow goes (its swivel about the shoulder-wrist line) is chosen each frame: the one where the hand's twist
//   on the forearm (pronation / supination), the wrist's bend and the upper arm's roll stay in a human's range, the
//   elbow down, out and a little back, the elbow and forearm (their thickness too) out of the chest, the upper arm no
//   more than 50 degrees behind the chest or across it, with both hands held the elbow on its own side of the chest's
//   middle (9/10 of a shoulder's half width out: the elbows - sleeves - don't go into each other; one hand reaching
//   across the body may cross it), and near where it was (palm up: the elbow in; palm down or overhead: out).
// - What the arm still can't do is taken off the hand: its bend on the forearm is limited (70 degrees toward the palm,
//   60 back, 20 toward the thumb, 30 away), its twist to 90 degrees either way; the twist joints share it (the
//   wrist's all of it, the forearm's half) so no stretch of skin twists more than 45 degrees.
// - A target inside the chest is taken to its surface (the hand doesn't go into the body); past reach the arm points at
//   it, straight. Bones are only turned: nothing is stretched.
static struct { bool on; V3 wrist, aim; float dist, reach; M3 want; float gird; } g_ikt[2];  // (aim: the target the arm took - out of the chest)
#define DEG (3.14159265f / 180.0f)
// (per skeleton: the bind's forward, each hand's thumb side - skel_cache)
static struct { const float *inv; int n; V3 fb; float thumb[2]; } g_sk;
// the chest as posed (pose(): after the upper body is placed): its spine joint, up, forward, left; height, half-sizes
typedef struct { bool ok; V3 sp, up, fwd, left; float L, rx, rz; } Chest;
static Chest g_chest;
static V3 g_prev_v[2];  // (each elbow's last swivel direction, in the chest's frame: left, up, forward)
static bool g_both;     // (both hands posed: the elbows kept apart)
static bool g_prev_ok[2];

static float torso_depth(const Chest *c, V3 p, float margin) {  // (how far p is inside the chest grown by margin; 0 outside)
    if (!c->ok) return 0;
    V3 q = sub(p, c->sp);
    float rx = c->rx + margin, rz = c->rz + margin;
    float y = dot(q, c->up), x = dot(q, c->left) / rx, z = dot(q, c->fwd) / rz, e = sqrtf(x * x + z * z);
    if (y < -0.5f * c->L || y > c->L || e >= 1) return 0;
    return (1 - e) * fminf(rx, rz);
}
static V3 torso_out(const Chest *c, V3 p, float margin) {  // (p moved out of the chest across, to `margin` past its surface)
    if (!c->ok) return p;
    V3 q = sub(p, c->sp);
    float y = dot(q, c->up), x = dot(q, c->left), z = dot(q, c->fwd);
    float rx = c->rx + margin, rz = c->rz + margin, e = sqrtf((x / rx) * (x / rx) + (z / rz) * (z / rz));
    if (y < -0.5f * c->L || y > c->L || e >= 1) return p;
    if (e < 1e-3f) z = rz, x = 0;  // (dead centre: out the front)
    else x /= e, z /= e;
    return add(c->sp, add(mul(c->up, y), add(mul(c->left, x), mul(c->fwd, z))));
}
// the twist of rotation cn (bind cb) relative to rn (bind rb) about the model-space axis ax (as in the bind): radians
static float twist_m(const M3 *cn, const M3 *cb, const M3 *rn, const M3 *rb, V3 ax) {
    M3 rnt = m3_t(rn), cbt = m3_t(cb), rbt = m3_t(rb);
    M3 t1 = m3_mul(&rnt, cn), t2 = m3_mul(&t1, &cbt), d = m3_mul(&t2, rb);
    return twist_about(&d, norm(m3v(&rbt, ax)));
}
// the wrist's bend: the forearm direction fa as the hand (rotation hw, bind hb) sees it in its bind frame - hbf the
// hand's bind direction, bp its palm, tl toward its thumb. wf: toward the palm (flexion, + ) or its back; wd: toward
// the thumb (radial, +) or away. Radians.
static V3 wrist_seen(const M3 *hw, const M3 *hb, V3 fa) {
    M3 r = m3_t(hb);
    r = m3_mul(hw, &r);
    M3 rt = m3_t(&r);
    return m3v(&rt, fa);
}
static float sq(float x) { return x * x; }
static float over(float x, float lim) { return x > lim ? x - lim : 0; }

// The shoulder girdle (before the arm is solved): reaching far, the shoulder comes along as a shoulder blade slides - the
// joint above the upper arm (the collarbone's) turns about itself, everything on it with it, so the shoulder moves
// toward the target: forward (protraction) up to 25 degrees, up (elevation) 30, back 10, down 6, in between on an
// ellipse. Nothing for a target under 0.988 of the arm's length from the shoulder (poses in reach as they were: a
// ramp from 0.94 bent an arm held straight overhead 20 degrees); from there it eases in (a short smooth ramp, no pop),
// past 1.008 as far as it takes to have the arm at full length - or as far as it goes (the rest of the way the arm
// points, straight, as before). (The eyes 10 cm ahead of the head joint - 9fd2324 - leave the
// shoulders 12 cm behind them: held straight ahead the hand stopped 4-7 cm short of the controller.)
// LEGENDSVR_GIRDLE: its limits' scale (a test's A/B: 0 off). Returns the turn, degrees (for the IK check).
static float g_girdle = -1;
static float smooth01(float x);
static float girdle(Pose *ps, int bs, V3 T, float L, int side) {
    if (g_girdle < 0) g_girdle = getenv("LEGENDSVR_GIRDLE") ? fmaxf((float)atof(getenv("LEGENDSVR_GIRDLE")), 0) : 1.0f;
    int pc = ps->parent[bs];
    if (g_girdle <= 0 || pc < 0 || !g_chest.ok || L < 1e-4f) return 0;
    // (only that arm's own joint: not one the head or the other arm hangs from too - that would move them)
    int other = bone_at(ps, S_ARM_01 + (side > 0 ? 1 : 0)), head = bone_at(ps, S_HEAD);
    for (int k = 0; k < 2; k++)
        for (int b = k ? other : head, n = 0; b >= 0 && n < 96; b = ps->parent[b], n++)
            if (b == pc) return 0;
    V3 S = bpos(ps, bs), C = bpos(ps, pc), c = sub(S, C);
    float lc = len(c), d = len(sub(T, S));
    if (lc < 1e-3f || d < 1e-4f) return 0;
    float x = d / L, h = 0.01f, x0 = 0.998f - h;  // (the wanted distance: d up to x0, then a short smooth ramp to 0.998 of L)
    if (x <= x0) return 0;
    float want = L * (x < x0 + 2 * h ? x - sq(x - x0) / (4 * h) : x0 + h);
    V3 ch = mul(c, 1.0f / lc), u = norm(sub(T, S)), t = sub(u, mul(ch, dot(u, ch)));
    // (a target out along the collarbone - arms out to the sides: turning it hardly brings the shoulder nearer - a T-pose
    // shrugged 16 degrees for 2 mm - so it doesn't: none within 20 degrees of it, all from 50)
    float along = smooth01((len(t) - 0.35f) / 0.4f);
    if (along <= 0) return 0;
    t = norm(t);
    float tf = dot(t, g_chest.fwd), tu = dot(t, g_chest.up), n2 = sqrtf(tf * tf + tu * tu);
    if (n2 < 1e-3f) return 0;
    tf /= n2, tu /= n2;
    float lf = (tf > 0 ? 25.0f : 10.0f) * DEG * g_girdle, lu = (tu > 0 ? 30.0f : 6.0f) * DEG * g_girdle;
    float cap = along / sqrtf(sq(tf / lf) + sq(tu / lu));
    V3 ax = norm(cross(ch, t));
    // the least turn that brings the shoulder to `want` from the target, else the one that brings it nearest
    float best = d, bth = 0, lo = 0, hi = -1;
    for (int k = 1; k <= 16; k++) {
        float th = cap * (float)k / 16;
        M3 r = m3_axis(ax, th);
        float dk = len(sub(T, add(C, m3v(&r, c))));
        if (dk < best) best = dk, bth = th;
        if (dk <= want) { lo = cap * (float)(k - 1) / 16, hi = th; break; }
    }
    if (hi > 0) {
        for (int it = 0; it < 10; it++) {
            float m = 0.5f * (lo + hi);
            M3 r = m3_axis(ax, m);
            if (len(sub(T, add(C, m3v(&r, c)))) <= want) hi = m;
            else lo = m;
        }
        bth = hi;
    } else if (bth > 0 && bth < cap) {  // (the nearest between two samples: found exactly - no steps as the target moves)
        float a0 = bth - cap / 16, a1 = fminf(bth + cap / 16, cap);
        for (int it = 0; it < 16; it++) {
            float m0 = a0 + (a1 - a0) / 3, m1 = a1 - (a1 - a0) / 3;
            M3 r0 = m3_axis(ax, m0), r1 = m3_axis(ax, m1);
            if (len(sub(T, add(C, m3v(&r0, c)))) < len(sub(T, add(C, m3v(&r1, c))))) a1 = m1;
            else a0 = m0;
        }
        bth = 0.5f * (a0 + a1);
    }
    if (bth <= 0) return 0;
    M3 r = m3_axis(ax, bth);
    turn_tree(ps, pc, &r, C);
    return bth / DEG;
}

// The arm's helper joints, which the game poses from the arm each frame (its animations have no keys for them) - the IK
// turns the arm's bones, and these hang from them, so without this they keep the game's pose relative to their parent:
// - the upper arm's roll joint (arm_01_roll, at the shoulder; it skins most of the sleeve's top, from the shoulder seam
//   down the upper arm) takes only part of the upper arm's twist relative to the shoulder: Z-A none of it (within 9
//   degrees while the upper arm's goes -10..46 on the game's walk), Arceus 0.40. Carried whole, a high reach ahead
//   (the upper arm twisted 65 degrees relative to the shoulder, 47 without the shoulder girdle) twisted the top of the
//   sleeve with it. The roll keeps the twist the game gave it plus uroll_k of the IK's change;
// - the elbow's (arm_02_sub, on the forearm at the elbow) sits halfway between the upper arm and the forearm (both
//   games: 0.50, Z-A up to 0.6 bent far): it takes half the IK's change of the elbow's bend, not all of it.
// LEGENDSVR_ARM_HELPERS=0: left as they hang (a test's A/B)
static float twist_rel(const Pose *ps, int c, int ref, V3 ax);
static M3 rel_now(const Pose *ps, int b);
static int g_helpers = -1;
static void arm_helpers(Pose *ps, int r, int bs, int be, float hum0, float ur0, const M3 *r2, V3 elbow) {
    int ur = g_game->uroll[r] < MAXS ? ps->slot_bone[g_game->uroll[r]] : -1, es = g_game->esub[r] < MAXS ? ps->slot_bone[g_game->esub[r]] : -1;
    int pu = ps->parent[bs];
    if (ur >= 0 && ps->parent[ur] == bs && pu >= 0) {
        V3 bu = norm(sub(bind_pos(ps, be), bind_pos(ps, bs)));
        float hum1 = twist_rel(ps, bs, pu, bu), ur1 = twist_rel(ps, ur, pu, bu);
        float d = remainderf(ur0 + g_game->uroll_k * remainderf(hum1 - hum0, 360.0f) - ur1, 360.0f) * DEG;
        M3 rn = rel_now(ps, ur), t = m3_axis(norm(m3v(&rn, bu)), d);  // (about its own twist axis: its swing kept)
        turn_tree(ps, ur, &t, bpos(ps, ur));
    }
    if (es >= 0 && ps->parent[es] == be) {
        M3 id = m3_axis(v3(1, 0, 0), 0), r2t = m3_t(r2), half = m3_toward(&id, &r2t, 0.5f);
        turn_tree(ps, es, &half, elbow);
    }
}

// The hand out of other bodies (collide.c: people, Pokémon near): its wrist, the hand's middle and its fingers (model
// space; b the forearm's length - the hand's sizes go by it) as spheres - the wrist moved by what takes them all out
static const float *g_pose_wm;  // (the posed skeleton's world matrix: pose / hands_pose)
static V3 to_world(const float *wm, V3 p);
static V3 hand_out(int h, V3 wrist, V3 fingers, float b) {
    const float *wm = g_pose_wm;
    if (!wm) return wrist;
    V3 X = at3(wm), Y = at3(wm + 4), Z = at3(wm + 8);
    float sc = len(X);
    if (sc < 1e-4f || b < 1e-4f) return wrist;
    V3 f = norm(fingers), p[3] = {wrist, add(wrist, mul(f, 0.3f * b)), add(wrist, mul(f, 0.6f * b))};
    float rr[3] = {0.10f * b, 0.11f * b, 0.05f * b}, pts[3][3], rads[3], sh[3];
    for (int k = 0; k < 3; k++) {
        V3 w = to_world(wm, p[k]);
        pts[k][0] = w.x, pts[k][1] = w.y, pts[k][2] = w.z, rads[k] = rr[k] * sc;
    }
    if (!vr_collide_hand(h, (const float (*)[3])pts, rads, 3, sh)) return wrist;
    V3 sw = v3(sh[0], sh[1], sh[2]);
    return add(wrist, mul(v3(dot(sw, X), dot(sw, Y), dot(sw, Z)), 1.0f / (sc * sc)));
}

// The arm out of the world and other bodies: the elbow's swivel scores each candidate's upper arm and forearm (their
// thickness) against the surfaces world.c met near that arm (planes, kept a moment: vr_world_arm_planes) and the shapes of
// the bodies near (collide.c's capsules) - how far the deepest of a few points along them is inside, from 1 cm in (a
// hand resting on a surface has its wrist near it). Everything model space here. Nothing near: nothing changes.
#define NOP 8
#define NOC 64
typedef struct {
    int np, nc;
    V3 pp[NOP], pn[NOP];  // (planes: a point, the normal)
    float pr;             // (... met within this of the point, across)
    V3 ca[NOC], cb[NOC], ce[NOC];
    float cr[NOC], ck[NOC];
    uint64_t csk[NOC];
} Obst;
static VrArmPose g_armp[2];
static pthread_mutex_t g_arm_lk = PTHREAD_MUTEX_INITIALIZER;
static float g_mpu = 1.0f;     // (meters per model unit, as posed)
static float g_arm_pen[2];     // (the posed arm's depth in the world / a body, m: the IK check)
static volatile bool g_mounted;  // (riding: the player's skeleton well over the body's place - no stance, no stepping: palette_maker)
bool vr_body_mounted(void) { return g_mounted; }
static int g_arm_near;         // (the last arm had planes or bodies near: the cost log)
static int g_armobst = -1;     // (LEGENDSVR_ARM_WORLD=0: the arms pass through the world and bodies, as before - a test's A/B)
bool vr_body_arm_pose(int arm, VrArmPose *out) {
    if (arm < 0 || arm > 1) return false;
    pthread_mutex_lock(&g_arm_lk);
    *out = g_armp[arm];
    pthread_mutex_unlock(&g_arm_lk);
    return out->ok;
}
static V3 to_world(const float *wm, V3 p);
static V3 to_model(const float *wm, V3 w) {
    V3 X = at3(wm), Y = at3(wm + 4), Z = at3(wm + 8), d = sub(w, at3(wm + 12));
    float i = 1.0f / fmaxf(dot(X, X), 1e-8f);
    return mul(v3(dot(d, X), dot(d, Y), dot(d, Z)), i);
}
static V3 dir_model(const float *wm, V3 w) { return norm(v3(dot(w, at3(wm)), dot(w, at3(wm + 4)), dot(w, at3(wm + 8)))); }
// Holding (collide.c): a hand holding a body is drawn on its grab point, turned with the body. Its grip point - where it
// meets the body: the palm's middle, HAND_LP of the forearm's length (bl) from the wrist along the fingers and HAND_TP of it
// out of the palm - is handed over as the controller puts it, and the hand drawn where collide.c says (true)
static float g_hand_lp = 0.25f, g_hand_tp = 0.06f;  // (LEGENDSVR_HAND_GRIP="lp tp": tests)
static bool g_holding[2];
static V3 dir_world(const float *wm, V3 d) { return norm(add(add(mul(at3(wm), d.x), mul(at3(wm + 4), d.y)), mul(at3(wm + 8), d.z))); }
// (the arm's reach - its shoulder S, the most the wrist goes from it, rmax; 0: none - the hand's grip point handed over as far as
// the arm reaches: a body held past it is held where the hand can be drawn)
static bool hold_override(int h, const float *wm, V3 *wrist, V3 *fingers, V3 *palm, float bl, V3 S, float rmax, float rmin) {
    V3 w0 = *wrist, sw = sub(w0, S);
    if (rmax > 0 && len(sw) > rmax) w0 = add(S, mul(norm(sw), rmax));
    V3 gp = add(w0, add(mul(*fingers, g_hand_lp * bl), mul(*palm, g_hand_tp * bl)));
    V3 P = to_world(wm, gp), F = dir_world(wm, *fingers), A = dir_world(wm, *palm), Sw = to_world(wm, S);
    float p[3] = {P.x, P.y, P.z}, f[3] = {F.x, F.y, F.z}, a[3] = {A.x, A.y, A.z}, sw3[3] = {Sw.x, Sw.y, Sw.z}, op[3], of[3], oa[3];
    // (the grip point's reach: the wrist's, less a little for the hand's turn moving it)
    float gr = rmax > 0 ? fmaxf(rmax - 0.1f * bl, 0.5f * rmax) * len(at3(wm)) : 0, gn = rmax > 0 ? (rmin + 0.25f * bl) * len(at3(wm)) : 0;
    if (!vr_collide_hold_hand(h, p, f, a, sw3, gr, gn, op, of, oa)) return false;
    *fingers = dir_model(wm, at3(of)), *palm = dir_model(wm, at3(oa));
    *wrist = sub(sub(to_model(wm, at3(op)), mul(*fingers, g_hand_lp * bl)), mul(*palm, g_hand_tp * bl));
    sw = sub(*wrist, S);
    if (rmax > 0 && len(sw) > rmax) {  // (the body's grab point out of reach still - it's on its way back: VLOG once a second)
        static uint64_t said;
        if (vr_present_count > said + 60) said = vr_present_count, VLOG("hold: %s hand - its grab point %.1f cm past the arm's reach\n", h ? "right" : "left",
                                                                         (len(sw) - rmax) * len(at3(wm)) * 100);
    }
    return true;
}
// ... the grip point as the hand is posed (bh the hand's bone, be the forearm's; model space)
static V3 hand_grip(const Pose *ps, int bh, int be, int side) {
    V3 bf = norm(sub(bind_pos(ps, bh), bind_pos(ps, be))), bp = mul(norm(cross(bf, v3(0, 0, 1))), (float)side);
    M3 hr = bone_rot(ps, bh), hb = bind_rot(ps, bh), hbt = m3_t(&hb), now = m3_mul(&hr, &hbt);
    float bl = len(sub(bind_pos(ps, bh), bind_pos(ps, be)));
    return add(bpos(ps, bh), add(mul(m3v(&now, bf), g_hand_lp * bl), mul(m3v(&now, bp), g_hand_tp * bl)));
}
// ... and as the hand was finally posed: collide.c's gap check, a squeeze's grab
static void hold_report(const Pose *ps, int h, const float *wm, int bh, int be, int side) {
    if (bh < 0 || be < 0) return;
    V3 P = to_world(wm, hand_grip(ps, bh, be, side));
    float p[3] = {P.x, P.y, P.z};
    vr_collide_hand_drawn(h, p);
}
static void obst_gather(Obst *o, int r, V3 S, float reach, float a, float b) {
    o->np = o->nc = 0;
    if (g_armobst < 0) g_armobst = !getenv("LEGENDSVR_ARM_WORLD") || atoi(getenv("LEGENDSVR_ARM_WORLD")) != 0;
    const float *wm = g_pose_wm;
    if (!wm) return;
    float sw = len(at3(wm));
    if (sw < 1e-4f) return;
    float p[NOP][3], n[NOP][3];
    int k = vr_world_arm_planes(r, p, n, NOP);
    for (int i = 0; i < k; i++) {  // (only those the shoulder is out of)
        o->pp[o->np] = to_model(wm, at3(p[i])), o->pn[o->np] = dir_model(wm, at3(n[i]));
        if (dot(sub(S, o->pp[o->np]), o->pn[o->np]) > 0.02f / g_mpu) o->np++;
    }
    o->pr = 0.4f / g_mpu;
    VrCapsule cp[NOC];
    V3 Sw = to_world(wm, S);
    float c[3] = {Sw.x, Sw.y, Sw.z};
    int m = vr_collide_caps_near(c, (reach + 0.16f * a) * sw, cp, NOC);
    for (int i = 0; i < m; i++) {
        o->ca[o->nc] = to_model(wm, at3(cp[i].a)), o->cb[o->nc] = to_model(wm, at3(cp[i].b)), o->ce[o->nc] = dir_model(wm, at3(cp[i].e));
        o->cr[o->nc] = cp[i].r / sw, o->ck[o->nc] = cp[i].k, o->csk[o->nc] = cp[i].sk, o->nc++;
    }
    (void)b;
}
// the closest points of segments p0..p1 and q0..q1: s along the first, t the second
static void seg_seg(V3 p0, V3 p1, V3 q0, V3 q1, float *s, float *t) {
    V3 d1 = sub(p1, p0), d2 = sub(q1, q0), r = sub(p0, q0);
    float A = dot(d1, d1), E = dot(d2, d2), F = dot(d2, r), sc, tc;
    if (A < 1e-12f && E < 1e-12f) { *s = *t = 0; return; }
    if (A < 1e-12f) { *s = 0, *t = fminf(fmaxf(F / E, 0), 1); return; }
    float C = dot(d1, r);
    if (E < 1e-12f) { *t = 0, *s = fminf(fmaxf(-C / A, 0), 1); return; }
    float B = dot(d1, d2), den = A * E - B * B;
    sc = den > 1e-12f ? fminf(fmaxf((B * F - C * E) / den, 0), 1) : 0;
    tc = (B * sc + F) / E;
    if (tc < 0) tc = 0, sc = fminf(fmaxf(-C / A, 0), 1);
    else if (tc > 1) tc = 1, sc = fminf(fmaxf((B - C) / A, 0), 1);
    *s = sc, *t = tc;
}
// how deep a segment of radius rr is in the obstacles (model units) - planes too or bodies only; the deepest body's shape
// (its index, the way out of it)
static float obst_seg(const Obst *o, V3 p0, V3 p1, float rr, bool planes, int *ci, V3 *cn) {
    float worst = 0, tol = 0.01f / g_mpu;
    for (int i = 0; planes && i < o->np; i++) {  // (a plane: the segment's deeper end, within the plane's reach across)
        for (int e = 0; e < 3; e++) {
            V3 q = e == 0 ? p0 : e == 1 ? p1 : mul(add(p0, p1), 0.5f), dq = sub(q, o->pp[i]);
            float h = dot(dq, o->pn[i]), lat2 = dot(dq, dq) - h * h, dep = rr - h - tol;
            if (dep > worst && lat2 < o->pr * o->pr) worst = dep;
        }
    }
    for (int i = 0; i < o->nc; i++) {
        float s, t;
        seg_seg(p0, p1, o->ca[i], o->cb[i], &s, &t);
        V3 q = add(p0, mul(sub(p1, p0), s)), c = add(o->ca[i], mul(sub(o->cb[i], o->ca[i]), t)), dq = sub(q, c), d0 = dq;
        if (o->ck[i] != 1) {  // (elliptic: squeezed along e)
            float de = dot(dq, o->ce[i]);
            dq = add(sub(dq, mul(o->ce[i], de)), mul(o->ce[i], de / o->ck[i]));
        }
        float dep = o->cr[i] + rr - len(dq) - tol;
        if (dep > worst) {
            worst = dep;
            if (ci) *ci = i, *cn = norm(d0);
        }
    }
    return worst;
}
typedef struct {
    V3 S, E, H, W, u, e1, e2, hinge0, pref, prev, fw, out, bf, bp, tl, bu;
    float a, b, ca, sa, pref_w;
    M3 hw, hb, U0, Ub, F0, Fb, Pn, Pb;
} Swv;
// one swivel angle's cost (as the arm's limits score it - see above), and pen: how deep the arm is in the obstacles
static float swivel_cost(const Swv *k, const Obst *ob, float phi, float *pen, float *base) {
    V3 S = k->S, E = k->E, H = k->H, W = k->W, u = k->u, fw = k->fw, out = k->out, bf = k->bf, bp = k->bp, tl = k->tl, bu = k->bu;
    float a = k->a, b = k->b, ca = k->ca, sa = k->sa;
    V3 v = add(mul(k->e1, cosf(phi)), mul(k->e2, sinf(phi)));
    V3 E2 = add(S, add(mul(u, a * ca), mul(v, a * sa)));
    M3 r1 = m3_frames(sub(E, S), k->hinge0, sub(E2, S), cross(v, u));
    V3 Hp = add(S, m3v(&r1, sub(H, S)));
    M3 r2 = m3_between(sub(Hp, E2), sub(W, E2)), m = m3_mul(&r2, &r1), Fn = m3_mul(&m, &k->F0), Un = m3_mul(&r1, &k->U0);
    V3 fa = norm(sub(W, E2));
    float pro = twist_m(&k->hw, &k->hb, &Fn, &k->Fb, bf) / DEG, hum = twist_m(&Un, &k->Ub, &k->Pn, &k->Pb, bu) / DEG;
    V3 fdh = wrist_seen(&k->hw, &k->hb, fa);
    float x = dot(fdh, bf), wf = atan2f(-dot(fdh, bp), x) / DEG, wd = atan2f(-dot(fdh, tl), x) / DEG;
    V3 ud = mul(sub(E2, S), 1.0f / a);  // (the upper arm: behind the chest's plane, across it - a shoulder's limits)
    float ext = asinf(fminf(fmaxf(-dot(ud, fw), -1.0f), 1.0f)) / DEG, acr = asinf(fminf(fmaxf(-dot(ud, out), -1.0f), 1.0f)) / DEG;
    // (the elbow on its own side of the chest's middle: the two elbows don't go into each other - hands at the face)
    float xs = g_chest.ok ? dot(sub(E2, g_chest.sp), out) : 1.0f, hs = g_chest.rx / 0.85f;
    float tpen = (torso_depth(&g_chest, E2, 0.15f * b) + torso_depth(&g_chest, mul(add(E2, W), 0.5f), 0.12f * b)) * 100;
    float cost = sq(over(fabsf(pro), 60) / 25) + sq(over(wf, 55) / 20) + sq(over(-wf, 45) / 20) + sq(over(wd, 15) / 12) +
                 sq(over(-wd, 25) / 12) + 0.5f * sq(over(fabsf(hum), 100) / 30) + k->pref_w * (1 - dot(v, k->pref)) + sq(tpen / 1.0f) + sq(over(ext, 50) / 10) + sq(over(acr, 50) / 10) + (g_both ? sq(over(0.9f * hs - xs, 0) / (0.12f * hs)) : 0) +
                 0.4f * (1 - dot(v, k->prev));
    *base = cost, *pen = 0;
    if (ob->np || ob->nc) {  // (the upper arm, the forearm up to its last quarter - the wrist rests where the hand does)
        float ru = 0.16f * a, rf = 0.14f * b;
        float p1 = obst_seg(ob, add(S, mul(sub(E2, S), 0.3f)), E2, ru, true, NULL, NULL), p2 = obst_seg(ob, E2, add(E2, mul(sub(W, E2), 0.75f)), rf, true, NULL, NULL);
        *pen = fmaxf(p1, p2);
        cost += sq(*pen * g_mpu * 100);
    }
    return cost;
}
// the best swivel (three passes, each finer around the best so far): its cost, angle, depth in the obstacles - and the
// best with nothing in the way (phi0, the first pass')
static float swivel_best(const Swv *k, const Obst *ob, float *bphi_out, float *bpen_out, float *phi0) {
    float best = 1e30f, bphi = 0, bpen = 0, best0 = 1e30f;
    float lo = 0, step = 10 * DEG;
    int nstep = 36;
    *phi0 = 0;
    for (int pass = 0; pass < 3; pass++) {
        float c0 = bphi;
        for (int i = 0; i < nstep; i++) {
            float phi = pass == 0 ? lo + step * (float)i : c0 + step * (float)(i - nstep / 2), pen, base;
            float cost = swivel_cost(k, ob, phi, &pen, &base);
            if (cost < best) best = cost, bphi = phi, bpen = pen;
            if (pass == 0 && base < best0) best0 = base, *phi0 = phi;
        }
        step *= pass == 0 ? 0.2f : 0.25f, nstep = 11;
    }
    if (!ob->np && !ob->nc) *phi0 = bphi;
    *bphi_out = bphi, *bpen_out = bpen;
    return best;
}

static void arm_ik(Pose *ps, int side, V3 wrist, V3 fingers, V3 palm) {
    int r = side > 0 ? 0 : 1;
    g_ikt[r].on = false;
    int bs = bone_at(ps, S_ARM_01 + r), be = bone_at(ps, S_ARM_02 + r), bh = bone_at(ps, S_HAND + r);
    if (bs < 0 || be < 0 || bh < 0 || ps->parent[bh] != be) return;  // (not the chain it should be: left alone)
    V3 S = bpos(ps, bs), E = bpos(ps, be), H = bpos(ps, bh);
    float a = len(sub(E, S)), b = len(sub(H, E));
    if (a < 1e-4f || b < 1e-4f) return;
    if (g_helpers < 0) g_helpers = !getenv("LEGENDSVR_ARM_HELPERS") || atoi(getenv("LEGENDSVR_ARM_HELPERS")) != 0;
    float hum0 = 0, ur0 = 0;  // (the upper arm's and its roll joint's twist relative to the shoulder, as the game had them)
    {
        int ur = g_game->uroll[r] < MAXS ? ps->slot_bone[g_game->uroll[r]] : -1, pu = ps->parent[bs];
        V3 bu = norm(sub(bind_pos(ps, be), bind_pos(ps, bs)));
        if (ur >= 0 && pu >= 0) hum0 = twist_rel(ps, bs, pu, bu), ur0 = twist_rel(ps, ur, pu, bu);
    }
    // the hand as asked (the bind's: pointing on from the forearm, its palm (forearm x forward) x side), and its length
    V3 bf = norm(sub(bind_pos(ps, bh), bind_pos(ps, be))), bp = mul(norm(cross(bf, v3(0, 0, 1))), (float)side);
    V3 tl = mul(norm(cross(bp, bf)), g_sk.thumb[r]);
    M3 hb = bind_rot(ps, bh), hand = m3_frames(bf, bp, fingers, palm), hw = m3_mul(&hand, &hb);
    {
        V3 to0 = sub(wrist, S);
        g_ikt[r] = (typeof(g_ikt[r])){true, wrist, wrist, len(to0), a + b, hw, 0};
    }
    // into the chest: out to its surface (the wrist, or as far as the hand's middle needs)
    if (g_chest.ok && !g_holding[r]) {
        float m = 0.25f * b;  // (the hand's half thickness and some)
        V3 hc = add(wrist, mul(norm(fingers), 0.4f * b)), w1 = torso_out(&g_chest, wrist, m * 0.5f), h1 = torso_out(&g_chest, hc, m * 0.5f);
        V3 dw = sub(w1, wrist), dh = sub(h1, hc);
        wrist = add(wrist, len(dh) > len(dw) ? dh : dw);
    }
    wrist = hand_out(r, wrist, fingers, b);  // (into someone else: out to their surface - the hand rests on it)
    g_ikt[r].aim = wrist;
    g_ikt[r].gird = girdle(ps, bs, wrist, a + b, side);
    if (g_ikt[r].gird > 0) S = bpos(ps, bs), E = bpos(ps, be), H = bpos(ps, bh);  // (the arm from the moved shoulder)
    V3 to = sub(wrist, S);
    float d = len(to);
    if (d < 1e-4f) return;
    V3 u = mul(to, 1.0f / d);
    float dmin = sqrtf(fmaxf(a * a + b * b + 2 * a * b * cosf(145.0f * DEG), 1e-8f));
    d = fminf(fmaxf(d, dmin), (a + b) * 0.999f);
    float ca = fminf(fmaxf((a * a + d * d - b * b) / (2 * a * d), -1.0f), 1.0f), sa = sqrtf(1 - ca * ca);
    V3 W = add(S, mul(u, d));  // (the wrist where it can reach)
    // the hinge: the bind's upper arm x its forward (the elbow folds the forearm ahead), as the upper arm is turned now
    V3 bu = norm(sub(bind_pos(ps, be), bind_pos(ps, bs)));
    M3 U0 = bone_rot(ps, bs), Ub = bind_rot(ps, bs), Ubt = m3_t(&Ub), F0 = bone_rot(ps, be), Fb = bind_rot(ps, be);
    M3 rel1 = m3_mul(&U0, &Ubt);
    V3 hinge0 = m3v(&rel1, norm(cross(bu, g_sk.fb)));
    int pu = ps->parent[bs];
    M3 Pn = pu >= 0 ? bone_rot(ps, pu) : U0, Pb = pu >= 0 ? bind_rot(ps, pu) : Ub;
    // the elbow's swivel: candidates about the shoulder-wrist line, each scored
    V3 e1 = cross(u, v3(0, 1, 0));
    if (len(e1) < 1e-3f) e1 = cross(u, v3(1, 0, 0));
    e1 = norm(e1);
    V3 e2 = cross(u, e1);
    V3 up = g_chest.ok ? g_chest.up : v3(0, 1, 0), fw = g_chest.ok ? g_chest.fwd : g_sk.fb;
    V3 out = g_chest.ok ? mul(g_chest.left, (float)side) : v3((float)side, 0, 0);
    V3 pref = add(add(mul(out, 0.35f), mul(up, -1.0f)), mul(fw, -0.25f));
    pref = sub(pref, mul(u, dot(pref, u)));
    float pref_w = 1.5f * fminf(len(pref) / 0.5f, 1.0f);
    pref = norm(pref);
    V3 prev = g_prev_ok[r] ? norm(add(add(mul(g_chest.left, g_prev_v[r].x), mul(up, g_prev_v[r].y)), mul(fw, g_prev_v[r].z))) : pref;
    prev = norm(sub(prev, mul(u, dot(prev, u))));
    Swv k = {S, E, H, W, u, e1, e2, hinge0, pref, prev, fw, out, bf, bp, tl, bu, a, b, ca, sa, pref_w, hw, hb, U0, Ub, F0, Fb, Pn, Pb};
    static Obst ob;
    static const Obst none;
    obst_gather(&ob, r, S, a + b, a, b);
    g_arm_near = ob.np || ob.nc;
    float bphi, bpen, bphi0;
    float best = swivel_best(&k, g_armobst ? &ob : &none, &bphi, &bpen, &bphi0);
    if (!g_armobst) {  // (LEGENDSVR_ARM_WORLD=0: the arm as before - how deep it goes measured all the same, for the A/B)
        float base;
        swivel_cost(&k, &ob, bphi, &bpen, &base);
        bphi0 = bphi;
    }
    if (ob.nc && g_pose_wm && g_armobst) {  // (the arm as you hold it - the elbow where nothing would be in the way, the whole reach - in a body: it's shoved)
        V3 v0 = add(mul(e1, cosf(bphi0)), mul(e2, sinf(bphi0))), F2 = add(S, add(mul(u, a * ca), mul(v0, a * sa)));
        int ci = -1, cj = -1;
        V3 cn = v3(0, 1, 0), cn2 = cn;
        float q1 = obst_seg(&ob, add(S, mul(sub(F2, S), 0.3f)), F2, 0.16f * a, false, &ci, &cn), q2 = obst_seg(&ob, F2, add(F2, mul(sub(W, F2), 0.75f)), 0.14f * b, false, &cj, &cn2);
        if (q2 > q1) q1 = q2, ci = cj, cn = cn2;
        if (ci >= 0 && q1 > 0) {
            V3 X = at3(g_pose_wm), Y = at3(g_pose_wm + 4), Z = at3(g_pose_wm + 8), nw = norm(add(add(mul(X, cn.x), mul(Y, cn.y)), mul(Z, cn.z)));
            float n3[3] = {nw.x, nw.y, nw.z};
            vr_collide_arm_push(r, ob.csk[ci], n3, q1 * len(X));
        }
    }
    // (the arm can't reach the hand without going into the world or a body: the hand stops short - as far back toward the
    // shoulder as it takes, down to 0.6 of the way)
    if (g_armobst && bpen * g_mpu > 0.015f) {
        float pen0 = bpen, kk = 1.0f;
        for (int it = 1; it <= 5; it++) {
            float f = 1.0f - 0.08f * (float)it, d2 = fmaxf(d * f, dmin);
            Swv k2 = k;
            k2.ca = fminf(fmaxf((a * a + d2 * d2 - b * b) / (2 * a * d2), -1.0f), 1.0f), k2.sa = sqrtf(1 - k2.ca * k2.ca);
            k2.W = add(S, mul(u, d2));
            float p2, q2, p0;
            float c2 = swivel_best(&k2, &ob, &p2, &q2, &p0);
            if (q2 < bpen) k = k2, best = c2, bphi = p2, bpen = q2, kk = f;
            if (q2 * g_mpu < 0.01f) break;
        }
        ca = k.ca, sa = k.sa, W = k.W;
        if (kk < 1.0f) {
            g_ikt[r].aim = W;
            static double said;
            double tn = (double)vr_present_count;
            if (tn - said > 60) said = tn, VLOG("arms: %s arm - the hand stopped %.0f%% short: the arm would go %.1f cm into %s (now %.1f cm)\n",
                                                 side > 0 ? "left" : "right", (1 - kk) * 100, pen0 * g_mpu * 100, ob.np ? "the world" : "a body", bpen * g_mpu * 100);
        }
    }
    g_arm_pen[r] = bpen * g_mpu;
    V3 v = add(mul(e1, cosf(bphi)), mul(e2, sinf(bphi)));
    if (g_chest.ok) g_prev_v[r] = v3(dot(v, g_chest.left), dot(v, up), dot(v, fw)), g_prev_ok[r] = true;
    V3 E2 = add(S, add(mul(u, a * ca), mul(v, a * sa)));
    if (g_pose_wm) {  // (the arm as posed - and its elbow with nothing in the way: world.c sweeps them)
        V3 v0 = add(mul(e1, cosf(bphi0)), mul(e2, sinf(bphi0))), F2 = add(S, add(mul(u, a * ca), mul(v0, a * sa)));
        float sw = len(at3(g_pose_wm));
        VrArmPose ap = {true, vr_present_count, {0}, {0}, {0}, {0}, 0.16f * a * sw, 0.14f * b * sw};
        V3 q[4] = {to_world(g_pose_wm, S), to_world(g_pose_wm, E2), to_world(g_pose_wm, W), to_world(g_pose_wm, F2)};
        memcpy(ap.s, &q[0], 12), memcpy(ap.e, &q[1], 12), memcpy(ap.w, &q[2], 12), memcpy(ap.ef, &q[3], 12);
        pthread_mutex_lock(&g_arm_lk);
        g_armp[r] = ap;
        pthread_mutex_unlock(&g_arm_lk);
    }
    M3 r1 = m3_frames(sub(E, S), hinge0, sub(E2, S), cross(v, u));
    turn_tree(ps, bs, &r1, S);
    M3 r2 = m3_between(sub(bpos(ps, bh), E2), sub(W, E2));
    turn_tree(ps, be, &r2, E2);
    if (g_helpers) arm_helpers(ps, r, bs, be, hum0, ur0, &r2, E2);
    // the hand: its twist on the forearm and its bend limited (each once more after the other: they share the axis)
    V3 fa = norm(sub(W, E2));
    M3 Fn = bone_rot(ps, be);
    for (int it = 0; it < 2; it++) {
        float tw = twist_m(&hw, &hb, &Fn, &Fb, bf), lim = 90 * DEG;
        if (fabsf(tw) > lim) {  // (hw x hb^T x (about the bind's forearm, back by the excess) x hb)
            float e = tw - (tw > 0 ? lim : -lim);
            M3 hbt = m3_t(&hb), t = m3_axis(bf, -e), x1 = m3_mul(&hw, &hbt), x2 = m3_mul(&x1, &t);
            hw = m3_mul(&x2, &hb);
        }
        V3 fdh = wrist_seen(&hw, &hb, fa);
        float x = dot(fdh, bf), wf = atan2f(-dot(fdh, bp), x), wd = atan2f(-dot(fdh, tl), x);
        float wf2 = fminf(fmaxf(wf, -60 * DEG), 70 * DEG), wd2 = fminf(fmaxf(wd, -30 * DEG), 20 * DEG);
        if (wf2 != wf || wd2 != wd) {  // (the forearm as the hand would see it within the limits: the hand turned to that)
            V3 f2 = norm(sub(sub(bf, mul(bp, tanf(wf2))), mul(tl, tanf(wd2))));
            M3 c = m3_between(fdh, f2), ct = m3_t(&c), hbt = m3_t(&hb), x1 = m3_mul(&hw, &hbt), x2 = m3_mul(&x1, &ct);
            hw = m3_mul(&x2, &hb);
        }
    }
    M3 now = bone_rot(ps, bh), nowt = m3_t(&now);
    M3 dh = m3_mul(&hw, &nowt);
    turn_tree(ps, bh, &dh, W);
    float tw = twist_about(&dh, fa);
    int roll = bone_at(ps, S_HAND_ROLL + r), roll2 = bone_at(ps, S_ARM_02_ROLL + r);
    if (roll >= 0 && roll != bh && ps->parent[roll] != bh) {
        M3 t = m3_axis(fa, tw);
        turn_bone(ps->b + roll * 16, &t, W);
    }
    if (roll2 >= 0) {
        M3 t = m3_axis(fa, tw * 0.5f);
        turn_bone(ps->b + roll2 * 16, &t, bpos(ps, roll2));
    }
    if (getenv("LEGENDSVR_IK_LOG") && vr_present_count % 300 == 0) {
        VLOG("ik %s: target (%.3f %.3f %.3f) reach %.3f of %.3f, wrist now (%.3f %.3f %.3f), elbow (%.3f %.3f %.3f), "
             "swivel cost %.2f, twist %.0f deg\n", side > 0 ? "left" : "right", wrist.x, wrist.y, wrist.z, len(to), a + b, bpos(ps, bh).x,
             bpos(ps, bh).y, bpos(ps, bh).z, E2.x, E2.y, E2.z, best, tw / DEG);
    }
}

// The eyes: the head joint's place and facing as the game posed it, for camera.c (before anything is folded away)
static void pose_head(Pose *ps, const float *wm) {
    int head = bone_at(ps, S_HEAD);
    V3 X = at3(wm), Y = at3(wm + 4), Z = at3(wm + 8), T = at3(wm + 12);
    if (head < 0 || len(X) < 1e-4f) return;
    V3 hw = add(T, add(mul(X, bpos(ps, head).x), add(mul(Y, bpos(ps, head).y), mul(Z, bpos(ps, head).z))));
    M3 hr = bone_rot(ps, head), hb = bind_rot(ps, head), hbt = m3_t(&hb);
    M3 rel = m3_mul(&hr, &hbt);  // (the bind pose's +z (forward) and +y (up), as the head is now)
    g_char_eye = bind_pos(ps, head).y * len(X);  // (the model stands on its origin)
    if (!g_ag.valid) {
        int ok = 0;
        for (int h = 0; h < 2; h++) {
            int a0 = bone_at(ps, S_ARM_01 + h), a1 = bone_at(ps, S_ARM_02 + h), a2 = bone_at(ps, S_HAND + h);
            if (a0 < 0 || a1 < 0 || a2 < 0) continue;
            V3 d = mul(sub(bind_pos(ps, a0), bind_pos(ps, head)), len(X));
            g_ag.sh[h].x = d.x, g_ag.sh[h].y = d.y, g_ag.sh[h].z = d.z;
            g_ag.len[h] = (len(sub(bind_pos(ps, a1), bind_pos(ps, a0))) + len(sub(bind_pos(ps, a2), bind_pos(ps, a1)))) * len(X);
            ok++;
        }
        if (ok == 2) {
            g_ag.valid = true;
            VLOG("arms: shoulders %.3f %.3f %.3f / %.3f %.3f %.3f from the head joint, arms %.3f / %.3f (world units)\n", g_ag.sh[0].x,
                 g_ag.sh[0].y, g_ag.sh[0].z, g_ag.sh[1].x, g_ag.sh[1].y, g_ag.sh[1].z, g_ag.len[0], g_ag.len[1]);
        }
    }
    V3 f = m3v(&rel, FWD), u = m3v(&rel, v3(0, 1, 0));
    V3 fw = norm(add(mul(X, f.x), add(mul(Y, f.y), mul(Z, f.z)))), uw = norm(add(mul(X, u.x), add(mul(Y, u.y), mul(Z, u.z))));
    pthread_mutex_lock(&g_lock);
    g_head.valid = true, g_head.present = vr_present_count;
    g_head.p[0] = hw.x, g_head.p[1] = hw.y, g_head.p[2] = hw.z;
    g_head.fwd[0] = fw.x, g_head.fwd[1] = fw.y, g_head.fwd[2] = fw.z;
    g_head.up[0] = uw.x, g_head.up[1] = uw.y, g_head.up[2] = uw.z;
    // the body's facing: the chest's (the spine joint's forward, level) - a cutscene turns the character by its
    // animation, not by the model's place (its -z stays put: the eyes looked away from who's talking)
    // (the character walks along its model's +z: measured 2026-11-05 - stick forward on the beach moved the player
    // (0.94, -0.35), the model's +z; FWD below is the -z the IK's math is written around, its view vector negated too)
    V3 fc = norm(v3(Z.x, 0, Z.z));  // (the model's own +z: the fallback)
    int spine = bone_at(ps, S_SPINE);
    if (spine >= 0) {
        M3 sr = bone_rot(ps, spine), sb = bind_rot(ps, spine), sbt = m3_t(&sb), srl = m3_mul(&sr, &sbt);
        V3 sf = m3v(&srl, FWD), sw = add(mul(X, sf.x), add(mul(Y, sf.y), mul(Z, sf.z)));
        V3 sl = v3(-sw.x, 0, -sw.z);  // (the chest's -FWD: where it faces)
        if (len(sl) > 1e-4f) {
            // (the chest only once it has stayed turned well away from the model - over 40 degrees for 1.2 s: a cutscene
            // turning the character by its animation; a throw's wind-up twists it for a moment - the view didn't follow)
            static uint64_t away_since;
            V3 cs = norm(sl);
            bool away = dot(cs, fc) < cosf(40.0f * 3.14159265f / 180.0f);
            if (!away) away_since = 0;
            else if (!away_since) away_since = vr_present_count;
            if (getenv("LEGENDSVR_FACING_LOG") && vr_present_count % 120 == 0)
                VLOG("facing: chest %.2f %.2f, model %.2f %.2f, head %.2f %.2f%s\n", cs.x, cs.z, fc.x, fc.z, fw.x, fw.z, away ? " (chest away)" : "");
            if (away && vr_present_count - away_since > 72) fc = cs;
        }
    }
    g_head.facing[0] = fc.x, g_head.facing[1] = 0, g_head.facing[2] = fc.z;
    pthread_mutex_unlock(&g_lock);
}

// The upper body still (LEGENDSVR_BODY=arms; LEGENDSVR_STILL_UPPER=0: as the game animates it): the game's walk and run
// lean, twist and swing the chest and the shoulders, and arms reaching for the controllers from there flail. The hips and
// legs stay the game's; the spine joint keeps the game's place (the hips' bob) but stands upright, turned `yaw` (toward
// the view, within the limit of the hips' facing), and all above it takes the bind pose's shape on it. An arm without
// a controller keeps the game's swing, relative to the chest (no T-pose).
static bool g_still_upper = true;
static void set_bone(float *b, const M3 *r, V3 p);
static int finger_root(Pose *ps, int b);
static void ik_check(Pose *ps, const float *orig, int pi, const char *name);
static void leg_check(Pose *ps, const float *orig, int pi, const char *name);
static void leg_track(Pose *ps, const float *wm, int pi);
static void skel_cache(Pose *ps);
static Chest chest_of(Pose *ps);
static void bend_fingers(Pose *ps, int hand, V3 bf, V3 bp, const M3 *now, const VrFingers *fg, V3 *pos, M3 *rot);
static void finger_grip(Pose *ps, int h, int hand, V3 bf, V3 bp, const M3 *now, V3 *pos, M3 *rot, const M3 *A, V3 T, const float *wm,
                        const VrBody *vb);
static void lay_palm(int h, const float *wm, V3 *fingers, V3 *palm);
static void still_upper(Pose *ps, int spine, float yaw, const bool game_arm[2]) {
    static float game[MAXB * 16];
    static uint8_t up[MAXB], keep[MAXB];
    memcpy(game, ps->b, (size_t)ps->n * 64);
    mark_tree(ps, spine);
    for (int i = 0; i < ps->n; i++) up[i] = ps->under[i] == 1, keep[i] = 0;
    for (int h = 0; h < 2; h++) {
        int a0 = bone_at(ps, S_ARM_01 + h);
        if (!game_arm[h] || a0 < 0) continue;
        mark_tree(ps, a0);
        for (int i = 0; i < ps->n; i++) if (ps->under[i] == 1) keep[i] = 1;
    }
    M3 sb = bind_rot(ps, spine), sbt = m3_t(&sb), ry = m3_axis(v3(0, 1, 0), yaw);
    M3 sn = m3_mul(&ry, &sb), M = m3_mul(&sn, &sbt);                    // (the bind pose's spine -> the still one)
    M3 sg = m3_cols(norm(at3(game + spine * 16)), norm(at3(game + spine * 16 + 4)), norm(at3(game + spine * 16 + 8)));
    M3 sgt = m3_t(&sg), G = m3_mul(&sn, &sgt);                          // (the game's spine -> the still one)
    V3 sp = at3(game + spine * 16 + 12), spb = bind_pos(ps, spine);
    for (int i = 0; i < ps->n; i++) {
        if (!up[i]) continue;
        if (keep[i]) {
            const float *g = game + i * 16;
            M3 gr = m3_cols(norm(at3(g)), norm(at3(g + 4)), norm(at3(g + 8))), r = m3_mul(&G, &gr);
            set_bone(ps->b + i * 16, &r, add(sp, m3v(&G, sub(at3(g + 12), sp))));
        } else {
            M3 br = bind_rot(ps, i), r = m3_mul(&M, &br);
            set_bone(ps->b + i * 16, &r, add(sp, m3v(&M, sub(bind_pos(ps, i), spb))));
        }
    }
}

// The arm reach's auto: the one that has the character's arm straight where yours is - your arms out to the sides (a
// T-pose: the grips half your arm span out from your eyes' middle, 0.12 of your height below them, 3 cm behind, pointing
// ahead), each mapped as the IK maps a hand (from the head joint: (the eyes' offset + your hand from your eyes x the
// movement's scale) x the reach, the wrist wrist_offset back along the controller), the reach the one that puts that
// wrist the arm's length from its shoulder. Your span: as the height menu measured it, else 0.92 of your height (the
// grips' span is your fingertips' less two hands; that's about your height). H meters, ts world units per meter, eo
// the eyes from the head joint (world: left, up, ahead).
static float arm_auto(float H, float ts, const float eo[3]) {
    if (!g_ag.valid || H < 0.8f || ts <= 0) return 1.0f;
    float span = g_span > 0.5f ? g_span : 0.92f * H, sum = 0;
    int n = 0;
    for (int h = 0; h < 2; h++) {
        float side = g_ag.sh[h].x >= 0 ? 1.0f : -1.0f;  // (that arm's side of the model)
        V3 V = add(at3(eo), mul(v3(side * span * 0.5f, -0.12f * H, -0.03f), ts));
        V.z -= g_wrist * ts;  // (the wrist at reach 1, from the head joint: world units)
        V3 S = v3(g_ag.sh[h].x, g_ag.sh[h].y, g_ag.sh[h].z);
        float L = g_ag.len[h], a = dot(V, V), b = dot(V, S), c = dot(S, S) - L * L, d = b * b - a * c;
        if (a < 1e-6f || d < 0) continue;
        sum += (b + sqrtf(d)) / a, n++;  // (|reach V - S| = L)
    }
    return n ? fminf(fmaxf(sum / (float)n, 0.3f), 2.0f) : 1.0f;
}

// ---- Standing (body = arms, first person): while the game's character stands still - no stick, not moving, on foot (not
// riding, swimming, gliding), no event - the lower body is the mod's, not the game's idle (its weight on one leg, the
// hips pushed out sideways, a knee bent, slowly shifting: under the straightened upper body the character looked tilted).
// - The hips level, under your head, turned the way your body faces (your head's ahead and - twice that - your hands'
//   middle, when it's ahead of you; they follow it past 20 degrees); the spine straight on them (the bind's), the chest turned toward where you face.
// - The feet planted (in the world) a shoulder width apart, toes ahead; each leg a two-bone IK hip -> knee -> ankle with
//   the knee's hinge from the model's real forward (+z: the bind's thigh x ahead - the arms' elbow had been built from -z
//   and bent backwards), the knee over the toes, its bend 145 degrees at most; the foot flat on the ground (the ankle
//   takes the shin's tip), the toes flat; in a deep squat the heel lifts (about the ball of the foot) rather than the
//   ankle bending past 30 degrees or the knee past its limit.
// - Leaning: your head's tip past what the neck takes (15 degrees) tips the torso (0.55 of it, 35 at most) - the pelvis
//   a third of it forward (a hip hinge), the spine the rest - and the whole body then goes where your head is: the hips
//   move, the feet stay. Crouching: your head's drop (the floor: camera.c's lean) lowers the hips - the knees bend - and
//   tips the torso forward with it (30 degrees at a full crouch: the hips go back). Seated: no crouch.
// - Stepping: when the hips' and head's middle drifts from between the feet (0.28 leg lengths - about 20 cm - you walked
//   in your room, leaned far) or the hips turn 40 degrees from the feet, a foot lifts and steps (0.25 s, a short arc) to
//   its place under you, the other after it if still needed (alternating). Drawn only: the game's character stays put.
// - Moving with the stick (or the character moving at all) blends back to the game's walk and run in 0.25 s (the planted
//   feet carried along with the character); stopping blends in the same way, the feet planted where the game's are
//   (the game's leg is the IK's target at the blend's start: no pop), then settling steps (in the first 2 s, a foot off
//   its place by a fifth of the step threshold) put them a shoulder width apart.
static struct {
    float w;          // (the stance's share, linear: 0 the game's animation, 1 ours - eased where used)
    bool planted;
    int stepping;     // (the foot stepping: -1 none)
    int steps;
    float heel[2];    // (each heel's lift, radians)
} g_lg = {0, false, -1, 0, {0, 0}};
static M3 rel_now(const Pose *ps, int b);
static V3 to_world(const float *wm, V3 p);
typedef struct {
    int waist, spine, thigh[2], knee[2], foot[2], toe[2];
    float a[2], b[2];     // (thigh, shin: bind lengths)
    float ankle_h[2], toe_h[2];
    V3 ball[2];           // (the ball of the foot (the toe joint) from the ankle, bind, level)
    float hw, zo;         // (the feet's half distance apart, how far ahead of the waist: model units)
    float leg, py, stand_y;  // (hip to ankle; the waist's height in the bind, standing in the stance)
} LegGeo;
static struct {
    V3 g[2];              // (each ankle's spot on the ground, world - its height: the model's ground)
    float fy[2], hy;      // (each foot's yaw, the hips' - world: atan2 of the direction's x, z)
    float st, yf, yt, dt, since, quiet;  // (since: seconds since planted - the settling steps; quiet: since the last step)
    V3 sf, stt;
    int last;
    V3 prev_t;
    bool have_prev;
    float still, game_y;
    struct timespec t;
} g_st = {.last = 1};
static float smooth01(float x) { x = fminf(fmaxf(x, 0), 1); return x * x * (3 - 2 * x); }
static V3 level(V3 a) { return v3(a.x, 0, a.z); }
static V3 lerp3(V3 a, V3 b, float t) { return add(a, mul(sub(b, a), t)); }
static M3 yaw_m(float a) { return m3_axis(v3(0, 1, 0), a); }
static M3 tip_m(V3 v) {  // (+y tipped toward v's level direction by |v| radians)
    float a = len(v);
    if (a < 1e-5f) return yaw_m(0);
    return m3_axis(norm(cross(v3(0, 1, 0), v)), a);
}
static void shift_all(Pose *ps, V3 d) {
    for (int i = 0; i < ps->n; i++) ps->b[i * 16 + 12] += d.x, ps->b[i * 16 + 13] += d.y, ps->b[i * 16 + 14] += d.z;
}
static void shift_tree(Pose *ps, int root, V3 d) {
    mark_tree(ps, root);
    for (int i = 0; i < ps->n; i++)
        if (ps->under[i] == 1) ps->b[i * 16 + 12] += d.x, ps->b[i * 16 + 13] += d.y, ps->b[i * 16 + 14] += d.z;
}
// the joints between `top` and `bottom` (both left out) turned back toward their bind shape on their parents, share t
static void straighten(Pose *ps, int top, int bottom, float t) {
    int ch[32], n = 0;
    for (int b = bottom >= 0 ? ps->parent[bottom] : -1; b >= 0 && b != top && n < 32; b = ps->parent[b]) ch[n++] = b;
    if (bottom < 0 || n == 32) return;
    for (int k = n - 1; k >= 0; k--) {
        int b = ch[k], p = ps->parent[b];
        if (p < 0) continue;
        M3 rp = bone_rot(ps, p), bp = bind_rot(ps, p), bpt = m3_t(&bp), bb = bind_rot(ps, b), x = m3_mul(&rp, &bpt), want = m3_mul(&x, &bb);
        M3 cur = bone_rot(ps, b), to = m3_toward(&cur, &want, t), ct = m3_t(&cur), d = m3_mul(&to, &ct);
        turn_tree(ps, b, &d, bpos(ps, b));
    }
}
static bool leg_geo(Pose *ps, LegGeo *g) {
    g->waist = leg_at(ps, G_WAIST), g->spine = bone_at(ps, S_SPINE);
    if (g->waist < 0 || g->spine < 0) return false;
    float hx = 0;
    g->leg = 0;
    for (int h = 0; h < 2; h++) {
        g->thigh[h] = leg_at(ps, G_THIGH + h), g->knee[h] = leg_at(ps, G_KNEE + h), g->foot[h] = leg_at(ps, G_FOOT + h), g->toe[h] = leg_at(ps, G_TOE + h);
        if (g->thigh[h] < 0 || g->knee[h] < 0 || g->foot[h] < 0 || g->toe[h] < 0) return false;
        V3 T = bind_pos(ps, g->thigh[h]), K = bind_pos(ps, g->knee[h]), A = bind_pos(ps, g->foot[h]), B = bind_pos(ps, g->toe[h]);
        g->a[h] = len(sub(K, T)), g->b[h] = len(sub(A, K));
        if (g->a[h] < 1e-3f || g->b[h] < 1e-3f) return false;
        g->ankle_h[h] = A.y, g->toe_h[h] = B.y, g->ball[h] = level(sub(B, A));
        g->leg += 0.5f * len(sub(A, T)), hx += 0.5f * fabsf(T.x);
    }
    int sh = bone_at(ps, S_ARM_01);
    g->hw = sh >= 0 ? fmaxf(0.95f * fabsf(bind_pos(ps, sh).x), 1.2f * hx) : 1.4f * hx;  // (a shoulder width: the shoulder joints')
    V3 W = bind_pos(ps, g->waist);
    g->py = W.y, g->zo = 0.5f * (bind_pos(ps, g->foot[0]).z + bind_pos(ps, g->foot[1]).z) - W.z;
    // standing: the knees soft (12 degrees), the feet a shoulder width apart - the waist's height over the ground
    float y = 0;
    for (int h = 0; h < 2; h++) {
        V3 T = bind_pos(ps, g->thigh[h]);
        float d = sqrtf(g->a[h] * g->a[h] + g->b[h] * g->b[h] + 2 * g->a[h] * g->b[h] * cosf(12 * DEG));
        float dx = g->hw - fabsf(T.x), dz = g->zo + W.z - T.z;
        y += 0.5f * (g->ankle_h[h] + sqrtf(fmaxf(d * d - dx * dx - dz * dz, 0)) + (W.y - T.y));
    }
    g->stand_y = fminf(y, W.y);
    return true;
}

// Each frame first (before the upper body is placed): whether the stance is on (its share: g_lg.w, returned eased), the
// hips' turn followed, and the waist put level at the standing height under where the head will be; the chest's turn
// `ang` (the model's yaw toward the view) toward where your body faces
static float stance_begin(Pose *ps, const float *wm, const VrBody *vb, const LegGeo *g, const float *orig, float *ang) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    float dt = g_st.t.tv_sec ? (float)(now.tv_sec - g_st.t.tv_sec) + (float)(now.tv_nsec - g_st.t.tv_nsec) * 1e-9f : 0;
    g_st.t = now, dt = fminf(fmaxf(dt, 0), 0.1f), g_st.dt = dt;
    V3 X = at3(wm), Z = at3(wm + 8), T = at3(wm + 12);
    float sc = len(X), psi_m = atan2f(Z.x, Z.z);
    // still: the model hasn't moved (under 0.3 model units a second) for 0.12 s, the left stick at rest
    float spd = g_st.have_prev && dt > 1e-4f ? len(sub(T, g_st.prev_t)) / sc / dt : 0;
    V3 dT = g_st.have_prev ? sub(T, g_st.prev_t) : v3(0, 0, 0);
    if (dt > 1e-4f || !g_st.have_prev) g_st.prev_t = T, g_st.have_prev = true;
    g_st.still = spd < 0.3f && vr_input_left_idle() ? g_st.still + dt : 0;
    // on foot: the game's own pose has its waist at a standing (or crouching) height over its feet, a foot on the ground
    const float *ow = orig + g->waist * 16;
    float wy = ow[13], lowest = 1e9f;
    bool on_foot = wy > 0.4f * g->py && wy < 1.25f * g->py && fabsf(ow[12]) + fabsf(ow[14]) < 0.5f * g->leg;
    for (int h = 0; h < 2; h++) {
        float ay = orig[g->foot[h] * 16 + 13] - g->ankle_h[h];
        if (ay < -0.12f * g->leg || ay > 0.45f * g->leg) on_foot = false;
        lowest = fminf(lowest, ay);
    }
    if (lowest > 0.15f * g->leg) on_foot = false;
    bool want = on_foot && g_st.still > 0.12f && !vr_in_event();
    if (getenv("LEGENDSVR_TEST_NO_STANCE")) want = false;  // (research: the game's legs, as before)
    g_lg.w = fminf(fmaxf(g_lg.w + fminf(dt / 0.25f, 0.12f) * (want ? 1 : -1), 0), 1);  // (a hitch doesn't jump it)
    if (g_lg.w <= 0) g_lg.planted = false, g_lg.stepping = -1;
    if (!want && g_lg.planted) {  // (blending back to the game's walk: the planted feet go along with the character)
        for (int h = 0; h < 2; h++) g_st.g[h] = add(g_st.g[h], dT);
        g_st.sf = add(g_st.sf, dT), g_st.stt = add(g_st.stt, dT);
    }
    g_st.since += dt, g_st.quiet += dt;
    g_st.game_y = g_st.game_y > 0 ? g_st.game_y + (wy - g_st.game_y) * fminf(dt / 0.12f, 1) : wy;
    float ws = smooth01(g_lg.w);
    // the hips' turn (world): the model's while not planted; then your body's facing, past 20 degrees off it
    V3 hf = level(at3(vb->head_fwd));
    if (len(hf) > 1e-3f) hf = norm(hf);
    if (vb->hand_valid[0] && vb->hand_valid[1]) {
        V3 hm = level(sub(mul(add(at3(vb->hand[0]), at3(vb->hand[1])), 0.5f), at3(vb->head)));
        // (the hands weigh more - looking over a shoulder, the chest stays with them - when they're held ahead of the
        // hips: hands behind your back don't turn you round)
        V3 hip_f = g_lg.planted ? v3(sinf(g_st.hy), 0, cosf(g_st.hy)) : level(Z);
        if (len(hm) > 0.15f * vb->scale && len(hip_f) > 1e-4f && dot(norm(hm), norm(hip_f)) > 0.3f) hf = add(hf, mul(norm(hm), 2.0f));
    }
    float psi_b = len(hf) > 1e-3f ? atan2f(hf.x, hf.z) : psi_m;
    if (!g_lg.planted) g_st.hy = psi_m;
    else {
        float d = remainderf(psi_b - g_st.hy, 6.2831853f), dz = 20 * DEG;
        if (fabsf(d) > dz) {
            float mv = d - copysignf(dz, d), mx = 4.0f * dt;
            g_st.hy += fminf(fmaxf(mv, -mx), mx);
        }
    }
    float hips = remainderf(g_st.hy - psi_m, 6.2831853f), cs = remainderf(psi_b - psi_m, 6.2831853f);
    cs = hips + fminf(fmaxf(remainderf(cs - hips, 6.2831853f), -40 * DEG), 40 * DEG);
    *ang += remainderf(cs - *ang, 6.2831853f) * ws;
    if (ws <= 0) return 0;
    // the waist: level (the bind's, turned with the hips), at the standing height - the game's own crouch kept when it
    // crouched without you (B; not the crouch camera.c pressed for yours, whose drop is your head's: stand_eye)
    int wb = g->waist;
    V3 Pg = bpos(ps, wb);
    M3 Rg = bone_rot(ps, wb), Ry = yaw_m(hips), Rb = bind_rot(ps, wb), Rs = m3_mul(&Ry, &Rb);
    float ys = g->stand_y;
    if (!vb->stand_eye && g_st.game_y < 0.85f * g->py) ys = fminf(g_st.game_y, ys);
    V3 bw = bind_pos(ps, wb), Ps = add(m3v(&Ry, v3(bw.x, 0, bw.z)), v3(0, ys, 0));
    M3 Rn = m3_toward(&Rg, &Rs, ws), Rgt = m3_t(&Rg), dR = m3_mul(&Rn, &Rgt);
    turn_tree(ps, wb, &dR, Pg);
    shift_tree(ps, wb, mul(sub(Ps, Pg), ws));
    straighten(ps, wb, g->spine, ws);  // (the spine between: straight on it)
    for (int h = 0; h < 2; h++) straighten(ps, wb, g->thigh[h], ws);  // (and the hips' joints)
    return ws;
}

// One leg: hip (where it is) -> knee -> ankle at A, the knee toward `pole`, the foot turned to rf, the toe to rt
static void leg_ik(Pose *ps, const LegGeo *g, int h, V3 A, V3 pole, const M3 *rf, const M3 *rt) {
    int t = g->thigh[h], k = g->knee[h], f = g->foot[h], o = g->toe[h];
    float a = g->a[h], b = g->b[h];
    V3 H = bpos(ps, t), to = sub(A, H);
    float d = len(to);
    if (d < 1e-4f) return;
    V3 u = mul(to, 1.0f / d);
    float dmin = sqrtf(fmaxf(a * a + b * b + 2 * a * b * cosf(145 * DEG), 1e-8f));
    d = fminf(fmaxf(d, dmin), (a + b) * 0.999f);
    float ca = fminf(fmaxf((a * a + d * d - b * b) / (2 * a * d), -1), 1), sa = sqrtf(1 - ca * ca);
    V3 v = sub(pole, mul(u, dot(pole, u)));
    if (len(v) < 1e-4f) { M3 rt0 = rel_now(ps, t); v = m3v(&rt0, g_sk.fb); v = sub(v, mul(u, dot(v, u))); }
    v = norm(v);
    V3 K = add(H, add(mul(u, a * ca), mul(v, a * sa))), A2 = add(H, mul(u, d)), hinge = norm(cross(v, u));
    V3 tb = norm(sub(bind_pos(ps, k), bind_pos(ps, t))), sb = norm(sub(bind_pos(ps, f), bind_pos(ps, k))), hb = norm(cross(g_sk.fb, tb));
    M3 Q = m3_frames(tb, hb, sub(K, H), hinge), bt = bind_rot(ps, t), R = m3_mul(&Q, &bt), cur = bone_rot(ps, t), ct = m3_t(&cur), dl = m3_mul(&R, &ct);
    turn_tree(ps, t, &dl, H);
    M3 Q2 = m3_frames(sb, hb, sub(A2, K), hinge), bk = bind_rot(ps, k), R2 = m3_mul(&Q2, &bk);
    cur = bone_rot(ps, k), ct = m3_t(&cur), dl = m3_mul(&R2, &ct);
    turn_tree(ps, k, &dl, bpos(ps, k));
    cur = bone_rot(ps, f), ct = m3_t(&cur), dl = m3_mul(rf, &ct);
    turn_tree(ps, f, &dl, bpos(ps, f));
    cur = bone_rot(ps, o), ct = m3_t(&cur), dl = m3_mul(rt, &ct);
    turn_tree(ps, o, &dl, bpos(ps, o));
}

// The foot as the stance has it (model space): its spot G on the ground, yaw, lift, heel lift beta - the ankle, the foot's
// and toe's turns, where the knee points
static V3 foot_place(Pose *ps, const LegGeo *g, int h, V3 G, float yaw, float lift, float beta, const M3 *tl, M3 *rf, M3 *rt, V3 *pole) {
    M3 Ry = yaw_m(yaw);
    V3 lf = m3v(&Ry, v3(1, 0, 0));
    M3 Rh = m3_axis(lf, beta), x = m3_mul(&Rh, &Ry), bf = bind_rot(ps, g->foot[h]), bo = bind_rot(ps, g->toe[h]);
    M3 xt = m3_mul(tl, &x), yt = m3_mul(tl, &Ry);  // (the ground's slope under it: the whole foot tipped about its spot)
    *rf = m3_mul(&xt, &bf), *rt = m3_mul(&yt, &bo), *pole = m3v(&Ry, v3(0, 0, 1));
    V3 Af = add(G, v3(0, g->ankle_h[h] + lift, 0)), Ball = add(add(G, m3v(&Ry, g->ball[h])), v3(0, g->toe_h[h] + lift, 0));
    return add(G, m3v(tl, sub(add(Ball, m3v(&Rh, sub(Af, Ball))), G)));
}
// the knee's bend and the ankle's dorsiflexion (degrees) with the hip at H and the foot so: whether the leg can stand so
static bool foot_ok(Pose *ps, const LegGeo *g, int h, V3 H, V3 A, const M3 *rf, V3 pole) {
    float a = g->a[h], b = g->b[h], d = len(sub(A, H));
    if (d < sqrtf(fmaxf(a * a + b * b + 2 * a * b * cosf(145 * DEG), 1e-8f))) return false;
    V3 u = norm(sub(A, H)), v = sub(pole, mul(u, dot(pole, u)));
    if (len(v) < 1e-4f) return true;
    v = norm(v);
    d = fminf(d, (a + b) * 0.999f);
    float ca = fminf(fmaxf((a * a + d * d - b * b) / (2 * a * d), -1), 1), sa = sqrtf(1 - ca * ca);
    V3 K = add(H, add(mul(u, a * ca), mul(v, a * sa)));
    M3 bf = bind_rot(ps, g->foot[h]), bft = m3_t(&bf), r = m3_mul(rf, &bft);
    V3 sb = norm(sub(bind_pos(ps, g->knee[h]), bind_pos(ps, g->foot[h]))), sn = m3v(&r, sb), s = norm(sub(K, A)), lf = m3v(&r, v3(1, 0, 0));
    float dorsi = atan2f(dot(cross(sn, s), lf), dot(sn, s)) / DEG;
    return dorsi <= 30;
}

// After the eyes are placed (head_pre: the head they're on): the torso tipped, the body moved to your head, the feet
// planted and stepping, the legs to them
static void stance_body(Pose *ps, const float *wm, const VrBody *vb, const LegGeo *g, float ws, V3 head_pre) {
    V3 X = at3(wm), Y = at3(wm + 4), Z = at3(wm + 8), T = at3(wm + 12);
    float sc = len(X), isc = 1.0f / (sc * sc), psi_m = atan2f(Z.x, Z.z), dt = g_st.dt;
#define DIR_MODEL(w) norm(v3(dot((w), X), dot((w), Y), dot((w), Z)))
#define POS_MODEL(w) mul(v3(dot(sub((w), T), X), dot(sub((w), T), Y), dot(sub((w), T), Z)), isc)
    int head = bone_at(ps, S_HEAD), wb = g->waist;
    if (head < 0) return;
    float hips_full = remainderf(g_st.hy - psi_m, 6.2831853f), hips = g_lg.planted ? hips_full * ws : 0;
    M3 Rh = yaw_m(hips);
    V3 hfw = m3v(&Rh, v3(0, 0, 1)), hlf = m3v(&Rh, v3(1, 0, 0));
    // where your head is (model units): across always (the body steps under it), up and down with the stance's share
    V3 D = v3(0, 0, 0), tv = v3(0, 0, 0);
    if (g_follow) {
        V3 lw = at3(vb->lean);
        D = mul(DIR_MODEL(lw), len(lw) / sc);
        float hd = len(level(D)), mx = 1.5f * vb->scale / sc;  // (at most 1.5 m: walking off in your room isn't followed)
        if (hd > mx) D.x *= mx / hd, D.z *= mx / hd;
        D.y = vb->seated ? 0 : fminf(fmaxf(D.y * ws, -0.8f * g->leg), 0.1f * g->leg);
        // (a lean: your head moved and tipped the same way - as far as it tips (35 degrees at most) the torso leans to
        // put the head there, the hips staying; moved without tipping (you stepped, walked in your room): the body goes
        // with it, the feet step. Tipped without moving (looking down at your feet): the torso a little past the neck's
        // share - the hips go back)
        V3 hu = DIR_MODEL(at3(vb->head_up)), tl = level(hu);
        float tilt = acosf(fminf(fmaxf(hu.y, -1), 1)), Lt = len(sub(bpos(ps, head), bpos(ps, wb)));
        if (len(tl) > 1e-4f && Lt > 1e-3f) {
            V3 td = norm(tl);
            float along = dot(level(D), td), budget = fminf(tilt, 35 * DEG);
            float th = fmaxf(fminf(asinf(fminf(fmaxf(along / Lt, 0), 1)), budget), fminf(fmaxf((tilt - 25 * DEG) * 0.4f, 0), 25 * DEG));
            tv = mul(td, th);
        }
        tv = add(tv, mul(hfw, 25 * DEG * smooth01(-D.y / (0.5f * g->leg))));
    }
    // the torso tipped: the pelvis a third of it forward (0.15 sideways), the spine's joints the rest (walking: the spine
    // all of it - the game's legs hang from the pelvis)
    float fw = dot(tv, hfw), sd = dot(tv, hlf);
    V3 tp = mul(add(mul(hfw, fw * 0.35f), mul(hlf, sd * 0.15f)), ws), tr = sub(tv, tp);
    M3 r = tip_m(tp);
    turn_tree(ps, wb, &r, bpos(ps, wb));
    int sp[16], nsp = 0;
    for (int b = g->spine; b >= 0 && b != wb && nsp < 16; b = ps->parent[b]) sp[nsp++] = b;
    if (nsp) {
        r = tip_m(mul(tr, 1.0f / (float)nsp));
        for (int k = nsp - 1; k >= 0; k--) turn_tree(ps, sp[k], &r, bpos(ps, sp[k]));
    }
    V3 dd = sub(add(head_pre, D), bpos(ps, head));
    dd.y *= ws;  // (walking: only across - the game's feet stay on its ground)
    shift_all(ps, dd);
    if (ws <= 0) return;
    // the feet: planted where the stance began - a shoulder width apart under you, toes the hips' way
    // (the balance: mostly the hips - leaning the head goes out over the feet, the hips stay; walking in your room both go)
    V3 Pw = bpos(ps, wb), B = level(add(mul(Pw, 0.7f), mul(bpos(ps, head), 0.3f)));
    V3 spot[2];
    {   // (each foot's place: across, mirrored about the hips' middle; ahead, under the balance)
        V3 Pl = level(Pw), c = add(Pl, mul(hfw, dot(sub(B, Pl), hfw)));
        for (int h = 0; h < 2; h++) spot[h] = add(c, m3v(&Rh, v3((h ? -1.0f : 1.0f) * g->hw, 0, g->zo)));
    }
#define TO_W(p) add(T, add(mul(X, (p).x), add(mul(Y, (p).y), mul(Z, (p).z))))
    if (!g_lg.planted) {  // (where the game's feet are as it stops: nothing slides; settling steps put them in place)
        for (int h = 0; h < 2; h++) {
            int f = g->foot[h], o = g->toe[h];
            V3 tn = level(sub(bpos(ps, o), bpos(ps, f))), tb = level(sub(bind_pos(ps, o), bind_pos(ps, f)));
            float y = len(tn) > 1e-4f && len(tb) > 1e-4f ? atan2f(tn.x, tn.z) - atan2f(tb.x, tb.z) : 0;
            g_st.g[h] = TO_W(level(bpos(ps, f))), g_st.fy[h] = psi_m + remainderf(y, 6.2831853f);
        }
        g_lg.planted = true, g_lg.stepping = -1, g_st.since = 0;
    }
    V3 G[2];
    float fyaw[2], lift[2] = {0, 0};
    for (int h = 0; h < 2; h++) G[h] = level(POS_MODEL(g_st.g[h])), fyaw[h] = remainderf(g_st.fy[h] - psi_m, 6.2831853f);
    float thr = 0.28f * g->leg;
    if (len(sub(mul(add(G[0], G[1]), 0.5f), B)) > 6 * thr) {  // (far off: the game moved the character - planted again)
        for (int h = 0; h < 2; h++) g_st.g[h] = TO_W(spot[h]), g_st.fy[h] = g_st.hy, G[h] = spot[h], fyaw[h] = hips;
        g_lg.stepping = -1;
    }
    if (g_lg.stepping >= 0) {
        int h = g_lg.stepping;
        g_st.st += fminf(dt / 0.25f, 0.15f);
        if (g_st.st >= 1) g_st.g[h] = g_st.stt, g_st.fy[h] = g_st.yt, g_lg.stepping = -1, g_st.last = h, g_lg.steps++;
        else {
            float e = smooth01(g_st.st);
            G[h] = level(POS_MODEL(lerp3(g_st.sf, g_st.stt, e)));
            fyaw[h] = remainderf(g_st.yf + remainderf(g_st.yt - g_st.yf, 6.2831853f) * e - psi_m, 6.2831853f);
            lift[h] = 0.12f * g->leg * sinf(3.14159265f * g_st.st);
        }
        if (g_lg.stepping < 0) G[h] = level(POS_MODEL(g_st.g[h])), fyaw[h] = remainderf(g_st.fy[h] - psi_m, 6.2831853f);
    } else if (g_lg.w >= 0.999f) {
        V3 C = mul(add(G[0], G[1]), 0.5f);
        float drift = len(sub(B, C)), turn = fabsf(remainderf(g_st.hy - atan2f(sinf(g_st.fy[0]) + sinf(g_st.fy[1]), cosf(g_st.fy[0]) + cosf(g_st.fy[1])), 6.2831853f));
        float e0 = len(sub(spot[0], G[0])), e1 = len(sub(spot[1], G[1]));
        // (and settling: in the first 2 s, a foot 0.2 off its place - after stopping, the game's stride)
        if (drift > thr || turn > 40 * DEG || fmaxf(e0, e1) > (g_st.since < 2.0f ? 0.2f : 0.9f) * thr) {
            // the one farther from its place (about as far: the one that didn't step last)
            int h = fabsf(e0 - e1) < 0.2f * fmaxf(e0, e1) ? 1 - g_st.last : e0 > e1 ? 0 : 1;
            g_lg.stepping = h, g_st.st = 0, g_st.sf = g_st.g[h], g_st.stt = TO_W(spot[h]), g_st.yf = g_st.fy[h], g_st.yt = g_st.hy, g_st.quiet = 0;
            if (getenv("LEGENDSVR_LEG_LOG")) VLOG("step: %s foot, drift %.2f turn %.0f off %.2f %.2f (leg lengths)\n", h ? "right" : "left", drift / g->leg, turn / DEG, e0 / g->leg, e1 / g->leg);
        } else {
            // the feet mirrored across the hips' middle: the same width (a shoulder's), the same distance ahead (theirs
            // now, on average), toes the hips' way - one foot further out or ahead than the other bends one knee more and
            // the body looks tilted (the game's idle stance planted as it stopped did so; a squat showed it most). After
            // stopping (2.5 s), crouching, or once quiet (0.4 s without a step): a foot 3 cm (the character's) or 10
            // degrees off its mirrored place steps there.
            V3 Pl = level(Pw), hf0 = v3(sinf(hips_full), 0, cosf(hips_full)), hl0 = v3(cosf(hips_full), 0, -sinf(hips_full));
            float zm = 0.5f * (dot(sub(G[0], Pl), hf0) + dot(sub(G[1], Pl), hf0));
            V3 sym[2];
            float off[2];
            for (int k = 0; k < 2; k++) {
                sym[k] = add(Pl, add(mul(hl0, (k ? -1.0f : 1.0f) * g->hw), mul(hf0, zm)));
                off[k] = fmaxf(len(sub(sym[k], G[k])) / 0.03f, fabsf(remainderf(g_st.fy[k] - g_st.hy, 6.2831853f)) / (10 * DEG));
            }
            bool settle = g_st.since < 2.5f || D.y < -0.06f * g->leg || g_st.quiet > 0.4f;
            if (settle && fmaxf(off[0], off[1]) > 1) {
                int h = off[0] >= off[1] ? 0 : 1;
                g_lg.stepping = h, g_st.st = 0, g_st.sf = g_st.g[h], g_st.stt = TO_W(sym[h]), g_st.yf = g_st.fy[h], g_st.yt = g_st.hy, g_st.quiet = 0;
                if (getenv("LEGENDSVR_LEG_LOG")) VLOG("step: %s foot to its mirrored place (%.1f, %.1f of 3 cm / 10 deg)\n", h ? "right" : "left", off[0], off[1]);
            }
        }
    }
    // the ground under each foot (world.c: the game's own collision, asked once per spot a foot plants or steps on - its
    // height against the ground under the character's root, and its slope): the foot on it, tipped with it (30 degrees at
    // most); the hips' clamp below then lowers them so the lower foot still reaches
    M3 tilt[2] = {yaw_m(0), yaw_m(0)};
    if (g_ground) {
        // (the reference: the model's own ground (its root) plus how far the world's ground under it was from it on level
        // ground - a model standing a little in or over its collision; on a step's edge the root's own spot is ambiguous)
        static float cal;
        float g0, n0[3], Tp[3] = {T.x, T.y, T.z};
        if (vr_world_ground(Tp, &g0, n0) == 1 && n0[1] > 0.995f && fabsf(g0 - T.y) < 0.1f * vb->scale) {
            // (level ground under the root and both feet alike: what the model's ground is to the world's)
            float y[2], nn[3];
            bool same = true;
            for (int h = 0; h < 2; h++) {
                float p[3] = {g_st.g[h].x, T.y, g_st.g[h].z};
                same = same && vr_world_ground(p, &y[h], nn) == 1 && nn[1] > 0.995f && fabsf(y[h] - g0) < 0.01f * vb->scale;
            }
            if (same) cal = g0 - T.y;
        }
        g0 = T.y + cal;
        // (each foot's ground and slope; all within 1.5 cm of the model's ground and under 4 degrees - the model stands on
        // it as it is: nothing changed, a paving's unevenness isn't followed)
        float dy[2] = {0, 0}, ang[2] = {0, 0};
        V3 nm[2] = {v3(0, 1, 0), v3(0, 1, 0)};
        bool known[2] = {false, false}, flat = true;
        for (int h = 0; h < 2; h++) {
            V3 w0 = g_st.g[h], w1 = w0;
            float e = 0;
            if (g_lg.stepping == h) w0 = g_st.sf, w1 = g_st.stt, e = smooth01(g_st.st);
            float y0, y1, nn0[3], nn1[3], p0[3] = {w0.x, T.y, w0.z}, p1[3] = {w1.x, T.y, w1.z};
            if (vr_world_ground(p0, &y0, nn0) != 1 || vr_world_ground(p1, &y1, nn1) != 1) continue;
            float gy = y0 + (y1 - y0) * e;
            known[h] = true, dy[h] = (gy - g0) * Y.y * isc;
            nm[h] = DIR_MODEL(v3(nn1[0], nn1[1], nn1[2]));
            ang[h] = acosf(fminf(fmaxf(nm[h].y, -1), 1));
            if (fabsf(gy - g0) > 0.015f * vb->scale || ang[h] > 4 * DEG) flat = false;
            if (getenv("LEGENDSVR_GROUND_LOG") && vr_present_count % 30 == 0)
                VLOG("ground: %s foot %.3f m off the root's ground (world %.3f vs %.3f: the root %.3f + %.3f), slope %.1f deg\n", h ? "right" : "left",
                     (gy - g0) / vb->scale, gy, g0, T.y, cal, ang[h] / DEG);
        }
        for (int h = 0; h < 2 && !flat; h++) {
            if (!known[h]) continue;
            G[h].y = dy[h];
            if (ang[h] > 1e-3f && len(level(nm[h])) > 1e-4f) tilt[h] = m3_axis(norm(cross(v3(0, 1, 0), nm[h])), fminf(ang[h], 30 * DEG));
        }
    }
    // the hips' height: within the legs' reach of the feet (straight: lower; folded with the heel up: higher)
    float lo = 0, hi = 0;
    for (int h = 0; h < 2; h++) {
        M3 rf, rt;
        V3 pole, H = bpos(ps, g->thigh[h]);
        V3 A0 = foot_place(ps, g, h, G[h], fyaw[h], lift[h], 0, &tilt[h], &rf, &rt, &pole), A1 = foot_place(ps, g, h, G[h], fyaw[h], lift[h], 50 * DEG, &tilt[h], &rf, &rt, &pole);
        float a = g->a[h], b = g->b[h], mxr = 0.995f * (a + b), mnr = sqrtf(a * a + b * b + 2 * a * b * cosf(145 * DEG));
        float hq = len(level(sub(A0, H)));
        float top = A0.y + sqrtf(fmaxf(mxr * mxr - hq * hq, 0.01f * mxr * mxr)), bot = A1.y + sqrtf(fmaxf(mnr * mnr - hq * hq, 0));
        if (H.y > top) lo = fminf(lo, top - H.y);
        if (H.y < bot) hi = fmaxf(hi, bot - H.y);
    }
    if (lo < 0 || hi > 0) shift_all(ps, v3(0, (lo < 0 ? lo : hi) * ws, 0));
    // the legs: the game's (as carried) blended into the stance's
    for (int h = 0; h < 2; h++) {
        int t = g->thigh[h], k = g->knee[h], f = g->foot[h], o = g->toe[h];
        V3 H = bpos(ps, t), Ag = bpos(ps, f), Kg = bpos(ps, k), ug = norm(sub(Ag, H)), pg = sub(sub(Kg, H), mul(ug, dot(sub(Kg, H), ug)));
        if (len(pg) < 1e-3f) { M3 r0 = rel_now(ps, t); pg = m3v(&r0, g_sk.fb); }
        M3 Rfg = bone_rot(ps, f), Rtg = bone_rot(ps, o), Rfgt = m3_t(&Rfg), trel = m3_mul(&Rfgt, &Rtg);
        M3 rf, rt;
        V3 pole, As = v3(0, 0, 0);
        float beta = 0;
        for (; beta <= 50.5f * DEG; beta += 2.5f * DEG) {
            As = foot_place(ps, g, h, G[h], fyaw[h], lift[h], beta, &tilt[h], &rf, &rt, &pole);
            if (foot_ok(ps, g, h, H, As, &rf, pole)) break;
        }
        if (beta > 50.5f * DEG) beta = 50 * DEG, As = foot_place(ps, g, h, G[h], fyaw[h], lift[h], beta, &tilt[h], &rf, &rt, &pole);
        g_lg.heel[h] = beta;
        V3 A = lerp3(Ag, As, ws), pl = norm(add(mul(norm(pg), 1 - ws), mul(pole, ws)));
        M3 rfb = m3_toward(&Rfg, &rf, ws), tg = m3_mul(&rfb, &trel), rtb = m3_toward(&tg, &rt, ws);
        leg_ik(ps, g, h, A, pl, &rfb, &rtb);
    }
#undef TO_W
#undef DIR_MODEL
#undef POS_MODEL
}

static float rot_deg(const M3 *r) { return acosf(fminf(fmaxf((r->m[0] + r->m[4] + r->m[8] - 1) * 0.5f, -1.0f), 1.0f)) * 57.29578f; }
static float rel_deg(const Pose *ps, int c, int ref) {  // (c's turn relative to ref, from the bind's relation: degrees)
    M3 a = rel_now(ps, c), b = rel_now(ps, ref), bt = m3_t(&b), d = m3_mul(&bt, &a);
    return rot_deg(&d);
}
static void pose(Pose *ps, const float *wm, const VrBody *vb) {
    static float orig[MAXB * 16];
    g_pose_wm = wm;
    vr_collide_frame(vr_present_count);
    memcpy(orig, ps->b, (size_t)ps->n * 64);
    skel_cache(ps);
    // the model's frame in the world: axes X, Y, Z (rows of the skeleton's matrix) and its position
    V3 X = at3(wm), Y = at3(wm + 4), Z = at3(wm + 8);
    float sc = len(X);
    if (sc < 1e-4f) return;
    float isc = 1.0f / (sc * sc);
    g_mpu = vb->scale > 1e-4f ? sc / vb->scale : sc;
#define DIR_MODEL(w) norm(v3(dot((w), X), dot((w), Y), dot((w), Z)))
    int head = bone_at(ps, S_HEAD), spine = bone_at(ps, S_SPINE);
    // the chest toward the view (about the spine, upright): the arms reach from where you face
    float ang = 0;
    if (g_turn > 0 && vb->valid) {
        V3 f = DIR_MODEL(v3(-sinf(vb->yaw), 0, -cosf(vb->yaw)));
        float lim = g_turn * 3.14159265f / 180.0f;
        ang = fminf(fmaxf(atan2f(-f.x, -f.z), -lim), lim);  // (about +y, from the model's forward -z toward the view)
    }
    if (getenv("LEGENDSVR_SKEL_LOG") && vr_present_count % 900 == 0 && spine >= 0) {  // (research: the upper body's bones)
        mark_tree(ps, spine);
        int nu = 0, hd = bone_at(ps, S_HEAD), nk = bone_at(ps, S_NECK);
        for (int i = 0; i < ps->n; i++) nu += ps->under[i] == 1;
        VLOG("skel: %d bones, spine %d (parent %d) has %d under it; neck %d under %d, head %d under %d; arm %d under %d\n", ps->n, spine,
             ps->parent[spine], nu, nk, nk >= 0 ? ps->under[nk] : -1, hd, hd >= 0 ? ps->under[hd] : -1, bone_at(ps, S_ARM_01),
             bone_at(ps, S_ARM_01) >= 0 ? ps->under[bone_at(ps, S_ARM_01)] : -1);
        for (int b = hd; b >= 0; b = ps->parent[b]) vr_api->log(" %d", b);
        vr_api->log(" <- the head's chain\n");
    }
    if (getenv("LEGENDSVR_SKEL_LOG") && vr_present_count % 120 == 0 && vb->valid) {
        V3 f = DIR_MODEL(v3(-sinf(vb->yaw), 0, -cosf(vb->yaw)));
        VLOG("skel: view in the model %.2f %.2f %.2f (yaw %.0f deg), chest turn %.0f deg\n", f.x, f.y, f.z, atan2f(f.x, f.z) * 57.3f, ang * 57.3f);
    }
    // standing still: the legs and hips the mod's (stance_begin: the waist level, turned with your body; the chest too)
    LegGeo lgeo;
    bool stance = g_mode == BODY_ARMS && vb->first && vb->valid && head >= 0 && !g_mounted && !vr_climbing() && leg_geo(ps, &lgeo);  // (climbing: the legs hang as the game has them)
    float ws = 0;
    if (stance) ws = stance_begin(ps, wm, vb, &lgeo, orig, &ang);
    else g_lg.w = 0, g_lg.planted = false, g_lg.stepping = -1;
    // (riding: the game's own upper body - the rider's model frame tilts with the mount's gait, so the bind pose held
    // still in it hunched the rider forward, the head down behind the arms, the eyes low by the mount's neck)
    if (g_still_upper && g_mode == BODY_ARMS && spine >= 0 && !g_mounted) {
        bool game_arm[2] = {!(g_ik && vb->valid && vb->hand_valid[0]), !(g_ik && vb->valid && vb->hand_valid[1])};
        still_upper(ps, spine, ang, game_arm);
    } else if (ang != 0 && spine >= 0) {
        M3 r = m3_axis(v3(0, 1, 0), ang);
        turn_tree(ps, spine, &r, bpos(ps, spine));
    }
    pose_head(ps, wm);  // (the eyes go on the head as the game has it - before the body follows your head, or it would chase itself)
    V3 head_pre = head >= 0 ? bpos(ps, head) : v3(0, 0, 0);  // (the hands are placed from it: where the eyes were put)
    // the body follows your head (stance_body: the torso tips as your head does, the body goes where it is, the feet
    // stay planted and step; moving with the stick, only across - the game's legs carried)
    if (stance) stance_body(ps, wm, vb, &lgeo, ws, head_pre);
    // (a game without the legs' joints: the chest leans toward where your head went (about the spine, up to 25
    // degrees), and what that doesn't cover the whole body steps - only across)
    else if (g_follow && g_mode == BODY_ARMS && vb->first && vb->valid && head >= 0 && spine >= 0 && !g_mounted) {
        V3 lw = at3(vb->lean);
        V3 l = mul(DIR_MODEL(lw), len(lw) / sc);  // (model units)
        V3 hl = v3(l.x, 0, l.z);
        float d = len(hl), L = len(sub(bpos(ps, head), bpos(ps, spine)));
        if (d > 1e-4f && L > 1e-4f) {
            V3 dir = mul(hl, 1.0f / d);
            float reach = L * sinf(25.0f * 3.14159265f / 180.0f), a = fminf(d, reach), th = asinf(a / L);
            M3 r = m3_between(v3(0, 1, 0), add(mul(v3(0, 1, 0), cosf(th)), mul(dir, sinf(th))));
            turn_tree(ps, spine, &r, bpos(ps, spine));
            float step = fminf(d - a, 1.5f * vb->scale / sc);  // (at most 1.5 m: walking off in your room isn't followed)
            if (step > 0)
                for (int i = 0; i < ps->n; i++) ps->b[i * 16 + 12] += dir.x * step, ps->b[i * 16 + 14] += dir.z * step;
            if (getenv("LEGENDSVR_FOLLOW_LOG") && vr_present_count % 60 == 0)
                VLOG("follow: your head %.3f m across, chest leans %.1f deg, body steps %.3f m\n", d * sc / vb->scale, th * 57.3f, step * sc / vb->scale);
        }
    }
    // the arms: your hands' place from the head the eyes were put on, at the character's head; the hands turned as the controllers are
    g_ikt[0].on = g_ikt[1].on = false;
    g_chest = chest_of(ps), g_both = vb->hand_valid[0] && vb->hand_valid[1];
    if (g_ik && head >= 0 && vb->valid) {
        float as = g_arm_scale > 0 ? g_arm_scale : arm_auto(vb->user_height, vb->scale, vb->eye_off);
        g_arm_now = as;
        static float said;
        if (fabsf(as - said) > 0.01f) {
            said = as;
            VLOG("arms: reach x%.2f (%s)\n", as, g_arm_scale > 0 ? "set" : g_span > 0.5f ? "auto: from your arm span" : "auto: from your height");
        }
        V3 head_m = head_pre, you = at3(vb->head_joint);
        if (vb->head_joint[0] == 0 && vb->head_joint[1] == 0 && vb->head_joint[2] == 0) you = sub(at3(vb->head), at3(vb->lean));
        for (int h = 0; h < 2; h++) {
            if (!vb->hand_valid[h]) continue;
            int side = h == 0 ? 1 : -1;  // (your left hand is the character's left: its +x)
            V3 cx = at3(vb->hand_rot[h]), cz = at3(vb->hand_rot[h] + 6);
            // the grip's frame (OpenXR's): -z where the controller points, +x out of the left palm / into the right;
            // held, the fingers go the way the controller points and the palm faces in
            V3 fingers = DIR_MODEL(mul(cz, -1.0f)), palm = DIR_MODEL(mul(cx, (float)side));
            lay_palm(h, wm, &fingers, &palm);
            V3 off = sub(at3(vb->hand[h]), you);  // (world units)
            V3 grip = add(head_m, mul(DIR_MODEL(off), len(off) * as * isc * sc));
            V3 wrist = sub(grip, mul(fingers, g_wrist * vb->scale * as / sc));
            int hb0 = bone_at(ps, S_HAND + h), he0 = bone_at(ps, S_ARM_02 + h);
            {
                int hs0 = bone_at(ps, S_ARM_01 + h);
                float ra = hs0 >= 0 && he0 >= 0 ? len(sub(bind_pos(ps, he0), bind_pos(ps, hs0))) : 0, rb = hb0 >= 0 && he0 >= 0 ? len(sub(bind_pos(ps, hb0), bind_pos(ps, he0))) : 0;
                // (the least: the arm folded as far as arm_ik folds it, 145 degrees)
                float rmn = sqrtf(fmaxf(ra * ra + rb * rb + 2 * ra * rb * cosf(145.0f * 3.14159265f / 180.0f), 0));
                g_holding[h] = hb0 >= 0 && he0 >= 0 && hold_override(h, wm, &wrist, &fingers, &palm, rb, hs0 >= 0 ? bpos(ps, hs0) : wrist,
                                                                     hs0 >= 0 ? (ra + rb) * 0.95f : 0, rmn);
            }
            {   // (LEGENDSVR_ARM_LOG=<presents>: the arms' IK time - the swivel against the world and bodies in it)
                static int alog = -1;
                static double at, amax;
                static int an, anear;
                if (alog < 0) alog = getenv("LEGENDSVR_ARM_LOG") ? atoi(getenv("LEGENDSVR_ARM_LOG")) : 0;
                struct timespec t0, t1;
                if (alog > 0) clock_gettime(CLOCK_MONOTONIC, &t0);
                if (g_holding[h]) {
                    // (holding: the hand's turn may be limited on the forearm (arm_ik) - its grip point kept on the body all the same:
                    // the wrist moved by what that leaves and the arm posed again, up to twice)
                    static float save[MAXB * 16];
                    memcpy(save, ps->b, (size_t)ps->n * 64);
                    float bl = len(sub(bind_pos(ps, hb0), bind_pos(ps, he0)));
                    V3 want = add(wrist, add(mul(fingers, g_hand_lp * bl), mul(palm, g_hand_tp * bl))), w = wrist;
                    for (int it = 0; it < 3; it++) {
                        if (it) memcpy(ps->b, save, (size_t)ps->n * 64);
                        arm_ik(ps, side, w, fingers, palm);
                        V3 e = sub(want, hand_grip(ps, hb0, he0, side));
                        if (len(e) * sc < 0.002f) break;
                        w = add(w, e);
                    }
                } else arm_ik(ps, side, wrist, fingers, palm);
                hold_report(ps, h, wm, hb0, he0, side);
                if (alog > 0) {
                    clock_gettime(CLOCK_MONOTONIC, &t1);
                    double d = (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) * 1e-9;
                    at += d, an++, anear += g_arm_near;
                    if (d > amax) amax = d;
                    static uint64_t last;
                    if (vr_present_count >= last + (uint64_t)alog) {
                        VLOG("arms: IK %.1f us an arm (max %.1f), %d of %d with something near (world planes / bodies)\n", an ? at / an * 1e6 : 0, amax * 1e6, anear, an);
                        last = vr_present_count, at = amax = 0, an = anear = 0;
                    }
                }
            }
        }
    }
    // the fingers, as the hands are now (LEGENDSVR_FINGERS: hand tracking or the controllers' grip / trigger / touch)
    if (g_mode == BODY_ARMS && vb->valid)
        for (int h = 0; h < 2; h++) {
            int bh = bone_at(ps, S_HAND + h);
            if (bh < 0 || !vb->fingers[h].valid) continue;
            bh = finger_root(ps, bh);
            int be = ps->parent[bh];
            if (be < 0) continue;
            int side = h == 0 ? 1 : -1;
            V3 bf = norm(sub(bind_pos(ps, bh), bind_pos(ps, be))), bp = mul(norm(cross(bf, v3(0, 0, 1))), (float)side);
            M3 hr = bone_rot(ps, bh), hb = bind_rot(ps, bh), hbt = m3_t(&hb), now = m3_mul(&hr, &hbt);
            static V3 pos[MAXB];
            static M3 rot[MAXB];
            for (int i = 0; i < ps->n; i++) pos[i] = bpos(ps, i), rot[i] = bone_rot(ps, i);
            bend_fingers(ps, bh, bf, m3v(&now, bp), &now, &vb->fingers[h], pos, rot);
            {
                M3 I = {{1, 0, 0, 0, 1, 0, 0, 0, 1}};
                finger_grip(ps, h, bh, bf, m3v(&now, bp), &now, pos, rot, &I, v3(0, 0, 0), wm, vb);
            }
            mark_tree(ps, bh);
            for (int i = 0; i < ps->n; i++) if (ps->under[i] == 1 && i != bh) set_bone(ps->b + i * 16, &rot[i], pos[i]);
        }
    if (stance && getenv("LEGENDSVR_LEG_LOG")) {  // (each frame: the drawn hips, knees and ankles' move since the last against the game's own)
        static V3 pd[5], pg[5];
        static bool have;
        int j[5] = {lgeo.waist, lgeo.knee[0], lgeo.knee[1], lgeo.foot[0], lgeo.foot[1]};
        float md = 0, mg = 0, ex = 0;
        for (int i = 0; i < 5; i++) {
            V3 d = to_world(wm, bpos(ps, j[i])), g = to_world(wm, at3(orig + j[i] * 16 + 12));
            if (have) {
                float a = len(sub(d, pd[i])) / sc * 100, b = len(sub(g, pg[i])) / sc * 100;
                md = fmaxf(md, a), mg = fmaxf(mg, b), ex = fmaxf(ex, a - b);
            }
            pd[i] = d, pg[i] = g;
        }
        have = true;
        VLOG("legpop %llu w=%.2f drawn=%.2f game=%.2f excess=%.2f stepping=%d ghead=%.2f\n", (unsigned long long)vr_present_count, g_lg.w, md, mg, ex,
             g_lg.stepping, g_char_eye > 0 ? g_game_head / g_char_eye : 0);
    }
    follow_copies(ps, orig);
    {   // (the IK check: the sweep's pose at its end, or every LEGENDSVR_IK_CHECK presents)
        static int done = -1, every = -1;
        static uint64_t last;
        if (every < 0) every = getenv("LEGENDSVR_IK_CHECK") ? atoi(getenv("LEGENDSVR_IK_CHECK")) : 0;
        const char *nm = "live";
        bool measure = false;
        int pi = vr_sweep_pose(vr_present_count, &nm, &measure);
        leg_track(ps, wm, pi >= 0 ? pi : (int)(last / (uint64_t)(every > 0 ? every : 1)));
        if (pi >= 0 && measure && pi != done) done = pi, ik_check(ps, orig, pi, nm), leg_check(ps, orig, pi, nm);
        else if (pi < 0 && every > 0 && vr_present_count >= last + (uint64_t)every)
            last = vr_present_count, ik_check(ps, orig, -1, nm), leg_check(ps, orig, -1, nm);
    }
    // first person: the neck, the head and all on them (hair, hat, face: hanging from them, or copies of their bones
    // and what hangs from those) folded into the neck's base. (The head alone folded left the neck drawn with its top
    // pulled down to the base by the head's share of its skin: a funnel 10-15 cm under your eyes - looking down, a big
    // pale shape filled the bottom of the view.)
    if (g_hide_head && vb->first && head >= 0 && !vr_sweep_outside(vr_present_count)) {
        static uint8_t hide[MAXB];
        int top = head, nk = bone_at(ps, S_NECK);
        for (int b = ps->parent[head], k = 0; nk >= 0 && b >= 0 && b < ps->n && k < 8; b = ps->parent[b], k++)
            if (b == nk) { top = nk; break; }  // (the neck on the head's chain: from it - else the head alone)
        mark_tree(ps, top);
        for (int i = 0; i < ps->n; i++) hide[i] = ps->under[i] == 1;
        for (int i = 0; i < ps->n; i++) {
            if (hide[i] != 1) continue;
            for (int k = 0; k < ps->n; k++) {
                if (hide[k]) continue;
                float d = 0;
                for (int e = 0; e < 16; e++) d += fabsf(orig[i * 16 + e] - orig[k * 16 + e]);
                if (d >= 1e-4f) continue;
                mark_tree(ps, k);
                for (int m = 0; m < ps->n; m++) if (ps->under[m] == 1 && !hide[m]) hide[m] = 2;
            }
        }
        V3 n = bpos(ps, top != head ? top : nk >= 0 ? nk : head);
        // (the neck's base joint sits a little over the collar: folded there, the skin around it - partly the chest's -
        // stood as a stub right under your eyes; most of the way down to the shoulder joints' middle it lies flush)
        int sl = bone_at(ps, S_ARM_01), sr = bone_at(ps, S_ARM_01 + 1);
        if (top != head && sl >= 0 && sr >= 0) n = add(n, mul(sub(mul(add(bpos(ps, sl), bpos(ps, sr)), 0.5f), n), NECK_DROP));
        M3 zero = {{0}};
        for (int i = 0; i < ps->n; i++) if (hide[i]) turn_bone(ps->b + i * 16, &zero, n);
    }
#undef DIR_MODEL
}

// A bone's matrix (4x4 column-major, model space) from a rotation and a place
static void set_bone(float *b, const M3 *r, V3 p) {
    for (int c = 0; c < 3; c++) b[c * 4] = r->m[c * 3], b[c * 4 + 1] = r->m[c * 3 + 1], b[c * 4 + 2] = r->m[c * 3 + 2], b[c * 4 + 3] = 0;
    b[12] = p.x, b[13] = p.y, b[14] = p.z, b[15] = 1;
}

// The bone the fingers hang from, at or below `b`: the one with the most children that have children of their own (the
// finger chains). Legends: Arceus' hand joint is it; in Legends Z-A the joint table's "hand" is the forearm (its
// children: the hand and four twist bones along the forearm) - a whole forearm was drawn with the hand.
static int finger_root(Pose *ps, int b) {
    static int nch[MAXB], ngr[MAXB];
    memset(nch, 0, sizeof nch), memset(ngr, 0, sizeof ngr);
    for (int i = 0; i < ps->n; i++) if (ps->parent[i] >= 0 && ps->parent[i] < ps->n) nch[ps->parent[i]]++;
    for (int i = 0; i < ps->n; i++) if (nch[i] && ps->parent[i] >= 0 && ps->parent[i] < ps->n) ngr[ps->parent[i]]++;
    mark_tree(ps, b);
    int best = b;
    for (int i = 0; i < ps->n; i++) if (ps->under[i] == 1 && ngr[i] > ngr[best]) best = i;
    return best;
}

// The fingers under a hand (bind pose), found by shape: each child of the hand with children of its own starts one,
// the chain following the child with the most below it. The thumb's points most away from the hand's direction `bf`;
// the others are ordered across the palm from the thumb's side (index first). Returns how many (thumb first; up to 5).
typedef struct { int n, b[5]; } Chain;
static int descendants(Pose *ps, int b) {
    mark_tree(ps, b);
    int n = 0;
    for (int i = 0; i < ps->n; i++) n += ps->under[i] == 1;
    return n - 1;
}
static int finger_chains(Pose *ps, int hand, V3 bf, Chain out[5]) {
    Chain c[8];
    int nc = 0;
    for (int i = 0; i < ps->n && nc < 8; i++) {
        if (ps->parent[i] != hand || descendants(ps, i) < 1) continue;
        Chain *ch = &c[nc++];
        ch->n = 0;
        for (int b = i; b >= 0 && ch->n < 5;) {
            ch->b[ch->n++] = b;
            int next = -1, best = -1;
            for (int k = 0; k < ps->n; k++)
                if (ps->parent[k] == b) { int d = descendants(ps, k); if (d > best) best = d, next = k; }
            b = next;
        }
    }
    if (nc < 2) return 0;
    V3 hb = bind_pos(ps, hand);
    int th = 0;
    float tmin = 2;
    for (int k = 0; k < nc; k++) {
        V3 d = norm(sub(bind_pos(ps, c[k].b[c[k].n - 1]), bind_pos(ps, c[k].b[0])));
        if (dot(d, bf) < tmin) tmin = dot(d, bf), th = k;
    }
    V3 tlat = sub(sub(bind_pos(ps, c[th].b[0]), hb), mul(bf, dot(sub(bind_pos(ps, c[th].b[0]), hb), bf)));  // (toward the thumb)
    int n = 0;
    out[n++] = c[th];
    bool used[8] = {0};
    used[th] = true;
    while (n < 5) {  // (nearest the thumb's side first; the longer chains: Z-A has a sixth child, shorter)
        int pick = -1;
        float best = -1e30f;
        for (int k = 0; k < nc; k++) {
            if (used[k] || c[k].n < 2) continue;
            float x = dot(sub(bind_pos(ps, c[k].b[0]), hb), tlat);
            if (x > best) best = x, pick = k;
        }
        if (pick < 0) break;
        used[pick] = true;
        out[n++] = c[pick];
    }
    return n;
}

// The fingers bent (bind pose, model space: pos / rot of each bone, before the hand is placed): each joint of a finger
// about one hinge axis - toward the palm `bp`, the thumb toward the palm and across it (to the little finger's side)
static void bend_fingers(Pose *ps, int hand, V3 bf, V3 bp, const M3 *now, const VrFingers *fg, V3 *pos, M3 *rot) {
    if (!fg->valid) return;
    Chain ch[5];
    int nf = finger_chains(ps, hand, bf, ch);
    if (nf < 2) return;
    V3 hb = bind_pos(ps, hand);
    V3 tl = norm(sub(sub(bind_pos(ps, ch[0].b[0]), hb), mul(bf, dot(sub(bind_pos(ps, ch[0].b[0]), hb), bf))));
    if (now) tl = m3v(now, tl);  // (bf: the bind pose's, for finding the fingers; bp, pos, rot: as the hand is now)
    for (int f = 0; f < nf; f++) {
        Chain *c = &ch[f];
        // (the three bends on the finger's last three bones - knuckle, middle, tip: Legends Z-A's ring and little
        // fingers start with a bone in the palm)
        int j0 = c->n > 3 ? c->n - 3 : 0;
        V3 d = norm(sub(pos[c->b[j0 + 1 < c->n ? j0 + 1 : j0]], pos[c->b[j0 + 1 < c->n ? j0 : j0 - 1]]));
        V3 to = f == 0 ? norm(sub(bp, mul(tl, 0.7f))) : bp;
        V3 ax = cross(d, to);
        if (len(ax) < 1e-5f) continue;
        ax = norm(ax);
        for (int j = 0; j < 3 && j0 + j < c->n; j++) {
            float a = fg->bend[f][j];
            if (fabsf(a) < 1e-4f) continue;
            M3 r = m3_axis(ax, a);
            V3 p0 = pos[c->b[j0 + j]];
            mark_tree(ps, c->b[j0 + j]);
            for (int i = 0; i < ps->n; i++) {
                if (ps->under[i] != 1) continue;
                pos[i] = add(p0, m3v(&r, sub(pos[i], p0)));
                rot[i] = m3_mul(&r, &rot[i]);
            }
        }
    }
    if (getenv("LEGENDSVR_HANDS_LOG") && vr_present_count % 600 == 0)
        for (int f = 0; f < nf; f++)
            VLOG("hands: finger %d of %d: %d bones from %d\n", f, nf, ch[f].n, ch[f].b[0]);
}

// The fingers grip what the hand holds (LEGENDSVR_FINGER_IK=0: as before - a test's A/B). A hand holding a body (collide.c's
// hold), or anchored to the world (climb.c: a ledge, a rail, a rock): each finger closes joint by joint, knuckle first -
// each joint turning in until its part of the finger (that joint to the tip) touches the surface, then stopping there, the
// next joint going on from it - so the fingers end on the surface, around it as far as it lets them; the thumb the same
// way, across the palm (it opposes). A hand resting on a body (petting, pushing) or on the world lies along it: each joint
// from the controller's pose bends in until it meets the surface (a curved one: the fingers follow it, up to 50 degrees a
// joint more) or straightens out of it (to 20 degrees back). Free hands: the controllers' fingers, as before.
// The surface: the bodies' capsules near the hand (as drawn - the held one on the hands), or the world's surface under
// the hand (world.c: a few thin rays once at rest - the nearest point's plane at each spot). Each joint's angle eases
// to its target at 14 rad/s (a grip closes in about a tenth of a second; let go, it opens as fast).
static bool g_finger_ik = true;
static int g_finger_log;  // (LEGENDSVR_FINGER_LOG=<presents>: each hand's grip - its fingers' angles and how far each is off the surface)
static float g_fd[2][5][3];  // (each joint's turn on top of the controller's pose, as eased)
static double g_fd_t[2];
enum { FG_FREE, FG_GRIP, FG_REST };
typedef struct { int nc, ns, nm; VrCapsule c[24]; V3 sp[12], sn[12], mp[192]; } FSurf;  // (mp: the drawn mesh's vertices near)
static float fs_dist(const FSurf *S, V3 p) {
    float d = 1e9f;
    for (int i = 0; i < S->nc; i++) {
        VrCapsule kc = S->c[i];  // (with its mesh's vertices known: the shape only as its core)
        if (S->nm) kc.r *= 0.6f;
        const VrCapsule *k = &kc;
        V3 a = at3(k->a), ab = sub(at3(k->b), a);
        float L2 = dot(ab, ab), t = L2 > 1e-12f ? fminf(fmaxf(dot(sub(p, a), ab) / L2, 0), 1) : 0;
        V3 dq = sub(p, add(a, mul(ab, t)));
        float e;
        if (k->k != 1 && k->k > 0) {  // (elliptic: squeezed along e to a circle, the distance there stretched back by the way it points)
            V3 E = at3(k->e);
            float de = dot(dq, E);
            V3 q = add(sub(dq, mul(E, de)), mul(E, de / k->k));
            float l = len(q);
            V3 u = l > 1e-5f ? mul(q, 1.0f / l) : v3(0, 1, 0);
            float ue = dot(u, E);
            e = (l - k->r) * len(add(sub(u, mul(E, ue)), mul(E, ue * k->k)));
        } else e = len(dq) - k->r;
        d = fminf(d, e);
    }
    for (int i = 0; i < S->nm; i++) d = fminf(d, len(sub(p, S->mp[i])) - 0.006f);  // (the mesh's vertices, a little round: between them)
    if (S->ns) {  // (the world's: the nearest point's plane)
        int b = 0;
        float bd = 1e9f;
        for (int i = 0; i < S->ns; i++) { float l = len(sub(p, S->sp[i])); if (l < bd) bd = l, b = i; }
        d = fminf(d, dot(sub(p, S->sp[b]), S->sn[b]));
    }
    return d;
}
// (a finger's points - its joints from j on and its tip - turned by a about ax at its joint j)
static void fg_turn(V3 *P, int np, int j, V3 ax, float a) {
    if (fabsf(a) < 1e-6f) return;
    M3 r = m3_axis(ax, a);
    for (int k = j + 1; k < np; k++) P[k] = add(P[j], m3v(&r, sub(P[k], P[j])));
}
// (how far the finger from joint j on is off the surface, less its radius - world; P in the hand's space, A / T to the model's)
static float fg_clear(const FSurf *S, const V3 *P, int np, int j, const float *wm, const M3 *A, V3 T, float rf) {
    float m = 1e9f;
    for (int k = j; k + 1 < np; k++)
        for (int q = 1; q <= 2; q++) {
            V3 x = add(P[k], mul(sub(P[k + 1], P[k]), 0.5f * (float)q));
            m = fminf(m, fs_dist(S, to_world(wm, add(T, m3v(A, x)))) - rf);
        }
    return m;
}
// (just joint j's own segment - the finger drapes: each part rests on the surface in turn, knuckle first)
// A hand anchored to the world (climbing), or resting on it with its palm toward it: the palm laid on the surface - turned
// to face into it, the fingers along it the way they pointed - eased in and out over a tenth of a second (the grip point
// stays where it is: the hand turns about it)
static void lay_palm(int h, const float *wm, V3 *fingers, V3 *palm) {
    static float k[2];
    static V3 lastn[2];
    static double lt[2];
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    double t = (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
    float dt = lt[h] > 0 ? (float)fmin(t - lt[h], 0.05) : 0;
    lt[h] = t;
    if (!g_finger_ik) return;
    float p[3], n[3];
    bool anch = vr_climb_anchor(h, p, n), on = anch || vr_world_touch(h, n, NULL);
    V3 N = on ? dir_model(wm, at3(n)) : lastn[h];
    if (on && !anch && dot(*palm, N) > -0.3f) on = false;  // (resting: only a palm already toward it)
    if (on) lastn[h] = N;
    k[h] = fminf(fmaxf(k[h] + (on ? 10.0f : -10.0f) * dt, 0), 1);
    if (k[h] <= 0 || dot(N, N) < 0.5f) return;
    V3 f = sub(*fingers, mul(N, dot(*fingers, N)));
    if (len(f) < 0.35f) {  // (pointing into it - a hand pushed straight at a rail, a wall: the fingers up along it, over its top)
        V3 up = dir_model(wm, v3(0, 1, 0)), fu = sub(up, mul(N, dot(up, N)));
        if (len(fu) > 0.35f) f = fu;
    }
    if (len(f) < 0.2f) return;
    V3 nf = norm(add(mul(*fingers, 1 - k[h]), mul(norm(f), k[h]))), np = add(mul(*palm, 1 - k[h]), mul(N, -k[h]));
    np = norm(sub(np, mul(nf, dot(np, nf))));
    *fingers = nf, *palm = np;
}
static float fg_try(const FSurf *S, const V3 *P, int np, int j, V3 ax, float a, const float *wm, const M3 *A, V3 T, float rf) {
    V3 Q[4];
    memcpy(Q, P, sizeof(V3) * (size_t)np);
    fg_turn(Q, np, j, ax, a);
    return fg_clear(S, Q, j + 2 < np ? j + 2 : np, j, wm, A, T, rf);
}
static void finger_grip(Pose *ps, int h, int hand, V3 bf, V3 bp, const M3 *now, V3 *pos, M3 *rot, const M3 *A, V3 T, const float *wm,
                        const VrBody *vb) {
    if (!g_finger_ik) return;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    double tn = (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
    float dt = g_fd_t[h] > 0 ? (float)fmin(tn - g_fd_t[h], 0.05) : 0;
    g_fd_t[h] = tn;
    float sc = len(at3(wm)), ws = vb->scale > 1e-4f ? vb->scale : 1.0f;
    V3 hw = to_world(wm, add(T, m3v(A, pos[hand])));
    // what it grips or rests on
    static FSurf S[2];
    FSurf *F = &S[h];
    F->nc = F->ns = F->nm = 0;
    int mode = FG_FREE;
    float ap[3], an[3];
    VrContact ct;
    float hc[3] = {hw.x, hw.y, hw.z};
    if (g_holding[h]) mode = FG_GRIP, F->nc = vr_collide_caps_hand(hc, 0.22f * ws, F->c, 24);
    else if (vr_climb_anchor(h, ap, an)) mode = FG_GRIP;
    else if (vr_collide_contact(h, &ct)) mode = FG_REST, F->nc = vr_collide_caps_hand(hc, 0.22f * ws, F->c, 24);
    else if (vr_world_touch(h, an, NULL)) mode = FG_REST;
    if (mode != FG_FREE && !F->nc) {
        float p3[12][3], n3[12][3];
        F->ns = vr_world_hand_surface(h, p3, n3, 12);
        for (int i = 0; i < F->ns; i++) F->sp[i] = at3(p3[i]), F->sn[i] = norm(at3(n3[i]));
    }
    if (F->nc) {  // (a Pokemon's: its drawn mesh's vertices too - the shapes are only its core)
        float mp3[192][3];
        F->nm = vr_collide_mesh_near(hc, 0.16f * ws, mp3, 192);
        for (int i = 0; i < F->nm; i++) F->mp[i] = at3(mp3[i]);
    }
    if (mode != FG_FREE && !F->nc && !F->ns) mode = FG_FREE;  // (nothing known to close on)
    Chain ch[5];
    int nf = finger_chains(ps, hand, bf, ch);
    if (nf < 2) return;
    {   // (once a skeleton and hand: the joints found - each finger's bones from the hand, their lengths)
        static int said[2];
        if (said[h] != ps->n * 2 + 1) {
            said[h] = ps->n * 2 + 1;
            char buf[600];
            int k = 0;
            for (int f = 0; f < nf && k < 560; f++) {
                k += snprintf(buf + k, sizeof buf - k, " | %s:", f == 0 ? "thumb" : f == 1 ? "index" : f == 2 ? "middle" : f == 3 ? "ring" : "little");
                for (int j = 0; j < ch[f].n && k < 560; j++)
                    k += snprintf(buf + k, sizeof buf - k, " %d(%.1f cm)", ch[f].b[j],
                                  len(sub(bind_pos(ps, ch[f].b[j]), bind_pos(ps, j ? ch[f].b[j - 1] : hand))) * 100);
            }
            VLOG("fingers: hand %d of the %d-bone skeleton: joint %d (from %d), %d fingers%s\n", h, ps->n, hand, ps->parent[hand], nf, buf);
        }
    }
    V3 hb = bind_pos(ps, hand);
    V3 tl = norm(sub(sub(bind_pos(ps, ch[0].b[0]), hb), mul(bf, dot(sub(bind_pos(ps, ch[0].b[0]), hb), bf))));
    if (now) tl = m3v(now, tl);
    static const float amax[3] = {1.45f, 1.65f, 1.25f}, tmax[3] = {0.8f, 0.9f, 1.0f};
    float out_a[5][3] = {{0}}, out_g[5] = {0}, dg_tip[5] = {9, 9, 9, 9, 9}, dg_r = 0;
    V3 kn[2] = {{0, 0, 0}, {0, 0, 0}};
    for (int f = 0; f < nf; f++) {
        Chain *c = &ch[f];
        int j0 = c->n > 3 ? c->n - 3 : 0, nj = c->n - j0 < 3 ? c->n - j0 : 3;
        if (nj < 2) continue;
        V3 P[4];
        for (int j = 0; j < nj; j++) P[j] = pos[c->b[j0 + j]];
        P[nj] = add(P[nj - 1], mul(sub(P[nj - 1], P[nj - 2]), 0.85f));  // (the tip: past the last joint by most of the segment before it)
        int np = nj + 1;
        V3 d = norm(sub(P[1], P[0])), to = f == 0 ? norm(sub(bp, mul(tl, 0.7f))) : bp, ax = cross(d, to);
        if (len(ax) < 1e-5f) continue;
        ax = norm(ax);
        float rf = 0.2f * len(sub(P[1], P[0])) * sc;  // (the finger's thickness: a fifth of its first part)
        // (the surface as deep as the knuckle already is in it: the palm lies on the shape at the grab - the shapes are the
        // mesh's middle, and the hand's bones run inside the hand - so the fingers lie along it at the palm's depth, not
        // straightened back trying to leave it)
        if (mode != FG_FREE) rf += fminf(fs_dist(F, to_world(wm, add(T, m3v(A, P[0])))) - rf, 0);
        for (int j = 0; j < nj; j++) {
            float cb = vb->fingers[h].valid ? vb->fingers[h].bend[f][j] : 0, mx = f == 0 ? tmax[j] : amax[j], target = 0;
            if (mode != FG_FREE) {
                // (the angle from the controller's pose: cb; the search in absolute angles, turned from where the points are now)
                float lo, hi, step = 0.12f, a = 0, found = -99;
#define CLR(x) fg_try(F, P, np, j, ax, (x) - cb, wm, A, T, rf)
                if (mode == FG_GRIP) {
                    lo = -0.1f, hi = mx;
                    if (CLR(lo) <= 0) {  // (its part in it already, open: lifted out, as far as that joint bends back)
                        float lim = j == 0 ? -0.6f : -0.2f;
                        found = lim;
                        for (a = lo - 0.06f; a >= lim - 1e-4f; a -= 0.06f) if (CLR(a) > 0) { found = a; break; }
                    } else {
                        float prev = lo;
                        for (a = lo + step; a <= hi + 1e-4f; a += step) {
                            if (CLR(a) <= 0) {
                                float l = prev, r = a;
                                for (int it = 0; it < 4; it++) { float m = 0.5f * (l + r); if (CLR(m) <= 0) r = m; else l = m; }
                                found = l;
                                break;
                            }
                            prev = a;
                        }
                        if (found == -99) found = hi;  // (nothing in the way: closed)
                    }
                } else {
                    float c0 = CLR(cb);
                    lo = j == 0 ? -0.6f : -0.2f, hi = fminf(cb + 0.9f, mx);
                    if (c0 > 0.15f * rf) {  // (off the surface: in until it meets it - if it does, within reach)
                        float prev = cb;
                        for (a = cb + step; a <= hi + 1e-4f; a += step) {
                            if (CLR(a) <= 0) {
                                float l = prev, r = a;
                                for (int it = 0; it < 4; it++) { float m = 0.5f * (l + r); if (CLR(m) <= 0) r = m; else l = m; }
                                found = l;
                                break;
                            }
                            prev = a;
                        }
                        if (found == -99) found = cb;
                    } else if (c0 < 0) {  // (into it: out until clear)
                        float prev = cb;
                        for (a = cb - step; a >= lo - 1e-4f; a -= step) {
                            if (CLR(a) > 0) {
                                float l = a, r = prev;
                                for (int it = 0; it < 4; it++) { float m = 0.5f * (l + r); if (CLR(m) > 0) l = m; else r = m; }
                                found = l;
                                break;
                            }
                            prev = a;
                        }
                        if (found == -99) found = lo;
                    } else found = cb;
                }
#undef CLR
                target = found - cb;
            }
            float *fd = &g_fd[h][f][j], mv = 14.0f * (dt > 0 ? dt : 0.011f);
            *fd += fminf(fmaxf(target - *fd, -mv), mv);
            fg_turn(P, np, j, ax, *fd);
            out_a[f][j] = cb + *fd;
            if (fabsf(*fd) > 1e-5f) {  // (the bones from that joint on)
                M3 r = m3_axis(ax, *fd);
                V3 p0 = pos[c->b[j0 + j]];
                mark_tree(ps, c->b[j0 + j]);
                for (int i = 0; i < ps->n; i++) {
                    if (ps->under[i] != 1) continue;
                    pos[i] = add(p0, m3v(&r, sub(pos[i], p0)));
                    rot[i] = m3_mul(&r, &rot[i]);
                }
            }
        }
        out_g[f] = mode != FG_FREE ? fg_clear(F, P, np, 0, wm, A, T, rf) : 0;
        if (g_finger_log > 0 && vr_present_count % (uint64_t)g_finger_log == 0 && F->nc) {  // (the drawn gap: the tip's skin - its bone less the
            // finger's thickness - from the body's drawn mesh; and the palm's: the index and little knuckles' middle, a finger's
            // thickness toward the palm)
            float r0 = 0.2f * len(sub(P[1], P[0])) * sc;
            V3 tw = to_world(wm, add(T, m3v(A, P[np - 1])));
            dg_tip[f] = vr_collide_mesh_gap((float[3]){tw.x, tw.y, tw.z}) - r0;
            if (f == 1) kn[0] = P[0];
            if (f == nf - 1) kn[1] = P[0], dg_r = r0;
        }
    }
    if (g_finger_log > 0 && vr_present_count % (uint64_t)g_finger_log == 0) {
        struct timespec t2;
        clock_gettime(CLOCK_MONOTONIC, &t2);
        double us = ((double)t2.tv_sec + (double)t2.tv_nsec * 1e-9 - tn) * 1e6;
        char buf[512];
        int k = 0;
        for (int f = 0; f < nf && k < 480; f++)
            k += snprintf(buf + k, sizeof buf - k, " | %s %.0f/%.0f/%.0f deg off %.2f cm", f == 0 ? "thumb" : f == 1 ? "index" : f == 2 ? "middle" : f == 3 ? "ring" : "little",
                          out_a[f][0] * 57.3f, out_a[f][1] * 57.3f, out_a[f][2] * 57.3f, out_g[f] / ws * 100);
        VLOG("fingers: present %llu hand %d %s (%d shapes, %d mesh points, %d surface points) %.1f us%s\n", (unsigned long long)vr_present_count, h,
             mode == FG_GRIP ? "grips" : mode == FG_REST ? "rests" : "free", F->nc, F->nm, F->ns, us, buf);
        if (F->nc && dg_r > 0) {
            V3 pm = add(mul(add(kn[0], kn[1]), 0.5f), mul(bp, 1.5f * dg_r / fmaxf(sc, 1e-6f)));
            V3 pw = to_world(wm, add(T, m3v(A, pm)));
            float pg = vr_collide_mesh_gap((float[3]){pw.x, pw.y, pw.z}) - dg_r;
            VLOG("fingers: present %llu hand %d drawn gap to the mesh (cm): palm %.1f, tips %.1f %.1f %.1f %.1f %.1f\n", (unsigned long long)vr_present_count, h,
                 pg * 100 / ws, dg_tip[0] * 100 / ws, dg_tip[1] * 100 / ws, dg_tip[2] * 100 / ws, dg_tip[3] * 100 / ws, dg_tip[4] * 100 / ws);
        }
    }
}

// Hands only (first person, LEGENDSVR_BODY=hands): what's drawn of the player is its two hands, held as the
// controllers are and where they are from the eyes (camera.c's world places of them), in the model's own still pose
// (the bind pose: the fingers straight). The game's animated skeleton isn't touched - movement, attachments, physics
// see nothing - only the palette drawn. Each arm folds into its wrist (the skin there shrinks into the hand rather
// than stretching), everything else into the neck: nothing of it is drawn, its shadow neither.
static void hands_pose(Pose *ps, const float *wm, const VrBody *vb) {
    vr_collide_frame(vr_present_count);
    V3 X = at3(wm), Y = at3(wm + 4), Z = at3(wm + 8), T = at3(wm + 12);
    float sc = len(X);
    if (sc < 1e-4f) return;
    float isc = 1.0f / (sc * sc);
#define DIR_MODEL(w) norm(v3(dot((w), X), dot((w), Y), dot((w), Z)))
#define POS_MODEL(w) mul(v3(dot(sub((w), T), X), dot(sub((w), T), Y), dot(sub((w), T), Z)), isc)
    static uint8_t keep[MAXB];  // 1: a hand's bone (placed), 0: folded
    static V3 fold_at[MAXB];
    memset(keep, 0, (size_t)ps->n);
    int neck = bone_at(ps, S_NECK) >= 0 ? bone_at(ps, S_NECK) : bone_at(ps, S_HEAD);
    V3 nk = neck >= 0 ? bind_pos(ps, neck) : v3(0, 0, 0);
    for (int i = 0; i < ps->n; i++) fold_at[i] = nk;
    for (int h = 0; h < 2; h++) {
        int side = h == 0 ? 1 : -1;  // (your left hand is the character's left: its +x)
        int a0 = bone_at(ps, S_ARM_01 + h), be, bh = bone_at(ps, S_HAND + h);
        if (a0 < 0 || bh < 0 || !(vb->hand_valid[h] || vb->wrist_valid[h])) continue;  // (no controller: that hand folded too)
        bh = finger_root(ps, bh), be = ps->parent[bh];
        if (be < 0) continue;
        V3 fingers, palm, wrist;
        if (vb->wrist_valid[h]) {  // (hand tracking: the wrist where it is; the palm joint's -z the fingers, -y out of the palm)
            fingers = DIR_MODEL(mul(at3(vb->wrist_rot[h] + 6), -1.0f)), palm = DIR_MODEL(mul(at3(vb->wrist_rot[h] + 3), -1.0f));
            wrist = POS_MODEL(at3(vb->wrist[h]));
        } else {
            // the grip (OpenXR's): its origin in the handle, -z where a straightened index finger points, +x out of the
            // left palm / into the right; held, the palm lies on the handle (LEGENDSVR_PALM_OFFSET off its middle) and the
            // wrist is LEGENDSVR_WRIST_OFFSET back from it
            V3 cx = at3(vb->hand_rot[h]), cz = at3(vb->hand_rot[h] + 6);
            fingers = DIR_MODEL(mul(cz, -1.0f)), palm = DIR_MODEL(mul(cx, (float)side));
            lay_palm(h, wm, &fingers, &palm);
            V3 grip = POS_MODEL(at3(vb->hand[h]));
            wrist = sub(sub(grip, mul(fingers, g_wrist * vb->scale / sc)), mul(palm, g_palm * vb->scale / sc));
        }
        // the bind pose's hand: pointing on from the forearm, its palm (forearm x forward) x side - turned as held
        V3 bf = norm(sub(bind_pos(ps, bh), bind_pos(ps, be))), bp = mul(norm(cross(bf, v3(0, 0, 1))), (float)side);
        g_holding[h] = hold_override(h, wm, &wrist, &fingers, &palm, len(sub(bind_pos(ps, bh), bind_pos(ps, be))), wrist, 0, 0);  // (holding: on the body)
        g_pose_wm = wm;
        wrist = hand_out(h, wrist, fingers, len(sub(bind_pos(ps, bh), bind_pos(ps, be))));  // (into someone else: out to their surface)
        M3 hand = m3_frames(bf, bp, fingers, palm);
        V3 hb = bind_pos(ps, bh);
        static V3 pos[MAXB];
        static M3 rot[MAXB];
        for (int i = 0; i < ps->n; i++) pos[i] = bind_pos(ps, i), rot[i] = bind_rot(ps, i);
        bend_fingers(ps, bh, bf, bp, NULL, &vb->fingers[h], pos, rot);
        finger_grip(ps, h, bh, bf, bp, NULL, pos, rot, &hand, sub(wrist, m3v(&hand, hb)), wm, vb);
        mark_tree(ps, bh);
        for (int i = 0; i < ps->n; i++) {
            if (ps->under[i] != 1) continue;
            M3 nr = m3_mul(&hand, &rot[i]);
            set_bone(ps->b + i * 16, &nr, add(wrist, m3v(&hand, sub(pos[i], hb))));
            keep[i] = 1;
        }
        hold_report(ps, h, wm, bh, be, side);
        mark_tree(ps, a0);  // (the arm above the hand: into the wrist)
        for (int i = 0; i < ps->n; i++) if (ps->under[i] == 1 && !keep[i]) fold_at[i] = wrist;
    }
    M3 zero = {{0}};
    for (int i = 0; i < ps->n; i++)
        if (!keep[i]) { M3 r = zero; set_bone(ps->b + i * 16, &r, fold_at[i]); }
    if (getenv("LEGENDSVR_HANDS_LOG") && vr_present_count % 600 == 0) {
        int nk = 0;
        for (int i = 0; i < ps->n; i++) nk += keep[i];
        VLOG("hands: skeleton of %d bones, slots hand %d %d arm %d %d, kept %d:", ps->n, bone_at(ps, S_HAND), bone_at(ps, S_HAND + 1),
             bone_at(ps, S_ARM_02), bone_at(ps, S_ARM_02 + 1), nk);
        for (int i = 0; i < ps->n; i++) if (keep[i]) vr_api->log(" %d", i);
        vr_api->log("\n");
    }
#undef DIR_MODEL
#undef POS_MODEL
}

// The hand's attach joint (the socket): the game's slot if it hangs from the hand the fingers hang from, else found by
// shape - a child of that hand with nothing under it (the fingers' bones all have some), the farthest from it
static int attach_bone(Pose *ps, int h, int hand) {
    int b = g_game->attach[h] < MAXS ? ps->slot_bone[g_game->attach[h]] : -1;
    if (b >= 0 && ps->parent[b] == hand) return b;
    static int nch[MAXB];
    memset(nch, 0, sizeof nch);
    for (int i = 0; i < ps->n; i++) if (ps->parent[i] >= 0 && ps->parent[i] < ps->n) nch[ps->parent[i]]++;
    int best = -1;
    float bd = 0;
    for (int i = 0; i < ps->n; i++) {
        if (ps->parent[i] != hand || nch[i]) continue;
        float d = len(sub(bind_pos(ps, i), bind_pos(ps, hand)));
        if (d > bd) bd = d, best = i;
    }
    return best;
}

// After the posing: each hand posed to its controller - where its attach joint is drawn, from the controller (meters,
// in the grip's axes); the others' sockets cleared
static void socket_update(Pose *ps, const float *wm, const VrBody *vb, const bool posed[2]) {
    V3 X = at3(wm), Y = at3(wm + 4), Z = at3(wm + 8), T = at3(wm + 12);
    for (int h = 0; h < 2; h++) {
        bool ok = false;
        float rel[3] = {0};
        int bh = bone_at(ps, S_HAND + h);
        if (posed[h] && vb->hand_valid[h] && bh >= 0 && vb->scale > 0) {
            int hand = finger_root(ps, bh), a = attach_bone(ps, h, hand);
            if (a >= 0) {
                // (the joint's bind-pose place on the hand, carried by the hand as drawn - where the posed joint is too
                // (0.000 apart in both games' tests), but whatever an animation might do to the joint itself)
                M3 hr = bone_rot(ps, hand), hb = bind_rot(ps, hand), hbt = m3_t(&hb);
                V3 loc = m3v(&hbt, sub(bind_pos(ps, a), bind_pos(ps, hand)));
                V3 ap = add(bpos(ps, hand), m3v(&hr, loc)), w = add(T, add(mul(X, ap.x), add(mul(Y, ap.y), mul(Z, ap.z))));
                V3 d = sub(w, at3(vb->hand[h]));
                for (int k = 0; k < 3; k++) rel[k] = dot(d, at3(vb->hand_rot[h] + k * 3)) / vb->scale;
                ok = len(v3(rel[0], rel[1], rel[2])) < 3.0f;  // (meters: farther, something's off)
                static uint64_t logged[2];
                if (getenv("LEGENDSVR_SOCKET_LOG") && vr_present_count >= logged[h] + 120) {
                    logged[h] = vr_present_count;
                    V3 an = bpos(ps, a);
                    VLOG("socket: %s hand's attach joint (bone %d under %d) %.3f m from the controller (%.3f %.3f %.3f in its axes); "
                         "the game's animated joint %.3f model units from it\n", h ? "right" : "left", a, hand,
                         len(v3(rel[0], rel[1], rel[2])), rel[0], rel[1], rel[2], len(sub(an, ap)));
                }
            }
        }
        pthread_mutex_lock(&g_lock);
        g_sock[h].valid = ok;
        if (ok) g_sock[h].present = vr_present_count, memcpy(g_sock[h].rel, rel, sizeof rel), g_sock[h].k = len(X) / vb->scale;
        pthread_mutex_unlock(&g_lock);
    }
}

// ---- The IK check (LEGENDSVR_TEST_POSES' sweep at each pose's end, or every LEGENDSVR_IK_CHECK=<presents>): the posed
// arms measured against the bind pose and a human's limits, one "ikcheck" line per arm. Angles in degrees, lengths in
// the character's cm (its model's units are meters); "anatomical" forward is found from the bind pose (the thumbs: a
// T- or A-pose's palms face down or in, the thumbs ahead) - not from FWD:
//   reach    the wrist's target from the shoulder over the arm's length (over 1: past reach)
//   miss     the wrist from its target, cm (past reach: the rest) - flagged when the target was in reach and the
//            elbow not folded as far as it goes; out: how far the IK moved the target out of the chest first, cm
//   rot      the hand's turn off the controller's
//   up/fore  the upper arm's / forearm's length off the bind's, %; stretch: the most any bone's distance from its
//            parent changed over what the game's own pose had (which bone)
//   flex     the elbow's bend (0 straight); bend: its bend's axis off the anatomical hinge (0 forward as an elbow
//            bends, 180 backwards - hyperextended, 90 sideways)
//   hum      the upper arm's twist (humeral rotation) about itself relative to the shoulder joint, from the bind's
//            (swing-twist from the T- / A-pose: how far a roll is from there depends on the way the arm got there -
//            flagged only past 150); epoint: where the elbow's point (the bind's back of the upper arm, carried) faces
//            across the arm, off a natural one (down, back, a little out): 0 natural, 180 the opposite - up, ahead, in
//   pro      the hand's twist about the forearm relative to it (pronation / supination) from the bind's; seg: the most
//            twist between neighbours along the forearm (forearm, its roll joint, the wrist's, the hand: a candy
//            wrapper); uroll: the upper arm's roll joint's twist relative to the shoulder (Z-A's game keeps it near 0,
//            Arceus' 0.4 x hum: arm_helpers); esub: the elbow's helper joint's share of the elbow's bend from the upper
//            arm (the game's: 0.5; -1 under 8 degrees of bend)
//   wf/wd    the wrist's bend toward the palm (flexion; - extension) and toward the thumb (radial; - ulnar deviation)
//   ext/acr/elev  the upper arm behind the chest's plane, across toward the other side, above level
//   torso    how deep the elbow, forearm, wrist or hand is inside the chest (an elliptic cylinder from the shoulders' width)
//   elat     the elbow's distance out from the chest's middle line, cm (its own side +): under a quarter of the
//            shoulders' half width the two elbows go into each other (hands at the face, together)
//   gird     the shoulder girdle's turn toward the target (girdle: reaching far), degrees
static float twist_rel(const Pose *ps, int c, int ref, V3 ax) {  // (c's twist about ax (model space, bind) relative to ref)
    M3 rn = bone_rot(ps, ref), rb = bind_rot(ps, ref), cn = bone_rot(ps, c), cb = bind_rot(ps, c);
    M3 rnt = m3_t(&rn), cbt = m3_t(&cb), rbt = m3_t(&rb);
    M3 t1 = m3_mul(&rnt, &cn), t2 = m3_mul(&t1, &cbt), d = m3_mul(&t2, &rb);
    return twist_about(&d, norm(m3v(&rbt, ax))) * 57.29578f;
}
static M3 rel_now(const Pose *ps, int b) {  // (b's turn from the bind pose, model space)
    M3 n = bone_rot(ps, b), bb = bind_rot(ps, b), bt = m3_t(&bb);
    return m3_mul(&n, &bt);
}
// the bind's forward (the side the left thumb is on) and each hand's thumb side, once per skeleton
static void skel_cache(Pose *ps) {
    if (g_sk.inv == ps->inv && g_sk.n == ps->n) return;
    g_sk.inv = ps->inv, g_sk.n = ps->n, g_sk.fb = v3(0, 0, 1), g_sk.thumb[0] = g_sk.thumb[1] = 1;
    for (int h = 0; h < 2; h++) {
        int bh = bone_at(ps, S_HAND + h), side = h ? -1 : 1;
        if (bh < 0 || ps->parent[bh] < 0) continue;
        V3 bf = norm(sub(bind_pos(ps, bh), bind_pos(ps, ps->parent[bh]))), bp = mul(norm(cross(bf, v3(0, 0, 1))), (float)side);
        V3 tl = norm(cross(bp, bf));
        int hr = finger_root(ps, bh);
        if (ps->parent[hr] < 0) continue;
        Chain ch[5];
        if (finger_chains(ps, hr, norm(sub(bind_pos(ps, hr), bind_pos(ps, ps->parent[hr]))), ch) < 2) continue;
        V3 t = sub(bind_pos(ps, ch[0].b[0]), bind_pos(ps, hr));
        g_sk.thumb[h] = dot(t, tl) < 0 ? -1.0f : 1.0f;
        if (h == 0) g_sk.fb = v3(0, 0, t.z < 0 ? -1.0f : 1.0f);
    }
    VLOG("body: skeleton of %d bones - its forward %+.0f z, the thumbs %+.0f %+.0f\n", ps->n, g_sk.fb.z, g_sk.thumb[0], g_sk.thumb[1]);
}
static Chest chest_of(Pose *ps) {
    Chest c = {0};
    int spine = bone_at(ps, S_SPINE), neck = bone_at(ps, S_NECK), sl = bone_at(ps, S_ARM_01), sr = bone_at(ps, S_ARM_01 + 1);
    if (spine < 0 || neck < 0 || sl < 0 || sr < 0) return c;
    c.sp = bpos(ps, spine);
    V3 d = sub(bpos(ps, neck), c.sp);
    c.L = len(d);
    if (c.L < 1e-4f) return c;
    c.up = mul(d, 1.0f / c.L);
    M3 rs = rel_now(ps, spine);
    V3 f = m3v(&rs, g_sk.fb);
    f = sub(f, mul(c.up, dot(f, c.up)));
    if (len(f) < 1e-4f) return c;
    c.fwd = norm(f), c.left = cross(c.up, c.fwd);
    float hs = len(sub(bind_pos(ps, sl), bind_pos(ps, sr))) * 0.5f;
    c.rx = 0.85f * hs, c.rz = 0.75f * hs, c.ok = true;
    return c;
}
static float angle_deg(V3 a, V3 b) { return acosf(fminf(fmaxf(dot(norm(a), norm(b)), -1.0f), 1.0f)) * 57.29578f; }
static float dist_ratio(const float *b, const Pose *ps, int i, int p) {  // (bone i from its parent p in b over the bind's)
    float bl = len(sub(bind_pos(ps, i), bind_pos(ps, p)));
    return bl > 1e-3f ? len(sub(at3(b + i * 16 + 12), at3(b + p * 16 + 12))) / bl : 1.0f;
}
static int finger_chains(Pose *ps, int hand, V3 bf, Chain out[5]);
static void ik_check(Pose *ps, const float *orig, int pi, const char *name) {
    int spine = bone_at(ps, S_SPINE), neck = bone_at(ps, S_NECK), sl = bone_at(ps, S_ARM_01), sr = bone_at(ps, S_ARM_01 + 1);
    if (spine < 0 || neck < 0 || sl < 0 || sr < 0) return;
    // the stretch the posing added: each bone's distance from its parent, over the bind's, against the game's own pose
    float worst[2] = {0, 0};
    int wb[2] = {-1, -1};
    static uint8_t arm_of[MAXB];  // (1 left arm, 2 right, 0 other)
    memset(arm_of, 0, (size_t)ps->n);
    for (int h = 0; h < 2; h++) {
        int a0 = bone_at(ps, S_ARM_01 + h);
        if (a0 < 0 || ps->parent[a0] < 0) continue;
        mark_tree(ps, ps->parent[a0]);
        for (int i = 0; i < ps->n; i++) if (ps->under[i] == 1) arm_of[i] = (uint8_t)(h + 1);
    }
    float wother = 0;
    int wob = -1;
    for (int i = 0; i < ps->n; i++) {
        int p = ps->parent[i];
        if (p < 0 || p >= ps->n) continue;
        float d = fabsf(dist_ratio(ps->b, ps, i, p) - 1) - fabsf(dist_ratio(orig, ps, i, p) - 1);
        if (arm_of[i]) { if (d > worst[arm_of[i] - 1]) worst[arm_of[i] - 1] = d, wb[arm_of[i] - 1] = i; }
        else if (d > wother) wother = d, wob = i;
    }
    // the chest: up from the spine joint to the neck, ahead (anatomical), its width from the shoulders'
    float hs = len(sub(bind_pos(ps, sl), bind_pos(ps, sr))) * 0.5f;
    int hl = finger_root(ps, bone_at(ps, S_HAND) >= 0 ? bone_at(ps, S_HAND) : sl);
    V3 fb = v3(0, 0, 1);  // (the bind's ahead: the side the left thumb is on)
    Chain ch[5];
    int nfl = hl >= 0 && ps->parent[hl] >= 0 ? finger_chains(ps, hl, norm(sub(bind_pos(ps, hl), bind_pos(ps, ps->parent[hl]))), ch) : 0;
    if (nfl >= 2 && bind_pos(ps, ch[0].b[0]).z < bind_pos(ps, hl).z) fb = v3(0, 0, -1);
    V3 sp = bpos(ps, spine), up = norm(sub(bpos(ps, neck), sp));
    float L = len(sub(bpos(ps, neck), sp));
    M3 rs = rel_now(ps, spine);
    V3 cf = m3v(&rs, fb);
    cf = norm(sub(cf, mul(up, dot(cf, up))));
    V3 cl = cross(up, cf);  // (the chest's left: +x in the bind, as the model's left is)
    float rx = 0.85f * hs, rz = 0.75f * hs;
    for (int h = 0; h < 2; h++) {
        int side = h == 0 ? 1 : -1;
        char sc = h == 0 ? 'L' : 'R';
        int bs = bone_at(ps, S_ARM_01 + h), be = bone_at(ps, S_ARM_02 + h), bh = bone_at(ps, S_HAND + h);
        if (!g_ikt[h].on || bs < 0 || be < 0 || bh < 0) {
            VLOG("ikcheck pose=%d name=%s side=%c off\n", pi, name, sc);
            continue;
        }
        int hr = finger_root(ps, bh), fr = ps->parent[hr], pu = ps->parent[bs];
        V3 S = bpos(ps, bs), E = bpos(ps, be), H = bpos(ps, bh);
        V3 bu = norm(sub(bind_pos(ps, be), bind_pos(ps, bs))), bfa = norm(sub(bind_pos(ps, bh), bind_pos(ps, be)));
        float ua = len(sub(E, S)) / fmaxf(len(sub(bind_pos(ps, be), bind_pos(ps, bs))), 1e-4f) - 1;
        float fo = len(sub(H, E)) / fmaxf(len(sub(bind_pos(ps, bh), bind_pos(ps, be))), 1e-4f) - 1;
        float miss = len(sub(H, g_ikt[h].aim)) * 100, outcm = len(sub(g_ikt[h].aim, g_ikt[h].wrist)) * 100, reach = g_ikt[h].dist / fmaxf(g_ikt[h].reach, 1e-4f);
        M3 got = bone_rot(ps, bh), wt = m3_t(&g_ikt[h].want), dr = m3_mul(&got, &wt);
        float rot = acosf(fminf(fmaxf((dr.m[0] + dr.m[4] + dr.m[8] - 1) * 0.5f, -1.0f), 1.0f)) * 57.29578f;
        // the elbow: its bend, and the bend's axis against the anatomical hinge (the bind's upper arm x ahead, carried)
        V3 ud = sub(E, S), fd = sub(H, E);
        float flex = angle_deg(ud, fd), bside = -1;
        M3 ru = rel_now(ps, bs);
        V3 hinge = m3v(&ru, norm(cross(bu, fb))), n = cross(ud, fd);
        if (flex > 8 && len(n) > 1e-6f) bside = angle_deg(n, hinge);
        float hum = pu >= 0 ? twist_rel(ps, bs, pu, bu) * (float)side : 0;
        int ur = g_game->uroll[h] < MAXS ? ps->slot_bone[g_game->uroll[h]] : -1;
        float uroll = ur >= 0 && pu >= 0 ? twist_rel(ps, ur, pu, bu) * (float)side : 0;
        int es = g_game->esub[h] < MAXS ? ps->slot_bone[g_game->esub[h]] : -1;
        float ebend = rel_deg(ps, be, bs), esub = es >= 0 && ebend > 8 ? rel_deg(ps, es, bs) / ebend : -1;
        // the forearm's twist: along it the forearm (0), its roll joint, the wrist's roll joint, the hand
        int r2 = bone_at(ps, S_ARM_02_ROLL + h), rh = bone_at(ps, S_HAND_ROLL + h);
        float t2 = r2 >= 0 && fr >= 0 ? twist_rel(ps, r2, fr, bfa) * (float)side : 0;
        float th = rh >= 0 && fr >= 0 ? twist_rel(ps, rh, fr, bfa) * (float)side : 0;
        float pro = fr >= 0 ? twist_rel(ps, hr, fr, bfa) * (float)side : 0;
        float seg = fmaxf(fmaxf(fabsf(t2), fabsf(remainderf(th - t2, 360.0f))), fabsf(remainderf(pro - th, 360.0f)));
        // the wrist's bend: the forearm as the hand sees it (its bind frame), toward the back of the hand or the palm
        float wf = 0, wd = 0;
        if (fr >= 0) {
            V3 hbf = norm(sub(bind_pos(ps, hr), bind_pos(ps, fr)));
            V3 bp = mul(norm(cross(hbf, v3(0, 0, 1))), (float)side);  // (the palm, as in arm_ik)
            V3 tl = norm(cross(bp, hbf));
            Chain hc[5];
            int nf = finger_chains(ps, hr, hbf, hc);
            if (nf >= 2 && dot(sub(bind_pos(ps, hc[0].b[0]), bind_pos(ps, hr)), tl) < 0) tl = mul(tl, -1.0f);
            M3 rh2 = rel_now(ps, hr), rht = m3_t(&rh2);
            V3 fdh = m3v(&rht, norm(sub(bpos(ps, hr), bpos(ps, fr))));
            wf = atan2f(-dot(fdh, bp), dot(fdh, hbf)) * 57.29578f, wd = atan2f(-dot(fdh, tl), dot(fdh, hbf)) * 57.29578f;
        }
        // the upper arm in the chest's frame: out to its side, up, ahead
        V3 u = norm(ud), out = mul(cl, (float)side);
        float ext = asinf(fminf(fmaxf(-dot(u, cf), -1.0f), 1.0f)) * 57.29578f, acr = asinf(fminf(fmaxf(-dot(u, out), -1.0f), 1.0f)) * 57.29578f;
        float elev = asinf(fminf(fmaxf(dot(u, up), -1.0f), 1.0f)) * 57.29578f;
        V3 el = mul(norm(sub(E, S)), 1.0f);
        float elat = dot(sub(E, sp), out) * 100;  // (cm the elbow is out from the chest's middle, on its own side)
        V3 pt = m3v(&ru, mul(fb, -1.0f)), nat = add(add(mul(up, -1.0f), mul(cf, -0.5f)), mul(out, 0.3f));
        pt = sub(pt, mul(u, dot(pt, u))), nat = sub(nat, mul(u, dot(nat, u)));
        float epoint = len(pt) > 0.2f && len(nat) > 0.2f ? angle_deg(pt, nat) : -1;
        // inside the chest: the elbow, the forearm's middle, the wrist, the hand's middle
        V3 hm = H;
        Chain hc2[5];
        if (fr >= 0 && finger_chains(ps, hr, norm(sub(bind_pos(ps, hr), bind_pos(ps, fr))), hc2) >= 3) hm = mul(add(bpos(ps, hr), bpos(ps, hc2[2].b[0])), 0.5f);
        V3 pts[4] = {E, mul(add(E, H), 0.5f), H, hm};
        static const char *const pn[4] = {"elbow", "forearm", "wrist", "hand"};
        float deep = 0;
        int dk = -1;
        for (int k = 0; k < 4; k++) {
            V3 q = sub(pts[k], sp);
            float y = dot(q, up), x = dot(q, cl) / rx, z = dot(q, cf) / rz, e = sqrtf(x * x + z * z);
            if (y < -0.5f * L || y > L || e >= 1) continue;
            float d = (1 - e) * fminf(rx, rz) * 100;
            if (d > deep) deep = d, dk = k;
        }
        char fl[160] = "";
        size_t o = 0;
#define FLAG(c, s) do { if (c) o += (size_t)snprintf(fl + o, sizeof fl - o, "%s%s", o ? "," : "", s); } while (0)
        FLAG(worst[h] > 0.01f || fabsf(ua) > 0.01f || fabsf(fo) > 0.01f, "STRETCH");
        FLAG(flex > 150, "FOLDED");
        FLAG(bside > 120, "BACKWARDS");
        FLAG(bside > 35 && bside <= 120, "SIDEWAYS");
        FLAG(fabsf(hum) > 150, "HUMERAL");
        FLAG(epoint > 120, "ELBOW_POINT");
        FLAG(fabsf(pro) > 95, "FOREARM_TWIST");
        FLAG(seg > 60, "CANDY");
        FLAG(wf > 80 || wf < -75 || fabsf(wd) > 35, "WRIST");
        FLAG(ext > 60, "SHOULDER_BACK");
        FLAG(acr > 55, "SHOULDER_ACROSS");
        FLAG(deep > 1.5f, "IN_TORSO");
        FLAG(elat < 0.25f * hs * 100, "ELBOWS_MEET");
        FLAG(reach < 0.98f && flex < 144 && miss > 1.0f, "MISS");
#undef FLAG
        VLOG("ikcheck pose=%d name=%s side=%c reach=%.2f miss=%.1f out=%.1f rot=%.0f up=%+.1f fore=%+.1f stretch=%.1f@%d flex=%.0f "
             "bend=%.0f hum=%+.0f epoint=%.0f uroll=%+.0f esub=%.2f pro=%+.0f r2=%+.0f rh=%+.0f seg=%.0f wf=%+.0f wd=%+.0f ext=%.0f acr=%.0f elev=%.0f "
             "elbow=%+.2f,%+.2f,%+.2f elat=%.1f torso=%.1f@%s gird=%.1f apen=%.1f flags=%s\n", pi, name, sc, reach, miss, outcm, rot, ua * 100, fo * 100, worst[h] * 100,
             wb[h], flex, bside, hum, epoint, uroll, esub, pro, t2, th, seg, wf, wd, ext, acr, elev, dot(el, out), dot(el, up), dot(el, cf), elat, deep,
             dk >= 0 ? pn[dk] : "-", g_ikt[h].gird, g_arm_pen[h] * 100, o ? fl : "-");
    }
    if (wother > 0.01f) VLOG("ikcheck pose=%d name=%s other stretch=%.1f@%d\n", pi, name, wother * 100, wob);
}

// ---- The legs' check (with the IK check: the sweep's pose at its end, or every LEGENDSVR_IK_CHECK presents): the drawn
// legs and hips against the bind pose, a human's limits and the ground (the model's origin: it stands on it), one
// "legcheck" line per leg and one for the body. Angles in degrees, lengths in the character's cm:
//   flex     the knee's bend (0 straight); kbend: its bend's axis off the anatomical hinge (the bind's thigh x ahead, carried
//            by the thigh: 0 bends as a knee does, 180 backwards, 90 sideways)
//   ktw      the shin's twist about itself relative to the thigh, from the bind's; kover: where the knee points (the
//            thigh's ahead) off where the toes point, level
//   dorsi    the ankle: the shin tipped toward the toes from the bind's (dorsiflexion; - plantar flexion); evert: sideways
//   heel     the foot's pitch, toes down (the heel lifted) +; ftilt: its roll (the sole off level, sideways)
//   fy       the foot's lowest of ankle and ball over where they are in the bind pose standing on the ground (0: on it,
//            -: in it); fyg: the game's own pose's the same (its ground at the feet); slide: the most a planted foot
//            moved in one frame (world, cm; the ankle or the ball, the less: a heel may lift) since the pose began; stretch: the legs' bones' lengths off the bind's, %
//   body: hipline: the hip joints' line off level (+ left up: the pelvis' roll); hpitch: the pelvis tipped forward from
//         the bind's; lean: the neck over the feet's middle off upright (off the bind's); side: that line sideways, as
//         the front view sees it (+ to the left); spine: the neck over the pelvis off upright; headoff: the head joint off
//         the pelvis, level; bal: the middle of pelvis and head off the feet's middle, level; hipsx: the pelvis across
//         from the feet's middle; kdiff: the knees' bends apart; fasym: the feet not mirrored about the pelvis (one
//         further out, ahead, or the pair off to a side), cm; w: the stance's share (0: the game's animation); steps:
//         the feet's steps since the pose began
static struct { bool have; V3 prev[2], prevb[2]; float max[2]; int pose, steps0; } g_slide = {.pose = -2};
static V3 to_world(const float *wm, V3 p) {
    return add(at3(wm + 12), add(mul(at3(wm), p.x), add(mul(at3(wm + 4), p.y), mul(at3(wm + 8), p.z))));
}
// each frame: how far each planted foot's ankle moved since the last (world, the character's cm)
static void leg_track(Pose *ps, const float *wm, int pi) {
    int fl = leg_at(ps, G_FOOT), fr = leg_at(ps, G_FOOT + 1), tl = leg_at(ps, G_TOE), tr = leg_at(ps, G_TOE + 1);
    if (fl < 0 || fr < 0 || tl < 0 || tr < 0) return;
    if (pi != g_slide.pose) g_slide.pose = pi, g_slide.max[0] = g_slide.max[1] = 0, g_slide.steps0 = g_lg.steps;
    float sc = len(at3(wm));
    for (int h = 0; h < 2; h++) {
        V3 p = to_world(wm, bpos(ps, h ? fr : fl)), q = to_world(wm, bpos(ps, h ? tr : tl));  // (the ankle, the ball: the heel may lift)
        static int was[2] = {-1, -1};
        bool planted = g_lg.stepping != h && was[h] != h && (g_lg.w <= 0 || g_lg.w >= 0.999f);  // (not the frame it landed)
        was[h] = g_lg.stepping;
        if (g_slide.have && planted && sc > 1e-4f) {
            float d = fminf(len(sub(p, g_slide.prev[h])), len(sub(q, g_slide.prevb[h]))) / sc * 100;
            if (d < 50 && d > g_slide.max[h]) g_slide.max[h] = d;  // (over half a metre: a teleport, not a slide)
        }
        g_slide.prev[h] = p, g_slide.prevb[h] = q;
    }
    g_slide.have = true;
}
static float contact_cm(const Pose *ps, const float *b, int foot, int toe) {  // (the foot's lowest point over its standing bind place)
    float a = (b[foot * 16 + 13] - bind_pos(ps, foot).y) * 100;
    if (toe >= 0) a = fminf(a, (b[toe * 16 + 13] - bind_pos(ps, toe).y) * 100);
    return a;
}
static void leg_check(Pose *ps, const float *orig, int pi, const char *name) {
    int wb = leg_at(ps, G_WAIST), neck = bone_at(ps, S_NECK), head = bone_at(ps, S_HEAD);
    if (wb < 0 || neck < 0) return;
    V3 up = v3(0, 1, 0), fb = g_sk.fb;
    V3 mid = v3(0, 0, 0);
    int nf = 0;
    float flexs[2] = {0, 0};
    for (int h = 0; h < 2; h++) {
        char sc = h == 0 ? 'L' : 'R';
        int t = leg_at(ps, G_THIGH + h), k = leg_at(ps, G_KNEE + h), f = leg_at(ps, G_FOOT + h), toe = leg_at(ps, G_TOE + h);
        if (t < 0 || k < 0 || f < 0) { VLOG("legcheck pose=%d name=%s side=%c off\n", pi, name, sc); continue; }
        V3 H = bpos(ps, t), K = bpos(ps, k), A = bpos(ps, f);
        mid = add(mid, A), nf++;
        V3 tb = norm(sub(bind_pos(ps, k), bind_pos(ps, t))), sb = norm(sub(bind_pos(ps, f), bind_pos(ps, k)));
        V3 th = sub(K, H), sh = sub(A, K);
        float flex = angle_deg(th, sh), kbend = -1;
        flexs[h] = flex;
        M3 rt = rel_now(ps, t), rf = rel_now(ps, f);
        V3 hinge = m3v(&rt, norm(cross(fb, tb))), n = cross(th, sh);
        if (flex > 8 && len(n) > 1e-6f) kbend = angle_deg(n, hinge);
        float ktw = twist_rel(ps, k, t, sb);
        // where the knee points (the thigh's ahead) and the toes (the foot's ball from the ankle, as in the bind), level
        // (where the knee points: across its bend's axis, level - against the toes' way)
        V3 kn = norm(flex > 8 && len(n) > 1e-6f ? n : hinge), kfl = v3(-kn.z, 0, kn.x);
        V3 ff = toe >= 0 ? m3v(&rf, norm(sub(bind_pos(ps, toe), bind_pos(ps, f)))) : m3v(&rf, fb), ffl = v3(ff.x, 0, ff.z);
        float kover = len(kfl) > 0.2f && len(ffl) > 0.2f ? angle_deg(kfl, ffl) : -1;
        // the ankle: the shin (ankle to knee) as the foot sees it, against the bind's
        M3 rft = m3_t(&rf);
        V3 s_now = m3v(&rft, norm(sub(K, A))), s_b = norm(sub(bind_pos(ps, k), bind_pos(ps, f)));
        float dorsi = (asinf(fminf(fmaxf(dot(s_now, fb), -1), 1)) - asinf(fminf(fmaxf(dot(s_b, fb), -1), 1))) * 57.29578f;
        V3 sx = v3(1, 0, 0);
        float evert = (asinf(fminf(fmaxf(dot(s_now, sx), -1), 1)) - asinf(fminf(fmaxf(dot(s_b, sx), -1), 1))) * 57.29578f * (h ? -1.0f : 1.0f);
        // the foot's pitch (toes down +) and roll, from the bind's: its ahead and its left as now
        V3 fa = toe >= 0 ? norm(sub(bind_pos(ps, toe), bind_pos(ps, f))) : fb, fa_now = m3v(&rf, fa), fl_now = m3v(&rf, sx);
        float heel = (asinf(fminf(fmaxf(-fa_now.y, -1), 1)) - asinf(fminf(fmaxf(-fa.y, -1), 1))) * 57.29578f;
        float ftilt = asinf(fminf(fmaxf(fl_now.y, -1), 1)) * 57.29578f;
        float fy = contact_cm(ps, ps->b, f, toe), fyg = contact_cm(ps, orig, f, toe);
        float st = fmaxf(fabsf(len(th) / fmaxf(len(sub(bind_pos(ps, k), bind_pos(ps, t))), 1e-4f) - 1),
                         fabsf(len(sh) / fmaxf(len(sub(bind_pos(ps, f), bind_pos(ps, k))), 1e-4f) - 1)) * 100;
        if (toe >= 0) st = fmaxf(st, fabsf(len(sub(bpos(ps, toe), A)) / fmaxf(len(sub(bind_pos(ps, toe), bind_pos(ps, f))), 1e-4f) - 1) * 100);
        bool stepping = g_lg.stepping == h;
        char fl[160] = "";
        size_t o = 0;
#define FLAG(c, s) do { if (c) o += (size_t)snprintf(fl + o, sizeof fl - o, "%s%s", o ? "," : "", s); } while (0)
        FLAG(st > 1, "STRETCH");
        FLAG(kbend > 120, "KNEE_BACK");
        FLAG(kbend > 35 && kbend <= 120, "KNEE_SIDE");
        FLAG(flex > 150, "KNEE_FOLD");
        FLAG(fabsf(ktw) > 20, "KNEE_TWIST");
        FLAG(flex > 15 && kover > 30, "KNEE_OUT");
        FLAG(dorsi > 40 || dorsi < -50 || fabsf(evert) > 20, "ANKLE");
        FLAG(fy < -1.5f, "SINK");
        FLAG(!stepping && fy > 2.0f, "FLOAT");
        FLAG(!stepping && fabsf(ftilt) > 10, "FOOT_TILT");
        FLAG(g_slide.max[h] > 0.5f, "SLIDE");
#undef FLAG
        VLOG("legcheck pose=%d name=%s side=%c flex=%.0f kbend=%.0f ktw=%+.0f kover=%.0f dorsi=%+.0f evert=%+.0f heel=%+.0f ftilt=%+.0f "
             "fy=%+.1f fyg=%+.1f slide=%.2f stretch=%.1f%s flags=%s\n", pi, name, sc, flex, kbend, ktw, kover, dorsi, evert, heel, ftilt,
             fy, fyg, g_slide.max[h], st, stepping ? " stepping" : "", o ? fl : "-");
    }
    if (nf < 2) return;
    mid = mul(mid, 0.5f);
    int tl = leg_at(ps, G_THIGH), tr = leg_at(ps, G_THIGH + 1);
    V3 hl = sub(bpos(ps, tl), bpos(ps, tr));
    float hipline = asinf(fminf(fmaxf(hl.y / fmaxf(len(hl), 1e-4f), -1), 1)) * 57.29578f;
    M3 rw = rel_now(ps, wb);
    V3 wf = m3v(&rw, fb);
    float hpitch = -asinf(fminf(fmaxf(wf.y, -1), 1)) * 57.29578f;
    // (the lean and the spine against the bind pose's own - standing straight: 0 - turned with the hips)
    V3 P = bpos(ps, wb), N = bpos(ps, neck), Hd = head >= 0 ? bpos(ps, head) : N;
    float yw = atan2f(wf.x, wf.z) - atan2f(fb.x, fb.z);
    M3 ry = m3_axis(up, yw);
    V3 bmid = mul(add(bind_pos(ps, leg_at(ps, G_FOOT)), bind_pos(ps, leg_at(ps, G_FOOT + 1))), 0.5f);
    float lean = angle_deg(sub(N, mid), m3v(&ry, sub(bind_pos(ps, neck), bmid))), spine = angle_deg(sub(N, P), m3v(&ry, sub(bind_pos(ps, neck), bind_pos(ps, wb))));
    V3 ho = sub(Hd, P), bo = sub(mul(add(P, Hd), 0.5f), mid);
    float headoff = len(v3(ho.x, 0, ho.z)) * 100, bal = len(v3(bo.x, 0, bo.z)) * 100;
    // (as the front view sees it - the hips' frame: across, up; ahead): the body's line from the ankles' middle to the
    // neck, sideways, off the bind's; the hips across from the feet's middle; each foot from the pelvis - the two
    // mirrored? (across: one further out, or the pair off to one side; ahead: one further ahead); the knees' bends apart
    V3 hfl = norm(v3(wf.x, 0, wf.z)), hll = cross(up, hfl);
    if (len(v3(wf.x, 0, wf.z)) < 1e-3f) hfl = v3(0, 0, 1), hll = v3(1, 0, 0);
    V3 nm = sub(N, mid), nb = sub(bind_pos(ps, neck), bmid);
    float side = (atan2f(dot(nm, hll), dot(nm, up)) - atan2f(nb.x, nb.y)) * 57.29578f;
    float hipsx = dot(sub(P, mid), hll) * 100;
    V3 fl0 = sub(bpos(ps, leg_at(ps, G_FOOT)), P), fr0 = sub(bpos(ps, leg_at(ps, G_FOOT + 1)), P);
    float xl = dot(fl0, hll), xr = dot(fr0, hll), zl = dot(fl0, hfl), zr = dot(fr0, hfl);
    float fasym = fmaxf(fmaxf(fabsf(xl + xr), fabsf(zl - zr)), fabsf(fabsf(xl) - fabsf(xr))) * 100, kdiff = fabsf(flexs[0] - flexs[1]);
    char fl[160] = "";
    size_t o = 0;
#define FLAG(c, s) do { if (c) o += (size_t)snprintf(fl + o, sizeof fl - o, "%s%s", o ? "," : "", s); } while (0)
    FLAG(fabsf(hipline) > 2, "HIPS_TILT");
    FLAG(fabsf(side) > 2, "SIDE_LEAN");
    FLAG(g_lg.stepping < 0 && kdiff > 6, "KNEE_DIFF");  // (a step's lifted leg bends: not these)
    FLAG(g_lg.stepping < 0 && fasym > 3, "FEET_ASYM");
    FLAG(fabsf(hipsx) > 3, "HIPS_OFF_FEET");
    FLAG(spine > 40, "SPINE_BENT");
    FLAG(lean > 35, "LEANING");
    FLAG(g_lg.stepping < 0 && bal > 30, "OFF_BALANCE");
#undef FLAG
    VLOG("legcheck pose=%d name=%s body hipline=%+.1f hpitch=%+.1f lean=%.1f side=%+.1f spine=%.1f headoff=%.1f bal=%.1f hipsx=%+.1f kdiff=%.0f "
         "fasym=%.1f w=%.2f steps=%d flags=%s\n", pi, name, hipline, hpitch, lean, side, spine, headoff, bal, hipsx, kdiff, fasym, g_lg.w,
         g_lg.steps - g_slide.steps0, o ? fl : "-");
}

// Posing: the skeleton being posed on each thread (its update's x0)
static __thread uint64_t t_skel, t_owner;  // (t_owner: the game object it belongs to, as collide.c finds it from the caller)
#define XREG(c, i) (((uint64_t *)(c))[i])

static int skeleton_update(struct Cpu *c, uint64_t addr) {
    uint64_t prev = t_skel, prevo = t_owner;
    t_skel = XREG(c, 0), t_owner = vr_collide_owner(c);
    vr_api->call_original(c, addr);
    t_skel = prev, t_owner = prevo;
    return 1;
}

// A cutscene acts with its own copy of the player (Legends: Arceus' intro: the field body stands frozen, facing the sea,
// while a copy talks to the professor): the copy is the skeleton built the same as the player's - the same bones, hung
// the same way (the outfit's hair, hat and clothes make that the player's alone) - somewhere else, while an event runs.
// The eyes go into it then; the field body is left as the game has it.
static volatile uint32_t g_sig;           // (the player's skeleton: its bone count and parents, hashed)
static volatile uint64_t g_sig_seen;      // (the present it was last posed)
static volatile uint64_t g_copy, g_copy_seen;
static uint32_t skel_sig(const int16_t *par, int n) {
    uint32_t h = 2166136261u ^ (uint32_t)n;
    for (int i = 0; i < n; i++) h = (h ^ (uint16_t)par[i]) * 16777619u;
    return h;
}

// The player's shape for the bodies near to yield to (collide.c): the pelvis, chest, neck and head - as posed (the arms'
// body) or as the game has them (just the hands: the rest is folded away) - and, posed, the upper arms and forearms; capsules
// as wide as a person's of that shoulder width (the same shares collide.c gives people); world
static void player_shape(const Pose *ps, const float *game, const float *wm, const VrBody *vb) {
    static uint64_t done;
    if (done == vr_present_count) return;
    done = vr_present_count;
    const float *B = g_mode == BODY_ARMS ? ps->b : game;
#define BP(i) to_world(wm, at3(B + (i) * 16 + 12))
    int hd = bone_at(ps, S_HEAD), nk = bone_at(ps, S_NECK), sp = bone_at(ps, S_SPINE), wa = leg_at(ps, G_WAIST);
    int a1 = bone_at(ps, S_ARM_01), a1r = bone_at(ps, S_ARM_01 + 1);
    if (hd < 0 || nk < 0 || sp < 0 || a1 < 0 || a1r < 0) return;
    float hs = 0.5f * len(sub(BP(a1), BP(a1r)));
    if (hs < 0.05f) return;
    VrCapsule cp[14];
    int n = 0;
#define CAP(p, q, rr) do { V3 P_ = (p), Q_ = (q); cp[n] = (VrCapsule){{P_.x, P_.y, P_.z}, {Q_.x, Q_.y, Q_.z}, {1, 0, 0}, (rr), 1, 0}; n++; } while (0)
    V3 H = BP(hd), N = BP(nk), S = BP(sp), up = norm(sub(H, N));
    if (wa >= 0) CAP(BP(wa), S, 0.62f * hs);
    CAP(S, sub(N, mul(up, 0.2f * hs)), 0.68f * hs);
    CAP(N, H, 0.32f * hs);
    CAP(add(H, mul(up, 0.25f * hs)), add(H, mul(up, 0.45f * hs)), 0.55f * hs);
    cp[n - 1].sk = 4;  // (the head)
    if (vb->valid) {  // (the eyes: where the headset is drawn from)
        CAP(add(H, mul(up, 0.35f * hs)), at3(vb->head), 0.35f * hs);
        cp[n - 1].sk = 2;
    }
    if (vb->valid && dot(at3(vb->head_fwd), at3(vb->head_fwd)) > 0.5f) {  // (the camera's sphere: 9 cm, its middle 4 cm ahead of the eyes - the
        // near plane (3 cm) never reaches past it; bodies keep their mesh off it: their joints turn, a held one moves, others are pushed)
        float mw = len(at3(wm));  // (meters to world: the player's own model is in meters)
        V3 C = add(at3(vb->head), mul(norm(at3(vb->head_fwd)), 0.04f * mw));
        CAP(C, C, 0.09f * mw);
        cp[n - 1].sk = 3;
    }
    if (g_mode == BODY_ARMS)
        for (int h = 0; h < 2; h++) {
            int u = bone_at(ps, S_ARM_01 + h), e = bone_at(ps, S_ARM_02 + h), w = bone_at(ps, S_HAND + h);
            if (u < 0 || e < 0 || w < 0) continue;
            CAP(BP(u), BP(e), 0.26f * hs);
            cp[n - 1].sk = 10 + (uint64_t)h;
            CAP(BP(e), BP(w), 0.21f * hs);
            cp[n - 1].sk = 10 + (uint64_t)h;
        }
#undef CAP
#undef BP
    vr_collide_player_shape(cp, n);
}

// The belt on the body: its party balls ride on the hips as drawn (the posed skeleton - the arms' body - or the game's, just
// the hands), so they follow the body as it walks, crouches, leans and turns. The band: midway between the hip joints and
// the waist joint; its front the way the hips face (across the hip joints, up); the balls on an ellipse round it - out to
// the side 1.9 hip joints' half-widths, to the front 1.35 (a body's hips are wider than deep), plus a ball's radius - from
// the dominant side (slot 0) across the front, BELT_STEP degrees apart. Each slot kept relative to your head (meters along
// its level forward, right, up) for throw.c: drawn there, taken there
static struct { bool ok, arms; uint64_t present; float f[6][3], arm[2][4][3]; } g_belt;  // (arm: shoulder, elbow, wrist, fingers' end)
bool vr_body_belt_arm(int h, int i, float fru[3]) {  // (your drawn arm's points, as the belt's slots are kept: what may hide them)
    if (h < 0 || h > 1 || i < 0 || i > 3 || !g_belt.ok || !g_belt.arms || vr_present_count - g_belt.present > 10) return false;
    memcpy(fru, g_belt.arm[h][i], 12);
    return true;
}
bool vr_body_belt(int k, float fru[3]) {
    if (k < 0 || k > 5 || !g_belt.ok || vr_present_count - g_belt.present > 10) return false;
    memcpy(fru, g_belt.f[k], 12);
    return true;
}
// The band from the outfit's meshes (outfit.c: the worn lower, upper and one-piece parts, as modelled - the bind pose).
// Its height: the outfit's belt where it has one - a shape named so (a belt, band, obi or sash), else a shape that rings the
// body (in 9 or more of 12 directions round it) within 8 cm of height - between the hip joints and the chest (45% of the way
// up to the head); none: midway between the hip joints and the waist joint, as before. (The narrowest ring of the clothes
// was tried for it: a T-shirt or a crop top narrows toward the chest, so it lands there - not used.)
// Its size: the belt's vertices, else theirs within BAND_H of that height, on the hips' / spine's / clothes' joints (not an arm's, the head's or
// below a knee - the bind pose's hands hang by the hips), by their direction round the band's middle (BAND_N of them, from
// ahead toward the right): the 85th percentile of their distance from it - the outfit's surface there, its loose bits and
// pockets aside. Directions with too few are filled from their neighbours; then smoothed. Made again when the outfit or
// the skeleton changes; until then (or with none readable) the band goes by the skeleton as before.
#define BAND_N 36
#define BAND_H 0.05f
#define BAND_GAP 0.01f  // (the balls off the outfit)
static struct { uint64_t gen; uint32_t sig; bool ok; float r[BAND_N], dy; } g_band;  // (dy: the band's height over the skeleton's, bind pose)
static float band_at(float phi) {  // (the surface's distance toward phi - radians from ahead toward the right)
    float u = phi / (2.0f * 3.14159265f) * BAND_N - 0.5f;
    u -= floorf(u / BAND_N) * BAND_N;
    int i = (int)u % BAND_N, j = (i + 1) % BAND_N;
    float f = u - floorf(u);
    return g_band.r[i] * (1 - f) + g_band.r[j] * f;
}
static int cmp_f(const void *a, const void *b) { float x = *(const float *)a, y = *(const float *)b; return x < y ? -1 : x > y; }
static void band_from_mesh(const Pose *ps, int wa, int tl, int tr, uint32_t sig) {
    uint64_t gen;
    const float *pos, *wt;
    const uint8_t *jnt, *tag;
    uint32_t nv;
    const char *desc;
    if (!vr_outfit_mesh(&gen, &pos, &jnt, &wt, &tag, &nv, &desc)) { g_band.ok = false, g_band.gen = 0; return; }
    if (gen == g_band.gen && sig == g_band.sig) return;
    g_band.gen = gen, g_band.sig = sig, g_band.ok = false, g_band.dy = 0;
    // (the band in the bind pose, its axes as belt_place takes them on the posed hips)
    V3 bl = bind_pos(ps, tl), br_ = bind_pos(ps, tr), bw = bind_pos(ps, wa), bm = mul(add(bl, br_), 0.5f), bc = add(bm, mul(sub(bw, bm), 0.5f));
    V3 up = v3(0, 1, 0), xr = sub(br_, bl);
    xr = norm(sub(xr, mul(up, dot(xr, up))));
    V3 fb = norm(cross(xr, up));
    if (fb.z < 0) fb = mul(fb, -1.0f);
    xr = mul(cross(up, fb), -1.0f);
    // (each palette slot's bone; the joints not to count: the arms', the head's, below the knees)
    static int16_t sb[256];
    static uint8_t skip[MAXB];
    for (int k = 0; k < 256; k++) sb[k] = -1;
    for (int b = 0; b < ps->n; b++) if (ps->slots && ps->slots[b] >= 0 && ps->slots[b] < 256 && sb[ps->slots[b]] < 0) sb[ps->slots[b]] = (int16_t)b;
    int roots[5] = {bone_at(ps, S_ARM_01), bone_at(ps, S_ARM_01 + 1), bone_at(ps, S_NECK), leg_at(ps, G_KNEE), leg_at(ps, G_KNEE + 1)};
    for (int b = 0; b < ps->n; b++) {
        skip[b] = 0;
        for (int d = 0, j = b; d < 96 && j >= 0 && j < ps->n; d++, j = ps->parent[j])
            for (int r = 0; r < 5; r++) if (roots[r] >= 0 && j == roots[r]) skip[b] = 1;
    }
    // (the vertices to go by: shown shapes, those joints)
    static uint8_t keep[65536];
    int offj = 0;
    uint32_t nk = nv < 65536 ? nv : 65536;
    for (uint32_t v = 0; v < nk; v++) {
        keep[v] = 0;
        if (tag[v] & VR_TAG_HIDDEN) continue;
        int k = 0;
        for (int c = 1; c < 4; c++) if (wt[4 * v + c] > wt[4 * v + k]) k = c;
        int b = sb[jnt[4 * v + k]];
        if (b < 0) { offj++; continue; }
        keep[v] = !skip[b];
    }
    // (its height: the belt's)
    int hd = bone_at(ps, S_HEAD);
    float ylo = bm.y + 0.02f, yhi = bm.y + 0.45f * ((hd >= 0 ? bind_pos(ps, hd).y : bm.y + 0.9f) - bm.y);
    static float ys[VR_TAG_SHAPE + 1][4096];
    int ny[VR_TAG_SHAPE + 1] = {0}, belt_name[VR_TAG_SHAPE + 1] = {0};
    unsigned dirs[VR_TAG_SHAPE + 1] = {0};
    for (uint32_t v = 0; v < nk; v++) {
        if (!keep[v]) continue;  // (each shape whole: a garment reaching into the range isn't a ring because it's cut there)
        int sh = tag[v] & VR_TAG_SHAPE;
        V3 q = sub(v3(pos[3 * v], pos[3 * v + 1], pos[3 * v + 2]), bc);
        float x = dot(q, xr), z = dot(q, fb);
        if (x * x + z * z < 0.02f * 0.02f) continue;
        float phi = atan2f(x, z) + 3.14159265f;
        dirs[sh] |= 1u << ((int)(phi / (2.0f * 3.14159265f) * 12) % 12);
        if (ny[sh] < 4096) ys[sh][ny[sh]++] = pos[3 * v + 1];
        if (tag[v] & VR_TAG_BELT) belt_name[sh] = 1;
    }
    int best = -1, best_score = 0;
    float best_y = 0;
    for (int sh = 0; sh <= VR_TAG_SHAPE; sh++) {
        if (ny[sh] < 8) continue;
        qsort(ys[sh], (size_t)ny[sh], sizeof(float), cmp_f);
        int cov = __builtin_popcount(dirs[sh]);
        float span = ys[sh][(ny[sh] * 9) / 10] - ys[sh][ny[sh] / 10], ym = ys[sh][ny[sh] / 2];
        if (ym < ylo || ym > yhi) continue;
        bool ring = ny[sh] >= 12 && cov >= 9 && span <= 0.08f;
        if (!ring && !(belt_name[sh] && cov >= 6)) continue;
        int score = (belt_name[sh] ? 1000 : 0) + cov * 10 - (int)(span * 100.0f);  // (a named one; round; thin)
        if (getenv("LEGENDSVR_BELT_DEBUG"))
            VLOG("belt debug: shape %d - %d vertices, %d of 12 directions, %.1f cm high at %.3f m%s: score %d\n", sh, ny[sh], cov, span * 100, ym,
                 belt_name[sh] ? " (named a belt)" : "", score);
        if (score > best_score) best_score = score, best = sh, best_y = ym;
    }
    if (best >= 0) g_band.dy = best_y - bc.y, bc.y = best_y;
    static float rad[BAND_N][2048];
    int cnt[BAND_N] = {0}, used = 0;
    for (uint32_t v = 0; v < nk; v++) {  // (with a belt: its own vertices - the balls hang on it, not on what sticks out by it)
        if (!keep[v] || (best >= 0 && (tag[v] & VR_TAG_SHAPE) != best)) continue;
        V3 q = sub(v3(pos[3 * v], pos[3 * v + 1], pos[3 * v + 2]), bc);
        if (fabsf(q.y) > BAND_H) continue;
        float x = dot(q, xr), z = dot(q, fb), r = sqrtf(x * x + z * z);
        if (r < 0.02f || r > 0.45f) continue;
        float phi = atan2f(x, z);
        if (phi < 0) phi += 2.0f * 3.14159265f;
        int bin = (int)(phi / (2.0f * 3.14159265f) * BAND_N) % BAND_N;
        if (cnt[bin] < 2048) rad[bin][cnt[bin]++] = r;
        used++;
    }
    float r85[BAND_N];
    int have = 0;
    for (int i = 0; i < BAND_N; i++) {
        r85[i] = -1;
        if (cnt[i] < (best >= 0 ? 1 : 3)) continue;  // (a belt: a few vertices round it - each counts)
        qsort(rad[i], (size_t)cnt[i], sizeof(float), cmp_f);
        r85[i] = rad[i][(int)(0.85f * (float)(cnt[i] - 1) + 0.5f)], have++;
    }
    if (have < (best >= 0 ? BAND_N / 4 : BAND_N / 2)) {
        VLOG("belt: the outfit's meshes (%s) give the band too little - %d of %d directions (%d vertices near it, %d on joints the "
             "skeleton hasn't): the skeleton's band\n", desc, have, BAND_N, used, offj);
        g_band.dy = 0;
        return;
    }
    for (int i = 0; i < BAND_N; i++) {  // (gaps: between the nearest on either side)
        if (r85[i] >= 0) { g_band.r[i] = r85[i]; continue; }
        int a = 1, b = 1;
        while (r85[(i - a + BAND_N) % BAND_N] < 0) a++;
        while (r85[(i + b) % BAND_N] < 0) b++;
        g_band.r[i] = (r85[(i - a + BAND_N) % BAND_N] * (float)b + r85[(i + b) % BAND_N] * (float)a) / (float)(a + b);
    }
    float sm[BAND_N];
    for (int i = 0; i < BAND_N; i++) sm[i] = 0.25f * g_band.r[(i + BAND_N - 1) % BAND_N] + 0.5f * g_band.r[i] + 0.25f * g_band.r[(i + 1) % BAND_N];
    memcpy(g_band.r, sm, sizeof sm);
    g_band.ok = true;
    float hw = 0.5f * len(sub(br_, bl));
    VLOG("belt: the band from the outfit's meshes (%s): at %s %.1f cm %s the skeleton's band (%.2f m up in the bind pose); %d "
         "vertices near it (%d on joints the skeleton hasn't), %d of %d directions - the surface %.1f cm ahead, %.1f right, %.1f "
         "left, %.1f behind, %.1f / %.1f at 45 degrees ahead right / left (the skeleton's band: %.1f at the side, %.1f ahead)\n",
         desc, best < 0 ? "the skeleton's height -" : belt_name[best] ? "its belt (named)," : "its belt (a ring of the clothes),",
         fabsf(g_band.dy) * 100, g_band.dy >= 0 ? "over" : "under", bc.y, used, offj, have, BAND_N, band_at(0) * 100,
         band_at(1.5708f) * 100, band_at(-1.5708f) * 100, band_at(3.14159f) * 100, band_at(0.7854f) * 100, band_at(-0.7854f) * 100,
         1.9f * hw * 100, 1.35f * hw * 100);
}

static void belt_place(const Pose *ps, const float *game, const float *wm, const VrBody *vb) {
    const float *B = g_mode == BODY_ARMS ? ps->b : game;
    int wa = leg_at(ps, G_WAIST), tl = leg_at(ps, G_THIGH), tr = leg_at(ps, G_THIGH + 1);
    if (wa < 0 || tl < 0 || tr < 0 || !vb->valid || dot(at3(vb->head_fwd), at3(vb->head_fwd)) < 0.5f) { g_belt.ok = false; return; }
#define BW(i) to_world(wm, at3(B + (i) * 16 + 12))
    V3 L = BW(tl), R = BW(tr), W = BW(wa), mid = mul(add(L, R), 0.5f), C = add(mid, mul(sub(W, mid), 0.5f));
#undef BW
    float ts = vb->scale > 1e-4f ? vb->scale : 1.0f, hw = 0.5f * len(sub(R, L));
    if (hw < 0.03f * ts) { g_belt.ok = false; return; }
    V3 up = v3(0, 1, 0), xr = sub(R, L);  // (the character's right: from its left hip joint to its right)
    xr = norm(sub(xr, mul(up, dot(xr, up))));
    V3 fb = norm(cross(xr, up));          // (ahead: right x up)
    V3 mf = dir_world(wm, v3(0, 0, 1));   // (the model faces +z)
    if (dot(fb, mf) < 0) fb = mul(fb, -1.0f), xr = mul(xr, -1.0f);
    xr = cross(up, fb);
    xr = mul(xr, -1.0f);  // (right = ahead x up)
    float a = 1.9f * hw + 0.035f * ts, b = 1.35f * hw + 0.035f * ts, sd = vr_throw_dominant_right() ? 1.0f : -1.0f;
    float msc = len(at3(wm));  // (model units to world)
    uint32_t bsig = (uint32_t)ps->n * 2654435761u ^ (uint32_t)wa;
    band_from_mesh(ps, wa, tl, tr, bsig);
    if (g_band.ok && g_band.dy != 0) {  // (the band up at the outfit's belt: carried by the spine's joint just under it, as
        // the clothes' skin is - a crouch bends the spine forward and the pelvis back; the belt goes with the spine)
        V3 L0 = bind_pos(ps, tl), R0 = bind_pos(ps, tr), W0 = bind_pos(ps, wa), m0 = mul(add(L0, R0), 0.5f), c0 = add(m0, mul(sub(W0, m0), 0.5f));
        c0.y += g_band.dy;
        int j = wa;
        for (int k = bone_at(ps, S_SPINE), d = 0; k >= 0 && k < ps->n && k != wa && d < 16; k = ps->parent[k], d++)
            if (bind_pos(ps, k).y <= c0.y && (j == wa || bind_pos(ps, k).y > bind_pos(ps, j).y)) j = k;
        M3 rn = m3_cols(norm(at3(B + j * 16)), norm(at3(B + j * 16 + 4)), norm(at3(B + j * 16 + 8))), rb = bind_rot(ps, j), rbt = m3_t(&rb);
        M3 rel = m3_mul(&rn, &rbt);
        C = to_world(wm, add(at3(B + j * 16 + 12), m3v(&rel, sub(c0, bind_pos(ps, j)))));
    }
    if (!g_band.ok) {   // (no outfit read: the skeleton's - the outfit: a coat's, a skirt's, a robe's cloth joints round the hips (the bind pose: joints within 12 cm of the band's
        // height, off the legs and the spine) - the band reaches past the outermost of them, a ball's radius and 2 cm more;
        // once a skeleton)
        static uint32_t said_sig;
        static float ex, ez;
        static int ncl;
        uint32_t sig = (uint32_t)ps->n * 2654435761u ^ (uint32_t)wa;
        if (said_sig != sig) {
            said_sig = sig, ex = ez = 0, ncl = 0;
            V3 bl = bind_pos(ps, tl), br_ = bind_pos(ps, tr), bw = bind_pos(ps, wa), bm = mul(add(bl, br_), 0.5f), bc = add(bm, mul(sub(bw, bm), 0.5f));
            int sp = bone_at(ps, S_SPINE);
            for (int i = 0; i < ps->n; i++) {
                if (i == wa || i == tl || i == tr || i == sp) continue;
                V3 q = sub(bind_pos(ps, i), bc);
                if (fabsf(q.y) > 0.12f || sqrtf(q.x * q.x + q.z * q.z) > 0.45f) continue;
                int up_ = i;  // (not a leg's or an arm's: under a thigh or an upper arm - the bind pose's hands hang by the hips)
                bool leg = false;
                int a0 = bone_at(ps, S_ARM_01), a1 = bone_at(ps, S_ARM_01 + 1);
                for (int d = 0; d < 64 && up_ >= 0 && up_ < ps->n; d++, up_ = ps->parent[up_])
                    if (up_ == tl || up_ == tr || up_ == a0 || up_ == a1) { leg = true; break; }
                if (leg) continue;
                ex = fmaxf(ex, fabsf(q.x)), ez = fmaxf(ez, q.z), ncl++;
            }
            VLOG("belt: the band on the hips - %d joints round it (an outfit's cloth): out to %.1f cm at the side, %.1f in front "
                 "(the hips' half-width %.1f cm)\n", ncl, ex * 100, ez * 100, hw / ts * 100 / fmaxf(len(at3(wm)) / ts, 1e-4f));
        }
        if (ncl) a = fmaxf(a, (ex + 0.02f) * msc + 0.035f * ts), b = fmaxf(b, (ez + 0.02f) * msc + 0.035f * ts);
    }
    V3 hf = at3(vb->head_fwd), H = at3(vb->head);
    hf = norm(v3(hf.x, 0, hf.z));
    V3 hr = v3(-hf.z, 0, hf.x);
    for (int k = 0; k < 6; k++) {
        float th = (BELT_A0 - BELT_STEP * (float)k) * 3.14159265f / 180.0f;
        V3 P = add(C, add(mul(fb, cosf(th) * b), mul(xr, sinf(th) * a * sd)));
        if (g_band.ok) {  // (on the outfit's surface: a ball's radius and BAND_GAP off it)
            float phi = atan2f(sinf(th) * sd, cosf(th)), r = band_at(phi);
            r = fminf(fmaxf(r, 0.05f), 0.35f);
            P = add(C, mul(add(mul(fb, cosf(phi)), mul(xr, sinf(phi))), (r + BAND_GAP) * msc + 0.035f * ts));
        }
        V3 d = mul(sub(P, H), 1.0f / ts);
        g_belt.f[k][0] = dot(d, hf), g_belt.f[k][1] = dot(d, hr), g_belt.f[k][2] = d.y;
    }
    g_belt.arms = false;
    if (g_mode == BODY_ARMS) {  // (the arms as drawn: a ball they pass in front of is hidden)
        g_belt.arms = true;
        for (int h = 0; h < 2; h++) {
            int u = bone_at(ps, S_ARM_01 + h), e = bone_at(ps, S_ARM_02 + h), w = bone_at(ps, S_HAND + h);
            if (u < 0 || e < 0 || w < 0) { g_belt.arms = false; break; }
            V3 P[4] = {to_world(wm, at3(B + u * 16 + 12)), to_world(wm, at3(B + e * 16 + 12)), to_world(wm, at3(B + w * 16 + 12)), v3(0, 0, 0)};
            P[3] = add(P[2], mul(sub(P[2], P[1]), 0.6f));
            for (int i = 0; i < 4; i++) {
                V3 d = mul(sub(P[i], H), 1.0f / ts);
                g_belt.arm[h][i][0] = dot(d, hf), g_belt.arm[h][i][1] = dot(d, hr), g_belt.arm[h][i][2] = d.y;
            }
        }
    }
    g_belt.ok = true, g_belt.present = vr_present_count;
    if (getenv("LEGENDSVR_BELT_DEBUG") && vr_present_count % 120 == 0)
        VLOG("belt debug: hips L %.3f %.3f %.3f R %.3f %.3f %.3f waist %.3f %.3f %.3f centre %.3f %.3f %.3f ahead %+.2f %+.2f right %+.2f %+.2f "
             "a %.3f b %.3f head %.3f %.3f %.3f slot0 f %.2f r %.2f u %.2f slot2 f %.2f r %.2f (mesh band %d, scale %.3f)\n", L.x, L.y, L.z, R.x, R.y, R.z, W.x, W.y, W.z, C.x, C.y, C.z,
             fb.x, fb.z, xr.x, xr.z, a, b, H.x, H.y, H.z, g_belt.f[0][0], g_belt.f[0][1], g_belt.f[0][2], g_belt.f[2][0],
             g_belt.f[2][1], g_band.ok, msc);
}

// ---- The Mega Ring (Legends Z-A; mega.c taps it): the ring is a prop of its own - ik_chara/model_ob/ob0001_00_bangle
// (bones chara_root, origin, loc_attach, waist, obj_stone_eff, obj_stone_mesh, obj_bangle_mesh; 7) - the game hangs on
// the player's left hand. Its skeleton comes through the palette maker like any other: found as a 7-bone one within
// 25 cm of where the game has the left hand (the fingers' root bone), its middle - the bones' mean, the ring and its
// stone - kept in that hand's frame. The posed left hand carries it: where the ring is drawn on your wrist (the prop
// itself is moved there too, below), the index fingertip of the right hand as drawn: mega.c's tap.
#define RING_BONES 7
static struct {
    bool ok;
    uint64_t present;
    V3 gp, pp;   // (the left hand: the game's, as drawn - world)
    M3 gr, pr;
    float s;     // (world units per model unit)
} g_lh;
static struct {
    bool ok;
    uint64_t present, sk;
    V3 loc;      // (the ring's middle in the game's left hand's frame, world units)
    uint32_t sig;
} g_ring;
static struct {
    bool ok;
    uint64_t present;
    float ring[3], axis[3], tip[3];
} g_mega;
static pthread_mutex_t g_mega_lk = PTHREAD_MUTEX_INITIALIZER;
// (LEGENDSVR_MEGA_LOG=<presents>: the ring's and the fingertip's places that often; 0 never)
static int g_mega_log = -1;

// mega.c: the ring's middle as drawn on your left wrist, the wrist's axis there (the forearm's way), the right index
// fingertip (world); false while either isn't known this second
bool vr_body_mega(float ring[3], float axis[3], float tip[3]) {
    pthread_mutex_lock(&g_mega_lk);
    bool ok = g_mega.ok && vr_present_count - g_mega.present < 30;
    if (ok) memcpy(ring, g_mega.ring, 12), memcpy(axis, g_mega.axis, 12), memcpy(tip, g_mega.tip, 12);
    pthread_mutex_unlock(&g_mega_lk);
    return ok;
}

static V3 w_of(const float *wm, V3 p) { return add(at3(wm + 12), add(mul(at3(wm), p.x), add(mul(at3(wm + 4), p.y), mul(at3(wm + 8), p.z)))); }
static M3 wr_of(const float *wm, const M3 *r) {
    M3 w = m3_cols(norm(at3(wm)), norm(at3(wm + 4)), norm(at3(wm + 8)));
    return m3_mul(&w, r);
}

// After the posing (the player's skeleton): the left hand as the game has it and as drawn; the right index fingertip;
// the ring's place from them
static void mega_update(Pose *ps, const float *game, const float *wm, const VrBody *vb) {
    float scale = vb->scale;
    if (g_mega_log < 0) g_mega_log = getenv("LEGENDSVR_MEGA_LOG") ? atoi(getenv("LEGENDSVR_MEGA_LOG")) : 0;
    int bl = bone_at(ps, S_HAND), br = bone_at(ps, S_HAND + 1);
    if (bl < 0 || br < 0) return;
    int hl = finger_root(ps, bl), hr = finger_root(ps, br);
    const float *gb = game + hl * 16;
    M3 gr = m3_cols(norm(at3(gb)), norm(at3(gb + 4)), norm(at3(gb + 8))), pr = bone_rot(ps, hl);
    pthread_mutex_lock(&g_mega_lk);
    g_lh.ok = true, g_lh.present = vr_present_count, g_lh.s = len(at3(wm));
    g_lh.gp = w_of(wm, at3(gb + 12)), g_lh.gr = wr_of(wm, &gr);
    g_lh.pp = w_of(wm, bpos(ps, hl)), g_lh.pr = wr_of(wm, &pr);
    // (the index fingertip: its chain's last joint and most of the segment before it again, as the finger IK has it)
    Chain ch[5];
    bool tip = hr >= 0 && ps->parent[hr] >= 0 && finger_chains(ps, hr, norm(sub(bind_pos(ps, hr), bind_pos(ps, ps->parent[hr]))), ch) >= 2 && ch[1].n >= 2;
    if (tip) {
        V3 a = bpos(ps, ch[1].b[ch[1].n - 2]), b = bpos(ps, ch[1].b[ch[1].n - 1]);
        V3 t = w_of(wm, add(b, mul(sub(b, a), 0.85f)));
        g_mega.tip[0] = t.x, g_mega.tip[1] = t.y, g_mega.tip[2] = t.z;
    }
    // (the ring: its place in the hand's frame, as the game hangs it there, carried by the drawn hand; the forearm's
    // way from the hand toward its parent - the ring's axis)
    bool ring = g_ring.ok && vr_present_count - g_ring.present < 60;
    if (ring) {
        V3 r = add(g_lh.pp, m3v(&g_lh.pr, g_ring.loc));
        g_mega.ring[0] = r.x, g_mega.ring[1] = r.y, g_mega.ring[2] = r.z;
        int fa = ps->parent[hl];
        V3 ax = fa >= 0 ? norm(sub(w_of(wm, bpos(ps, fa)), g_lh.pp)) : v3(0, 1, 0);
        g_mega.axis[0] = ax.x, g_mega.axis[1] = ax.y, g_mega.axis[2] = ax.z;
    }
    g_mega.ok = tip && ring;
    if (g_mega.ok) g_mega.present = vr_present_count;
    float mr[3], ma[3], mt[3];
    bool step = g_mega.ok;
    if (step) memcpy(mr, g_mega.ring, 12), memcpy(ma, g_mega.axis, 12), memcpy(mt, g_mega.tip, 12);
    pthread_mutex_unlock(&g_mega_lk);
    if (step) vr_mega_step(mr, ma, mt, scale);
    if (g_mega_log > 0 && vr_present_count % (uint64_t)g_mega_log == 0) {
        if (g_mega.ok) {
            V3 d = sub(v3(g_mega.tip[0], g_mega.tip[1], g_mega.tip[2]), v3(g_mega.ring[0], g_mega.ring[1], g_mega.ring[2]));
            // (from the head: right, up, ahead - meters - the ring, and the fingertip from the ring: for the tests' poses)
            V3 hf = norm(v3(vb->head_fwd[0], 0, vb->head_fwd[2])), hr = v3(-hf.z, 0, hf.x), H = at3(vb->head);
            V3 rg = mul(sub(v3(g_mega.ring[0], g_mega.ring[1], g_mega.ring[2]), H), 1.0f / scale), dd = mul(d, 1.0f / scale);
            VLOG("mega: the ring %.3f %.3f %.3f from the head (right, up, ahead), the right index tip %.3f %.3f %.3f from the ring - %.1f cm; "
                 "the drawn left hand %.1f cm from the game's\n", dot(rg, hr), rg.y, dot(rg, hf), dot(dd, hr), dd.y, dot(dd, hf), len(dd) * 100,
                 len(sub(g_lh.pp, g_lh.gp)) * 100 / scale);
        } else VLOG("mega: ring %s, fingertip %s\n", ring ? "known" : "not seen", tip ? "known" : "not found");
    }
}

// A skeleton not the player's: the ring prop? (7 bones, its place within 25 cm of the game's left hand) - its middle in
// that hand's frame kept; and the prop drawn where the posed hand carries it (the hand moved by the IK: the ring with it).
// Returns true when it drew it (moved).
static bool mega_ring_skeleton(struct Cpu *c, uint64_t addr, uint64_t sk, int n, const float *gb, const float *wm, const int16_t *par) {
    if (n != RING_BONES || !g_lh.ok || vr_present_count - g_lh.present > 2) return false;
    float s = len(at3(wm));
    V3 m = v3(0, 0, 0);
    for (int i = 0; i < n; i++) m = add(m, w_of(wm, at3(gb + i * 16 + 12)));
    m = mul(m, 1.0f / (float)n);
    if (len(sub(m, g_lh.gp)) > 0.25f) return false;
    pthread_mutex_lock(&g_mega_lk);
    M3 gt = m3_t(&g_lh.gr);
    V3 loc = m3v(&gt, sub(m, g_lh.gp));
    uint32_t sig = skel_sig(par, n);
    if (!g_ring.ok || g_ring.sk != sk) VLOG("mega: the ring prop - skeleton %llx (%d bones, signature %08x), its middle %.3f %.3f %.3f from the game's left hand (its frame)\n",
                                            (unsigned long long)sk, n, sig, loc.x, loc.y, loc.z);
    g_ring.ok = true, g_ring.present = vr_present_count, g_ring.sk = sk, g_ring.loc = loc, g_ring.sig = sig;
    // the hand's move (game -> drawn), applied to the prop's bones: R = pr * gr^T about the game hand, then to the drawn one
    M3 R = m3_mul(&g_lh.pr, &gt);
    V3 gp = g_lh.gp, pp = g_lh.pp;
    pthread_mutex_unlock(&g_mega_lk);
    if (getenv("LEGENDSVR_MEGA_RING_MOVE") && !atoi(getenv("LEGENDSVR_MEGA_RING_MOVE"))) return false;
    if (len(sub(pp, gp)) < 1e-4f) return false;
    // (model space: the bones are the prop's own; the move in world turned into its model space: wm^-1 (R (w - gp) + pp))
    static float mb[RING_BONES * 16];
    M3 W = m3_cols(norm(at3(wm)), norm(at3(wm + 4)), norm(at3(wm + 8))), Wt = m3_t(&W);
    M3 Rm = m3_mul(&Wt, &R);
    Rm = m3_mul(&Rm, &W);  // (the rotation in model space)
    for (int i = 0; i < n; i++) {
        const float *b = gb + i * 16;
        float *o2 = mb + i * 16;
        memcpy(o2, b, 64);
        for (int cc = 0; cc < 3; cc++) {
            V3 col = m3v(&Rm, at3(b + cc * 4));
            o2[cc * 4] = col.x, o2[cc * 4 + 1] = col.y, o2[cc * 4 + 2] = col.z;
        }
        V3 w = w_of(wm, at3(b + 12)), nw = add(pp, m3v(&R, sub(w, gp)));
        V3 d = m3v(&Wt, sub(nw, at3(wm + 12)));
        float k = s > 0 ? 1.0f / s : 1.0f;
        o2[12] = d.x * k, o2[13] = d.y * k, o2[14] = d.z * k;
    }
    uint64_t game = XREG(c, 2);
    XREG(c, 2) = (uint64_t)(uintptr_t)mb;
    vr_api->call_original(c, addr);
    XREG(c, 2) = game;
    return true;
}

static int palette_maker(struct Cpu *c, uint64_t addr) {
    uint64_t sk = t_skel, body = vr_player_body();
    if (vr_event_active()) return 0;  // (an event on the virtual screen: the player as the game draws it)
    int n = (int)(int16_t)XREG(c, 4);
    if (!sk || !body || n <= 0 || n > MAXB || *(const uint64_t *)(uintptr_t)(sk + g_game->bones_off) != XREG(c, 2)) return 0;
    const float *wm = (const float *)(uintptr_t)(sk + g_game->world_off), *bp = (const float *)(uintptr_t)(body + 0x90);
    const int16_t *par = (const int16_t *)(uintptr_t)*(const uint64_t *)(uintptr_t)(sk + g_game->parents_off);
    // The player's field body: the skeleton at the body's place built as the player's is (its signature: bones, parents) -
    // not merely the one near it: a Pikachu at your feet, a person pressed against you, Arceus' mount under you stand within
    // half a metre too and are someone else (collide.c: the hands meet them). A new signature (an outfit changed, a new
    // area's body) is taken when none has matched for SIG_LOST presents from a skeleton right at the body's place (5 cm),
    // and - should none be - after 12 times that (2 s) from any within half a metre, as before (the body never stays
    // unposed).
    // Every one taken is logged.
#define SIG_LOST 10
    // Riding (Arceus), the body's place is the mount's, on the ground: the player's skeleton - the rider - sits 1.3 m over it.
    // So the player's signature is the player's up to 3 m from the body's place (outside events: a cutscene's copy is
    // elsewhere); then it's mounted - the arms posed, the legs left in the game's riding pose. A skeleton of under 100
    // bones (not a person: the mount right at the body's place) is never taken for the player's.
    float dbody = fabsf(wm[12] - bp[0]) + fabsf(wm[13] - bp[1]) + fabsf(wm[14] - bp[2]);
    uint32_t sig = dbody <= 3.0f ? skel_sig(par, n) : 0;
    {   // (LEGENDSVR_TEST_SIG_LOSE=<present>: the known signature forgotten then - as an outfit change makes it: re-taken?)
        static long lose = -1;
        if (lose < 0) lose = getenv("LEGENDSVR_TEST_SIG_LOSE") ? atol(getenv("LEGENDSVR_TEST_SIG_LOSE")) : 0;
        if (lose && (long)vr_present_count >= lose && g_sig) lose = 0, g_sig ^= 0x5a5a5a5au, VLOG("test: the player's skeleton signature forgotten\n");
    }
    uint64_t lost = g_sig ? vr_present_count - g_sig_seen : 1000000;
    bool mine = (sig == g_sig && (dbody <= 0.5f || !vr_in_event())) ||
                (n >= 100 && ((dbody < 0.05f && lost > SIG_LOST) || (dbody <= 0.5f && lost > 12 * SIG_LOST)));
    if (!mine && dbody < 0.05f && lost > 1) return 0;  // (right at the body's place while the known one is missing: most likely
    // the player's own, re-made - not someone else for the hands to meet; the game's pose for those few presents)
    if (!mine) {  // (not the player's field body)
        if (!g_sig || !vr_in_event() || skel_sig(par, n) != g_sig) {
            // (someone else: collide.c keeps those near the player - the hands stop at them)
            if (g_mode == BODY_GAME) return 0;
            const float *gb = (const float *)(uintptr_t)XREG(c, 2);
            if (vr_collide_shaped(sk)) {  // (held: drawn on the hands - its bones turned and moved onto them; joints turned away from you)
                static pthread_mutex_t hl = PTHREAD_MUTEX_INITIALIZER;
                static float hb[MAXB * 16];
                pthread_mutex_lock(&hl);
                bool moved = vr_collide_palette(sk, n, gb, par, wm, hb);
                vr_collide_record(sk, t_owner, n, moved ? hb : gb, par, (const float *)(uintptr_t)XREG(c, 1), (const int16_t *)(uintptr_t)XREG(c, 3),
                                  wm, vr_present_count);
                if (moved) {
                    uint64_t game = XREG(c, 2);
                    XREG(c, 2) = (uint64_t)(uintptr_t)hb;
                    vr_api->call_original(c, addr);
                    XREG(c, 2) = game;
                }
                pthread_mutex_unlock(&hl);
                return moved;
            }
            if (g_game->title == 0x0100F43008C44000ull && n == RING_BONES && mega_ring_skeleton(c, addr, sk, n, gb, wm, par)) return 1;
            vr_collide_record(sk, t_owner, n, gb, par, (const float *)(uintptr_t)XREG(c, 1), (const int16_t *)(uintptr_t)XREG(c, 3), wm,
                              vr_present_count);
            return 0;
        }
        if (g_copy != sk && g_copy && vr_present_count - g_copy_seen < 30) return 0;  // (one copy: the one taken)
        if (g_copy != sk) VLOG("the cutscene's copy of the player: skeleton %llx (present %llu) - the eyes in it\n", (unsigned long long)sk, (unsigned long long)vr_present_count);
        g_copy = sk, g_copy_seen = vr_present_count;
    } else {
        if (g_sig != sig) VLOG("the player's skeleton: %llx, %d bones (signature %08x, was %08x), %.3f m from the body, the known one not posed "
                               "for %llu presents\n", (unsigned long long)sk, n, sig, g_sig, dbody, (unsigned long long)(g_sig ? vr_present_count - g_sig_seen : 0));
        g_sig = sig, g_sig_seen = vr_present_count;
        if ((dbody > 0.5f) != g_mounted) {
            g_mounted = dbody > 0.5f;
            if (g_mounted) VLOG("body: mounted (the player's skeleton %.2f m from the body's place) - the arms posed, the legs the game's\n", dbody);
            else VLOG("body: on foot again\n");
        }
        vr_collide_player(bp, vr_present_count, t_owner);
        if (g_copy && vr_present_count - g_copy_seen < 30 && vr_in_event()) return 0;  // (a copy acts: the field body as the game has it)
    }
    static pthread_mutex_t one = PTHREAD_MUTEX_INITIALIZER;  // (one copy: the player's is posed once at a time)
    static float bones[MAXB * 16];
    static Pose ps;
    pthread_mutex_lock(&one);
    memcpy(bones, (const void *)(uintptr_t)XREG(c, 2), (size_t)n * 64);
    ps.n = n, ps.b = bones;
    ps.parent = (const int16_t *)(uintptr_t)*(const uint64_t *)(uintptr_t)(sk + g_game->parents_off);
    ps.inv = (const float *)(uintptr_t)XREG(c, 1);
    const int16_t *slots = (const int16_t *)(uintptr_t)XREG(c, 3);
    ps.slots = slots;
    for (int s = 0; s < MAXS; s++) ps.slot_bone[s] = -1;
    for (int i = 0; i < n; i++) if (slots[i] >= 0 && slots[i] < MAXS) ps.slot_bone[slots[i]] = i;
    VrBody vb;
    pthread_mutex_lock(&g_lock);
    vb = g_body;
    pthread_mutex_unlock(&g_lock);
    if (getenv("LEGENDSVR_SKEL_LOG") && vr_present_count % 900 == 1) {  // (research: inverse binds by bone or by palette slot?)
        const float *bn = (const float *)(uintptr_t)XREG(c, 2), *iv = (const float *)(uintptr_t)XREG(c, 1);
        const int16_t *sl = (const int16_t *)(uintptr_t)XREG(c, 3);
        double e1 = 0, e2 = 0;
        int k1 = 0, k2 = 0;
        for (int i = 0; i < n; i++) {
            float m1[16], m2[16];
            for (int r = 0; r < 3; r++)
                for (int c2 = 0; c2 < 3; c2++) {
                    m1[c2 * 4 + r] = 0, m2[c2 * 4 + r] = 0;
                    for (int k = 0; k < 3; k++) {
                        m1[c2 * 4 + r] += bn[i * 16 + k * 4 + r] * iv[i * 16 + c2 * 4 + k];
                        if (sl[i] >= 0) m2[c2 * 4 + r] += bn[i * 16 + k * 4 + r] * iv[sl[i] * 16 + c2 * 4 + k];
                    }
                }
            float d1 = fabsf(m1[0] - 1) + fabsf(m1[5] - 1) + fabsf(m1[10] - 1), d2 = fabsf(m2[0] - 1) + fabsf(m2[5] - 1) + fabsf(m2[10] - 1);
            e1 += d1, k1++;
            if (sl[i] >= 0) e2 += d2, k2++;
            if (i < 40 && vr_present_count % 900 == 1) vr_api->log("skelinv %d slot %d: by bone %.3f by slot %.3f\n", i, sl[i], d1, sl[i] >= 0 ? d2 : -1);
        }
        VLOG("skel: inverse binds - by bone: %.3f, by slot: %.3f (mean off the identity's diagonal, rotation)\n", e1 / k1, k2 ? e2 / k2 : -1);
    }
    if (getenv("LEGENDSVR_SKEL_LOG") && vr_present_count % 900 == 1) {  // (research: the player's skeletons this frame)
        int ns = 0;
        for (int s2 = 0; s2 < MAXS; s2++) ns += ps.slot_bone[s2] >= 0;
        VLOG("skel: skeleton %llx, %d bones, %d body slots: spine %d neck %d head %d arm %d hand %d\n", (unsigned long long)sk, n, ns,
             ps.slot_bone[g_game->slot[S_SPINE]], ps.slot_bone[g_game->slot[S_NECK]], ps.slot_bone[g_game->slot[S_HEAD]],
             ps.slot_bone[g_game->slot[S_ARM_01]], ps.slot_bone[g_game->slot[S_HAND]]);
    }
    if (getenv("LEGENDSVR_SKEL_LOG") && vr_present_count % 900 == 2) {  // (research: the body's joints - slot, bone, parent's slot, bind and now)
        const float *gb = (const float *)(uintptr_t)XREG(c, 2);
        for (int s2 = 0; s2 < MAXS; s2++) {
            int b = ps.slot_bone[s2];
            if (b < 0) continue;
            int p = ps.parent[b], psl = -1, nch = 0;
            for (int s3 = 0; s3 < MAXS; s3++) if (p >= 0 && ps.slot_bone[s3] == p) psl = s3;
            for (int i = 0; i < n; i++) nch += ps.parent[i] == b;
            V3 bp2 = bind_pos(&ps, b);
            VLOG("skelslot %d bone %d parent %d (slot %d) children %d bind %.3f %.3f %.3f now %.3f %.3f %.3f\n", s2, b, p, psl, nch, bp2.x, bp2.y,
                 bp2.z, gb[b * 16 + 12], gb[b * 16 + 13], gb[b * 16 + 14]);
        }
    }
    {   // (the game's own head over the feet: camera.c's crouch goes by it - the drawn one may stand while the game crouches)
        int hb = bone_at(&ps, S_HEAD);
        if (hb >= 0) g_game_head = bones[hb * 16 + 13] * len(at3(wm));
    }
    bool posed[2] = {false, false};  // (the hands put at the controllers: their sockets known)
    if (getenv("LEGENDSVR_TEST_BIND")) {  // (research: the whole skeleton in its bind pose - the mesh as modelled)
        for (int i = 0; i < n; i++) { M3 r = bind_rot(&ps, i); set_bone(bones + i * 16, &r, bind_pos(&ps, i)); }
    } else if (g_mode == BODY_HANDS && vb.first) {
        pose_head(&ps, wm);  // (the eyes still follow the head as the game animates it: crouching, riding)
        hands_pose(&ps, wm, &vb);
        posed[0] = posed[1] = true;
    } else if (g_mode == BODY_GAME) pose_head(&ps, wm);
    else {
        pose(&ps, wm, &vb);
        posed[0] = posed[1] = g_ik && vb.valid && bone_at(&ps, S_HEAD) >= 0;
    }
    socket_update(&ps, wm, &vb, posed);
    if (g_game->title == 0x0100F43008C44000ull && vb.first) mega_update(&ps, (const float *)(uintptr_t)XREG(c, 2), wm, &vb);
    if (vb.first) player_shape(&ps, (const float *)(uintptr_t)XREG(c, 2), wm, &vb);
    if (vb.first) belt_place(&ps, (const float *)(uintptr_t)XREG(c, 2), wm, &vb);
    else g_belt.ok = false;
    uint64_t game = XREG(c, 2);
    XREG(c, 2) = (uint64_t)(uintptr_t)bones;  // (the palette made from the posed copy)
    vr_api->call_original(c, addr);
    XREG(c, 2) = game;
    pthread_mutex_unlock(&one);
    return 1;
}

void vr_body_install(uint64_t title_id) {
    const char *e;
    if ((e = getenv("LEGENDSVR_IK"))) g_ik = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_FINGER_IK"))) g_finger_ik = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_FINGER_LOG"))) g_finger_log = atoi(e);
    if ((e = getenv("LEGENDSVR_BODY"))) g_mode = !strcmp(e, "arms") ? BODY_ARMS : !strcmp(e, "game") ? BODY_GAME : BODY_HANDS;
    if ((e = getenv("LEGENDSVR_HIDE_HEAD"))) g_hide_head = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_BODY_TURN"))) g_turn = (float)atof(e);
    if ((e = getenv("LEGENDSVR_ARM_SCALE"))) g_arm_scale = (float)atof(e) > 0 ? (float)atof(e) : 0;  // ("auto": 0)
    if ((e = getenv("LEGENDSVR_ARM_SPAN"))) g_span = (float)atof(e) > 3.0f ? (float)atof(e) / 100.0f : (float)atof(e);  // (cm, or meters)
    if ((e = getenv("LEGENDSVR_WRIST_OFFSET"))) g_wrist = (float)atof(e);
    if ((e = getenv("LEGENDSVR_PALM_OFFSET"))) g_palm = (float)atof(e);
    if ((e = getenv("LEGENDSVR_HAND_GRIP"))) sscanf(e, "%f %f", &g_hand_lp, &g_hand_tp);
    if ((e = getenv("LEGENDSVR_STILL_UPPER"))) g_still_upper = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_BODY_FOLLOW"))) g_follow = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_GROUND"))) g_ground = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_TEST_BALL_AT_GRIP"))) g_sock_on = atoi(e) == 0;
    for (size_t i = 0; i < sizeof k_games / sizeof *k_games; i++)
        if (k_games[i].title == title_id) g_game = &k_games[i];
    if (!g_game) return;
    vr_api->register_fnhook(g_game->skel_update, skeleton_update);
    vr_api->register_fnhook(g_game->maker, palette_maker);
    {   // (collide.c: the human rig's slots - people are told from Pokémon by them, and shaped by them)
        const int *sl = g_game->slot, *lg = g_game->leg;
        int hs[] = {sl[S_SPINE], sl[S_NECK], sl[S_HEAD], sl[S_ARM_01], sl[S_ARM_01 + 1], sl[S_ARM_02], sl[S_ARM_02 + 1], sl[S_HAND],
                    sl[S_HAND + 1], lg[G_WAIST], lg[G_THIGH], lg[G_THIGH + 1], lg[G_KNEE], lg[G_KNEE + 1], lg[G_FOOT], lg[G_FOOT + 1]};
        vr_collide_install(title_id, hs);
    }
    vr_outfit_install(title_id);  // (the worn outfit's meshes: the belt's band)
    if (g_mode == BODY_HANDS) VLOG("body: in first person just the hands, at the controllers (the drawn pose still)\n");
    else VLOG("body: %s (arms %s, head %s)\n", g_mode == BODY_GAME ? "as the game animates it" : "the player's skeleton posed",
              g_ik && g_mode == BODY_ARMS ? "to the controllers" : "the game's", g_hide_head ? "hidden in first person" : "kept");
}
