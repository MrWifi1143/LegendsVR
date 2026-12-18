// The hands meet bodies: other people and Pokémon. In first person the posed hands (body.c: arms - the IK's target -
// or just the hands) stop at the surface of whoever they reach into instead of passing through them; each hand knows
// what it touches (whose body, where, for how long, how fast it moves across it, how fast it came in), a hand resting on
// or stroking a Pokémon pets it, and a hand hitting a body fast punches it: they react.
//
// Bodies: every skinned skeleton the game poses goes through the palette's maker (body.c palette_maker): the player's is
// posed there, the others come here (vr_collide_record) with their bones (model space), parents, inverse binds,
// palette slots, their place in the world - and the game object they belong to, found from the skeleton update's
// caller (vr_collide_owner):
// - Legends Z-A: the scene node (the update 0x700188e920 is called from 0x7001903ae8 with the node + 0x190 in x21):
//   its name (+0x2b8 / +0x2c0), its components (+0x148..+0x150) - a Pokémon's has one of vtable 0x7003d2a0b0 holding
//   its species (+0x110); its animation's blackboard (component 0x7003c2b008, +0x130) takes the reaction;
// - Legends: Arceus: the model's owner (the update 0x7002a6ba60 called from 0x70029abfec, the owner at [sp + 8]): the
//   model's scene object (vtable 0x700417dc80). The Pokémon's or person's own scene object is another, at the same place,
//   found by its animation component (pla_anim_at: a Pokémon's 0x7004147c18, a person's 0x7004146210): its components
//   listed at +0x1d8..+0x1e0 (each entry the component + 0x48) - a Pokémon's character (0x700413d130) has its
//   PokemonParam at +0x730 (vtable 0x700418ae40; GetMonsNo 0x7002b5be48 / GetFormNo 0x7002b5be50, called on a game
//   thread: its species, so its mesh as in Z-A - Lua-traced 2026-11-21).
// Those near the player are kept, their shape made from their bones each time they are posed:
// - a Pokémon whose model is known (its species -> romfs.c's catalog -> its .trmdl, .trmsh, .trmbf, read once):
//   a capsule per joint fitted to the vertices that joint moves most (their main axis, ends at its 10th / 90th
//   percentiles, the radius their median distance) - carried by the joint as the skinning carries them;
// - other Pokémon (and creatures): a capsule along each bone segment, its radius guessed from the bones (shape_bones);
// - people of the player's rig (the palette slots of body.c's table): a torso (an elliptic capsule from the waist to the
//   neck, as wide as the shoulders), head, arms, legs; people of other rigs as Pokémon without a mesh;
// - not: props of a few bones; Arceus' ride Pokemon while the player rides it (body.c says mounted: the creature at the
//   player's body's own place - or the player's attach component holds it: pla_is_mount). Anything else is kept however
//   close it stands.
// A hand's sample points (its middle, its fingers) inside a shape are taken out to its surface (vr_collide_hand).
//
// Petting: a hand on a Pokémon's upper side (its head, its back), resting there or moving slowly across it, for 0.6 s:
// the Pokémon reacts with a motion of its own, set through its animation's parameters from a game thread (camera.c's
// camera update: vr_collide_game) - Z-A: once_action_int 7 + once_action_trigger on its node's blackboard (its motion
// set's #0_def01_once_action07# = 00550_glad01); Arceus: one_emotion_int 1 (00550_glad01), loop_emotion_bool on +
// one_emotion_trigger, the bool off again the next frame (the net enters "emotion" with it on, picks one_emotion with
// it off), on its animation component - a buzz in that controller, and its own cry (voice types below). Once per 3 s per
// Pokémon.
//
// Punching: a hand coming into a body faster than 2 m/s (its speed into the surface, relative to where the player stands -
// not the player running into it) - the game's own reaction, a hard buzz, a Pokémon's cry; nothing else (no damage, no
// battle, no aggression, friendship as it was). Once a second per body; a punched body isn't petted for 1.5 s after.
// - Z-A Pokémon and townspeople: damage_int 1 + damage_trigger on their blackboard (a Pokémon's motion set's
//   #0_damage01#: 00500_damage01; a townsperson's net has the same parameters); a person without them, the stumble when
//   walked into (the bool move_to_bump, off again 0.6 s later);
// - Arceus Pokémon: damage01_bool + damage01_trigger, the bool off 0.5 s later (damage/00500_damage01_start ..);
// - Arceus people: their upper body's head shake (add_one_action_int 2 + add_one_action_trigger: npc_upperbody_add
//   07002_no01 - the layer every person's set shares).
// Picking up: a squeeze of the grip with the hand on a Pokemon takes hold of it - by its weight (the game's personal
// tables, below): a small one (up to 15 kg: Pikachu) follows that hand, held where it was taken (its place from the hand
// kept, turned as the view turns); a medium one (up to 70 kg: Gardevoir) only with both hands on either side of its trunk,
// and only so high - the lighter the higher (lift_max: 0.5 m at 15 kg, 0.05 m at 60) - the hands held back where it
// stops, its glad motion and cry now and then while it's up; heavier ones and people don't budge (a buzz, a Pokemon's
// cry). While held the hands aren't pushed by it, it's moved where they hold it each frame by the game's own physics
// (below: hold_step / vr_collide_body), its walking stopped; let go (or the hands lost, a menu, an event, a battle, out
// of first person, the player far, its body gone), it's lowered to its ground at 1 m/s and left to the game again. The
// game's L / R (the grips on Touch / Index) aren't sent while a squeeze takes hold of a Pokemon or holds one
// (vr_collide_mask).
// Cries, the game's own calls: Z-A Title/PokeVoice/PlayPokeVoice3D's 0x7000ad029c(&position, species, form, voice type,
// 0) - PLAY_PV_<species> with its FORM and PV switches (voice types, read from the game: 0 INDEX 1 SAD 2 ANGER 3 ATK 4 SPATK
// 5..7 GLAD1..3 8..11 EX1..4 12 ENV) - a pet GLAD1, a punch ANGER; Arceus SoundCommand.PlayPokeVoice2d's 0x7000f91160(
// species, form, type) - PLAY_PV_<species>_<form>_<type> (types 0..4; their names aren't in the game: a pet 0, a punch 2,
// the same order as Z-A's first five assumed). Arceus' field Pokémon have no audio component of their own (only the few
// pooled ones exist), so its cry is 2D - at arm's length that's where it is anyway.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifndef _WIN32
#include <sys/mman.h>
#endif

#include "vrmod.h"
#include "plat.h"

typedef struct { float x, y, z; } V3;
static V3 v3(float x, float y, float z) { return (V3){x, y, z}; }
static V3 add(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static V3 sub(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static V3 mul(V3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
static float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 cross(V3 a, V3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static float len(V3 a) { return sqrtf(dot(a, a)); }
static V3 norm(V3 a) { float l = len(a); return l > 1e-6f ? mul(a, 1.0f / l) : a; }
static V3 at3(const float *f) { return v3(f[0], f[1], f[2]); }
static V3 xform(const float *m, V3 p) {  // (a 4x4 column-major matrix on a point)
    return add(at3(m + 12), add(mul(at3(m), p.x), add(mul(at3(m + 4), p.y), mul(at3(m + 8), p.z))));
}
// rotations: 3x3, columns (a frame's axes in the world)
typedef struct { V3 c[3]; } M3;
static V3 mv(const M3 *m, V3 v) { return add(add(mul(m->c[0], v.x), mul(m->c[1], v.y)), mul(m->c[2], v.z)); }
static V3 mtv(const M3 *m, V3 v) { return v3(dot(m->c[0], v), dot(m->c[1], v), dot(m->c[2], v)); }  // (the transpose's)
static M3 mm(const M3 *a, const M3 *b) { M3 r; for (int i = 0; i < 3; i++) r.c[i] = mv(a, b->c[i]); return r; }
static M3 mt(const M3 *m) {
    M3 r = {{v3(m->c[0].x, m->c[1].x, m->c[2].x), v3(m->c[0].y, m->c[1].y, m->c[2].y), v3(m->c[0].z, m->c[1].z, m->c[2].z)}};
    return r;
}
static M3 m3_id(void) { M3 r = {{v3(1, 0, 0), v3(0, 1, 0), v3(0, 0, 1)}}; return r; }
static M3 m3_axis(V3 ax, float a) {  // (about a unit axis)
    float c = cosf(a), s = sinf(a), t = 1 - c;
    M3 r = {{v3(t * ax.x * ax.x + c, t * ax.x * ax.y + s * ax.z, t * ax.x * ax.z - s * ax.y),
             v3(t * ax.x * ax.y - s * ax.z, t * ax.y * ax.y + c, t * ax.y * ax.z + s * ax.x),
             v3(t * ax.x * ax.z + s * ax.y, t * ax.y * ax.z - s * ax.x, t * ax.z * ax.z + c)}};
    return r;
}
static M3 m3_rotv(V3 w) { float a = len(w); return a > 1e-7f ? m3_axis(mul(w, 1.0f / a), a) : m3_id(); }  // (a rotation vector's)
static V3 m3_log(const M3 *m) {  // (its rotation vector)
    float tr = m->c[0].x + m->c[1].y + m->c[2].z, ca = fminf(fmaxf((tr - 1) * 0.5f, -1), 1), a = acosf(ca);
    V3 v = v3(m->c[1].z - m->c[2].y, m->c[2].x - m->c[0].z, m->c[0].y - m->c[1].x);
    if (a < 1e-4f) return mul(v, 0.5f);
    if (a > 3.14f) {  // (near a half turn: the axis from the diagonal)
        V3 d = v3(sqrtf(fmaxf((m->c[0].x + 1) * 0.5f, 0)), sqrtf(fmaxf((m->c[1].y + 1) * 0.5f, 0)), sqrtf(fmaxf((m->c[2].z + 1) * 0.5f, 0)));
        if (m->c[1].x < 0) d.y = -d.y;
        if (m->c[2].x < 0) d.z = -d.z;
        return mul(norm(d), a);
    }
    return mul(v, a / (2 * sinf(a)));
}
static M3 m3_between(V3 a, V3 b, float maxa) {  // (the least turn taking direction a to b - at most maxa)
    V3 ax = cross(a, b);
    float s = len(ax), c = dot(a, b), ang = atan2f(s, c);
    if (s < 1e-6f) return m3_id();
    return m3_axis(mul(ax, 1.0f / s), fminf(ang, maxa));
}
static M3 m3_frame(V3 f, V3 p) {  // (a hand's: fingers, palm, their cross - kept square)
    f = norm(f);
    p = norm(sub(p, mul(f, dot(p, f))));
    M3 r = {{f, p, cross(f, p)}};
    return r;
}
static M3 m3_of(const float *m) {  // (a 4x4's rotation, its scale taken out)
    M3 r = {{norm(at3(m)), norm(at3(m + 4)), norm(at3(m + 8))}};
    r.c[1] = norm(sub(r.c[1], mul(r.c[0], dot(r.c[1], r.c[0]))));
    r.c[2] = cross(r.c[0], r.c[1]);
    return r;
}
static V3 xinv(const float *m, V3 p) {  // (a 4x4's inverse on a point: any 3x3, by its adjugate)
    V3 a = at3(m), b = at3(m + 4), c = at3(m + 8), d = sub(p, at3(m + 12));
    float det = dot(a, cross(b, c));
    if (fabsf(det) < 1e-12f) return v3(0, 0, 0);
    return mul(v3(dot(d, cross(b, c)), dot(d, cross(c, a)), dot(d, cross(a, b))), 1.0f / det);
}
static double now_s(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}
// game memory read through the kernel: a bad address is a failed read, never a crash (for objects not yet trusted)
static bool rd(uint64_t a, void *o, size_t n) {
    if (a < 0x10000) return false;
    return vr_read_mem(a, o, n);
}
static uint64_t rd64(uint64_t a) { uint64_t v = 0; return rd(a, &v, 8) ? v : 0; }

// ---- per game
typedef struct {
    uint64_t title;
    uint64_t owner_lr;  // (the skeleton update's caller: its return address)
    int owner_reg;      // (the owner in this register at the update (adjusted by owner_adj); -1: at [sp + owner_sp])
    int64_t owner_adj;
    int owner_sp;
    uint64_t owner_vt;  // (its vtable)
} CGame;
static const CGame k_cgames[] = {
    {0x0100F43008C44000ull, 0x7001903aecull, 21, -0x190, 0, 0x7003be0d28ull},  // Legends Z-A: the scene node
    {0x01001F5010DFA000ull, 0x70029abff0ull, -1, 0, 8, 0x700417dc80ull},      // Legends: Arceus: the model's owner
};
static const CGame *g_cg;
static bool g_za;
// Z-A's nodes
#define ZA_SPECIES_VT 0x7003d2a0b0ull  // (a Pokémon's component: +0x110 its species)
#define ZA_PARAMS_VT 0x7003c2b008ull   // (the animation's parameters: +0x130 the blackboard)
#define ZA_BB_VT 0x7003c2b7a8ull
#define ZA_BB_SET_INT 0x700010aad4ull  // (x0 the blackboard, x1 -> {u8 1, u32 index at +4}, w2 the value)
#define ZA_BB_SET_TRIGGER 0x700010ba8cull
#define ZA_BB_SET_BOOL 0x700010e8b8ull
#define ZA_CRY_3D 0x7000ad029cull     // (x0 -> the place (16 bytes), w1 species, w2 form, w3 voice type, w4 0: its playing id)
#define PLA_CRY_2D 0x7000f91160ull    // (w0 species, w1 form, w2 type: its playing id)
#define PLA_MONSNO 0x7002b5be48ull    // (x0 a PokemonParam: its species / form)
#define PLA_FORMNO 0x7002b5be50ull
#define PLA_POKECHR_VT 0x700413d130ull  // (a Pokémon's character component: +0x730 its PokemonParam)
#define PLA_PARAM_VT 0x700418ae40ull
#define PLA_PERSON_ANIM_VT 0x7004146210ull
enum { CRY_GLAD = 5, CRY_ANGER = 2 };  // (Z-A's voice types; Arceus: 0 and 2)

// The human slots (body.c's table): spine, neck, head, arm_01 L R, arm_02 L R, hand L R, waist, thigh L R, knee L R, foot L R
enum { H_SPINE, H_NECK, H_HEAD, H_ARM1, H_ARM2 = H_ARM1 + 2, H_HAND = H_ARM2 + 2, H_WAIST = H_HAND + 2, H_THIGH, H_KNEE = H_THIGH + 2,
       H_FOOT = H_KNEE + 2, H_N = H_FOOT + 2 };
static int g_hslot[H_N];
static bool g_on = true;    // (LEGENDSVR_COLLIDE=0: the hands go through bodies, as before - a test's A/B)
static bool g_mesh = true;  // (LEGENDSVR_COLLIDE_MESH=0: Pokémon shaped from their bones only - a test's A/B)
static bool g_pet = true;   // (LEGENDSVR_PET=0: no petting)
static bool g_punch = true; // (LEGENDSVR_PUNCH=0: no punching)
static bool g_cry = true;   // (LEGENDSVR_CRY=0: no cries - a test's A/B)
static int g_log;           // (LEGENDSVR_COLLIDE_LOG=<presents>: the bodies near and each hand's contact, every that many)

// ---- the shapes: capsules (a to b, radius r; an elliptic one wider along e by k - a torso)
typedef struct { V3 a, b; float r, k; V3 e; int16_t bone; uint8_t part; float ro; int16_t mc; float rh; } Cap;  // (rh: the hands' radius - the
// mesh's visible surface (85% of its vertices within), not its middle; 0: r)  // (ro: the farthest of its vertices from a..b - a crest, hair; 0: r)
enum { PART_BODY, PART_HEAD, PART_LIMB };
// a joint's capsule from the mesh: its ends in that joint's frame (the bind's inverse applied), its radius (model units)
typedef struct { int16_t bone; float a[3], b[3], r, ro; int np; float (*pt)[3]; float rh; } MCap;  // (ro: its farthest vertex from a..b; pt: its vertices,
// up to 256 spread over them, in the joint's frame - its visible surface: the camera and the hands keep off them)

// ---- what's known of a skeleton (by its inverse binds - the model's - and bone count): kind, size, shapes
enum { K_NONE, K_HUMAN, K_POKE };
#define NINFO 96
#define MAXB 512
typedef struct {
    const float *inv; int n;
    int kind;
    float reach, height;   // (model units: the farthest bone from the root in the bind pose; the bind's top over its lowest)
    int hb[H_N];           // (people of the player's rig: their slots' bones)
    float hs;              // (... half the shoulders' width)
    float *rad;            // (from the bones: each bone segment's radius - the segment from its parent; 0 none)
    uint8_t *part;
    int species, form;     // (Z-A: its Pokémon, from its node)
    int mesh;              // (0 not asked, 1..3 reading its files, 4 shaped from them, -1 not to be had)
    char path[3][256];     // (its .trmdl, .trmsh, .trmbf)
    MCap *mc; int nmc;
    float fit;             // (the mesh shape's mean distance from its vertices, model units)
    uint64_t used;
} Info;
static Info g_info[NINFO];

// ---- the bodies near the player (written by the palette's makers, read by the player's posing)
#define NBODY 24
#define MAXCAP 200
typedef struct {
    uint64_t sk, present;  // (0: free)
    uint64_t owner;        // (its game object as the update's caller had it; 0 not known)
    uint64_t checked;      // (the owner whose details below were read)
    int kind, info, species;
    char name[48];
    V3 root, lo, hi;       // (world: where it stands; its shapes' bounds)
    float scale;           // (world units per model unit)
    int ncap;
    Cap cap[MAXCAP];
    double next_pet;       // (no petting reaction before then)
    double next_punch;     // (no punch reaction before then)
    int form;
    V3 fwd;                // (world: which way it faces, level)
    double next_heavy;     // (a grip on it too heavy to lift: its cry not again before then)
    uint64_t bb;           // (Z-A: its animation's blackboard - its wait_int: in a battle?)
    uint64_t pres[4], pres_id[4];  // (Z-A: its physics presences (the NPC / Pokemon layers): out of the player's step in first person)
    int npres;
    uint64_t pres_tried;   // (the present they were last looked for)
} Body;
static Body g_bodies[NBODY];
static float g_bm[NBODY][MAXB * 16], g_bwm[NBODY][16];  // (each body's bones (model space) and world matrix as last recorded: a grab's joint)
static int g_bn[NBODY];
static volatile uint64_t g_held_sk;  // (the body held in the hands (picking up, below): kept however close it comes)
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile float g_player[3];
static volatile uint64_t g_player_present;

// ---- each hand's contact, and its petting
typedef struct {
    bool on;              // (touching now)
    uint64_t sk;          // (whose body)
    int kind, part, bone, species;
    V3 point, normal;     // (world: the body's surface where the hand is, its outward normal there)
    float depth;          // (how far the hand was asked into it: world units)
    double since, last;   // (seconds: contact began; last frame in contact)
    float speed;          // (the hand's speed across the surface, world units a second - smoothed)
    V3 prev;
    float push;           // (the shift given the hand this frame)
    double pet_since, pet_last;  // (petting: on the upper side, gently, since then; last such frame)
    float vin;            // (how fast it came into the surface as the touch began, world units a second)
    bool punched;         // (this touch: punched / measured)
    float vmax;           // (... its speed then, any way)
    double punch_t;       // (its last punch: no petting for a while after)
    V3 rel0, n0;          // (where the touch began, from the body's root, and the normal there: how far the hand goes on past it -
                          // shoving; a shape's own depth tops out at its radius, a hand past its axis would come out the far side)
} Contact;
// each hand's velocity (relative to the player's place), the last few frames: a touch's speed into the surface is the
// fastest of them toward it
#define NVEL 4
static struct { V3 v[NVEL]; double t[NVEL]; int k; } g_vel[2];
static Contact g_ct[2];
static pthread_mutex_t g_ct_lock = PTHREAD_MUTEX_INITIALIZER;

// ---- reactions waiting for a game thread (vr_collide_game)
enum { R_PET, R_PUNCH, R_GLAD, R_HEAVY };  // (glad: the motion without the cry; heavy: the cry only)
typedef struct { uint64_t owner, sk; int species, form, what, kind; V3 at; double t; } React;
static React g_rq[8];
static int g_nrq;
// Arceus: a Pokémon's animation component (vtable 0x7004147c18: the setters below take its parameters by name hash)
// isn't reachable from its skeleton or model owner; from it the owner is: its entity's component slice [+0x1a8],
// whose first entry (+0x18) is the owner + 0x50. They're allocated page-aligned, so they're found by a look at the
// first word of every page of the guest heap's mapped ranges (/proc/self/maps; ~ms) - matched to the petted body by
// the owner's place (+0xa0). (Lua-traced 2026-11-21: all 7 found page-aligned, Lucario's at its place.)
#define PLA_ANIM_VT 0x7004147c18ull
#define PLA_OWNER_VT 0x700417dc80ull
#define PLA_SET_INT 0x7001951334ull  // (x0 the component, x1 -> the name's FNV-1a 64, w2 / s0 the value)
#define PLA_SET_BOOL 0x700195bd74ull
#define PLA_SET_TRIGGER 0x700194f4d4ull
typedef struct { uint64_t actl; int step; double t0; int species; } Emote;
static Emote g_em[4];
static void scan_ask(void);
static int g_pla_mode = 1;  // (LEGENDSVR_PET_PLA: 1 glad - the emotion's trigger with loop_emotion_bool, the bool off the next frame; 2 the same off two frames later; 3 notice (idle_emotion 1))

// cost (LEGENDSVR_COLLIDE_LOG): time spent recording and pushing, per present
static double g_t_rec, g_t_push;
static float g_nearest = 99;  // (the nearest other body's distance, m - the log)
static int g_n_rec, g_n_calls;

static V3 bind_pos(const float *inv, int bone) {  // (-R^T t of the inverse bind: the bone's place in the bind pose)
    const float *a = inv + bone * 16;
    V3 t = at3(a + 12);
    return mul(v3(dot(at3(a), t), dot(at3(a + 4), t), dot(at3(a + 8), t)), -1.0f);
}
static V3 bind_point(const float *iv, V3 l) {  // (a point in a joint's frame back in the bind: the inverse bind undone)
    V3 q = sub(l, at3(iv + 12));
    return v3(dot(at3(iv), q), dot(at3(iv + 4), q), dot(at3(iv + 8), q));
}

// Pokémon without a mesh: each bone segment a capsule, its radius from the bones alone - a bone's thickness taken from
// how far the bones that branch off its parent sit (a trunk's limbs, a head's ears: at its surface), else from the
// segment's length. (Tuned on 65 of Z-A's Pokémon against their meshes: the vertices' median distance from the shape
// 3.6 cm - from the mesh 1.5 cm; testout/vr-collision/tools/tune.py.)
static void shape_bones(Info *in, const int16_t *par, const int16_t *slots) {
    int n = in->n;
    in->rad = calloc((size_t)n, sizeof(float));
    in->part = calloc((size_t)n, 1);
    static __thread V3 bp[MAXB];
    static __thread int nkid[MAXB];
    for (int i = 0; i < n; i++) bp[i] = bind_pos(in->inv, i), nkid[i] = 0;
    for (int i = 0; i < n; i++) if (par[i] >= 0 && par[i] < n && slots[i] >= 0) nkid[par[i]]++;
    float H = fmaxf(in->height, 0.05f);
    for (int i = 0; i < n; i++) {
        int p = par[i];
        if (p < 0 || p >= n || slots[i] < 0 || slots[p] < 0) continue;
        float L = len(sub(bp[i], bp[p]));
        if (L < 0.012f * H) continue;  // (a joint on top of its parent: the face's, the eyelids')
        float dk[32];
        int nd = 0;
        for (int k = 0; k < n && nd < 32; k++)
            if (par[k] == p && k != i && slots[k] >= 0) dk[nd++] = len(sub(bp[k], bp[p]));
        float r = 0.2f * L;
        if (nd >= 2) {
            for (int a = 1; a < nd; a++) for (int b = a; b > 0 && dk[b] < dk[b - 1]; b--) { float t = dk[b]; dk[b] = dk[b - 1]; dk[b - 1] = t; }
            r = fmaxf(r, 0.6f * dk[nd / 2]);
        }
        in->rad[i] = fminf(fmaxf(r, 0.04f * H), 0.3f * H);
        in->part[i] = nkid[i] == 0 ? PART_LIMB : PART_BODY;
    }
}

// ---- a Pokémon's shape from its mesh: a capsule per joint (see the top)
static int cmpf(const void *a, const void *b) { float x = *(const float *)a, y = *(const float *)b; return x < y ? -1 : x > y; }
static float seg_dist(V3 p, V3 a, V3 b) {
    V3 ab = sub(b, a);
    float L2 = dot(ab, ab), t = L2 > 1e-12f ? fminf(fmaxf(dot(sub(p, a), ab) / L2, 0), 1) : 0;
    return len(sub(p, add(a, mul(ab, t))));
}
static void shape_mesh(Info *in, const float *pos, const uint8_t *jnt, const float *wt, uint32_t nv, const int16_t *slots) {
    int sbone[256];
    for (int j = 0; j < 256; j++) sbone[j] = -1;
    for (int b = 0; b < in->n; b++) if (slots[b] >= 0 && slots[b] < 256 && sbone[slots[b]] < 0) sbone[slots[b]] = b;
    uint8_t *dom = malloc(nv);
    int cnt[256] = {0};
    float ylo = 1e9f, yhi = -1e9f;
    for (uint32_t v = 0; v < nv; v++) {
        int k = 0;
        for (int c = 1; c < 4; c++) if (wt[4 * v + c] > wt[4 * v + k]) k = c;
        dom[v] = jnt[4 * v + k], cnt[dom[v]]++;
        ylo = fminf(ylo, pos[3 * v + 1]), yhi = fmaxf(yhi, pos[3 * v + 1]);
    }
    // (the right model? about as tall as its skeleton - between half and three times its joints' height - and its
    // vertices' joints all the skeleton's)
    float mh = yhi - ylo;
    uint32_t lost = 0;
    for (int j = 0; j < 256; j++) if (sbone[j] < 0) lost += (uint32_t)cnt[j];
    if ((in->height > 1e-3f && (mh < 0.5f * in->height || mh > 3.0f * in->height + 0.05f)) || lost > nv / 20) {
        VLOG("collide: #%d's mesh (%.2f high, %u of %u vertices on joints it hasn't) doesn't fit its skeleton (%.2f high): shaped from the bones\n",
             in->species, mh, lost, nv, in->height);
        free(dom), in->mesh = -1;
        return;
    }
    in->mc = calloc(256, sizeof(MCap)), in->nmc = 0;
    float *t = malloc(nv * sizeof(float)), *d = malloc(nv * sizeof(float));
    V3 *pv = malloc(nv * sizeof(V3));
    for (int j = 0; j < 256; j++) {
        if (cnt[j] < 6 || sbone[j] < 0) continue;
        int m = 0;
        V3 c = v3(0, 0, 0);
        for (uint32_t v = 0; v < nv; v++) if (dom[v] == j) pv[m] = at3(pos + 3 * v), c = add(c, pv[m]), m++;
        c = mul(c, 1.0f / (float)m);
        float C[6] = {0};  // (covariance: xx xy xz yy yz zz)
        for (int i = 0; i < m; i++) {
            V3 q = sub(pv[i], c);
            C[0] += q.x * q.x, C[1] += q.x * q.y, C[2] += q.x * q.z, C[3] += q.y * q.y, C[4] += q.y * q.z, C[5] += q.z * q.z;
        }
        V3 u = v3(0.577f, 0.577f, 0.577f);  // (the main axis: power iteration)
        for (int it = 0; it < 40; it++) {
            V3 w = v3(C[0] * u.x + C[1] * u.y + C[2] * u.z, C[1] * u.x + C[3] * u.y + C[4] * u.z, C[2] * u.x + C[4] * u.y + C[5] * u.z);
            if (len(w) < 1e-12f) break;
            u = norm(w);
        }
        for (int i = 0; i < m; i++) t[i] = dot(sub(pv[i], c), u);
        qsort(t, (size_t)m, sizeof(float), cmpf);
        V3 A = add(c, mul(u, t[m / 10])), B = add(c, mul(u, t[m - 1 - m / 10]));
        for (int i = 0; i < m; i++) d[i] = seg_dist(pv[i], A, B);
        qsort(d, (size_t)m, sizeof(float), cmpf);
        float r = d[m / 2], L = len(sub(B, A)), rh = d[(m * 85) / 100];
        if (L > 2 * r) A = add(A, mul(u, 0.5f * r)), B = sub(B, mul(u, 0.5f * r));  // (a capsule's ends round past A, B)
        float ro = r;  // (its farthest vertex: a crest, a blade of hair, an ear's tip - what the eyes must keep off)
        int nout = 0;
        for (int i = 0; i < m; i++) { float dd = seg_dist(pv[i], A, B); ro = fmaxf(ro, dd); nout += dd > r; }
        int b = sbone[j];
        const float *iv = in->inv + b * 16;  // (into the joint's frame: the skinning's palette = bone x inverse bind)
        V3 la = xform(iv, A), lb = xform(iv, B);
        MCap mcp = {(int16_t)b, {la.x, la.y, la.z}, {lb.x, lb.y, lb.z}, r, ro, 0, NULL, rh};
        nout = m;  // (all of them - the surface where it's narrower than the shape too: the back of a head)
        if (nout) {  // (the vertices: the farthest out of each run of nout / 256)
            int every = (nout + 255) / 256, seen = 0;
            mcp.pt = malloc(256 * sizeof *mcp.pt);
            V3 best = v3(0, 0, 0);
            float bd = -1;
            for (int i = 0; i < m && mcp.pt; i++) {
                float dd = seg_dist(pv[i], A, B);
                if (dd > bd) bd = dd, best = pv[i];
                if (++seen % every == 0 || seen == nout) {
                    if (mcp.np < 256) { V3 q = xform(iv, best); mcp.pt[mcp.np][0] = q.x, mcp.pt[mcp.np][1] = q.y, mcp.pt[mcp.np][2] = q.z, mcp.np++; }
                    bd = -1;
                }
            }
        }
        in->mc[in->nmc++] = mcp;
    }
    // (how well it fits: the vertices' mean distance from the shape's surface, in the bind)
    double sum = 0;
    int ns = 0;
    for (uint32_t v = 0; v < nv; v += 7) {
        V3 p = at3(pos + 3 * v);
        float best = 1e9f;
        for (int k = 0; k < in->nmc; k++) {
            const MCap *mc = &in->mc[k];
            const float *iv = in->inv + mc->bone * 16;
            best = fminf(best, fabsf(seg_dist(p, bind_point(iv, at3(mc->a)), bind_point(iv, at3(mc->b))) - mc->r));
        }
        sum += best, ns++;
    }
    in->fit = ns ? (float)(sum / ns) : 0;
    free(dom), free(t), free(d), free(pv);
    in->mesh = in->nmc >= 3 ? 4 : -1;
    VLOG("collide: #%d shaped from its mesh: %d capsules from %u vertices, %.1f cm from them on average\n", in->species, in->nmc, nv,
         in->fit * 100);
}

// one step of reading a Pokémon's model files (romfs.c: each is read on a game thread, a frame or more later)
static void mesh_step(Info *in, const int16_t *slots) {
    if (!g_mesh || in->kind != K_POKE || in->species <= 0 || in->mesh < 0 || in->mesh >= 4) return;
    size_t n = 0;
    if (in->mesh == 0) {
        char stem[140];
        int st = vr_model_stem(in->species, in->form, stem, sizeof stem);
        if (st < 0) { in->mesh = -1; VLOG("collide: #%d form %d not in the catalog: shaped from the bones\n", in->species, in->form); return; }
        if (st == 0) return;
        snprintf(in->path[0], sizeof in->path[0], "%s.trmdl", stem);
        in->mesh = 1;
    }
    if (in->mesh == 1) {
        const uint8_t *d = vr_romfs_get(in->path[0], &n);
        char nm[96];
        if (!d) { if (vr_romfs_failed(in->path[0])) in->mesh = -1, VLOG("collide: %s not read\n", in->path[0]); return; }
        bool ok = vr_trmdl_mesh(d, n, nm, sizeof nm);
        const char *sl = strrchr(in->path[0], '/');
        char dir[160];
        snprintf(dir, sizeof dir, "%.*s", sl ? (int)(sl - in->path[0] + 1) : 0, in->path[0]);
        if (ok) snprintf(in->path[1], sizeof in->path[1], "%s%s", dir, nm);
        vr_romfs_drop(in->path[0]);
        if (!ok) { in->mesh = -1; VLOG("collide: %s has no mesh named\n", in->path[0]); return; }
        in->mesh = 2;
    }
    if (in->mesh == 2) {
        const uint8_t *d = vr_romfs_get(in->path[1], &n);
        char nm[96];
        if (!d) { if (vr_romfs_failed(in->path[1])) in->mesh = -1, VLOG("collide: %s not read\n", in->path[1]); return; }
        if (!vr_trmsh_buffer(d, n, nm, sizeof nm)) { in->mesh = -1, VLOG("collide: %s has no buffer named\n", in->path[1]); vr_romfs_drop(in->path[1]); return; }
        const char *sl = strrchr(in->path[1], '/');
        char dir[160];
        snprintf(dir, sizeof dir, "%.*s", sl ? (int)(sl - in->path[1] + 1) : 0, in->path[1]);
        snprintf(in->path[2], sizeof in->path[2], "%s%s", dir, nm);
        in->mesh = 3;
    }
    if (in->mesh == 3) {
        size_t mn = 0;
        const uint8_t *m = vr_romfs_get(in->path[1], &mn), *b = vr_romfs_get(in->path[2], &n);
        if (!m || !b) {
            if (vr_romfs_failed(in->path[1]) || vr_romfs_failed(in->path[2])) in->mesh = -1, VLOG("collide: %s / its buffer not read\n", in->path[1]);
            return;
        }
        float *pos, *wt;
        uint8_t *jnt;
        uint32_t nv;
        if (vr_skin_mesh_mem(m, mn, b, n, &pos, &jnt, &wt, &nv)) shape_mesh(in, pos, jnt, wt, nv, slots), free(pos), free(jnt), free(wt);
        else in->mesh = -1;
        vr_romfs_drop(in->path[1]), vr_romfs_drop(in->path[2]);
        if (in->mesh < 0) VLOG("collide: #%d's mesh not used (%s): shaped from the bones\n", in->species, in->path[1]);
    }
}

static int info_of(const float *inv, int n, const int16_t *par, const int16_t *slots, uint64_t present) {
    int free_at = -1, old = 0;
    for (int i = 0; i < NINFO; i++) {
        if (g_info[i].inv == inv && g_info[i].n == n) { g_info[i].used = present; return i; }
        if (!g_info[i].inv && free_at < 0) free_at = i;
        if (g_info[i].used < g_info[old].used) old = i;
    }
    int k = free_at >= 0 ? free_at : old;
    Info *in = &g_info[k];
    for (int i = 0; in->mc && i < in->nmc; i++) free(in->mc[i].pt);
    free(in->rad), free(in->part), free(in->mc);
    memset(in, 0, sizeof *in);
    in->inv = inv, in->n = n, in->used = present;
    float lo = 1e9f, hi = -1e9f, reach = 0;
    for (int i = 0; i < n; i++) {
        V3 p = bind_pos(inv, i);
        lo = fminf(lo, p.y), hi = fmaxf(hi, p.y), reach = fmaxf(reach, len(p));
    }
    in->height = hi - lo, in->reach = reach;
    // a person of the player's rig: its slots there, the head over the neck over the spine, the arms either side
    int sb[256];
    for (int s = 0; s < 256; s++) sb[s] = -1;
    int nslots = 0;
    for (int i = 0; i < n; i++) if (slots[i] >= 0 && slots[i] < 256) sb[slots[i]] = i, nslots++;
    bool human = n >= 60;
    for (int h = 0; h < H_N && human; h++) {
        int s = g_hslot[h];
        in->hb[h] = s >= 0 && s < 256 ? sb[s] : -1;
        if (in->hb[h] < 0 && h < H_WAIST) human = false;
    }
    if (human) {
        V3 sp = bind_pos(inv, in->hb[H_SPINE]), nk = bind_pos(inv, in->hb[H_NECK]), hd = bind_pos(inv, in->hb[H_HEAD]);
        V3 l = bind_pos(inv, in->hb[H_ARM1]), r = bind_pos(inv, in->hb[H_ARM1 + 1]);
        in->hs = 0.5f * len(sub(l, r));
        human = hd.y > nk.y && nk.y > sp.y && fabsf(l.x + r.x) < 0.2f * in->hs && fabsf(l.x - r.x) > 0.1f && in->height > 1.0f;
    }
    if (nslots >= 16 && in->height > 0.05f) shape_bones(in, par, slots);  // (also a person's, should its node say Pokémon)
    in->kind = human ? K_HUMAN : in->rad ? K_POKE : K_NONE;
    if (in->kind != K_NONE)
        VLOG("collide: skeleton of %d bones (%d skinned) - %s, %.2f high\n", n, nslots, in->kind == K_HUMAN ? "the player's rig" : "a creature",
             in->height);
    return k;
}

static int body_slot(uint64_t sk, uint64_t present) {
    int free_at = -1, old = 0;
    for (int i = 0; i < NBODY; i++) {
        if (g_bodies[i].sk == sk) return i;
        if ((!g_bodies[i].sk || present - g_bodies[i].present > 30) && free_at < 0) free_at = i;
        if (g_bodies[i].present < g_bodies[old].present) old = i;
    }
    return free_at >= 0 ? free_at : old;
}

// The skeleton about to be posed (body.c's hook on the game's skeleton update): its game object, from the caller (0:
// not known). Hot - every skeleton, every frame: nothing read but the caller's registers and stack; checked later.
uint64_t vr_collide_owner(struct Cpu *c) {
    const uint64_t *x = (const uint64_t *)c;
    if (!g_cg || x[30] != g_cg->owner_lr) return 0;
    if (g_cg->owner_reg >= 0) return x[g_cg->owner_reg] + (uint64_t)g_cg->owner_adj;
    uint64_t sp = *(const uint64_t *)((const uint8_t *)c + 256);
    return *(const uint64_t *)(uintptr_t)(sp + (uint64_t)g_cg->owner_sp);
}

// a body's owner looked at (once per owner): Z-A - its name, species; a Pokémon's node makes it one whatever its rig
// Arceus: a Pokémon's species, asked of the game on a game thread (vr_collide_game) by its owner - kept by owner and
// skeleton (an owner's memory taken by another later is another skeleton)
#define NSPC 64
static struct { uint64_t owner, sk; int state, species, form; V3 at; double t0, tried; } g_spc[NSPC];  // (state 0 asked, 1 known, -1 not a Pokémon)
static int g_nspc;
static pthread_mutex_t g_spc_lock = PTHREAD_MUTEX_INITIALIZER;
static int spc_get(uint64_t owner, uint64_t sk, V3 at, int *form) {  // (its species; 0 not known (yet: asked), -1 none)
    int r = 0, k = -1;
    pthread_mutex_lock(&g_spc_lock);
    for (int i = 0; i < g_nspc; i++) if (g_spc[i].owner == owner && g_spc[i].sk == sk) k = i;
    if (k >= 0) r = g_spc[k].state > 0 ? g_spc[k].species : g_spc[k].state < 0 ? -1 : 0, *form = g_spc[k].form, g_spc[k].at = at;
    else {
        k = g_nspc < NSPC ? g_nspc++ : (int)(owner >> 4) % NSPC;
        g_spc[k].owner = owner, g_spc[k].sk = sk, g_spc[k].state = 0, g_spc[k].species = 0, g_spc[k].form = 0;
        g_spc[k].at = at, g_spc[k].t0 = now_s(), g_spc[k].tried = 0;
    }
    pthread_mutex_unlock(&g_spc_lock);
    return r;
}
// an owner's component of that vtable (Arceus: listed at +0x1d8..+0x1e0, each entry the component + 0x48); 0 none
static uint64_t pla_comp(uint64_t owner, uint64_t vt) {
    uint64_t be[2], list[64];
    if (!rd(owner + 0x1d8, be, 16) || be[1] <= be[0] || be[1] - be[0] > sizeof list || !rd(be[0], list, be[1] - be[0])) return 0;
    for (size_t i = 0; i < (be[1] - be[0]) / 8; i++)
        if (list[i] > 0x48 && rd64(list[i] - 0x48) == vt) return list[i] - 0x48;
    return 0;
}
static void spc_step(struct Cpu *c);

static uint64_t za_blackboard(uint64_t node);
static void owner_read(Body *b, Info *in) {
    b->checked = b->owner, b->species = 0, b->name[0] = 0;
    if (!b->owner || rd64(b->owner) != g_cg->owner_vt) { b->owner = 0; return; }
    if (!g_za) return;
    uint64_t np = rd64(b->owner + 0x2b8), nl = rd64(b->owner + 0x2c0);
    if (np && nl && nl < sizeof b->name && rd(np, b->name, nl)) b->name[nl] = 0;
    uint64_t cb = rd64(b->owner + 0x148), ce = rd64(b->owner + 0x150), comps[128];
    uint16_t form = 0;
    if (cb && ce > cb && ce - cb <= sizeof comps && rd(cb, comps, ce - cb))
        for (size_t i = 0; i < (ce - cb) / 8; i++) {
            uint32_t sp = 0;
            if (rd64(comps[i]) == ZA_SPECIES_VT && rd(comps[i] + 0x110, &sp, 4) && sp > 0 && sp < 2000)
                b->species = (int)sp, rd(comps[i] + 0x114, &form, 2);
        }
    b->form = form < 64 ? form : 0;
    b->bb = b->species > 0 ? za_blackboard(b->owner) : 0;
    if (b->species > 0 && in->rad) {
        in->kind = K_POKE;
        if (in->species != b->species) in->species = b->species, in->form = form < 64 ? form : 0, in->mesh = 0;
    }
}

// ---- Z-A's battles (the field's: no screen of their own, the player walks on): every character's animation blackboard has
// wait_int - 3 is "battle wait" (its motion set's #0_battlewait#_loop: the wait between moves) for the trainer and both
// Pokemon in a battle, set as it starts and put back (1 / 2) as it ends - the player's own 3 means the player is in one.
// Its value isn't kept in the blackboard (only who listens to it), so each set is caught on its way in: the int setter
// 0x700010aad4 (x0 the blackboard, x1 -> {u8 1, u32 index}, w2 the value), the index's name hash checked.
// (Lua-traced 2026-11-21, a wild Gastly fought in Lumiose's cemetery: the partner, the player, the Gastly to 3 as Totodile
// attacked.) No Pokemon is picked up, petted or punched while the player battles, nor one in a battle of its own; one
// held is let go when a battle starts. (Arceus' battles have their own screen: vr_in_event.)
#define NWAIT 128
static struct { uint64_t bb; int val; } g_wait[NWAIT];
static int g_nwait;
static uint64_t g_wait_hash;
static volatile uint64_t g_player_owner, g_player_bb;
static volatile bool g_za_battle;
static pthread_mutex_t g_wait_lock = PTHREAD_MUTEX_INITIALIZER;  // (after g_lock when both)
static int bb_int_hook(struct Cpu *c, uint64_t addr) {
    (void)addr;
    const uint64_t *x = (const uint64_t *)c;
    uint64_t bb = x[0], key = x[1];
    if (bb < 0x10000 || key < 0x10000 || *(const uint64_t *)(uintptr_t)bb != ZA_BB_VT) return 0;
    uint32_t idx = *(const uint32_t *)(uintptr_t)(key + 4);
    uint64_t tb = *(const uint64_t *)(uintptr_t)(bb + 0x68), te = *(const uint64_t *)(uintptr_t)(bb + 0x70);
    if (!tb || (uint64_t)idx * 0x40 + 8 > te - tb || *(const uint64_t *)(uintptr_t)(tb + (uint64_t)idx * 0x40) != g_wait_hash) return 0;
    int v = (int)(uint32_t)x[2];
    pthread_mutex_lock(&g_wait_lock);
    int k = -1;
    for (int i = 0; i < g_nwait; i++) if (g_wait[i].bb == bb) k = i;
    if (k < 0) k = g_nwait < NWAIT ? g_nwait++ : (int)((bb >> 6) % NWAIT);
    int was = g_wait[k].bb == bb ? g_wait[k].val : 0;
    g_wait[k].bb = bb, g_wait[k].val = v;
    pthread_mutex_unlock(&g_wait_lock);
    if (bb == g_player_bb && (v == 3) != g_za_battle) {
        g_za_battle = v == 3;
        VLOG("battle: %s (the player's wait_int %d, present %llu)\n", v == 3 ? "the player is in one - no Pokemon picked up, petted or punched" :
             "over", v, (unsigned long long)vr_present_count);
    } else if ((v == 3) != (was == 3)) VLOG("battle: blackboard %llx's wait_int %d%s\n", (unsigned long long)bb, v, v == 3 ? " - in a battle" : "");
    return 0;
}
static int wait_of(uint64_t bb) {  // (0 not known)
    int v = 0;
    pthread_mutex_lock(&g_wait_lock);
    for (int i = 0; bb && i < g_nwait; i++) if (g_wait[i].bb == bb) v = g_wait[i].val;
    pthread_mutex_unlock(&g_wait_lock);
    return v;
}
static bool g_battles = true;  // (LEGENDSVR_ZA_BATTLES=0: battles not looked at - the old way, a test's A/B)
// The player's own wait_int isn't always set in a first-person fight (one ended by a single hit, no lock-on): a Pokemon
// fighting within BATTLE_NEAR of the player - your partner at your side, or the one it fights - counts as the player's
// battle too (vr_collide_player keeps it, once a present)
#define BATTLE_NEAR 12.0f
static volatile bool g_near_battle;
static bool player_battle(void) { return g_za && g_battles && (g_za_battle || g_near_battle); }
static bool in_battle(const Body *b) {  // (no taking hold, petting or punching: the player's battle, or its own)
    return player_battle() || (g_za && g_battles && b && b->species > 0 && wait_of(b->bb) == 3);
}

void vr_collide_player(const float pos[3], uint64_t present, uint64_t owner) {  // (body.c: where the player's body is - its feet; each pose)
    g_player[0] = pos[0], g_player[1] = pos[1], g_player[2] = pos[2], g_player_present = present;
    static uint64_t tried;
    if (!g_za && owner && owner != g_player_owner && rd64(owner) == PLA_OWNER_VT) g_player_owner = owner;  // (Arceus: the player's model
    // owner - its attach component tells the mount while riding: pla_is_mount)
    static uint64_t near_p;
    if (g_za && g_battles && present != near_p) {  // (a Pokemon fighting near: the player's battle too - once a present)
        near_p = present;
        int found = -1;
        float best = 1e30f;
        pthread_mutex_lock(&g_lock);
        V3 pl = v3(pos[0], pos[1], pos[2]);
        for (int i = 0; i < NBODY; i++) {
            const Body *b = &g_bodies[i];
            if (!b->sk || b->kind != K_POKE || !b->bb || present - b->present > 30) continue;
            float d = len(sub(b->root, pl));
            if (d > BATTLE_NEAR || d >= best || wait_of(b->bb) != 3) continue;
            best = d, found = b->species;
        }
        pthread_mutex_unlock(&g_lock);
        if ((found >= 0) != g_near_battle)
            VLOG("battle: %s\n", found >= 0 ? "a Pokemon fights near the player - a battle (no Pokemon picked up, petted or punched)" : "no Pokemon fights near the player now");
        if (found >= 0 && !g_near_battle) VLOG("battle: the nearest fighter #%d\n", found);
        g_near_battle = found >= 0;
    }
    if (g_za && owner && owner != g_player_owner && present >= tried + 60) {  // (Z-A: the player's node - its blackboard: battles)
        tried = present;
        // (the player's node by its name - whatever stands at the player's place (one held, the ride) comes here too)
        char nm[8] = {0};
        uint64_t np = rd64(owner + 0x2b8), nl = rd64(owner + 0x2c0);
        if (nl != 6 || !rd(np, nm, 6) || memcmp(nm, "Player", 6)) return;
        uint64_t bb = za_blackboard(owner);
        if (bb) g_player_owner = owner, g_player_bb = bb, VLOG("battle: the player's blackboard %llx (node %llx)\n", (unsigned long long)bb, (unsigned long long)owner);
    }
}

// Arceus: is this model owner the player's mount now? Riding, the player's model owner hangs off the ride Pokemon's: its
// attach component (vtable 0x70040ec370 - RideManager 0x70016e2bb4 attaches the player through 0x7000c81760) holds a weak
// reference {[owner + 0x58], [owner + 0x60]} to the ride Pokemon's model owner (pla-mp's notes) - that pair found in the
// component is the mount. (g_lock held)
#define PLA_ATTACH_VT 0x70040ec370ull
static uint64_t g_mount_said;
static bool pla_is_mount(uint64_t owner) {
    uint64_t po = g_player_owner;
    if (!owner || !po || owner == po || rd64(po) != PLA_OWNER_VT) return false;
    static uint64_t cpo, cac;
    if (po != cpo) cpo = po, cac = pla_comp(po, PLA_ATTACH_VT);
    uint64_t w[2], buf[64];
    if (!cac || !rd(owner + 0x58, w, 16) || !w[0] || !rd(cac, buf, sizeof buf)) return false;
    for (int i = 1; i < 63; i++)
        if (buf[i] == w[0] && buf[i + 1] == w[1]) {
            if (g_mount_said != owner) g_mount_said = owner, VLOG("collide: the player rides %llx (its attach component %llx +0x%x) - the mount left out\n",
                                                                (unsigned long long)owner, (unsigned long long)cac, i * 8);
            return true;
        }
    return false;
}
// A skeleton other than the player's being made a palette (body.c palette_maker): kept with its shape if near
static void bends_solve(Body *b, const Info *in, const float *bones, const float *wm, const int16_t *par, int n);
void vr_collide_record(uint64_t sk, uint64_t owner, int n, const float *bones, const int16_t *par, const float *inv,
                       const int16_t *slots, const float *wm, uint64_t present) {
    if (!g_on || n <= 0 || n > MAXB || !g_player_present || present - g_player_present > 30) return;
    double t0 = g_log ? now_s() : 0;
    V3 root = at3(wm + 12), me = v3(g_player[0], g_player[1], g_player[2]);
    float sc = len(at3(wm));
    V3 d = sub(root, me);
    float dh = sqrtf(d.x * d.x + d.z * d.z);
    if (dh > 8.0f || fabsf(d.y) > 6.0f || sc < 1e-4f) return;
    pthread_mutex_lock(&g_lock);
    int ii = info_of(inv, n, par, slots, present);
    Info *in = &g_info[ii];
    float reach = in->reach * sc;
    if (in->kind != K_NONE && dh >= 0.35f && dh < g_nearest) g_nearest = dh;
    int bi = -1;
    for (int i = 0; i < NBODY; i++) if (g_bodies[i].sk == sk) bi = i;
    // (out of arm's reach - or the ride: Arceus' mount while the player rides it - riding, the player's body's place is the
    // mount's own, so the creature right there is it; or the attach component says so (pla_is_mount: its layout from
    // pla-mp's notes, not yet seen to match). Anything else is kept however close - a Pokemon or person right at your feet
    // or pressed against you: that's where touching matters most; the player's own skeleton never comes here)
    bool ride = !g_za && ((vr_body_mounted() && dh < 0.3f && fabsf(d.y) < 0.5f && in->kind != K_HUMAN) || (dh < 1.5f && pla_is_mount(owner)));
    if (ride && g_mount_said != sk) g_mount_said = sk, VLOG("collide: riding - skeleton %llx at the body's place (%.2f m) is the mount: left out\n", (unsigned long long)sk, dh);
    if (in->kind == K_NONE || dh - reach > 1.6f || (ride && sk != g_held_sk)) {
        if (bi >= 0) g_bodies[bi].sk = 0;
        pthread_mutex_unlock(&g_lock);
        return;
    }
    bool fresh = bi < 0;
    if (fresh) bi = body_slot(sk, present), memset(&g_bodies[bi], 0, sizeof g_bodies[bi]);
    Body *b = &g_bodies[bi];
    b->sk = sk, b->present = present, b->info = ii, b->root = root, b->scale = sc, b->ncap = 0;
    if (in->kind != K_HUMAN) memcpy(g_bm[bi], bones, (size_t)n * 64), memcpy(g_bwm[bi], wm, 64), g_bn[bi] = n;
    else g_bn[bi] = 0;
    b->fwd = norm(v3(wm[8], 0, wm[10]));
    if (owner && owner != b->checked) b->owner = owner, owner_read(b, in);
    if (b->name[0] && !strcmp(b->name, "Player")) { b->sk = 0; pthread_mutex_unlock(&g_lock); return; }
    if (!g_za && b->owner && !b->species && in->kind != K_HUMAN) {  // (Arceus: its species, once the game has said)
        int form = 0, sp = spc_get(b->owner, sk, root, &form);
        if (sp > 0) {
            b->species = sp, b->form = form;
            if (in->rad) {
                in->kind = K_POKE;
                if (in->species != sp) in->species = sp, in->form = form, in->mesh = 0;
            }
        }
    }
    b->kind = in->kind;
    if (g_za && b->owner && !b->species) b->kind = K_HUMAN;  // (Z-A: a node without a Pokémon's: a person, whatever its rig)
    mesh_step(in, slots);
    if (fresh && !g_za && (g_pet || g_punch)) scan_ask();  // (Arceus: the animations looked for before a hand reaches it)
    if (fresh)
        VLOG("collide: %s near - skeleton %llx%s%s, %d bones, %.2f m away, %.2f high, species %d, owner %llx\n",
             b->kind == K_HUMAN ? "a person" : b->species ? "a Pokemon" : "a creature", (unsigned long long)sk, b->name[0] ? " " : "", b->name,
             n, dh, in->height * sc, b->species, (unsigned long long)b->owner);
#define BW(i) xform(wm, at3(bones + (i) * 16 + 12))
    if (in->kind == K_HUMAN) {
        const int *hb = in->hb;
        float hs = in->hs * sc;
        V3 sp = BW(hb[H_SPINE]), nk = BW(hb[H_NECK]), hd = BW(hb[H_HEAD]);
        V3 wa = hb[H_WAIST] >= 0 ? BW(hb[H_WAIST]) : sp;
        V3 la = BW(hb[H_ARM1]), ra = BW(hb[H_ARM1 + 1]);
        V3 up = norm(sub(nk, wa)), left = norm(sub(la, ra));
        left = norm(sub(left, mul(up, dot(left, up))));
        float rz = 0.62f * hs;  // (the torso: the waist to the neck's base, 1.24 half shoulders deep, 1.9 wide)
        b->cap[b->ncap++] = (Cap){wa, sub(nk, mul(up, 0.3f * rz)), rz, 0.95f / 0.62f, left, (int16_t)hb[H_SPINE], PART_BODY};
        V3 hu = norm(sub(hd, nk));
        float hr = 0.55f * hs;
        V3 hc = add(hd, mul(hu, 0.45f * hr));
        b->cap[b->ncap++] = (Cap){hc, add(hc, mul(hu, 0.25f * hr)), hr, 1, left, (int16_t)hb[H_HEAD], PART_HEAD};
        b->cap[b->ncap++] = (Cap){nk, hd, 0.32f * hs, 1, left, (int16_t)hb[H_NECK], PART_BODY};
        for (int s = 0; s < 2; s++) {
            V3 a1 = BW(hb[H_ARM1 + s]), a2 = BW(hb[H_ARM2 + s]), hn = BW(hb[H_HAND + s]);
            b->cap[b->ncap++] = (Cap){a1, a2, 0.26f * hs, 1, left, (int16_t)hb[H_ARM1 + s], PART_LIMB};
            b->cap[b->ncap++] = (Cap){a2, hn, 0.21f * hs, 1, left, (int16_t)hb[H_ARM2 + s], PART_LIMB};
            b->cap[b->ncap++] = (Cap){hn, add(hn, mul(norm(sub(hn, a2)), 0.45f * hs)), 0.2f * hs, 1, left, (int16_t)hb[H_HAND + s], PART_LIMB};
            if (hb[H_THIGH + s] >= 0 && hb[H_KNEE + s] >= 0 && hb[H_FOOT + s] >= 0) {
                V3 th = BW(hb[H_THIGH + s]), kn = BW(hb[H_KNEE + s]), ft = BW(hb[H_FOOT + s]);
                b->cap[b->ncap++] = (Cap){th, kn, 0.42f * hs, 1, left, (int16_t)hb[H_THIGH + s], PART_LIMB};
                b->cap[b->ncap++] = (Cap){kn, ft, 0.3f * hs, 1, left, (int16_t)hb[H_KNEE + s], PART_LIMB};
            }
        }
    } else if (in->mesh == 4) {
        for (int k = 0; k < in->nmc && b->ncap < MAXCAP; k++) {
            const MCap *mc = &in->mc[k];
            const float *bm = bones + mc->bone * 16;
            V3 A = xform(wm, xform(bm, at3(mc->a))), B = xform(wm, xform(bm, at3(mc->b)));
            b->cap[b->ncap++] = (Cap){A, B, mc->r * sc, 1, v3(1, 0, 0), mc->bone, PART_BODY, mc->ro * sc, (int16_t)k, mc->rh * sc};
        }
    } else if (in->rad) {
        for (int i = 0; i < n && b->ncap < MAXCAP; i++) {
            float r = in->rad[i];
            if (r <= 0) continue;
            b->cap[b->ncap++] = (Cap){BW(par[i]), BW(i), r * sc, 1, v3(1, 0, 0), (int16_t)i, in->part[i]};
        }
    }
#undef BW
    V3 lo = v3(1e9f, 1e9f, 1e9f), hi = v3(-1e9f, -1e9f, -1e9f);
    for (int k = 0; k < b->ncap; k++) {
        const Cap *c = &b->cap[k];
        float r = fmaxf(c->r * fmaxf(c->k, 1), c->rh);  // (the hands reach the visible surface)
        lo = v3(fminf(lo.x, fminf(c->a.x, c->b.x) - r), fminf(lo.y, fminf(c->a.y, c->b.y) - r), fminf(lo.z, fminf(c->a.z, c->b.z) - r));
        hi = v3(fmaxf(hi.x, fmaxf(c->a.x, c->b.x) + r), fmaxf(hi.y, fmaxf(c->a.y, c->b.y) + r), fmaxf(hi.z, fmaxf(c->a.z, c->b.z) + r));
    }
    b->lo = lo, b->hi = hi;
    if (in->kind != K_NONE) bends_solve(b, in, bones, wm, par, n);  // (its joints yield where it meets you)
    if (g_log) g_t_rec += now_s() - t0, g_n_rec++;
    pthread_mutex_unlock(&g_lock);
}

// ---- the push: a point (world) inside a capsule -> its surface, the normal there; returns how deep (0: outside)
static float cap_out(const Cap *c, V3 p, float pr, V3 *out, V3 *nrm) {
    V3 ab = sub(c->b, c->a);
    float L2 = dot(ab, ab), t = L2 > 1e-12f ? fminf(fmaxf(dot(sub(p, c->a), ab) / L2, 0), 1) : 0;
    V3 q = add(c->a, mul(ab, t)), dq = sub(p, q);
    float r = c->r + pr;
    if (c->k != 1) {  // (elliptic: the offset squeezed along e so the ellipse is a circle, pushed there, stretched back)
        float de = dot(dq, c->e);
        V3 s = add(sub(dq, mul(c->e, de)), mul(c->e, de / c->k));
        float l = len(s);
        if (l >= r) return 0;
        V3 u = l > 1e-5f ? mul(s, 1.0f / l) : norm(cross(ab, c->e));
        V3 o = mul(u, r);
        float oe = dot(o, c->e);
        o = add(sub(o, mul(c->e, oe)), mul(c->e, oe * c->k));
        *out = add(q, o);
        *nrm = norm(add(sub(u, mul(c->e, dot(u, c->e))), mul(c->e, dot(u, c->e) / c->k)));
        return len(sub(*out, p));
    }
    float l = len(dq);
    if (l >= r) return 0;
    V3 u = l > 1e-5f ? mul(dq, 1.0f / l) : v3(0, 1, 0);
    *out = add(q, mul(u, r)), *nrm = u;
    return r - l;
}

// ---- picking up (see the top): what a species weighs - the game's own personal tables, read once
// Z-A: avalon/data/personal_array.bin (a FlatBuffer: the root's field 0 a vector of tables whose field 0 is a struct
// {u16 species, u16 form, u16, u8, u8, u16 height cm, u16 weight hg}); Arceus: bin/pml/personal/personal_data_total.perbin
// (fields 0 species, 1 form, 20 height cm, 21 weight hg). Checked against the Pokedex: Pikachu 6.0 kg, Gardevoir 48.4,
// Lucario 54.0, Snorlax 460.0 in both.
#define ZA_PERSONAL "avalon/data/personal_array.bin"
#define PLA_PERSONAL "bin/pml/personal/personal_data_total.perbin"
#define NSPECIES 1100
#define NFORM 32
static uint16_t g_wt[NSPECIES][NFORM];  // (hectograms; 0 not known)
static volatile int g_wt_state;         // (0 not read yet, 1 read, -1 not to be had)
static size_t fb_at(const uint8_t *b, size_t n, size_t t, int f) {  // (a table's field f: where it is, 0 absent)
    if (t + 4 > n) return 0;
    int32_t so;
    memcpy(&so, b + t, 4);
    size_t vt = (size_t)((int64_t)t - so);
    uint16_t vs = 0, fo = 0;
    if (vt + 4 > n) return 0;
    memcpy(&vs, b + vt, 2);
    if ((size_t)(4 + 2 * f + 2) > vs || vt + 4 + 2 * (size_t)f + 2 > n) return 0;
    memcpy(&fo, b + vt + 4 + 2 * f, 2);
    return fo && t + fo < n ? t + fo : 0;
}
static uint32_t fb_u(const uint8_t *b, size_t n, size_t at, int sz) {
    uint32_t v = 0;
    if (at && at + (size_t)sz <= n) memcpy(&v, b + at, (size_t)sz);
    return v;
}
static void weights_load(void) {  // (any thread; Z-A's file comes through romfs.c - read on a game thread, a frame or more later)
    if (g_wt_state) return;
    size_t n = 0;
    uint8_t *own = NULL;
    const uint8_t *b = g_za ? vr_romfs_get(ZA_PERSONAL, &n) : (own = vr_game_file(PLA_PERSONAL, &n));
    if (!b) {
        if (!g_za || vr_romfs_failed(ZA_PERSONAL)) g_wt_state = -1, VLOG("hold: no %s - nothing is lifted\n", g_za ? ZA_PERSONAL : PLA_PERSONAL);
        return;
    }
    size_t root = n >= 4 ? (size_t)(b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24) : 0, vf = fb_at(b, n, root, 0), v = vf ? vf + fb_u(b, n, vf, 4) : 0;
    uint32_t cnt = v ? fb_u(b, n, v, 4) : 0, got = 0;
    for (uint32_t i = 0; i < cnt && v + 8 + (size_t)i * 4 <= n; i++) {
        size_t e = v + 4 + (size_t)i * 4 + fb_u(b, n, v + 4 + (size_t)i * 4, 4);
        uint32_t sp, fm, w;
        if (g_za) {
            size_t st = fb_at(b, n, e, 0);
            sp = fb_u(b, n, st, 2), fm = fb_u(b, n, st ? st + 2 : 0, 2), w = fb_u(b, n, st ? st + 10 : 0, 2);
        } else sp = fb_u(b, n, fb_at(b, n, e, 0), 2), fm = fb_u(b, n, fb_at(b, n, e, 1), 2), w = fb_u(b, n, fb_at(b, n, e, 21), 2);
        if (sp > 0 && sp < NSPECIES && fm < NFORM && w) g_wt[sp][fm] = (uint16_t)w, got++;
    }
    if (g_za) vr_romfs_drop(ZA_PERSONAL);
    free(own);
    g_wt_state = got ? 1 : -1;
    VLOG("hold: %u species' weights from %s (Pikachu %.1f kg, Gardevoir %.1f, Lucario %.1f)\n", got, g_za ? ZA_PERSONAL : PLA_PERSONAL,
         g_wt[25][0] * 0.1f, g_wt[282][0] * 0.1f, g_wt[448][0] * 0.1f);
}
static float weight_kg(int sp, int form) {  // (-1: not known)
    if (g_wt_state <= 0 || sp <= 0 || sp >= NSPECIES) return -1;
    int f = form >= 0 && form < NFORM && g_wt[sp][form] ? form : 0;
    return g_wt[sp][f] ? g_wt[sp][f] * 0.1f : -1;
}

// What can be lifted, by weight (kg): up to SMALL_KG with one hand (Pikachu 6, Eevee 6.5, Bulbasaur 6.9, Jigglypuff 5.5)
// - held anywhere the hand goes; up to MEDIUM_KG with both hands on either side of its trunk (under the arms, at the sides:
// Kirlia 20.2, Gardevoir 48.4, Lucario 54), the lighter the higher - lift_max over its ground; heavier (Charizard 90.5,
// Snorlax 460) and people: it doesn't come off the ground - the grip only buzzes, a Pokemon cries.
#define SMALL_KG 15.0f
#define MEDIUM_KG 70.0f
static float lift_max(float kg) {  // (meters: 0.5 at 15 kg, 0.05 at 60, nothing at 70)
    if (kg <= SMALL_KG) return 0.5f;
    if (kg <= 60.0f) return 0.5f - 0.45f * (kg - SMALL_KG) / (60.0f - SMALL_KG);
    return kg < MEDIUM_KG ? 0.05f * (MEDIUM_KG - kg) / (MEDIUM_KG - 60.0f) : 0;
}
#define GRIP_ON 0.6f    // (a squeeze: the grip past this)
#define GRIP_OFF 0.35f  // (held: let go only below this)
#define DOWN_SPEED 1.0f  // (m/s: let go, it's lowered to its ground)
#define GLAD_EVERY 2.6   // (held up with both hands: its glad motion again this often, the cry every other time)
enum { HOLD_NONE, HOLD_ON, HOLD_DOWN, HOLD_TOSS };
// Weight in the hands: the held body follows where the hands hold it through a critically damped spring - stiff for a light
// one (6 kg: 40 rad/s, 25 ms behind, 6 mm of sag), softer the heavier (Gardevoir's 48 kg: 14 rad/s, 70 ms, 5 cm) - and the
// drawn hands follow the body, not the controllers: they show its lag, its sag and where its weight or the world stops it.
// Let go moving (faster than TOSS_MIN), it flies from the hands with their velocity (at most TOSS_SMALL / TOSS_MEDIUM)
// on a short arc and lands where the world's ground is (world.c's queries: never through a wall or the ground), then the
// game has it again; let go still, it's lowered to the ground under it.
#define SPRING_W(kg) fminf(fmaxf(40.0f * sqrtf(6.0f / fmaxf((kg), 1.0f)), 8.0f), 45.0f)
#define GRAVITY 9.8f
#define TOSS_MIN 0.6f     // (m/s: let go slower - set down)
#define TOSS_SMALL 3.0f   // (m/s: the fastest toss of a small one (one hand))
#define TOSS_MEDIUM 1.5f  // (... of a medium one (both hands))
#define TOSS_UP 2.0f      // (m/s: the most of it upward)
typedef struct {
    volatile int state;
    int hands;              // (1 left, 2 right, 3 both)
    uint64_t sk, owner;
    int species, form, kind;
    float kg, lift;         // (lift: how far over its ground it may go, m; < 0 as far as the hand goes)
    V3 root0;               // (where it stood when taken)
    float ground0, feet0;   // (its ground then, the player's feet then: its ground now follows the player's)
    V3 off, face;           // (its place from the hands and its facing, in the view's frame (yaw) as taken)
    volatile float tgt[3], fwd[3];  // (where it is to be now (world) and its facing - the game side reads them)
    float dy;               // (the hands held back by its weight / the ground this frame: world y)
    V3 x, v;                // (the body's place (its root, world) and velocity: the spring after the hands' target)
    double sp_t;
    uint64_t sp_present;
    float omega, sag;
    V3 dv;                  // (the drawn hands moved by this (world): where the body is against where the controllers hold it)
    V3 tv, toss0;           // (tossed: its velocity, where it was let go)
    V3 vh[8]; double vt[8]; int vk;  // (its velocity the last few presents: a toss takes the fastest of the last 0.12 s - a
                                     // hand opens as the swing ends)
    float rad, hgt;         // (its size, m: the spheres the world's queries sweep - its width's half, its height)
    V3 wprev;               // (its root where the world let it be last (the game side))
    float gw;               // (the world's ground under it (the game side); gw_t: when found, 0 never)
    double gw_t, toss_t;
    int bumps;
    double t0, last, next_glad;
    int glads;
    // the game side (its thread)
    bool game_on;
    uint64_t cc, ctrl, nav, proxy, node;  // (node: Z-A, one without a stepped proxy - moved by its node)
    uint64_t pres[4], pres_id[4];         // (Z-A: its physics presences put out of the player's way, their filters before)
    uint32_t pres_was[4];
    int npres;
    bool pres_done;
    uint8_t ctrl_was;
    double game_t, resolve_t0;
    // the grab: each holding hand's point on the body - a point of one of its joints (gj: the bone, gl: the point in its frame) -
    // and the hand's turn against the body's; the body drawn so those points are where the hands are, the hands drawn on them
    int gj[2];
    V3 gl[2], gm[2];        // (gm: that point in the model's space, its joint as last posed)
    M3 ql[2], rrel[2];      // (ql: the drawn hand's turn against the controller's - its palm onto the surface; rrel: the body's against that hand)
    float gr[2];            // (the grabbed shape's radius there, world units: the fingers wrap it)
    V3 ga[2];               // (... its axis, in the body's frame as taken)
    M3 rb, rb0;             // (the body's turn (its model's axes in the world) - the spring's - and as taken)
    V3 w;                   // (... its spin: the spring's velocity, a rotation vector a second)
    V3 lineb;               // (both hands: from the left grab point to the right one, model space)
    M3 rc0[2];              // (... each controller's turn as taken: their turn about that line tips the body forward / back)
    float s;                // (world units per model unit)
    V3 hx[2];               // (each holding hand where it's drawn: its grip point - on the body)
    M3 hr[2];               // (... its turn: fingers, palm, their cross)
    V3 root, root_drawn;    // (the body's model origin where it's to be drawn; where its palette last put it)
    float lead;             // (the time between the spring's steps (a present): the mover leads by it)
    V3 tilt, tilt_was;      // (bodies yield, the camera: the held body turned about its grab (about the line between the hands,
    double tilt_t;          // held in two) so its head goes away from your eyes - a carry; rotation vector, world)
    V3 rpush, rpush_was;    // (bodies yield: what its joints couldn't take of where it meets the player - the whole body moved off
    double rpush_t;         // by it, last of all; let off over a moment once nothing presses)
    uint64_t solved;        // (the present the spring was stepped for)
    M3 rel_rb;              // (let go: the body's turn then - the game's own taken back over a moment)
    double rel_t;
    V3 rel_p, rel_gp, rel_o;  // (... the grab point (their middle) drawn then (world), in the model's space; how far it was drawn from the
    bool rel_init;            // game's pose's (the first palette after: the turn and that undone together - no jump)
    float res_d, res_a, res_dmax, res_amax;  // (the palette's change from the game's pose: how far its root was moved (world), how far turned
                                             // (degrees) - each present / the most since the last log)
    V3 rg[2];               // (the gap check: the grab points as the body was last drawn, and the drawn hands' grip points - each present)
    uint64_t rg_present, dh_present[2], gap_said[2];
    V3 dh[2];
} Hold;
static Hold g_hold;
static volatile float g_grip[2];
static volatile double g_grip_on[2];  // (its last squeeze, seconds)
static double g_grip_used[2];         // (... the squeeze already acted on)
static volatile float g_pyaw;
static volatile bool g_hold_can;
static V3 g_hp[2];                    // (each hand's middle, world, as last posed)
static double g_hp_t[2];
static int g_holdtest = -1;           // (LEGENDSVR_HOLD=0: no picking up - a test's A/B)
static bool g_grab = true;            // (LEGENDSVR_HOLD_GRAB=0: held by the old relation - the root kept where it was from the hands,
                                      // turned only with the view, the hands shifted by the body's lag - a test's A/B)
static int g_holdlog;                 // (LEGENDSVR_HOLD_LOG=1: each present's gap between a holding hand and its grab point)
static V3 g_pc[2];                    // (each hand's grip point where its controller puts it, world; its turn - body.c, each pose)
static M3 g_rc[2];
static uint64_t g_pc_present[2];
static V3 g_shd[2];                    // (each arm's reach: its shoulder (world), how far its grip point goes from it - 0: no arm (just the hands))
static float g_reach[2], g_rmin[2];  // (... and the least: an arm folded as far as it goes)
static V3 g_dp[2];                    // (... and as it was drawn: on the surface it touches - a squeeze's grab is the body's point nearest it)
static uint64_t g_dp_present[2];
static V3 roty(V3 v, float a) { float c = cosf(a), s = sinf(a); return v3(c * v.x + s * v.z, v.y, -s * v.x + c * v.z); }

void vr_collide_input(const float grip[2], float yaw, bool can) {
    double t = now_s();
    for (int h = 0; h < 2; h++) {
        if (grip[h] > GRIP_ON && g_grip[h] <= GRIP_ON) g_grip_on[h] = t;
        g_grip[h] = grip[h];
    }
    g_pyaw = yaw, g_hold_can = can;
}
float vr_collide_grip(int h) { return h >= 0 && h < 2 ? g_grip[h] : 0; }
// The game's L / R (the grips on Touch / Index; the input thread, with the buttons as the controllers have them): a grip
// that is taking hold of a Pokemon or holding one isn't the game's - squeezed on a Pokemon it can lift (one hand on a small
// one, either hand on a medium one: the other may follow), it's kept from the game until let go; holding one, too.
// Anything else goes through: a squeeze in the air, one on a person or on a Pokemon too heavy to lift, a hand just
// resting on a body - the game's L / R there are Arceus' throw wheel (its kind of ball, which Pokemon) and the like.
static bool grab_can(const Contact *c, double t) {  // (the hand on a Pokemon that a squeeze could lift; g_ct_lock held)
    // (on it within the squeeze's window: a hand resting there touches and lets go of its surface frame to frame)
    if (t - c->last > 0.4 || c->kind != K_POKE || c->species <= 0 || !g_hold_can || !g_holdtest) return false;
    int form = 0;
    for (int i = 0; i < NBODY; i++) if (g_bodies[i].sk == c->sk) form = g_bodies[i].form;
    float kg = weight_kg(c->species, form);
    return kg < MEDIUM_KG;  // (not known: as a medium one)
}
static bool vr_collide_battle_sk(uint64_t sk) {  // (Z-A: a battle on that this body can't be taken in)
    if (!g_za || !g_battles) return false;
    if (player_battle()) return true;
    uint64_t bb = 0;
    for (int i = 0; i < NBODY; i++) if (g_bodies[i].sk == sk) bb = g_bodies[i].bb;
    return bb && wait_of(bb) == 3;
}
// climb.c: a hand on a body (within the squeeze's window) or holding one - picking up's, not climbing's; the player's battle (Z-A)
bool vr_collide_busy(int h) {
    if (h < 0 || h > 1) return false;
    if (g_hold.state != HOLD_NONE && (g_hold.hands >> h & 1)) return true;
    pthread_mutex_lock(&g_ct_lock);
    bool on = g_ct[h].sk && now_s() - g_ct[h].last < 0.4 && (g_ct[h].kind == K_POKE || g_ct[h].kind == K_HUMAN);
    pthread_mutex_unlock(&g_ct_lock);
    return on;
}
bool vr_collide_in_battle(void) { return player_battle(); }
uint64_t vr_collide_mask(uint64_t buttons) {
    static bool keep[2], was[2], was_hold[2];
    uint64_t m = 0;
    double t = now_s();
    pthread_mutex_lock(&g_ct_lock);
    for (int h = 0; h < 2; h++) {
        bool down = buttons >> (6 + h) & 1, holding = g_hold.state == HOLD_ON && (g_hold.hands >> h & 1);
        if (down && !was[h]) {  // (a press: is it a grab's?)
            keep[h] = grab_can(&g_ct[h], t) && !vr_collide_battle_sk(g_ct[h].sk);
            VLOG("grips: %s pressed - %s\n", h ? "R" : "L", keep[h] ? "taking hold of a Pokemon: kept from the game until let go" :
                 holding ? "holding a Pokemon: kept from the game" : t - g_ct[h].last < 0.4 ? "on a body it doesn't lift: the game's" :
                 "the game's");
        }
        if (down && !keep[h] && holding && !was_hold[h]) {  // (a hold begun after the press - late in its window: kept from now)
            keep[h] = true;
            VLOG("grips: %s - a hold begun after the press: kept from the game from now\n", h ? "R" : "L");
        }
        if (!down) keep[h] = false;
        was[h] = down, was_hold[h] = holding;
        if (keep[h] || holding) m |= 1ull << (6 + h);
    }
    pthread_mutex_unlock(&g_ct_lock);
    return m;
}

// the hold's target from the hands (g_lock held): where it's carried, as far up as its weight lets it
static float hold_ground(const Hold *H) {  // (its ground: the world's under it when known, else as the player's feet moved)
    return H->gw_t > 0 && now_s() - H->gw_t < 0.5 ? H->gw : H->ground0 + (g_player[1] - H->feet0);
}
// a critically damped spring, exactly over dt: x after target T at w rad/s, v its velocity
static void spring(V3 *x, V3 *v, V3 T, float w, float dt) {
    V3 y = sub(*x, T), k = add(*v, mul(y, w));
    float e = expf(-w * dt);
    *x = add(T, mul(add(y, mul(k, dt)), e));
    *v = mul(sub(*v, mul(k, w * dt)), e);
}
static void hold_vel(Hold *H, double now) {  // (its velocity the last few presents: a toss)
    H->vk = (H->vk + 1) % 8, H->vh[H->vk] = H->v, H->vt[H->vk] = now;
}
static void hold_target(Hold *H) {  // (LEGENDSVR_HOLD_GRAB=0: the old relation - its root at its place from the hands, the view's yaw)
    V3 a = H->hands == 3 ? mul(add(g_hp[0], g_hp[1]), 0.5f) : g_hp[H->hands == 2];
    float yaw = g_pyaw;
    V3 t = add(a, roty(H->off, yaw)), f = roty(H->face, yaw), want = t;
    float ground = hold_ground(H);
    if (t.y < ground) t.y = ground;
    if (H->lift >= 0 && t.y > ground + H->lift) t.y = ground + H->lift;
    if (H->sp_present != vr_present_count) {  // (the body's spring, a step a present)
        double now = now_s();
        float dt = H->sp_t > 0 ? (float)fmin(now - H->sp_t, 0.05) : 0;
        H->sp_t = now, H->sp_present = vr_present_count;
        if (dt > 0) spring(&H->x, &H->v, sub(t, v3(0, H->sag, 0)), H->omega, dt);
        hold_vel(H, now);
        if (H->x.y < ground) H->x.y = ground, H->v.y = fmaxf(H->v.y, 0);
    }
    H->dv = sub(H->x, want), H->dy = H->dv.y;
    H->root = H->x;
    H->tgt[0] = H->x.x, H->tgt[1] = H->x.y, H->tgt[2] = H->x.z, H->fwd[0] = f.x, H->fwd[1] = 0, H->fwd[2] = f.z;
}
// The hold by its grab points (g_lock held; once a present - whichever of the player's pose (body.c) and the held body's own
// palette (vr_collide_held_palette) comes first steps it, both draw from it): where the controllers want the grab points -
// one hand: its grab point at the hand's grip point, the body turned as the hand is (rrel: the turn between them as taken);
// both: their middle between the hands' grip points, the line between them turned to the hands' line (tipped 35 degrees at
// most), upright otherwise - its root under the lift its weight allows and over its ground; then the spring (the place of
// the grab point / their middle, and the turn: the same rate) after it. The drawn hands go on the body's grab points.
#define TILT_MAX 0.61f  // (sin 37.5: both hands - their line tipped at most this)
static void hold_solve(Hold *H) {
    if (H->solved == vr_present_count) return;
    double now = now_s();
    float dt = H->sp_t > 0 ? (float)fmin(now - H->sp_t, 0.05) : 0;
    H->sp_t = now, H->solved = H->sp_present = vr_present_count;
    bool two = H->hands == 3;
    int h1 = two ? 0 : H->hands == 2;
    V3 T, gmid = two ? mul(add(H->gm[0], H->gm[1]), 0.5f) : H->gm[h1];
    M3 Rd;
    if (!two) {
        M3 a = mm(&g_rc[h1], &H->ql[h1]);
        T = g_pc[h1], Rd = mm(&a, &H->rrel[h1]);
    } else {
        T = mul(add(g_pc[0], g_pc[1]), 0.5f);
        V3 u = sub(g_pc[1], g_pc[0]), hu = v3(u.x, 0, u.z);
        u = norm(u);
        if (fabsf(u.y) > TILT_MAX && len(hu) > 1e-4f) u = add(mul(norm(hu), sqrtf(1 - TILT_MAX * TILT_MAX)), v3(0, u.y > 0 ? TILT_MAX : -TILT_MAX, 0));
        V3 u0 = mv(&H->rb0, H->lineb);
        M3 b = m3_between(u0, u, 3.2f);
        Rd = mm(&b, &H->rb0);
        // (pitched as the hands turn about their line - the mean of the two, 25 degrees at most: it stays upright-ish)
        float tw = 0;
        for (int k = 0; k < 2; k++) {
            M3 r0t = mt(&H->rc0[k]), rk = mm(&g_rc[k], &r0t);
            V3 v0 = norm(cross(u, cross(H->rc0[k].c[0], u)));
            if (len(cross(H->rc0[k].c[0], u)) < 0.2f) v0 = norm(cross(u, cross(H->rc0[k].c[1], u)));
            V3 v1 = mv(&rk, v0);
            v1 = sub(v1, mul(u, dot(v1, u)));
            tw += 0.5f * atan2f(dot(cross(v0, v1), u), dot(v0, v1));
        }
        tw = fminf(fmaxf(tw, -25.0f * 3.14159265f / 180.0f), 25.0f * 3.14159265f / 180.0f);
        M3 tr = m3_axis(u, tw);
        Rd = mm(&tr, &Rd);
    }
    if (dt > 0 && now_s() - H->tilt_t > 0.15) H->tilt = mul(H->tilt, expf(-2.0f * dt));  // (nothing at the camera: back as held)
    if (dot(H->tilt, H->tilt) > 1e-8f) { M3 tr = m3_rotv(H->tilt); Rd = mm(&tr, &Rd); }
    {   // (its change at once, not through the turn's spring - the camera never waits for it)
        V3 dtl = sub(H->tilt, H->tilt_was);
        if (dot(dtl, dtl) > 1e-10f) { M3 tr = m3_rotv(dtl); H->rb = mm(&tr, &H->rb); }
        H->tilt_was = H->tilt;
    }
    // (where its root would be: over its ground (its lowest point - a body turned in the hand reaches under its root), under
    // its lift; and its grab points where the arms reach - a body the hands can't be drawn on is pulled in to them)
    float ground = hold_ground(H), low = 0;
    for (int i = 0; i < NBODY; i++)
        if (g_bodies[i].sk == H->sk && vr_present_count - g_bodies[i].present < 4) low = fminf(g_bodies[i].lo.y - H->root_drawn.y, 0);
    V3 want = T;
    for (int it = 0; it < 3; it++) {
        V3 rt = sub(T, mul(mv(&Rd, gmid), H->s)), pull = v3(0, 0, 0);
        int np = 0;
        for (int k = 0; k < 2; k++) {
            if (!(H->hands >> k & 1) || g_reach[k] <= 0) continue;
            V3 g = add(rt, mul(mv(&Rd, H->gm[k]), H->s)), d = sub(g, g_shd[k]);
            float l = len(d);
            if (l > g_reach[k]) pull = add(pull, mul(d, (g_reach[k] - l) / l)), np++;
            else if (l < g_rmin[k] && l > 1e-3f) pull = add(pull, mul(d, (g_rmin[k] - l) / l)), np++;
        }
        if (np) T = add(T, mul(pull, 1.0f / (float)np));
        rt = sub(T, mul(mv(&Rd, gmid), H->s));
        if (rt.y + low < ground) T.y += ground - rt.y - low;
        if (H->lift >= 0 && rt.y > ground + H->lift) T.y -= rt.y - (ground + H->lift);
        if (!np) break;
    }
    // (a present nothing pushed it (bodies yield): it eases back toward the hands' hold - what still presses pushes it out again,
    // so it rests just off you and comes back as you move it away)
    if (dt > 0 && now_s() - H->rpush_t > 0.03) H->rpush = mul(H->rpush, expf(-2.5f * dt));
    T = add(T, H->rpush);  // (never into the player: what bending couldn't clear moves it all - at once, not through the spring)
    H->x = add(H->x, sub(H->rpush, H->rpush_was)), H->rpush_was = H->rpush;
    if (dt > 0) {
        H->lead = dt;
        spring(&H->x, &H->v, sub(T, v3(0, H->sag, 0)), H->omega, dt);
        M3 Rdt = mt(&Rd), e = mm(&H->rb, &Rdt);
        V3 y = m3_log(&e);
        spring(&y, &H->w, v3(0, 0, 0), H->omega, dt);
        M3 ry = m3_rotv(y);
        H->rb = mm(&ry, &Rd);
    }
    hold_vel(H, now);
    V3 root = sub(H->x, mul(mv(&H->rb, gmid), H->s));
    if (root.y + low < ground) H->x.y += ground - root.y - low, root.y = ground - low, H->v.y = fmaxf(H->v.y, 0);
    H->root = root;
    for (int k = 0; k < 2; k++) {
        if (!(H->hands >> k & 1)) continue;
        H->hx[k] = add(root, mul(mv(&H->rb, H->gm[k]), H->s));
        M3 rt2 = mt(&H->rrel[k]);
        H->hr[k] = mm(&H->rb, &rt2);
    }
    H->dv = sub(H->x, want), H->dy = H->dv.y;
    V3 f = v3(H->rb.c[2].x, 0, H->rb.c[2].z);  // (its facing for the game: its model's forward, level)
    H->tgt[0] = root.x, H->tgt[1] = root.y, H->tgt[2] = root.z;
    if (len(f) > 0.2f) f = norm(f), H->fwd[0] = f.x, H->fwd[1] = 0, H->fwd[2] = f.z;
}
// a hand's grab on the body (taking hold; g_lock held): the point of its shapes' surface nearest the hand's grip point (the
// palm's middle as the controller puts it), kept in that shape's joint's frame; the hand's turn so its palm faces into the
// surface there (at most 100 degrees), and the body's turn against it
static void grab_point(Hold *H, int k, const Body *pb, const Contact *c) {
    int bi = (int)(pb - g_bodies);
    const float *wm = g_bwm[bi], *bm = g_bm[bi];
    int n = g_bn[bi];
    // (where the hand touches it: the contact's point - the hand as you hold it, taken out to the surface; not the drawn hand,
    // which an arm out of reach leaves short of it)
    V3 P = c->on && c->sk == pb->sk ? c->point : vr_present_count - g_dp_present[k] < 4 ? g_dp[k] : g_pc[k], best = c->point, nrm = c->normal;
    int bone = c->bone;
    float bd = 1e9f, br = 0;
    V3 bax = v3(0, 1, 0);
    for (int i = 0; i < pb->ncap; i++) {
        const Cap *cp = &pb->cap[i];
        V3 ab = sub(cp->b, cp->a);
        float L2 = dot(ab, ab), t = L2 > 1e-12f ? fminf(fmaxf(dot(sub(P, cp->a), ab) / L2, 0), 1) : 0;
        V3 q = add(cp->a, mul(ab, t)), u = sub(P, q);
        float l = len(u);
        u = l > 1e-5f ? mul(u, 1.0f / l) : c->normal;
        float rr = fmaxf(cp->r, cp->rh);  // (on its visible surface - the hands' radius - not the mesh's middle)
        V3 sp = add(q, mul(u, rr));
        float d = len(sub(P, sp));
        if (d < bd && cp->bone >= 0 && cp->bone < n) bd = d, best = sp, nrm = u, bone = cp->bone, br = rr, bax = L2 > 1e-12f ? norm(ab) : u;
    }
    {   // (a mesh-shaped one: the grab on the mesh itself - the drawn vertex nearest where the hand touches (its visible surface;
        // the shapes are only near it), its joint's, its normal out from that joint's shape)
        const Info *in = &g_info[pb->info];
        float md = 0.10f;
        if (in->mesh == 4)
            for (int i = 0; i < in->nmc; i++) {
                const MCap *mc = &in->mc[i];
                if (mc->bone < 0 || mc->bone >= n) continue;
                const float *b16 = bm + mc->bone * 16;
                V3 A0 = xform(wm, xform(b16, at3(mc->a))), B0 = xform(wm, xform(b16, at3(mc->b)));
                for (int q2 = 0; q2 < mc->np; q2++) {
                    V3 w = xform(wm, xform(b16, at3(mc->pt[q2])));
                    float d = len(sub(w, P));
                    if (d >= md) continue;
                    V3 ab = sub(B0, A0);
                    float L2 = dot(ab, ab), tt = L2 > 1e-12f ? fminf(fmaxf(dot(sub(w, A0), ab) / L2, 0), 1) : 0;
                    V3 ax = add(A0, mul(ab, tt)), u = sub(w, ax);
                    if (len(u) < 1e-4f) continue;
                    md = d, best = w, nrm = norm(u), bone = mc->bone, br = len(u), bax = L2 > 1e-12f ? norm(ab) : nrm, bd = d;
                }
            }
    }
    H->gj[k] = bone >= 0 && bone < n ? bone : 0;
    V3 m = xinv(wm, best);
    H->gm[k] = m, H->gl[k] = xinv(bm + H->gj[k] * 16, m), H->gr[k] = br, H->ga[k] = mtv(&H->rb0, bax);
    M3 rc = vr_present_count - g_pc_present[k] < 4 ? g_rc[k] : m3_frame(v3(0, 0, -1), mul(nrm, -1));
    M3 q = m3_between(rc.c[1], mul(nrm, -1.0f), 100.0f * 3.14159265f / 180.0f), rct = mt(&rc), a = mm(&q, &rc);
    H->ql[k] = mm(&rct, &a);
    M3 at = mt(&a);
    H->rrel[k] = mm(&at, &H->rb0);
    VLOG("hold: hand %d grabs bone %d at %.3f %.3f %.3f (normal %+.2f %+.2f %+.2f, the shape %.3f thick there, %.1f cm from the grip point; "
         "the hand turned %.0f deg to lay its palm on it)\n", k, H->gj[k], best.x, best.y, best.z, nrm.x, nrm.y, nrm.z, br, bd * 100,
         len(m3_log(&q)) * 57.29578f);
}
// One posed hand (vr_collide_hand, both locks held): a squeeze on a body takes hold of it - or doesn't, too heavy; holding,
// letting go lowers it to the ground; the hands holding it shifted by what its weight / the ground keeps them from
static void hold_hand(int h, const Contact *c, Body *pb, const float (*pts)[3], double t, V3 *s) {
    Hold *H = &g_hold;
    g_hp[h] = at3(pts[1]), g_hp_t[h] = t;
    float gr = g_grip[h];
    if (H->state == HOLD_ON && (H->hands >> h & 1)) {
        if (gr < GRIP_OFF || !g_hold_can) {
            // (let go moving: a toss, with the hands' velocity - capped; else set down)
            V3 v = H->v;
            for (int k = 0; k < 8; k++) if (t - H->vt[k] < 0.12 && len(H->vh[k]) > len(v)) v = H->vh[k];
            float sp = len(v), cap = H->lift < 0 ? TOSS_SMALL : TOSS_MEDIUM;
            if (g_grab) {  // (from here on its root: lowered or flying; its turn the game's again)
                H->rel_gp = H->hands == 3 ? mul(add(H->gm[0], H->gm[1]), 0.5f) : H->gm[H->hands == 2];
                H->rel_p = add(H->root, mul(mv(&H->rb, H->rel_gp), H->s));
                // (the game's pose upright under the grab point - its root moved so: it turns upright about where it was held)
                float yaw = atan2f(H->fwd[0], H->fwd[2]);
                M3 ry = m3_axis(v3(0, 1, 0), yaw), r0 = m3_of(g_bwm[0]);
                for (int i = 0; i < NBODY; i++) if (g_bodies[i].sk == H->sk) r0 = m3_of(g_bwm[i]);  // (its model's own axes, the yaw put on them)
                V3 f0 = v3(r0.c[2].x, 0, r0.c[2].z);
                if (len(f0) > 0.2f) { M3 b = m3_between(norm(f0), v3(sinf(yaw), 0, cosf(yaw)), 3.2f); ry = mm(&b, &r0); }
                V3 up = sub(H->rel_p, mul(mv(&ry, H->rel_gp), H->s));
                float g = hold_ground(H);
                if (up.y < g) up.y = g;
                H->root = up, H->tgt[0] = up.x, H->tgt[1] = up.y, H->tgt[2] = up.z, H->wprev = up;
                H->x = H->root, H->rel_rb = H->rb, H->rel_t = t, H->rel_init = false;
            }
            if (g_hold_can && sp > TOSS_MIN) {
                if (sp > cap) v = mul(v, cap / sp);
                if (v.y > TOSS_UP) v.y = TOSS_UP;
                H->tv = v, H->toss0 = H->x, H->state = HOLD_TOSS, H->toss_t = t, H->bumps = 0;
                VLOG("hold: hand %d tosses #%d after %.1f s - %.2f m/s (%.2f %.2f %.2f; the hands' %.2f)\n", h, H->species, t - H->t0, len(v), v.x, v.y, v.z, sp);
            } else {
                H->state = HOLD_DOWN;
                VLOG("hold: hand %d let go of #%d after %.1f s (%.2f m/s) - lowered to its ground\n", h, H->species, t - H->t0, sp);
            }
            H->last = t;
            return;
        }
        H->last = t;
        if (g_grab) { hold_solve(H); *s = v3(0, 0, 0); return; }  // (the hand drawn on its grab point: body.c asked vr_collide_hold_hand)
        hold_target(H);
        *s = add(*s, H->dv);  // (the hand where the body it holds is: its lag, its sag, its weight and the world)
        return;
    }
    weights_load();
    if (H->state != HOLD_NONE || !g_hold_can || !g_holdtest || gr <= GRIP_ON || g_grip_on[h] <= g_grip_used[h] || t - g_grip_on[h] > 0.4) return;
    if (!pb || !c->on || c->sk != pb->sk || t - c->last > 0.15) return;  // (a squeeze in the air: nothing)
    g_grip_used[h] = g_grip_on[h];
    if (pb->kind == K_POKE && in_battle(pb)) {  // (Z-A: a battle on - the player's, or its own)
        vr_haptic(h, 0.3f, 0.05f);
        VLOG("hold: hand %d grips #%d - %s: not taken\n", h, pb->species, player_battle() ? "the player is in a battle" : "it's in a battle");
        return;
    }
    if (vr_throw_holding(h)) return;  // (a ball in that hand)
    float kg = pb->kind == K_POKE && pb->species > 0 ? weight_kg(pb->species, pb->form) : -1;
    if (pb->kind == K_POKE && pb->species > 0 && kg < 0) kg = 50.0f;  // (its weight not known: as a medium one)
    if (kg < 0 || kg >= MEDIUM_KG) {  // (a person, or too heavy: it doesn't budge)
        vr_haptic(h, 0.7f, 0.18f);
        VLOG("hold: hand %d grips %s%s (#%d, %.1f kg) - too heavy, it doesn't budge\n", h, pb->kind == K_HUMAN ? "a person " : "", pb->name,
             pb->species, kg);
        if (pb->species > 0 && t >= pb->next_heavy && g_nrq < 8)
            pb->next_heavy = t + 3.0, g_rq[g_nrq++] = (React){pb->owner, pb->sk, pb->species, pb->form, R_HEAVY, pb->kind, pb->root, t};
        return;
    }
    int o = 1 - h;
    const Contact *co = &g_ct[o];
    // (both hands on it, gripping, apart across it - each on its own side: the surface there facing away from the other
    // hand, not up - and not low down: under its arms, at its sides)
    float top = pb->hi.y - pb->root.y, ph = c->point.y - pb->root.y, po = co->point.y - pb->root.y;
    V3 across = sub(c->point, co->point);
    across.y = 0;
    float apart = len(across);
    across = norm(across);
    bool both = co->on && co->sk == pb->sk && t - co->last < 0.15 && g_grip[o] > GRIP_ON && apart > 0.03f && dot(c->normal, across) > 0.25f &&
                dot(co->normal, across) < -0.25f && ph > 0.3f * top && po > 0.3f * top &&
                c->normal.y < 0.7f && co->normal.y < 0.7f;  // (not from well above: nothing to lift it by)
    if (kg > SMALL_KG && !both) {  // (one hand on a medium one: a hint - both hands, either side)
        vr_haptic(h, 0.3f, 0.05f);
        VLOG("hold: hand %d grips #%d (%.1f kg) - too heavy for one hand (the other %s: %.2f m apart, normals %+.2f / %+.2f across, %.2f / %.2f of its height)\n",
             h, pb->species, kg, !co->on || co->sk != pb->sk ? "isn't on it" : g_grip[o] <= GRIP_ON ? "doesn't grip" : "isn't on its other side",
             apart, dot(c->normal, across), dot(co->normal, across), top > 0 ? ph / top : 0, top > 0 ? po / top : 0);
        return;
    }
    memset((void *)H, 0, sizeof *H);
    H->hands = both ? 3 : 1 << h;
    if (both) g_grip_used[o] = g_grip_on[o];
    H->sk = pb->sk, H->owner = pb->owner, H->species = pb->species, H->form = pb->form, H->kind = pb->kind;
    H->kg = kg, H->lift = kg <= SMALL_KG ? -1.0f : lift_max(kg);
    H->root0 = pb->root, H->ground0 = pb->root.y, H->feet0 = g_player[1];
    V3 a = both ? mul(add(g_hp[0], g_hp[1]), 0.5f) : g_hp[h];
    H->off = roty(sub(pb->root, a), -g_pyaw), H->face = roty(pb->fwd, -g_pyaw);
    H->t0 = H->last = t, H->next_glad = t + (both ? 0.6 : 0);
    H->x = H->wprev = pb->root, H->v = v3(0, 0, 0), H->sp_t = 0, H->sp_present = 0;
    memset(H->vh, 0, sizeof H->vh), memset(H->vt, 0, sizeof H->vt);
    H->omega = SPRING_W(kg), H->sag = GRAVITY / (H->omega * H->omega);
    {   // (its size for the world's queries: half its narrower width, its height - from its shapes' bounds)
        V3 e = sub(pb->hi, pb->lo);
        H->rad = fminf(fmaxf(0.5f * fminf(e.x, e.z), 0.08f), 0.35f), H->hgt = fmaxf(e.y, 2 * H->rad);
    }
    {   // the grab points (both ways: the old one measured by them too)
        int bi = (int)(pb - g_bodies);
        H->rb0 = H->rb = m3_of(g_bwm[bi]), H->w = v3(0, 0, 0), H->s = len(at3(g_bwm[bi])), H->rel_t = 0, H->solved = 0;
        H->rpush = H->rpush_was = v3(0, 0, 0), H->rpush_t = 0, H->tilt = H->tilt_was = v3(0, 0, 0), H->tilt_t = 0;
        for (int k = 0; k < 2; k++) if (H->hands >> k & 1) grab_point(H, k, pb, &g_ct[k]), H->rc0[k] = g_rc[k];
        if (both) {
            H->lineb = sub(H->gm[1], H->gm[0]);
            if (len(H->lineb) * H->s < 0.06f) {  // (both on one spot: its line from the hands' as they are)
                VLOG("hold: both grab points %.1f cm apart - the line between the hands taken for theirs\n", len(H->lineb) * H->s * 100);
                H->lineb = mtv(&H->rb0, sub(g_pc[1], g_pc[0]));
            }
            H->lineb = norm(H->lineb);
            H->x = add(H->root0, mul(mv(&H->rb, mul(add(H->gm[0], H->gm[1]), 0.5f)), H->s));
        } else H->x = add(H->root0, mul(mv(&H->rb, H->gm[h]), H->s));
        if (!g_grab) H->x = pb->root;
        H->root = pb->root;
    }
    if (g_grab) hold_solve(H);
    else hold_target(H);
    H->state = HOLD_ON, g_held_sk = H->sk;
    vr_haptic(h, 0.45f, 0.1f);
    if (both) vr_haptic(o, 0.45f, 0.1f);
    VLOG("hold: %s %s (#%d form %d, %.1f kg, skeleton %llx) - up to %.2f m over its ground (-1: where the hand goes); normals %+.2f %+.2f %+.2f"
         " / %+.2f %+.2f %+.2f\n", both ? "both hands lift" : h ? "the right hand picks up" : "the left hand picks up", pb->name[0] ? pb->name : "a Pokemon",
         pb->species, pb->form, kg, (unsigned long long)pb->sk, H->lift, c->normal.x, c->normal.y, c->normal.z, co->normal.x, co->normal.y, co->normal.z);
}

// ---- shoving (palette side): a hand (or an arm, body.c) pushed into a Pokemon or a person moves them - by how far the
// controller is behind their surface (past SHOVE_DEAD: a resting or petting hand doesn't) and how fast it comes in, times
// their mobility 1 / (1 + kg / 18) (Pikachu 0.75, Lucario 0.25, a person - 60 kg - 0.23, Snorlax 0.04): small ones go
// along with the hand, heavy ones barely move. Across only (a hand pressing down on one doesn't sink it). What they don't
// give the player takes: pushed back by (1 - mobility) of it - leaning on a Snorlax shoves you off it. A punch keeps its
// reaction and adds a knockback by its speed, the same mobility. The moves are made on the game's side (shove_step: the
// world's queries keep them out of walls, then the same movers picking up uses); never in a battle, an event, a menu.
#define NSHOVE 4
#define SHOVE_DEAD 0.03f  // (m: the controller this far behind the surface before it shoves)
#define SHOVE_MAX 2.0f    // (m/s: the fastest a shove moves a body)
#define STEP_BACK 1.3f    // (m/s: a body stepping back from the camera - a walk)
#define PLAYER_BACK 0.6f  // (m/s: the fastest the player is pushed back)
#define PERSON_KG 60.0f
typedef struct {
    uint64_t sk, owner;
    int kind, species;
    float kg, mob, rad;
    V3 at;            // (its root when the shove began: its mover is found by it)
    V3 pend, knock;   // (world: the move waiting for the game side; the knockback's velocity)
    double last, said, t0;
    float total;      // (how far it's been moved)
    int n;
    // the game side
    bool game_on;
    uint64_t cc, proxy, node;
    double resolve_t0;
    V3 zp;            // (Z-A: the move waiting for its proxy's step)
} Shove;
static Shove g_sh[NSHOVE];
static V3 g_ppend, g_pz;   // (the player pushed back: waiting for the game side's look at the world; then for its step)
static double g_pback_said;
static float g_pback_total;
static bool g_shove = true;  // (LEGENDSVR_SHOVE=0: no shoving - a test's A/B)
static float mobility(float kg) { return 1.0f / (1.0f + kg / 18.0f); }
static Shove *shove_slot(const Body *pb, double t) {  // (g_lock held)
    int fr = -1;
    for (int i = 0; i < NSHOVE; i++) {
        if (g_sh[i].sk == pb->sk) return &g_sh[i];
        if (fr < 0 && (!g_sh[i].sk || (t - g_sh[i].last > 3.0 && len(g_sh[i].knock) < 0.01f && len(g_sh[i].pend) < 1e-5f && len(g_sh[i].zp) < 1e-5f))) fr = i;
    }
    if (fr < 0) return NULL;
    Shove *s = &g_sh[fr];
    memset(s, 0, sizeof *s);
    s->sk = pb->sk, s->owner = pb->owner, s->kind = pb->kind, s->species = pb->species;
    float kg = pb->kind == K_HUMAN ? PERSON_KG : pb->species > 0 ? weight_kg(pb->species, pb->form) : -1;
    s->kg = kg > 0 ? kg : 50.0f, s->mob = mobility(s->kg), s->at = pb->root, s->t0 = t;
    V3 e = sub(pb->hi, pb->lo);
    s->rad = fminf(fmaxf(0.5f * fminf(e.x, e.z), 0.08f), 0.35f);
    return s;
}
static bool shove_can(const Body *pb) {
    return g_shove && g_on && g_hold_can && pb && pb->sk && (g_hold.state == HOLD_NONE || pb->sk != g_hold.sk) && !(pb->kind == K_POKE && in_battle(pb)) &&
           !player_battle() && (pb->kind == K_HUMAN || pb->kind == K_POKE);
}
// (g_lock held) nrm: the body's surface's outward normal there; depth: how far the hand / arm is asked in; vin: how fast it
// comes in (m/s); dt: since this pusher's last
static void shove_add2(const Body *pb, V3 nrm, float depth, float vin, float dt, double t, bool back);
static void shove_add(const Body *pb, V3 nrm, float depth, float vin, float dt, double t) { shove_add2(pb, nrm, depth, vin, dt, t, true); }
static void shove_add2(const Body *pb, V3 nrm, float depth, float vin, float dt, double t, bool back) {
    if (!shove_can(pb) || dt <= 0 || dt > 0.1f) return;
    V3 nh = v3(nrm.x, 0, nrm.z);
    float l = len(nh);
    if (l < 0.3f) return;
    nh = mul(nh, 1.0f / l);
    float de = fminf(fmaxf(depth - SHOVE_DEAD, 0), 0.4f), vi = fmaxf(vin - 0.15f, 0);
    if (de <= 0 && vi <= 0) return;
    Shove *s = shove_slot(pb, t);
    if (!s) return;
    // (the camera's: it steps back of its own accord - at a walk whatever it weighs, by how far in the camera is)
    float sp = back ? fminf(s->mob * (vi + de / 0.15f), SHOVE_MAX) : fminf(de / 0.08f, STEP_BACK);
    s->pend = add(s->pend, mul(nh, -sp * dt)), s->last = t;
    float pp = back ? fminf((1 - s->mob) * de / 0.3f, PLAYER_BACK) : 0;  // (the camera's: the player never moved - the view is the headset's)
    if (pp > 0) g_ppend = add(g_ppend, mul(nh, pp * dt));
}
void vr_collide_arm_push(int arm, uint64_t sk, const float n[3], float depth) {  // (body.c: an arm into a body as you hold it)
    static double last[2];
    if (arm < 0 || arm > 1) return;
    double t = now_s();
    float dt = last[arm] > 0 ? (float)(t - last[arm]) : 0;
    last[arm] = t;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < NBODY; i++)
        if (g_bodies[i].sk == sk && vr_present_count - g_bodies[i].present < 5) shove_add(&g_bodies[i], at3(n), depth, 0, dt, t);
    pthread_mutex_unlock(&g_lock);
}

// One hand (0 left, 1 right): its sample points (world: n of them, each with a radius) - the shift (world) that takes
// them all out of every body near, and the contact noted (touching: pushed out, or resting within TOUCH of a surface)
#define TOUCH 0.012f  // (world units: a hand this near a surface touches it - held still on it, it's resting there)
#define PET_TIME 0.6f
#define PET_EVERY 3.0
#define PUNCH_SPEED 2.0f   // (world units a second into the surface: a punch)
#define PUNCH_EVERY 1.0    // (per body)
#define PUNCH_NO_PET 1.5   // (a punched body / the hand that punched: no petting for this long)
#define PUNCH_WINDOW 0.07  // (s: a touch's first moments, its speed into the surface taken then)
// (bodies yield - below: the player's shape, each body's turned joints)
typedef struct { V3 a, b; float r; int hand, arm; } PCap;
// (hand: that hand as held (0 / 1), -2 the eyes' capsule, -3 the camera's sphere, -1 the rest; arm: that arm's capsules)
#define NPCAP 16
#define NBEND 10
#define BEND_ALL 0.30f  // (rad: 17 degrees - a body's trunk, neck and head joints together)
#define BEND_LIMBS 1.2f // (rad: its arms' and legs' together)
typedef struct { int16_t bone, depth; V3 th, w; double touch; bool limb, stiff; } Bend;  // (stiff: an ear's root - its spring back wobbles)  // (limb: turned for an arm or a leg - its own budget)  // (th: its turn, a rotation vector in the model's space)
typedef struct { uint64_t sk, present; int nb; Bend b[NBEND]; double t, t0s; V3 off; double off_t; } Bends;  // (off: drawn moved off the camera, world)
#define BUSY(B) ((B)->nb || dot((B)->off, (B)->off) > 1e-8f)
static bool g_react = true;
static int g_bendlog;  // (LEGENDSVR_BEND_LOG=1: each stiff joint's turn every present - an ear's spring back)
static PCap g_pcap[NPCAP], g_hcap[2];
static int g_npcap;
static uint64_t g_pcap_present, g_hcap_present[2];
static Bends g_bend[NBODY];
static double g_t_react; static int g_n_react, g_n_bent;
static int mesh_near_locked(V3 c, float rad, V3 *out, int max);
bool vr_collide_hand(int h, const float (*pts)[3], const float *rads, int npts, float shift[3]) {
    shift[0] = shift[1] = shift[2] = 0;
    if (!g_on || h < 0 || h > 1) return false;
    double t0 = g_log ? now_s() : 0;
    {   // (its velocity: its wrist's, relative to where the player stands - the player's walking left out; a jump - a snap
        // turn swinging the hands around, a teleport - isn't one)
        static V3 prev[2];
        static double tp[2];
        double tn = now_s(), dt = tn - tp[h];
        V3 rel = sub(at3(pts[0]), v3(g_player[0], g_player[1], g_player[2]));
        if (dt > 0.002) {
            V3 v = mul(sub(rel, prev[h]), 1.0f / (float)dt);
            if (tp[h] > 0 && dt < 0.1 && len(v) < 12.0f) {
                int k = g_vel[h].k = (g_vel[h].k + 1) % NVEL;
                g_vel[h].v[k] = v, g_vel[h].t[k] = tn;
            }
            prev[h] = rel, tp[h] = tn;
        }
    }
    static int vlog = -1;
    if (vlog < 0) vlog = getenv("LEGENDSVR_VEL_LOG") != NULL;
    if (vlog) VLOG("vel: present %llu hand %d %.2f m/s at %.3f %.3f %.3f\n", (unsigned long long)vr_present_count, h, len(g_vel[h].v[g_vel[h].k]),
                   pts[0][0], pts[0][1], pts[0][2]);
    {   // (the hand as you hold it - its wrist to its fingers, before anything moved it: the player's shape that bodies yield to)
        float r = 0;
        for (int k = 0; k < npts; k++) r = fmaxf(r, rads[k]);
        pthread_mutex_lock(&g_lock);
        g_hcap[h] = (PCap){at3(pts[0]), at3(pts[npts - 1]), r, h, h}, g_hcap_present[h] = vr_present_count;
        pthread_mutex_unlock(&g_lock);
    }
    V3 s = v3(0, 0, 0), cpoint = v3(0, 0, 0), cn = v3(0, 1, 0);
    float cdepth = 0, cbest = -1;
    uint64_t csk = 0;
    int ckind = 0, cpart = 0, cbone = -1, cspecies = 0;
    pthread_mutex_lock(&g_lock);
    uint64_t pc = vr_present_count;
    for (int it = 0; it < 3; it++) {
        float best = 0;  // (the deepest sample: how far past TOUCH it is inside)
        V3 bmove = v3(0, 0, 0);
        for (int bi = 0; bi < NBODY; bi++) {
            const Body *b = &g_bodies[bi];
            if (!b->sk || pc - b->present > 4 || !b->ncap) continue;
            if (g_hold.state != HOLD_NONE && b->sk == g_hold.sk) continue;  // (held: the hands holding it aren't pushed by it)
            for (int k = 0; k < npts; k++) {
                V3 p = add(at3(pts[k]), s);
                float m = rads[k] + TOUCH;
                if (p.x < b->lo.x - m || p.y < b->lo.y - m || p.z < b->lo.z - m || p.x > b->hi.x + m || p.y > b->hi.y + m || p.z > b->hi.z + m) continue;
                for (int ci = 0; ci < b->ncap; ci++) {
                    V3 o, nrm;
                    Cap ch = b->cap[ci];  // (a mesh-shaped one: only its core here (0.6 of the shape) - its own vertices below are its surface)
                    if (b->kind == K_POKE && g_info[b->info].mesh == 4) ch.r *= 0.6f;
                    float dep = cap_out(&ch, p, m, &o, &nrm);
                    if (dep <= 0) continue;
                    if (it == 0 && dep > cbest) {  // (the contact: the deepest)
                        cbest = dep, csk = b->sk, ckind = b->kind, cpart = b->cap[ci].part, cbone = b->cap[ci].bone, cn = nrm, cspecies = b->species;
                        cpoint = sub(o, mul(nrm, m));
                    }
                    if (dep - TOUCH > best) best = dep - TOUCH, bmove = mul(nrm, dep - TOUCH);
                }
                if (b->kind == K_POKE && g_info[b->info].mesh == 4) {  // (the drawn mesh's vertices near: the visible surface)
                    static V3 mp[256];
                    int nm = mesh_near_locked(p, m, mp, 256);
                    if (getenv("LEGENDSVR_MESH_DBG") && it == 0 && vr_present_count % 30 == 0) {
                        static V3 mq[512];
                        int n2 = mesh_near_locked(p, 0.3f, mq, 512);
                        float md = 9;
                        for (int q = 0; q < n2; q++) md = fminf(md, len(sub(mq[q], p)));
                        VLOG("meshdbg: present %llu hand %d point %d r %.3f: %d within it, %d within 0.3 m, nearest %.3f\n", (unsigned long long)vr_present_count, h, k, m, nm, n2, md);
                    }
                    for (int q = 0; q < nm; q++) {
                        V3 dv = sub(p, mp[q]);
                        float dl = len(dv), dep = m - dl;
                        if (dep <= 0 || dl < 1e-5f) continue;
                        // (its normal: out from its nearest shape's axis there - smooth, as the shapes' were; the vertex-to-hand way
                        // only if that faces away)
                        int cb = 0;
                        float cd = 1e9f;
                        for (int ci = 0; ci < b->ncap; ci++) { float dd = seg_dist(mp[q], b->cap[ci].a, b->cap[ci].b); if (dd < cd) cd = dd, cb = ci; }
                        V3 ca = b->cap[cb].a, cab = sub(b->cap[cb].b, ca);
                        float cl2 = dot(cab, cab), ct = cl2 > 1e-12f ? fminf(fmaxf(dot(sub(mp[q], ca), cab) / cl2, 0), 1) : 0;
                        V3 nrm = norm(sub(mp[q], add(ca, mul(cab, ct))));
                        if (dot(nrm, dv) <= 0.2f * dl) nrm = mul(dv, 1.0f / dl);
                        dep = m - dot(dv, nrm);  // (how far in along that normal)
                        if (dep <= 0) continue;
                        if (it == 0 && dep > cbest) {
                            cbest = dep, csk = b->sk, ckind = b->kind, cpart = b->cap[cb].part, cbone = b->cap[cb].bone, cn = nrm, cspecies = b->species;
                            cpoint = mp[q];
                        }
                        if (dep - TOUCH > best) best = dep - TOUCH, bmove = mul(nrm, dep - TOUCH);
                    }
                }
            }
        }
        if (it == 0) cdepth = best;
        if (best <= 1e-5f) break;
        s = add(s, bmove);
    }
    double t = now_s();
    pthread_mutex_lock(&g_ct_lock);
    Contact *c = &g_ct[h];
    bool on = csk != 0;
    bool coming = false;  // (the touch's first moments: how fast the hand came in is measured then)
    if (on) {
        if (!c->on || c->sk != csk) {
            c->since = t, c->prev = cpoint, c->speed = 0, c->pet_since = 0, c->vin = 0, c->vmax = 0, c->punched = false;
            c->rel0 = cpoint, c->n0 = cn;
            for (int bi = 0; bi < NBODY; bi++) if (g_bodies[bi].sk == csk) c->rel0 = sub(cpoint, g_bodies[bi].root);
            vr_haptic(h, 0.15f, 0.02f);  // (a touch: felt)
        }
        // (how fast it came in: the fastest of the last frames' velocities toward the surface - the normal of each of the
        // touch's first frames: a first graze is across, the hand stopped at the surface a frame later is into it)
        if (t - c->since < PUNCH_WINDOW && !c->punched) {
            coming = true;
            for (int k = 0; k < NVEL; k++)
                if (t - g_vel[h].t[k] < 0.1) c->vin = fmaxf(c->vin, -dot(g_vel[h].v[k], cn)), c->vmax = fmaxf(c->vmax, len(g_vel[h].v[k]));
        }
        float dt = (float)(t - c->last);
        if (c->on && dt > 1e-4f && dt < 0.2f) {
            V3 mv = sub(cpoint, c->prev);
            mv = sub(mv, mul(cn, dot(mv, cn)));  // (across the surface)
            c->speed += (len(mv) / dt - c->speed) * fminf(dt / 0.15f, 1.0f);
        }
        c->on = true, c->sk = csk, c->kind = ckind, c->part = cpart, c->bone = cbone, c->point = cpoint, c->normal = cn, c->species = cspecies;
        c->depth = cdepth, c->last = t, c->prev = cpoint, c->push = len(s);
    } else if (c->on && t - c->last > 0.12f) c->on = false;  // (a frame or two off the surface: still the same touch)
    Body *pb = NULL;
    for (int bi = 0; bi < NBODY && c->on; bi++) if (g_bodies[bi].sk == c->sk) pb = &g_bodies[bi];
    float sc = pb ? pb->scale : 1;
    // a punch: the hand came in fast (relative to the player's body), a body that can react
    if (g_log && c->on && !coming && !c->punched && t - c->since >= PUNCH_WINDOW && c->vin > 0)
        VLOG("collide: hand %d came in at %.2f m/s into the surface (%.2f m/s), bone %d, normal %+.2f %+.2f %+.2f\n", h, c->vin, c->vmax, c->bone,
             c->normal.x, c->normal.y, c->normal.z), c->punched = true;
    bool battle = pb && pb->kind == K_POKE && in_battle(pb);  // (Z-A: no petting or punching a Pokemon while a battle is on)
    if (battle && coming && c->vin >= PUNCH_SPEED && t >= pb->next_punch) {
        pb->next_punch = t + PUNCH_EVERY, c->punched = true;
        VLOG("punch: hand %d hits #%d at %.2f m/s - a battle is on: no reaction\n", h, pb->species, c->vin);
    }
    if (g_punch && !battle && coming && pb && c->vin >= PUNCH_SPEED && t >= pb->next_punch && (pb->owner || pb->species)) {
        pb->next_punch = t + PUNCH_EVERY, c->punch_t = t, c->punched = true;
        if (pb->next_pet < t + PUNCH_NO_PET) pb->next_pet = t + PUNCH_NO_PET;
        VLOG("punch: hand %d punches %s%s%s(#%d, skeleton %llx) at %.2f m/s into it, bone %d, normal %+.2f %+.2f %+.2f\n", h,
             pb->kind == K_HUMAN ? "a person " : "", pb->name, pb->name[0] ? " " : "", pb->species, (unsigned long long)pb->sk, c->vin,
             c->bone, c->normal.x, c->normal.y, c->normal.z);
        if (g_nrq < 8) g_rq[g_nrq++] = (React){pb->owner, pb->sk, pb->species, pb->form, R_PUNCH, pb->kind, pb->root, t};
        vr_haptic(h, 0.9f, 0.12f);
        V3 nh = v3(c->normal.x, 0, c->normal.z);
        Shove *sv = shove_can(pb) && len(nh) > 0.3f ? shove_slot(pb, t) : NULL;
        if (sv) {  // (knocked back: by the punch's speed, its mobility)
            float k0 = fminf(sv->mob * c->vin * 0.6f, 2.5f);
            sv->knock = mul(norm(nh), -k0), sv->last = t;
            VLOG("shove: hand %d's punch knocks #%d (%.1f kg, mobility %.2f) back at %.2f m/s - about %.2f m\n", h, pb->species, sv->kg, sv->mob, k0, k0 / 8.0f);
        }
    }
    {   // (shoving: the hand pushed on into it)
        static double tl[2];
        float dt = tl[h] > 0 ? (float)(t - tl[h]) : 0;
        tl[h] = t;
        // (not in a punch's first moments: its knockback is the push)
        if (pb && c->on && t - c->last < 0.05 && t - c->punch_t > 0.3 && !(g_hold.state == HOLD_ON && (g_hold.hands >> h & 1))) {
            const V3 *vv = &g_vel[h].v[g_vel[h].k];
            float vin = t - g_vel[h].t[g_vel[h].k] < 0.1 ? -dot(*vv, c->normal) : 0;
            float dp = dot(sub(add(pb->root, c->rel0), at3(pts[1])), c->n0);  // (the hand's middle past where the touch began)
            shove_add(pb, c->n0, fmaxf(c->depth, fminf(dp, 0.4f)), vin, dt, t);
        }
    }
    // petting: on a Pokémon's upper side, not shoving into it, still or moving across it gently - not just punched
    bool gentle = pb && t - c->last < 0.05 && c->kind == K_POKE && pb->species > 0 && c->normal.y > 0.35f && c->depth < 0.25f * sc &&
                  c->speed < 0.8f * sc && t - c->punch_t > PUNCH_NO_PET && !battle;
    if (g_pet && gentle) {
        if (!c->pet_since || t - c->pet_last > 0.25) c->pet_since = t;
        c->pet_last = t;
        if (t - c->pet_since >= PET_TIME && t >= pb->next_pet) {
            pb->next_pet = t + PET_EVERY;
            VLOG("pet: hand %d pets %s%s(#%d, skeleton %llx) - %s for %.2f s, %.2f m/s across, normal %+.2f %+.2f %+.2f, bone %d\n", h,
                 pb->name, pb->name[0] ? " " : "", pb->species, (unsigned long long)pb->sk, c->speed < 0.05f * sc ? "resting" : "stroking",
                 t - c->pet_since, c->speed / sc, c->normal.x, c->normal.y, c->normal.z, c->bone);
            if (g_nrq < 8) g_rq[g_nrq++] = (React){pb->owner, pb->sk, pb->species, pb->form, R_PET, pb->kind, pb->root, t};
            vr_haptic(h, 0.35f, 0.08f);
        }
    }
    hold_hand(h, c, pb, pts, t, &s);  // (picking up)
    shift[0] = s.x, shift[1] = s.y, shift[2] = s.z;
    bool held = g_hold.state == HOLD_ON && (g_hold.hands >> h & 1);
    pthread_mutex_unlock(&g_ct_lock);
    pthread_mutex_unlock(&g_lock);
    if (g_log) g_t_push += now_s() - t0, g_n_calls++;
    return on || held;
}

// The shapes near a place (body.c's arms: the elbow and forearm kept out of them) - not the held body's: the hands hold it
static int caps_near(const float c[3], float rad, VrCapsule *out, int max, bool with_held);
int vr_collide_caps_near(const float c[3], float rad, VrCapsule *out, int max) { return caps_near(c, rad, out, max, false); }
int vr_collide_caps_hand(const float c[3], float rad, VrCapsule *out, int max) { return caps_near(c, rad, out, max, true); }
static int caps_near(const float c[3], float rad, VrCapsule *out, int max, bool with_held) {
    if (!g_on || max <= 0) return 0;
    V3 p = at3(c);
    int n = 0;
    pthread_mutex_lock(&g_lock);
    uint64_t pc = vr_present_count;
    for (int bi = 0; bi < NBODY && n < max; bi++) {
        const Body *b = &g_bodies[bi];
        if (!b->sk || pc - b->present > 4 || !b->ncap || (!with_held && g_hold.state != HOLD_NONE && b->sk == g_hold.sk)) continue;
        if (p.x < b->lo.x - rad || p.y < b->lo.y - rad || p.z < b->lo.z - rad || p.x > b->hi.x + rad || p.y > b->hi.y + rad || p.z > b->hi.z + rad) continue;
        for (int ci = 0; ci < b->ncap && n < max; ci++) {
            const Cap *k = &b->cap[ci];
            float r = fmaxf(k->r * fmaxf(k->k, 1), k->rh) + rad;
            if (seg_dist(p, k->a, k->b) > r) continue;
            VrCapsule *o = &out[n++];
            o->a[0] = k->a.x, o->a[1] = k->a.y, o->a[2] = k->a.z, o->b[0] = k->b.x, o->b[1] = k->b.y, o->b[2] = k->b.z;
            o->e[0] = k->e.x, o->e[1] = k->e.y, o->e[2] = k->e.z, o->r = k->r, o->k = k->k, o->sk = b->sk;
        }
    }
    pthread_mutex_unlock(&g_lock);
    return n;
}

// The drawn mesh near a place (world): each mesh-shaped Pokemon's vertex samples (outside its shapes - its visible surface)
// within rad of c, as drawn; g_lock held
static int mesh_near_locked(V3 c, float rad, V3 *out, int max) {
    int n = 0;
    for (int bi = 0; bi < NBODY && n < max; bi++) {
        const Body *b = &g_bodies[bi];
        if (!b->sk || vr_present_count - b->present > 4 || b->kind != K_POKE) continue;
        if (c.x < b->lo.x - rad || c.y < b->lo.y - rad || c.z < b->lo.z - rad || c.x > b->hi.x + rad || c.y > b->hi.y + rad || c.z > b->hi.z + rad) continue;
        const Info *in = &g_info[b->info];
        if (in->mesh != 4) continue;
        for (int k = 0; k < in->nmc && n < max; k++) {
            const MCap *mc = &in->mc[k];
            if (mc->bone < 0 || mc->bone >= g_bn[bi] || !mc->np) continue;
            const float *bm = g_bm[bi] + mc->bone * 16;
            V3 A = xform(g_bwm[bi], xform(bm, at3(mc->a))), B = xform(g_bwm[bi], xform(bm, at3(mc->b)));
            if (seg_dist(c, A, B) > rad + mc->ro * b->scale) continue;  // (none of its vertices can be that near)
            for (int q = 0; q < mc->np && n < max; q++) {
                V3 w = xform(g_bwm[bi], xform(bm, at3(mc->pt[q])));
                if (len(sub(w, c)) <= rad) out[n++] = w;
            }
        }
    }
    return n;
}
int vr_collide_mesh_near(const float c[3], float rad, float (*out)[3], int max) {
    static V3 tmp[512];
    if (max > 512) max = 512;
    pthread_mutex_lock(&g_lock);
    int n = mesh_near_locked(at3(c), rad, tmp, max);
    pthread_mutex_unlock(&g_lock);
    for (int i = 0; i < n; i++) out[i][0] = tmp[i].x, out[i][1] = tmp[i].y, out[i][2] = tmp[i].z;
    return n;
}

// Tests: how far a point (world) is from the nearest Pokemon's drawn mesh - its vertices outside its shapes (up to 256 a
// joint, as drawn: bent, held), within 0.4 m; 9: none near
float vr_collide_mesh_gap(const float p[3]) {
    V3 P = at3(p);
    float best = 9;
    pthread_mutex_lock(&g_lock);
    for (int bi = 0; bi < NBODY; bi++) {
        const Body *b = &g_bodies[bi];
        if (!b->sk || vr_present_count - b->present > 4 || b->kind != K_POKE) continue;
        if (P.x < b->lo.x - 0.4f || P.y < b->lo.y - 0.4f || P.z < b->lo.z - 0.4f || P.x > b->hi.x + 0.4f || P.y > b->hi.y + 0.4f || P.z > b->hi.z + 0.4f) continue;
        const Info *in = &g_info[b->info];
        if (in->mesh != 4) continue;
        for (int k = 0; k < in->nmc; k++) {
            const MCap *mc = &in->mc[k];
            if (mc->bone < 0 || mc->bone >= g_bn[bi]) continue;
            const float *bm = g_bm[bi] + mc->bone * 16;
            for (int q = 0; q < mc->np; q++) best = fminf(best, len(sub(xform(g_bwm[bi], xform(bm, at3(mc->pt[q]))), P)));
        }
    }
    pthread_mutex_unlock(&g_lock);
    return best;
}

// Tests (the pose sweep's at=): the nearest Pokemon's shapes' middle and half their size (world) - the made-up hands aim
// at it where it is now, a wild one walking about included
bool vr_collide_aim(float mid[3], float half[3]) {
    static int want = -1;  // (LEGENDSVR_TEST_AIM=<species>: that one's)
    if (want < 0) want = getenv("LEGENDSVR_TEST_AIM") ? atoi(getenv("LEGENDSVR_TEST_AIM")) : 0;
    pthread_mutex_lock(&g_lock);
    const Body *best = NULL;
    float bd = 1e9f;
    for (int i = 0; i < NBODY; i++) {
        const Body *b = &g_bodies[i];
        if (!b->sk || vr_present_count - b->present > 4 || !b->ncap || b->kind != K_POKE || (want && b->species != want)) continue;
        float d = len(sub(b->root, v3(g_player[0], g_player[1], g_player[2]))) - (b->species > 0 ? 1.0f : 0);  // (a known Pokemon first)
        if (d < bd) bd = d, best = b;
    }
    if (best) for (int k = 0; k < 3; k++) mid[k] = 0.5f * ((&best->lo.x)[k] + (&best->hi.x)[k]), half[k] = 0.5f * ((&best->hi.x)[k] - (&best->lo.x)[k]);
    if (best && g_hold.state != HOLD_NONE && best->sk == g_hold.sk)  // (held: where it was when taken - aimed where it is now, the
        for (int k = 0; k < 3; k++) mid[k] += (&g_hold.root0.x)[k] - (&best->root.x)[k];  // hand and what it holds would chase each other up)
    static float trunk = -1;  // (LEGENDSVR_TEST_AIM_TRUNK=<height share>: its trunk there - the thickest of its shapes at that height,
    // near its middle: the middle of that shape's axis there, half its size the shape's radius (a wide dress, a tail, raised
    // arms make the bounds no use for where its sides are)
    if (trunk < 0) trunk = getenv("LEGENDSVR_TEST_AIM_TRUNK") ? (float)atof(getenv("LEGENDSVR_TEST_AIM_TRUNK")) : 0;
    if (best && trunk > 0) {
        float y = best->lo.y + trunk * (best->hi.y - best->lo.y), br = 0;
        V3 c = v3(mid[0], mid[1], mid[2]);
        for (int i = 0; i < best->ncap; i++) {
            const Cap *k = &best->cap[i];
            float y0 = fminf(k->a.y, k->b.y), y1 = fmaxf(k->a.y, k->b.y);
            if (y < y0 - k->r || y > y1 + k->r || k->r <= br) continue;
            float u = fabsf(k->b.y - k->a.y) > 1e-4f ? fminf(fmaxf((y - k->a.y) / (k->b.y - k->a.y), 0), 1) : 0.5f;
            V3 p = add(k->a, mul(sub(k->b, k->a), u));
            if (len(v3(p.x - c.x, 0, p.z - c.z)) > 0.3f * (best->hi.y - best->lo.y)) continue;
            br = k->r, mid[0] = p.x, mid[1] = y, mid[2] = p.z;
        }
        if (br > 0) half[0] = half[1] = half[2] = br;
    }
    pthread_mutex_unlock(&g_lock);
    return best != NULL;
}

bool vr_collide_contact(int h, VrContact *out) {
    if (h < 0 || h > 1) return false;
    pthread_mutex_lock(&g_ct_lock);
    Contact *c = &g_ct[h];
    bool ok = c->on;
    if (ok) {
        out->sk = c->sk, out->kind = c->kind, out->part = c->part, out->bone = c->bone;
        out->point[0] = c->point.x, out->point[1] = c->point.y, out->point[2] = c->point.z;
        out->normal[0] = c->normal.x, out->normal[1] = c->normal.y, out->normal[2] = c->normal.z;
        out->depth = c->depth, out->seconds = (float)(c->last - c->since), out->speed = c->speed, out->push = c->push;
    }
    pthread_mutex_unlock(&g_ct_lock);
    return ok;
}

// ---- bodies yield: geometry against geometry, both ways. The player's shape - its head, neck, chest and pelvis, its upper
// arms and forearms (body.c, as posed) and its hands as you hold them (vr_collide_hand: before anything stopped them) -
// against every shape of every body near (as drawn: held ones on the hands). Where two overlap, the body's side gives:
// the joint its shape hangs from and up to two more toward its root turn it away (the nearest half of it, then 0.3, 0.2),
// each within a limit by its weight (35 degrees a joint at 10 kg or less, down to 12 at 70 kg and over), and a critically
// damped spring brings them back once nothing presses there (within 1 cm). The player's side gives as before: the hands
// stop at the surface (vr_collide_hand), the arms bend around it (body.c's swivel), the head and chest follow the headset.
// The root and the joint under it never turn (a body pushed whole: shoving, and a held one's trunk kept off the chest);
// a held body never turns the joints its grab points hang from, nor gives to the hands holding it. Drawn only: the
// bodies' palettes (vr_collide_palette) - their shapes as drawn (the hands meet the bent body), the game's movers as
// they were. LEGENDSVR_REACT=0: nothing yields - a test's A/B.
void vr_collide_player_shape(const VrCapsule *c, int n) {
    pthread_mutex_lock(&g_lock);
    g_npcap = 0;
    for (int i = 0; i < n && g_npcap < NPCAP; i++) g_pcap[g_npcap++] = (PCap){at3(c[i].a), at3(c[i].b), c[i].r, c[i].sk == 2 ? -2 : c[i].sk == 3 ? -3 : c[i].sk == 4 ? -4 : -1, c[i].sk >= 10 && c[i].sk <= 11 ? (int)c[i].sk - 10 : -1};
    g_pcap_present = vr_present_count;
    pthread_mutex_unlock(&g_lock);
}
static Bends *bends_find(uint64_t sk) {
    for (int i = 0; i < NBODY; i++) if (g_bend[i].sk == sk && BUSY(&g_bend[i])) return &g_bend[i];
    return NULL;
}
bool vr_collide_shaped(uint64_t sk) {  // (its palette made here: held, or a joint turned)
    if (!sk) return false;
    if (sk == g_held_sk) return true;
    for (int i = 0; i < NBODY; i++) if (g_bend[i].sk == sk && BUSY(&g_bend[i])) return true;
    return false;
}
// (the closest points of two segments: the distance)
static float seg_seg(V3 p1, V3 q1, V3 p2, V3 q2, V3 *c1, V3 *c2) {
    V3 d1 = sub(q1, p1), d2 = sub(q2, p2), r = sub(p1, p2);
    float a = dot(d1, d1), e = dot(d2, d2), f = dot(d2, r), s, t;
    if (a < 1e-10f && e < 1e-10f) s = t = 0;
    else if (a < 1e-10f) s = 0, t = fminf(fmaxf(f / e, 0), 1);
    else {
        float c = dot(d1, r);
        if (e < 1e-10f) t = 0, s = fminf(fmaxf(-c / a, 0), 1);
        else {
            float b = dot(d1, d2), den = a * e - b * b;
            s = den > 1e-10f ? fminf(fmaxf((b * f - c * e) / den, 0), 1) : 0;
            t = (b * s + f) / e;
            if (t < 0) t = 0, s = fminf(fmaxf(-c / a, 0), 1);
            else if (t > 1) t = 1, s = fminf(fmaxf((b - c) / a, 0), 1);
        }
    }
    *c1 = add(p1, mul(d1, s)), *c2 = add(p2, mul(d2, t));
    return len(sub(*c1, *c2));
}
static int kids(const int16_t *par, int n, int b) {
    int k = 0;
    for (int i = 0; i < n; i++) k += par[i] == b;
    return k;
}
static int bone_depth(const int16_t *par, int n, int b) {
    int d = 0;
    while (b >= 0 && b < n && d < 64) b = par[b], d++;
    return d;
}
// (the turns put on a palette (model space), the joints nearest the root first - each about where its joint is then)
static void bends_apply(const Bends *B, const int16_t *par, int n, float *o, const float *wm) {
    static uint8_t mk[MAXB];
    int ord[NBEND], no = 0;
    for (int i = 0; i < B->nb; i++) {
        int j = no++;
        while (j > 0 && B->b[ord[j - 1]].depth > B->b[i].depth) ord[j] = ord[j - 1], j--;
        ord[j] = i;
    }
    for (int q = 0; q < no; q++) {
        const Bend *e = &B->b[ord[q]];
        if (dot(e->th, e->th) < 1e-8f || e->bone < 0 || e->bone >= n) continue;
        M3 R = m3_rotv(e->th);
        V3 pv = at3(o + e->bone * 16 + 12);
        // (every joint under it, however the skeleton orders them - its eyes' joints come before their parents in some: two
        // passes in index order left them behind and their skin stretched into ribbons as the head turned)
        memset(mk, 0, (size_t)n);
        for (int i = 0; i < n; i++)
            for (int j = i, d = 0; j >= 0 && j < n && d < 64; j = par[j], d++)
                if (j == e->bone) { mk[i] = 1; break; }
        for (int i = 0; i < n; i++) {
            if (!mk[i]) continue;
            float *m = o + i * 16;
            for (int c = 0; c < 3; c++) { V3 v = mv(&R, at3(m + c * 4)); m[c * 4] = v.x, m[c * 4 + 1] = v.y, m[c * 4 + 2] = v.z; }
            V3 p = add(pv, mv(&R, sub(at3(m + 12), pv)));
            m[12] = p.x, m[13] = p.y, m[14] = p.z;
        }
    }
    if (dot(B->off, B->off) > 1e-8f) {  // (moved off the camera: every bone, by the offset in the model's space)
        V3 X = at3(wm), Y = at3(wm + 4), Z = at3(wm + 8);
        float s2 = dot(X, X);
        V3 om = s2 > 1e-12f ? mul(v3(dot(B->off, X), dot(B->off, Y), dot(B->off, Z)), 1.0f / s2) : v3(0, 0, 0);
        for (int i = 0; i < n; i++) o[i * 16 + 12] += om.x, o[i * 16 + 13] += om.y, o[i * 16 + 14] += om.z;
    }
}
// (record, g_lock held: the body's shapes as drawn against the player's - each overlap turns the joints it hangs from away)
static void bends_solve(Body *b, const Info *in, const float *bones, const float *wm, const int16_t *par, int n) {
    if (!g_react || !b->ncap) return;
    if (vr_body_mounted()) {  // (riding: you sit in your mount's shapes - nothing yields, nothing is pushed off; what's bent springs back)
        for (int i = 0; i < NBODY; i++) if (g_bend[i].sk == b->sk) g_bend[i].off = v3(0, 0, 0), g_bend[i].nb = 0, g_bend[i].sk = 0;
        return;
    }
    double t = now_s(), t0 = t;
    Bends *B = NULL;
    for (int i = 0; i < NBODY; i++) if (g_bend[i].sk == b->sk) B = &g_bend[i];
    if (B && B->present == vr_present_count) return;  // (once a present)
    // the player's shape now: body.c's, and the hands as held
    PCap pc[NPCAP + 2];
    int np = 0;
    if (vr_present_count - g_pcap_present < 4) for (int i = 0; i < g_npcap; i++) pc[np++] = g_pcap[i];
    for (int h = 0; h < 2; h++) if (vr_present_count - g_hcap_present[h] < 4) pc[np++] = g_hcap[h];
    bool held = g_hold.state == HOLD_ON && g_hold.sk == b->sk;
    V3 lo = v3(1e9f, 1e9f, 1e9f), hi = v3(-1e9f, -1e9f, -1e9f);
    for (int j = 0; j < np; j++) {
        float r = pc[j].r + 0.01f + (pc[j].hand == -3 ? 0.25f : 0);  // (the camera: against the mesh past the shapes - a crest, a face)
        lo = v3(fminf(lo.x, fminf(pc[j].a.x, pc[j].b.x) - r), fminf(lo.y, fminf(pc[j].a.y, pc[j].b.y) - r), fminf(lo.z, fminf(pc[j].a.z, pc[j].b.z) - r));
        hi = v3(fmaxf(hi.x, fmaxf(pc[j].a.x, pc[j].b.x) + r), fmaxf(hi.y, fmaxf(pc[j].a.y, pc[j].b.y) + r), fmaxf(hi.z, fmaxf(pc[j].a.z, pc[j].b.z) + r));
    }
    bool near = np && !(b->hi.x < lo.x || b->lo.x > hi.x || b->hi.y < lo.y || b->lo.y > hi.y || b->hi.z < lo.z || b->lo.z > hi.z);
    if (!near && !B) return;
    if (!B) {  // (a slot: a free one, or the stalest)
        for (int i = 0; i < NBODY && !B; i++) if (!BUSY(&g_bend[i])) B = &g_bend[i];
        if (!B) return;
        memset(B, 0, sizeof *B), B->sk = b->sk;
    }
    float dt = B->t > 0 ? (float)fmin(t - B->t, 0.05) : 0;
    B->t0s = B->t > 0 ? B->t : t;
    B->t = t, B->present = vr_present_count;
    float kg = b->kind == K_HUMAN ? PERSON_KG : b->species > 0 ? weight_kg(b->species, b->form) : 30.0f;
    if (kg <= 0) kg = 30.0f;
    float lim = fminf(fmaxf(35.0f - (kg - 10.0f) * (23.0f / 60.0f), 12.0f), 35.0f) * 3.14159265f / 180.0f;
    float wb = fminf(fmaxf(30.0f * sqrtf(10.0f / fmaxf(kg, 1)), 9.0f), 30.0f);  // (its spring back: rad/s - light ones snap back quicker)
    M3 R0 = m3_of(wm);
    static uint8_t anc[MAXB];  // (a held body's joints its grab points hang from: never turned)
    if (held) {
        memset(anc, 0, (size_t)n);
        for (int k = 0; k < 2; k++)
            if (g_hold.hands >> k & 1)
                for (int j = g_hold.gj[k], d = 0; j >= 0 && j < n && d < 64; j = par[j], d++) anc[j] = 1;
    }
    bool mesh = in->mesh == 4 && in->kind != K_HUMAN;
    float tot0 = 0;  // (its trunk's joints already turned as far as all of them may: what presses now moves it whole)
    for (int i = 0; i < B->nb; i++) if (!B->b[i].limb) tot0 += len(B->b[i].th);
    bool capped = tot0 >= 0.9f * BEND_ALL;
    float eyegap = 9, eyept = 9, campen = 0;
    V3 camn = v3(0, 0, 0);  // (LEGENDSVR_HOLD_LOG: the eyes' clearance from this body - their capsule's, the eye point's own)
    for (int k = 0; near && k < b->ncap; k++) {
        const Cap *c = &b->cap[k];
        float cr = c->r * fmaxf(c->k, 1), cro = fmaxf(cr, c->ro);
        V3 clo = v3(fminf(c->a.x, c->b.x) - cro, fminf(c->a.y, c->b.y) - cro, fminf(c->a.z, c->b.z) - cro);
        V3 chi = v3(fmaxf(c->a.x, c->b.x) + cro, fmaxf(c->a.y, c->b.y) + cro, fmaxf(c->a.z, c->b.z) + cro);
        if (chi.x < lo.x || clo.x > hi.x || chi.y < lo.y || clo.y > hi.y || chi.z < lo.z || clo.z > hi.z) continue;
        for (int j = 0; j < np; j++) {
            if (held && pc[j].arm >= 0 && (g_hold.hands >> pc[j].arm & 1)) continue;  // (the hand holding it, and its arm: they bend round it)
            V3 cb, cp;
            float d = seg_seg(c->a, c->b, pc[j].a, pc[j].b, &cb, &cp), pen = cr + pc[j].r - d, ccr = cr;
            // (soft: an ear, a tail, hair, an antenna - a thin shape (under 2.2 cm) or a thin one on a joint with nothing under it:
            // it gives to a hand at once, bends far and along its own chain only. Else a hand resting on it, petting it, doesn't
            // make it give - one pressed in does)
            bool soft = c->bone >= 0 && c->bone < n && pc[j].hand >= 0 && (cr < 0.022f || (cr < 0.04f && kids(par, n, c->bone) == 0));
            // (stiff: a chain of at most 3 joints from where it leaves the body to its tip - an ear, an antenna, a horn: it turns
            // at its root and stays straight; a longer one - a tail, hair, cloth - bends along its length)
            int sbase = -1, slen = 0;
            if (soft) {
                int x = c->bone;
                for (int k2 = 0; k2 < 8 && par[x] >= 0 && par[x] < n && kids(par, n, par[x]) == 1; k2++) x = par[x];
                sbase = x;
                for (int y = x, k2 = 0; y >= 0 && k2 < 12; k2++) {
                    slen++;
                    int ch = -1;
                    for (int i = 0; i < n; i++) if (par[i] == y) { ch = i; break; }
                    y = ch;
                }
            }
            bool stiff = soft && sbase >= 0 && slen <= 3;
            if (stiff && pen > -0.15f) {  // (a hand coming down on it slowly, from above, within 15 cm: it's pinned back before
                // the hand lands - folded back from its root toward the body's back, 60 degrees - and springs up once the hand goes)
                int hh = pc[j].hand;
                float sp = len(g_vel[hh].v[g_vel[hh].k]);
                // (petting's: the palm facing down, the grip open - a hand reaching to take the ear doesn't flatten it)
                bool palm_down = vr_present_count - g_pc_present[hh] < 4 && g_rc[hh].c[1].y < -0.5f && g_grip[hh] < 0.3f;
                if (sp < 0.6f && cp.y > cb.y + 0.02f && palm_down) {
                    V3 bp0 = xform(wm, at3(bones + sbase * 16 + 12)), tip = len(sub(c->a, bp0)) > len(sub(c->b, bp0)) ? c->a : c->b;
                    V3 ed = norm(sub(tip, bp0)), back = mul(norm(at3(wm + 8)), -1.0f), ax = cross(ed, back);
                    if (len(ax) > 0.1f) {
                        V3 want = mtv(&R0, mul(norm(ax), 1.05f));  // (model space, as the turns are kept)
                        int e = -1;
                        for (int i = 0; i < B->nb; i++) if (B->b[i].bone == sbase) e = i;
                        if (e < 0 && B->nb < NBEND) e = B->nb++, B->b[e] = (Bend){(int16_t)sbase, (int16_t)bone_depth(par, n, sbase), v3(0, 0, 0), v3(0, 0, 0), 0, true, true};
                        if (e >= 0) {
                            Bend *be = &B->b[e];
                            V3 d0 = sub(want, be->th);
                            float l0 = len(d0), mvr = 8.0f * (dt > 0 ? dt : 0.011f);
                            V3 th = l0 > mvr ? add(be->th, mul(d0, mvr / l0)) : want;
                            if (dt > 0) be->w = mul(sub(th, be->th), 1.0f / dt);
                            be->th = th, be->touch = t;
                        }
                    }
                }
            }
            if (pc[j].hand >= 0 && !soft) pen -= SHOVE_DEAD;
            bool comfort = false;
            if (pc[j].hand == -3) {
                // (the camera's sphere, just ahead of the eyes: against the shape and the mesh outside it - its vertices there (a
                // face's eyes, a crest) as the body is drawn - the deepest of them; so the near plane never cuts into anything)
                V3 C = pc[j].a;
                comfort = true;
                if (mesh && c->mc >= 0 && c->mc < in->nmc && in->mc[c->mc].np && c->bone >= 0 && c->bone < n) {
                    const MCap *mc = &in->mc[c->mc];
                    const float *bm = bones + c->bone * 16;
                    for (int q = 0; q < mc->np; q++) {
                        V3 w = xform(wm, xform(bm, at3(mc->pt[q])));
                        float dq = len(sub(w, C));
                        eyept = fminf(eyept, dq);
                        if (pc[j].r - dq > pen) pen = pc[j].r - dq, d = dq, cb = w, cp = C, ccr = 0;
                    }
                }
                eyegap = fminf(eyegap, -pen), eyept = fminf(eyept, d - ccr);
            }
            if (pen < -0.01f) continue;
            V3 nrm = d > 1e-5f ? mul(sub(cb, cp), 1.0f / d) : v3(0, 1, 0);
            V3 surf = sub(cb, mul(nrm, ccr));  // (its surface where it meets)
            // the joints it hangs from: a mesh shape's own joint; a bone segment's - from its parent - that parent
            int j0 = mesh ? c->bone : c->bone >= 0 && c->bone < n ? par[c->bone] : -1;
            bool limb = (c->part == PART_LIMB && pc[j].hand != -3) || soft;
            static const float share[3] = {0.5f, 0.3f, 0.2f}, sshare[3] = {0.7f, 0.5f, 0.4f};
            int jj = j0, took = 0;
            for (int q = 0; q < 3 && jj >= 0 && jj < n; q++, jj = par[jj]) {
                if (stiff) {  // (a stiff one: turned at its root - and the joint under it a little)
                    if (q > 1) break;
                    int ch = -1;
                    if (q == 1) for (int i = 0; i < n; i++) if (par[i] == sbase) { ch = i; break; }
                    jj = q == 0 ? sbase : ch;
                    if (jj < 0) break;
                }
                int dep = bone_depth(par, n, jj);
                if (dep < 3 || (held && anc[jj])) break;  // (the root and the joint under it: the body as a whole)
                if (soft && q > 0 && kids(par, n, jj) > 1) break;  // (an ear's chain: not the head it hangs from)
                int e = -1;
                for (int i = 0; i < B->nb; i++) if (B->b[i].bone == jj) e = i;
                if (e < 0 && B->nb < NBEND) e = B->nb++, B->b[e] = (Bend){(int16_t)jj, (int16_t)dep, v3(0, 0, 0), v3(0, 0, 0), 0, limb, stiff};
                if (e < 0) break;
                Bend *be = &B->b[e];
                be->touch = t;
                if (pen <= 0) continue;
                V3 pw = xform(wm, at3(bones + jj * 16 + 12)), r = sub(surf, pw), push = mul(nrm, pen);
                if (limb) push = mul(norm(add(nrm, v3(0, -0.8f, 0))), pen);  // (an arm on you: swung down and out, not rested on you)
                float r2 = dot(r, r);
                if (r2 < 1e-6f) continue;
                static const float tshare[3] = {0.85f, 0.15f, 0};
                V3 dw = mul(cross(r, push), (stiff ? tshare[q] : soft ? sshare[q] : share[q] * 0.8f) / r2);  // (the turn moving that point out by its share, world)
                V3 th = add(be->th, mtv(&R0, dw));
                float a = len(th), lm = soft ? 1.05f : lim;  // (soft: up to 60 degrees a joint)
                if (a > lm) th = mul(th, lm / a);
                else took++;
                if (dt > 0) be->w = mul(sub(th, be->th), 1.0f / dt);
                be->th = th;
            }
            // (held, and its joints couldn't take it - at their limits, or its trunk: the whole body moved off, half of it a present)
            // (the eyes: moved off whatever the joints took - as a body is carried: its head beside yours and lower, not
            // face to face - across (the side its head is already on) and down, as much as clears it)
            if (capped) took = 0;
            bool eye = comfort && pen > 0, face = pc[j].hand <= -2;  // (the camera, the eyes, the head)
            // (not held, your head or trunk pressed on with its own turning used up - or an arm of it resting on you: it steps back)
            if (!held && !comfort && pc[j].arm < 0 && pc[j].hand < 0 && (capped || limb) && pen > 0.005f)
                shove_add2(b, mul(nrm, -1.0f), pen + SHOVE_DEAD, 0, dt, t, false);
            (void)face;
            if (!held && eye && pen > campen) campen = pen, camn = nrm;  // (not held: drawn off the camera at once - the deepest of its shapes)
            if (held && pen > 0 && (!took || eye) && pc[j].arm < 0) {  // (the head, the eyes, the trunk: never into them)
                V3 pu = mul(nrm, 0.5f * pen);
                if (eye) {  // (turned about its grab first - the hands stay on it; only past 50 degrees moved off them)
                    V3 r = sub(surf, g_hold.x), dth = mul(cross(r, mul(nrm, pen)), 0.5f / fmaxf(dot(r, r), 1e-4f));
                    float full = len(dth);
                    if (g_hold.hands == 3) { V3 ax = norm(sub(g_hold.hx[1], g_hold.hx[0])); dth = mul(ax, dot(dth, ax)); }
                    V3 tl = add(g_hold.tilt, dth);
                    if (len(tl) < 0.87f && len(dth) > 1e-5f) {
                        g_hold.tilt = tl, g_hold.tilt_t = t;
                        if (len(dth) > 0.5f * full) continue;  // (the turn clears it; held in two hands, the turn about their line
                        pen *= 1 - len(dth) / fmaxf(full, 1e-6f);  // may only do part: the rest moved off as below)
                    }
                }
                if (eye) {
                    V3 fw = v3(sinf(g_pyaw), 0, cosf(g_pyaw)), rt = v3(fw.z, 0, -fw.x), lat = mul(rt, dot(nrm, rt));
                    if (len(lat) < 0.3f) lat = mul(rt, dot(sub(cb, cp), rt) < 0 ? -1.0f : 1.0f);
                    V3 dir = norm(add(mul(norm(lat), 0.8f), v3(0, -0.6f, 0)));
                    pu = mul(dir, 0.5f * pen / fmaxf(dot(dir, nrm), 0.35f));
                } else pu.y *= 0.5f;
                g_hold.rpush = add(g_hold.rpush, pu), g_hold.rpush_t = t;
            }
        }
    }
    if (held && len(g_hold.rpush) > 0.45f) g_hold.rpush = mul(norm(g_hold.rpush), 0.45f);  // (at most 45 cm)
    if (g_holdlog && eyegap < 1)
        VLOG("react: present %llu skeleton %llx the camera's sphere %.2f cm clear (its middle %.2f cm from its mesh), residual push %.1f cm\n", (unsigned long long)vr_present_count,
             (unsigned long long)b->sk, eyegap * 100, eyept * 100, held ? len(g_hold.rpush) * 100 : 0.0f);
    // back: a joint nothing pressed for 0.12 s springs back; one at rest dropped
    int m = 0;
    for (int i = 0; i < B->nb; i++) {
        Bend *be = &B->b[i];
        if (t - be->touch > 0.12 && dt > 0) {
            if (be->stiff) {  // (an ear, an antenna: cartilage, not a hinge - underdamped (zeta 0.53, omega 14 rad/s): one overshoot
                // about 13 % past upright, settled in about 0.43 s)
                const float zw = 2 * 0.53f * 14.0f, w2 = 14.0f * 14.0f;
                float tdt = dt;  // (the frame's time, at most 0.05 s - a frame held up (a screenshot) doesn't jump it)
                int ns = (int)ceilf(tdt / 0.004f);
                for (int k = 0; k < ns; k++) {  // (4 ms steps: stable whatever the frame)
                    float h4 = tdt / (float)ns;
                    V3 a = sub(mul(be->th, -w2), mul(be->w, zw));
                    be->w = add(be->w, mul(a, h4)), be->th = add(be->th, mul(be->w, h4));
                }
            } else spring(&be->th, &be->w, v3(0, 0, 0), wb, dt);
        }
        if (g_bendlog && be->stiff) {  // (t: this frame's step, as the spring took it)
            VLOG("bendlog: present %llu t %.4f bone %d th %.5f %.5f %.5f touched %.3f s ago\n", (unsigned long long)vr_present_count, dt, be->bone,
                 be->th.x, be->th.y, be->th.z, t - be->touch);
        }
        if (t - be->touch > 0.12 && dot(be->th, be->th) < 1e-6f && dot(be->w, be->w) < 1e-4f) continue;
        B->b[m++] = *be;
    }
    {   // (all its joints together turn at most BEND_ALL - a body leans away a little, then steps back (the camera's shove) -
        // not a limbo dancer's back bend)
        float tot = 0, tl = 0;
        for (int i = 0; i < B->nb; i++) *(B->b[i].limb ? &tl : &tot) += len(B->b[i].th);
        for (int i = 0; i < B->nb; i++)
            if (!B->b[i].limb && tot > BEND_ALL) B->b[i].th = mul(B->b[i].th, BEND_ALL / tot);
            else if (B->b[i].limb && tl > BEND_LIMBS) B->b[i].th = mul(B->b[i].th, BEND_LIMBS / tl);
    }
    if (campen > 0) B->off = add(B->off, mul(camn, campen)), B->off_t = t;
    if (len(B->off) > 0.5f) B->off = mul(norm(B->off), 0.5f);  // (never drawn more than half a metre from where it is)
    {   // (... and then it steps back that far through its own mover, at a walk (you aren't moved): the drawn offset shrinks as
        // it goes - it stands off the camera where it really is)
        V3 oh = v3(B->off.x, 0, B->off.z);
        float l = len(oh);
        if (!held && l > 0.002f && dt > 0 && shove_can(b)) {
            shove_add2(b, mul(oh, -1.0f / l), l + SHOVE_DEAD, 0, dt, t, false);
            B->off = sub(B->off, mul(oh, fminf(fminf(l / 0.08f, STEP_BACK) * dt, l) / l)), B->off_t = t;
        }
    }
    B->nb = m;
    if (t - B->off_t > 0.15 && dt > 0) B->off = mul(B->off, expf(-4.0f * dt));  // (nothing at the camera: drawn where it is again)
    if (dot(B->off, B->off) < 1e-8f) B->off = v3(0, 0, 0);
    if (!BUSY(B)) B->sk = 0;
    else g_n_bent++;
    if (g_log) g_t_react += now_s() - t0, g_n_react++;
}
// a body's palette (body.c, its palette maker - before vr_collide_record): held, its bones moved onto the hands
// (vr_collide_held_palette); any joints turned away from the player (bends_apply) - true: out has them
bool vr_collide_held_palette(uint64_t sk, int n, const float *bones, const float *wm, float *out);
bool vr_collide_palette(uint64_t sk, int n, const float *bones, const int16_t *par, const float *wm, float *out) {
    if (!g_on || !sk || n <= 0 || n > MAXB) return false;
    bool moved = vr_collide_held_palette(sk, n, bones, wm, out);
    pthread_mutex_lock(&g_lock);
    Bends *B = bends_find(sk);
    if (B && g_react) {
        if (!moved) memcpy(out, bones, (size_t)n * 64);
        bends_apply(B, par, n, out, wm), moved = true;
    }
    pthread_mutex_unlock(&g_lock);
    return moved;
}

// ---- holding: the hands drawn on the body, the body drawn on the hands
// body.c, each posed hand (before it's placed): its grip point (the palm's middle, world) and turn (fingers, palm) as the
// controller puts it - kept (a squeeze's grab point is the body's surface nearest it); a hand holding the body: where to
// draw it instead (true) - on its grab point, turned with the body
bool vr_collide_hold_hand(int h, const float p[3], const float f[3], const float pa[3], const float sh[3], float reach, float rmin, float op[3], float of[3],
                          float opa[3]) {
    if (!g_on || h < 0 || h > 1) return false;
    pthread_mutex_lock(&g_lock);
    g_pc[h] = at3(p), g_rc[h] = m3_frame(at3(f), at3(pa)), g_pc_present[h] = vr_present_count;
    g_shd[h] = at3(sh), g_reach[h] = reach, g_rmin[h] = rmin;
    Hold *H = &g_hold;
    bool held = g_grab && H->state == HOLD_ON && (H->hands >> h & 1);
    if (held) {
        hold_solve(H);
        V3 x = H->hx[h];
        M3 r = H->hr[h];
        op[0] = x.x, op[1] = x.y, op[2] = x.z, of[0] = r.c[0].x, of[1] = r.c[0].y, of[2] = r.c[0].z, opa[0] = r.c[1].x, opa[1] = r.c[1].y, opa[2] = r.c[1].z;
    }
    pthread_mutex_unlock(&g_lock);
    return held;
}
// the gap check (g_lock held): a holding hand's grip point as drawn against its grab point as the body is drawn - the same present;
// and how far the grip point is from the drawn body's surface (its shapes as drawn)
static void gap_check(Hold *H, int h) {
    if (!g_holdlog || H->state != HOLD_ON || !(H->hands >> h & 1) || H->dh_present[h] != H->rg_present || H->gap_said[h] == H->rg_present) return;
    H->gap_said[h] = H->rg_present;
    float gap = len(sub(H->dh[h], H->rg[h])), surf = 1e9f;
    for (int i = 0; i < NBODY; i++) {
        const Body *b = &g_bodies[i];
        if (b->sk != H->sk) continue;
        for (int k = 0; k < b->ncap; k++) {
            const Cap *cp = &b->cap[k];
            V3 ab = sub(cp->b, cp->a);
            float L2 = dot(ab, ab), t = L2 > 1e-12f ? fminf(fmaxf(dot(sub(H->dh[h], cp->a), ab) / L2, 0), 1) : 0;
            float d = len(sub(H->dh[h], add(cp->a, mul(ab, t)))) - cp->r;
            if (d < surf) surf = d;
        }
    }
    V3 c = g_pc[h];
    VLOG("grab: present %llu hand %d gap %.2f cm, surface %+.2f cm (the hand %.3f %.3f %.3f, its grab point %.3f %.3f %.3f; the controller's %.1f cm off; "
         "asked %.1f cm from the drawn, the grab point %.1f cm from the asked; the palette %.1f cm %.0f deg off the game's pose)\n",
         (unsigned long long)H->rg_present, h, gap * 100, surf < 1e8f ? surf * 100 : -99, H->dh[h].x, H->dh[h].y, H->dh[h].z, H->rg[h].x, H->rg[h].y,
         H->rg[h].z, len(sub(c, H->dh[h])) * 100, len(sub(H->hx[h], H->dh[h])) * 100, len(sub(H->hx[h], H->rg[h])) * 100, H->res_d * 100, H->res_a);
}
// body.c: a hand's grip point as finally drawn (world) - the gap check
void vr_collide_hand_drawn(int h, const float p[3]) {
    if (h < 0 || h > 1) return;
    pthread_mutex_lock(&g_lock);
    g_dp[h] = at3(p), g_dp_present[h] = vr_present_count;
    Hold *H = &g_hold;
    if (H->state == HOLD_ON && (H->hands >> h & 1)) H->dh[h] = at3(p), H->dh_present[h] = vr_present_count, gap_check(H, h);
    pthread_mutex_unlock(&g_lock);
}
// the held body's palette (body.c, its palette maker - before vr_collide_record): its bones turned and moved so its grab
// points are where the hands hold them and it's turned as they hold it (true: out has them). The game's own mover has its
// root near there already (hold_step): this is the rest - the game's lag behind the hands, its animation's moving the
// grabbed joint, and the turns the game's mover can't make (pitch, roll). Let go, the turn it was held at goes over 0.15 s.
bool vr_collide_held(uint64_t sk) { return sk && sk == g_held_sk; }
bool vr_collide_held_palette(uint64_t sk, int n, const float *bones, const float *wm, float *out) {
    if (!g_on || !sk || sk != g_held_sk || n <= 0 || n > MAXB) return false;
    pthread_mutex_lock(&g_lock);
    Hold *H = &g_hold;
    if (H->sk != sk || H->state == HOLD_NONE) { pthread_mutex_unlock(&g_lock); return false; }
    for (int k = 0; k < 2; k++) if ((H->hands >> k & 1) && H->gj[k] < n) H->gm[k] = xform(bones + H->gj[k] * 16, H->gl[k]);
    M3 R0 = m3_of(wm), Rb = R0;
    V3 t0 = at3(wm + 12), root = t0;
    float s = len(at3(wm));
    bool turn = false;
    if (g_grab && H->state == HOLD_ON) {
        hold_solve(H);
        bool two = H->hands == 3;
        V3 gmid = two ? mul(add(H->gm[0], H->gm[1]), 0.5f) : H->gm[H->hands == 2];
        Rb = H->rb, root = sub(H->x, mul(mv(&Rb, gmid), H->s)), turn = true;
    } else if (g_grab && H->rel_t > 0) {
        // (let go: drawn from where it was - its turn about the grab point and that point's offset from the game's pose, both
        // going to nothing over ~0.25 s)
        // (its root where the hold puts it - lowered, flying - not where the game had it a present ago: the game follows)
        V3 base = v3(H->tgt[0], H->tgt[1], H->tgt[2]), q = add(base, mul(mv(&R0, H->rel_gp), s));
        if (!H->rel_init) H->rel_init = true, H->rel_o = sub(H->rel_p, q), H->rel_t = now_s();
        float f = expf(-(float)(now_s() - H->rel_t) / 0.08f);
        root = base, turn = true;
        if (f > 0.01f) {
            M3 r0t = mt(&R0), e = mm(&H->rel_rb, &r0t);
            M3 ef = m3_rotv(mul(m3_log(&e), f));
            Rb = mm(&ef, &R0);
            V3 pv = add(q, mul(H->rel_o, f));  // (the grab point drawn here, the body turned about it)
            root = sub(pv, mul(mv(&Rb, H->rel_gp), s));
            if (g_holdlog && H->rg_present != vr_present_count)
                VLOG("grab: present %llu let go - its grab point drawn at %.3f %.3f %.3f (%.1f cm from where it was held, %.1f cm off the game's pose)\n",
                     (unsigned long long)vr_present_count, pv.x, pv.y, pv.z, len(sub(pv, H->rel_p)) * 100, len(mul(H->rel_o, f)) * 100);
        }
    }
    {   // (how far the palette is from the game's own pose: the root moved, the turn)
        M3 r0t = mt(&R0), e = mm(&Rb, &r0t);
        H->res_d = len(sub(root, t0)), H->res_a = len(m3_log(&e)) * 57.29578f;
        if (H->res_d > H->res_dmax) H->res_dmax = H->res_d;
        if (H->res_a > H->res_amax) H->res_amax = H->res_a;
    }
    H->root_drawn = root;
    for (int k = 0; k < 2; k++) if (H->hands >> k & 1) H->rg[k] = add(root, mul(mv(&Rb, H->gm[k]), s));
    H->rg_present = vr_present_count;
    gap_check(H, 0), gap_check(H, 1);
    if (turn && s > 1e-5f) {
        M3 r0t = mt(&R0), A = mm(&r0t, &Rb);
        V3 tm = mul(mtv(&R0, sub(root, t0)), 1.0f / s);
        for (int i = 0; i < n; i++) {
            const float *b = bones + i * 16;
            float *o = out + i * 16;
            for (int c = 0; c < 3; c++) {
                V3 v = mv(&A, at3(b + c * 4));
                o[c * 4] = v.x, o[c * 4 + 1] = v.y, o[c * 4 + 2] = v.z, o[c * 4 + 3] = b[c * 4 + 3];
            }
            V3 p = add(mv(&A, at3(b + 12)), tm);
            o[12] = p.x, o[13] = p.y, o[14] = p.z, o[15] = b[15];
        }
    }
    pthread_mutex_unlock(&g_lock);
    return turn;
}
// the shape a holding hand grabbed: its radius there (world units; 0 none) - body.c's fingers wrap it
// (across the fingers: a shape's surface bends 1/r around its axis, none along it - the fingers lie along a curve of radius
// r / sin^2 of their angle to the axis)
float vr_collide_hold_wrap(int h) {
    if (h < 0 || h > 1 || !g_grab || g_hold.state != HOLD_ON || !(g_hold.hands >> h & 1)) return 0;
    pthread_mutex_lock(&g_lock);
    V3 ax = mv(&g_hold.rb, g_hold.ga[h]);
    float c = dot(ax, g_hold.hr[h].c[0]), s2 = fmaxf(1 - c * c, 0.05f), r = g_hold.gr[h] / s2;
    pthread_mutex_unlock(&g_lock);
    return r;
}

// ---- reactions, on a game thread (camera.c's scene camera update: its guest context)
static uint8_t g_key[16] __attribute__((aligned(16)));
static void bb_set(struct Cpu *c, uint64_t fn, uint64_t bb, uint32_t idx, uint32_t val) {
    uint8_t save[1024];
    memcpy(save, c, sizeof save);  // (x0..x30, sp and the rest up to the vector registers, v0..v31: as romfs.c's call)
    uint64_t *x = (uint64_t *)c;
    memset(g_key, 0, sizeof g_key), g_key[0] = 1, memcpy(g_key + 4, &idx, 4);
    x[0] = bb, x[1] = (uint64_t)(uintptr_t)g_key, x[2] = val;
    vr_api->guest_call(c, fn);
    memcpy(c, save, sizeof save);
}
static bool bb_index(uint64_t bb, uint64_t tab, uint64_t hash, uint32_t *idx) {  // (a parameter's index by its name's hash)
    uint64_t be[2];
    if (!rd(bb + tab, be, 16) || be[1] <= be[0] || be[1] - be[0] > 0x40 * 512) return false;
    for (uint64_t p = be[0]; p < be[1]; p += 0x40)
        if (rd64(p) == hash) { *idx = (uint32_t)((p - be[0]) / 0x40); return true; }
    return false;
}
static uint64_t za_blackboard(uint64_t node) {
    uint64_t cb = rd64(node + 0x148), ce = rd64(node + 0x150), comps[128];
    if (rd64(node) != 0x7003be0d28ull || !cb || ce <= cb || ce - cb > sizeof comps || !rd(cb, comps, ce - cb)) return 0;
    for (size_t i = 0; i < (ce - cb) / 8; i++) {
        uint64_t bb = rd64(comps[i] + 0x130);
        if (rd64(comps[i]) == ZA_PARAMS_VT && rd64(bb) == ZA_BB_VT) return bb;
    }
    return 0;
}
// The scan runs on a thread of its own (never on a game frame: ~17 ms), into a cache of {component, its owner}; asked
// for when a creature first comes near (warmed before any hand reaches it) and when a petted one isn't in the cache.
static unsigned char g_mc[0x4000000 >> 12];
#define NANIM 256
static struct { uint64_t actl, owner; } g_anim[NANIM];  // (Pokémon's (vtable 0x7004147c18) and people's (0x7004146210))
static int g_nanim;
static pthread_mutex_t g_scan_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_scan_cv = PTHREAD_COND_INITIALIZER;
static bool g_scan_want, g_scan_thread;
static double g_scan_last;
static void anim_scan(void) {
    static uint64_t found[NANIM][2];
    int np = 0;
    int n = 0;
    double t0 = now_s();
#ifdef _WIN32
    // (Windows: the guest heap's committed, readable regions - VirtualQuery; every committed page is looked at)
    for (uint64_t q = 0x7200000000ull; q < 0x7400000000ull;) {
        MEMORY_BASIC_INFORMATION mb;
        if (!VirtualQuery((LPCVOID)(uintptr_t)q, &mb, sizeof mb)) break;
        uint64_t lo = (uint64_t)(uintptr_t)mb.BaseAddress, hi = lo + mb.RegionSize;
        q = hi > q ? hi : q + 0x1000;
        if (mb.State != MEM_COMMIT || (mb.Protect & (PAGE_NOACCESS | PAGE_GUARD)) ||
            !(mb.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE))) continue;
        memset(g_mc, 1, sizeof g_mc);
#else
    FILE *f = fopen("/proc/self/maps", "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        unsigned long long lo, hi;
        char perm[8];
        if (sscanf(line, "%llx-%llx %7s", &lo, &hi, perm) != 3 || perm[0] != 'r') continue;
#endif
        if (lo < 0x7200000000ull) lo = 0x7200000000ull;
        if (hi > 0x7400000000ull) hi = 0x7400000000ull;
        lo = (lo + 0xfff) & ~0xfffull;
        for (uint64_t a = lo; a < hi && n < NANIM; a += 0x1000) {
            if (!((a - lo) & 0x3ffffff)) {  // (64 MB at a time: which pages are in memory - those never touched aren't looked at)
                uint64_t n2 = hi - a < 0x4000000ull ? hi - a : 0x4000000ull;
#ifndef _WIN32
                if (mincore((void *)(uintptr_t)a, n2, g_mc) != 0) memset(g_mc, 0, sizeof g_mc);
#else
                (void)n2;
#endif
            }
            if (!(g_mc[((a - lo) & 0x3ffffff) >> 12] & 1)) continue;
            uint64_t vt = rd64(a);
            if (vt != PLA_ANIM_VT && vt != PLA_PERSON_ANIM_VT) continue;
            uint64_t x = rd64(a + 0x1a8), e = x ? rd64(x + 0x18) : 0;
            if (e && rd64(e - 0x50) == PLA_OWNER_VT) found[n][0] = a, found[n][1] = e - 0x50, n++, np += vt == PLA_PERSON_ANIM_VT;
        }
    }
#ifndef _WIN32
    fclose(f);
#endif
    pthread_mutex_lock(&g_scan_lock);
    for (int i = 0; i < n; i++) g_anim[i].actl = found[i][0], g_anim[i].owner = found[i][1];
    g_nanim = n;
    pthread_mutex_unlock(&g_scan_lock);
    VLOG("collide: %d Pokemon's and %d people's animations in memory (looked for in %.1f ms, off the game's frames)\n", n - np, np, (now_s() - t0) * 1e3);
}
static void *scan_main(void *arg) {
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&g_scan_lock);
        while (!g_scan_want) pthread_cond_wait(&g_scan_cv, &g_scan_lock);
        g_scan_want = false;
        pthread_mutex_unlock(&g_scan_lock);
        anim_scan();
    }
    return NULL;
}
static void scan_ask(void) {  // (at most once a second)
    double t = now_s();
    pthread_mutex_lock(&g_scan_lock);
    if (t - g_scan_last > 1.0) {
        g_scan_last = t, g_scan_want = true;
        if (!g_scan_thread) {
            pthread_t th;
            g_scan_thread = pthread_create(&th, NULL, scan_main, NULL) == 0;
            if (g_scan_thread) pthread_detach(th);
        }
        pthread_cond_signal(&g_scan_cv);
    }
    pthread_mutex_unlock(&g_scan_lock);
}
static uint64_t pla_anim_at(V3 at, uint64_t vt) {  // (the cached animation component (vtable vt) of who stands at `at` (world); 0 none)
    uint64_t best = 0;
    float bd = 0.6f;
    pthread_mutex_lock(&g_scan_lock);
    for (int i = 0; i < g_nanim; i++) {
        float p[3];
        if (rd64(g_anim[i].actl) != vt || rd64(g_anim[i].owner) != PLA_OWNER_VT || !rd(g_anim[i].owner + 0xa0, p, 12)) continue;
        float d = sqrtf((p[0] - at.x) * (p[0] - at.x) + (p[2] - at.z) * (p[2] - at.z));
        if (d < bd && fabsf(p[1] - at.y) < 1.5f) bd = d, best = g_anim[i].actl;
    }
    pthread_mutex_unlock(&g_scan_lock);
    return best;
}
static uint64_t g_hash_slot[2] __attribute__((aligned(16)));
static void anim_set(struct Cpu *c, uint64_t fn, uint64_t actl, const char *name, uint32_t v) {
    uint64_t vt = rd64(actl);
    if (vt != PLA_ANIM_VT && vt != PLA_PERSON_ANIM_VT) return;
    uint8_t save[1024];
    memcpy(save, c, sizeof save);
    uint64_t *x = (uint64_t *)c;
    g_hash_slot[0] = vr_fnv64(name, strlen(name));
    x[0] = actl, x[1] = (uint64_t)(uintptr_t)g_hash_slot, x[2] = v;
    memset((uint8_t *)c + 512, 0, 16);  // (s0: a float setter's value - none of ours)
    vr_api->guest_call(c, fn);
    memcpy(c, save, sizeof save);
}
// a game function called from a hook's guest context (its registers put back after): x0..x4; its x0
static uint64_t gcall(struct Cpu *c, uint64_t fn, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) {
    uint8_t save[1024];
    memcpy(save, c, sizeof save);
    uint64_t *x = (uint64_t *)c;
    x[0] = a0, x[1] = a1, x[2] = a2, x[3] = a3, x[4] = a4;
    vr_api->guest_call(c, fn);
    uint64_t r = x[0];
    memcpy(c, save, sizeof save);
    return r;
}
// a Pokémon's cry (see the top); Z-A's at `at`
static float g_cry_at[4] __attribute__((aligned(16)));
static void cry(struct Cpu *c, int species, int form, int type, V3 at) {
    if (!g_cry || species <= 0) return;
    uint64_t id;
    if (g_za) {
        g_cry_at[0] = at.x, g_cry_at[1] = at.y, g_cry_at[2] = at.z, g_cry_at[3] = 0;
        id = gcall(c, ZA_CRY_3D, (uint64_t)(uintptr_t)g_cry_at, (uint32_t)species, (uint32_t)form, (uint32_t)type, 0) & 0xffffffffu;
    } else id = gcall(c, PLA_CRY_2D, (uint32_t)species, (uint32_t)form, (uint32_t)type, 0, 0) & 0xffffffffu;
    VLOG("cry: #%d form %d, voice type %d - %s (playing id %llu)\n", species, form, type, id ? "posted" : "not posted",
         (unsigned long long)id);
}

// Arceus: the species asked for (spc_get), a couple a frame. The skeleton's owner is its model's scene object; the
// Pokémon's own (its character, its animation) is another, at the same place - found by its animation (the scan's
// cache, pla_anim_at): its owner [[anim + 0x1a8] + 0x18] - 0x50 has the character component.
static void spc_step(struct Cpu *c) {
    double t = now_s();
    for (int n = 0; n < 2; n++) {
        int k = -1;
        V3 at = v3(0, 0, 0);
        uint64_t owner = 0;
        pthread_mutex_lock(&g_spc_lock);
        for (int i = 0; i < g_nspc && k < 0; i++) {
            // (one found no Pokemon at its place asked again after 5 s: a wild one on the move outran the scan's cache)
            if (g_spc[i].state < 0 && t - g_spc[i].tried > 5.0) g_spc[i].state = 0, g_spc[i].t0 = t;
            if (g_spc[i].state == 0 && t - g_spc[i].tried > 0.25) k = i, at = g_spc[i].at, owner = g_spc[i].owner, g_spc[i].tried = t;
        }
        bool late = k >= 0 && t - g_spc[k].t0 > 6.0;
        pthread_mutex_unlock(&g_spc_lock);
        if (k < 0) return;
        uint64_t a = pla_anim_at(at, PLA_ANIM_VT), x = a ? rd64(a + 0x1a8) : 0, o2 = x ? rd64(x + 0x18) - 0x50 : 0;
        uint64_t ch = o2 && rd64(o2) == PLA_OWNER_VT ? pla_comp(o2, PLA_POKECHR_VT) : 0, pp = ch ? rd64(ch + 0x730) : 0;
        int sp = 0, fm = 0;
        if (pp && rd64(pp) == PLA_PARAM_VT && rd64(pp + 0x98)) {
            sp = (int)(gcall(c, PLA_MONSNO, pp, 0, 0, 0, 0) & 0xffff), fm = (int)(gcall(c, PLA_FORMNO, pp, 0, 0, 0, 0) & 0xffff);
            if (sp > 1100) sp = 0;
        }
        if (!sp && !late) { if (!a) scan_ask(); continue; }  // (the scan not done yet, or not there yet: tried again)
        pthread_mutex_lock(&g_spc_lock);
        if (g_spc[k].owner == owner) g_spc[k].state = sp ? 1 : -1, g_spc[k].species = sp, g_spc[k].form = fm < 64 ? fm : 0;
        pthread_mutex_unlock(&g_spc_lock);
        if (sp) VLOG("collide: owner %llx is #%d form %d (its Pokemon's owner %llx, PokemonParam %llx)\n", (unsigned long long)owner, sp, fm,
                     (unsigned long long)o2, (unsigned long long)pp);
        else {
            float nd = 1e9f, np[3] = {0, 0, 0};  // (the nearest Pokemon animation's owner: how far)
            pthread_mutex_lock(&g_scan_lock);
            for (int i = 0; i < g_nanim; i++) {
                float p[3];
                if (rd64(g_anim[i].actl) != PLA_ANIM_VT || !rd(g_anim[i].owner + 0xa0, p, 12)) continue;
                float d = (p[0] - at.x) * (p[0] - at.x) + (p[2] - at.z) * (p[2] - at.z);
                if (d < nd) nd = d, memcpy(np, p, 12);
            }
            pthread_mutex_unlock(&g_scan_lock);
            VLOG("collide: owner %llx at %.2f %.2f %.2f - no Pokemon at its place (animation %llx; the nearest %.2f m off, at %.2f %.2f %.2f): not one "
                 "for now\n", (unsigned long long)owner, at.x, at.y, at.z, (unsigned long long)a, sqrtf(nd), np[0], np[1], np[2]);
        }
    }
}

// parameters to set again later (a reaction's bool let go): Z-A a blackboard's (index), Arceus an animation's (name)
typedef struct { uint64_t obj; uint32_t idx, val; const char *name; double due; } Later;
static Later g_later[8];
static void later(uint64_t obj, uint32_t idx, const char *name, uint32_t val, double after) {
    for (int i = 0; i < 8; i++)
        if (!g_later[i].obj) { g_later[i] = (Later){obj, idx, val, name, now_s() + after}; return; }
}
static void pla_emote_step(struct Cpu *c) {  // (each game frame: the emotions under way, a step further)
    for (int i = 0; i < 4; i++) {
        Emote *e = &g_em[i];
        if (!e->actl) continue;
        if (e->step == 0) {
            if (g_pla_mode == 3) {
                anim_set(c, PLA_SET_INT, e->actl, "idle_emotion_int", 1);
                anim_set(c, PLA_SET_TRIGGER, e->actl, "idle_emotion_trigger", 1);
                e->actl = 0;
                continue;
            }
            anim_set(c, PLA_SET_INT, e->actl, "one_emotion_int", 1);
            anim_set(c, PLA_SET_BOOL, e->actl, "loop_emotion_bool", 1);
            anim_set(c, PLA_SET_TRIGGER, e->actl, "one_emotion_trigger", 1);
        } else if (e->step >= g_pla_mode) {
            anim_set(c, PLA_SET_BOOL, e->actl, "loop_emotion_bool", 0);
            e->actl = 0;
            continue;
        }
        e->step++;
    }
}
static double g_game_max;  // (LEGENDSVR_COLLIDE_LOG: the longest vr_collide_game since the last log - the reactions' cost on a frame)
static void collide_game(struct Cpu *c);
void vr_collide_game(struct Cpu *c) {
    double t0 = now_s();
    collide_game(c);
    double d = now_s() - t0;
    if (d > g_game_max) g_game_max = d;
}
// Arceus: a body's animation component - one of its owner's (vt), else (a Pokémon) the scan's at its place
static uint64_t pla_anim(uint64_t owner, uint64_t vt, V3 at) {
    uint64_t a = owner && rd64(owner) == PLA_OWNER_VT ? pla_comp(owner, vt) : 0;
    return a ? a : pla_anim_at(at, vt);
}
static bool react(struct Cpu *c, const React *r) {  // (false: to be tried again - Arceus' scan not done yet)
    bool poke = r->species > 0;
    const char *what = r->what == R_PET ? "pet" : r->what == R_PUNCH ? "punch" : r->what == R_GLAD ? "glad" : "heavy";
    if (r->what == R_HEAVY) {  // (gripped, too heavy to lift: its cry only)
        if (poke) cry(c, r->species, r->form, g_za ? 0 : 0, r->at);
        return true;
    }
    bool glad = r->what == R_PET || r->what == R_GLAD;
    if (g_za) {
        uint64_t bb = r->owner ? za_blackboard(r->owner) : 0;
        uint32_t ii, it;
        if (!bb) VLOG("%s: #%d - no blackboard of its own found to react with\n", what, r->species);
        else if (glad) {  // (its own glad motion: once-action 7)
            if (bb_index(bb, 0x68, vr_fnv64("once_action_int", 15), &ii) && bb_index(bb, 0xc8, vr_fnv64("once_action_trigger", 19), &it)) {
                bb_set(c, ZA_BB_SET_INT, bb, ii, 7);
                bb_set(c, ZA_BB_SET_TRIGGER, bb, it, 1);
                VLOG("%s: #%d's glad motion played (once_action 7, blackboard %llx)\n", what, r->species, (unsigned long long)bb);
            }
        } else {  // (its own flinch - a Pokémon's or a townsperson's: damage 1; else a person's stumble when walked into)
            if (bb_index(bb, 0x68, vr_fnv64("damage_int", 10), &ii) && bb_index(bb, 0xc8, vr_fnv64("damage_trigger", 14), &it)) {
                bb_set(c, ZA_BB_SET_INT, bb, ii, 1);
                bb_set(c, ZA_BB_SET_TRIGGER, bb, it, 1);
                VLOG("punch: %s%d's damage motion played (damage_int 1 + damage_trigger, blackboard %llx)\n", poke ? "#" : "the person #", r->species,
                     (unsigned long long)bb);
            } else if (bb_index(bb, 0xa8, vr_fnv64("move_to_bump", 12), &ii)) {
                bb_set(c, ZA_BB_SET_BOOL, bb, ii, 1);
                later(bb, ii, NULL, 0, 0.6);
                VLOG("punch: the person's stumble (move_to_bump, blackboard %llx)\n", (unsigned long long)bb);
            } else VLOG("punch: #%d has neither damage_int / damage_trigger nor move_to_bump\n", r->species);
        }
    } else {
        uint64_t a = pla_anim(r->owner, poke || r->kind != K_HUMAN ? PLA_ANIM_VT : PLA_PERSON_ANIM_VT, r->at);
        if (!a && !poke) a = pla_anim(r->owner, PLA_PERSON_ANIM_VT, r->at);
        if (!a && now_s() - r->t < 1.5) { scan_ask(); return false; }
        if (!a) VLOG("%s: #%d - no animation of its own found to react with (the buzz only)\n", what, r->species);
        else if (glad) {  // (its own emotion: glad - see pla_emote_step)
            bool done = false;
            for (int k = 0; k < 4 && !done; k++)
                if (!g_em[k].actl) g_em[k] = (Emote){a, 0, now_s(), r->species}, done = true;
            VLOG("%s: its animation %llx: %s\n", what, (unsigned long long)a, g_pla_mode == 3 ? "notice (idle_emotion 1)" : "glad (one_emotion 1)");
        } else if (rd64(a) == PLA_ANIM_VT) {  // (a Pokémon's flinch: damage01)
            anim_set(c, PLA_SET_BOOL, a, "damage01_bool", 1);
            anim_set(c, PLA_SET_TRIGGER, a, "damage01_trigger", 1);
            later(a, 0, "damage01_bool", 0, 0.5);
            VLOG("punch: #%d's damage motion (damage01_bool + damage01_trigger, its animation %llx)\n", r->species, (unsigned long long)a);
        } else {  // (a person's head shake)
            anim_set(c, PLA_SET_INT, a, "add_one_action_int", 2);
            anim_set(c, PLA_SET_TRIGGER, a, "add_one_action_trigger", 1);
            VLOG("punch: the person's head shake (add_one_action 2, its animation %llx)\n", (unsigned long long)a);
        }
    }
    if (poke && r->what != R_GLAD) cry(c, r->species, r->form, r->what == R_PET ? (g_za ? CRY_GLAD : 0) : CRY_ANGER, r->at);
    return true;
}
// ---- the held body moved, on the game's side (vr_collide_game: a game thread; Z-A's bodies: vr_collide_body)
// Legends: Arceus: the Pokemon's own scene object (its animation's, as for petting) has its physics character (vtable
// 0x700413ef88): Warp 0x7001983770(cc, &pos, &quat) puts it there each frame and SetForwardDirection 0x70019853a8 turns
// it - as the runtime moves the Pokemon people ride (pla_npc.c). Its character controller's "stands at its spot" byte
// (+0x240, vtable 0x700413c888) is set while held and its navigator's path stopped (StopPathfinding 0x700171b198), the way
// the runtime keeps a mount from walking off; both put back after.
// Legends Z-A: its character proxy (vtable 0x7003be6218, the one at its place) is written where it's held (+0x90) as the
// physics steps it (camera.c's body hook, before the step - as the runtime's warp moves the player), and its physics
// presence's filter is None while held (it doesn't shove the player: runtime warp.c's stand-ins), put back after.
#define PLA_POKE_CC_VT 0x700413ef88ull
#define PLA_CTRL_VT 0x700413c888ull
#define PLA_NAV_VT 0x7004127458ull
#define PLA_CC_WARP 0x7001983770ull
#define PLA_CC_FORWARD 0x70019853a8ull
#define PLA_NAV_STOP 0x700171b198ull
#define ZA_PROXY_VT 0x7003be6218ull
static float g_warp[8] __attribute__((aligned(16))), g_fwdv[4] __attribute__((aligned(16)));
static double g_hold_cost;  // (LEGENDSVR_COLLIDE_LOG: the longest hold step)
static uint64_t za_presence(uint64_t proxy, uint64_t *idp) {  // (Z-A: a proxy's body record in the hknp world - runtime warp.c)
    uint64_t id = rd64(proxy + 0x38), w = rd64(proxy + 0x50), hw = w ? rd64(w + 0x10) : 0, arr = hw ? rd64(hw + 0x38) : 0;
    if (!(id >> 63) || !arr) return 0;
    uint64_t r = arr + (id & 0xffffff) * 0xc0;
    uint32_t i1 = 0, i2 = 0;
    if (rd64(r + 0xb0) != id || !rd(r + 0x50, &i1, 4) || i1 != (uint32_t)id || !rd(r + 0x84, &i2, 4) || i2 != (uint32_t)id) return 0;
    *idp = id;
    return r;
}
// (Z-A: a body of the physics world standing at a place - a character's presence (the NPC or Pokemon layers, 4 / 5) - found
// in the world's body array (the player's proxy's world: runtime warp.c), the nearest within 0.5 m across; 0 none)
static int za_presence_at(V3 at, uint64_t *recs, uint64_t *ids, int max) {
    uint64_t me = vr_player_body(), w = me ? rd64(me + 0x50) : 0, hw = w ? rd64(w + 0x10) : 0, arr = hw ? rd64(hw + 0x38) : 0;
    int n = 0;
    if (!arr) return 0;
    static uint8_t buf[0xc0 * 256];
    for (uint64_t i0 = 0; i0 < 16384 && n < max; i0 += 256) {
        if (!rd(arr + i0 * 0xc0, buf, sizeof buf)) break;
        for (int k = 0; k < 256 && n < max; k++) {
            const uint8_t *r = buf + k * 0xc0;
            uint64_t id;
            uint32_t f;
            float p[3];
            memcpy(&id, r + 0xb0, 8), memcpy(&f, r + 0x8c, 4), memcpy(p, r + 0x30, 12);
            if (!(id >> 63) || (id & 0xffffff) != i0 + (uint64_t)k || ((f & 0x1f) != 4 && (f & 0x1f) != 5)) continue;
            float dx = p[0] - at.x, dz = p[2] - at.z;
            if (dx * dx + dz * dz < 0.5f * 0.5f && fabsf(p[1] - at.y) < 1.5f) recs[n] = arr + (i0 + (uint64_t)k) * 0xc0, ids[n] = id, n++;
        }
    }
    return n;
}
static void pres_away(Hold *H, const uint64_t *recs, const uint64_t *ids, int n) {  // (those presences: filter None, kept to put back)
    for (int i = 0; i < n && H->npres < 4; i++) {
        uint32_t f = *(volatile uint32_t *)(uintptr_t)(recs[i] + 0x8c);
        if (f == 0x1f) continue;
        H->pres[H->npres] = recs[i], H->pres_id[H->npres] = ids[i], H->pres_was[H->npres] = f, H->npres++;
        *(volatile uint32_t *)(uintptr_t)(recs[i] + 0x8c) = 0x1f;
    }
    H->pres_done = true;
}
// (where the mover puts it: held, a present ahead along its velocity - the game's pose is drawn a present after it's moved,
// the palette's correction is then only what the motion bends)
static V3 hold_lead(const Hold *H) {
    V3 t = v3(H->tgt[0], H->tgt[1], H->tgt[2]);
    if (g_grab && H->state == HOLD_ON) t = add(t, mul(H->v, H->lead));
    return t;
}
static void hold_game_end(struct Cpu *c, Hold *H, const char *why) {  // (the Pokemon its own again)
    if (H->game_on) {
        if (!g_za && H->cc && rd64(H->cc) == PLA_POKE_CC_VT) {
            float y = hold_ground(H);
            g_warp[0] = H->tgt[0], g_warp[1] = fmaxf(fminf(H->tgt[1], y + 0.05f), y), g_warp[2] = H->tgt[2], g_warp[3] = 0;
            float yaw = atan2f(H->fwd[0], H->fwd[2]);
            g_warp[4] = 0, g_warp[5] = sinf(yaw * 0.5f), g_warp[6] = 0, g_warp[7] = cosf(yaw * 0.5f);
            gcall(c, PLA_CC_WARP, H->cc, (uint64_t)(uintptr_t)g_warp, (uint64_t)(uintptr_t)(g_warp + 4), 0, 0);
        }
        if (!g_za && H->ctrl && rd64(H->ctrl) == PLA_CTRL_VT) *(volatile uint8_t *)(uintptr_t)(H->ctrl + 0x240) = H->ctrl_was;
        for (int i = 0; g_za && i < H->npres; i++)
            if (rd64(H->pres[i] + 0xb0) == H->pres_id[i] && *(volatile uint32_t *)(uintptr_t)(H->pres[i] + 0x8c) == 0x1f)
                *(volatile uint32_t *)(uintptr_t)(H->pres[i] + 0x8c) = H->pres_was[i];
    }
    VLOG("hold: #%d let go (%s) after %.1f s, at %.2f %.2f %.2f\n", H->species, why, now_s() - H->t0, H->tgt[0], H->tgt[1], H->tgt[2]);
    H->game_on = false, H->state = HOLD_NONE, g_held_sk = 0;
}
static void hold_step1(struct Cpu *c);
static void hold_step(struct Cpu *c) {  // (Z-A's camera update serves several cameras a frame, on more than one thread: one at a
    // time, once a present)
    static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;
    static uint64_t last;
    if (g_hold.state == HOLD_NONE || vr_present_count == last || pthread_mutex_trylock(&lk)) return;
    if (vr_present_count != last) last = vr_present_count, hold_step1(c);
    pthread_mutex_unlock(&lk);
}
static void hold_step1(struct Cpu *c) {
    Hold *H = &g_hold;
    if (H->state == HOLD_NONE) return;
    double t = now_s(), dt = H->game_t > 0 ? fmin(t - H->game_t, 0.1) : 0;
    static double pause_s = -1;  // (LEGENDSVR_HOLD_PAUSE=<s>: that long - tests whose screenshots hold a frame up)
    if (pause_s < 0) pause_s = getenv("LEGENDSVR_HOLD_PAUSE") ? atof(getenv("LEGENDSVR_HOLD_PAUSE")) : 0.5;
    bool paused = H->game_t > 0 && t - H->game_t > pause_s;  // (the scene camera not updated for half a second: the game's menu, a load)
    H->game_t = t;
    if (paused) { hold_game_end(c, H, "the game was paused - a menu, a load"); return; }
    // the world (world.c - the game's own queries, here on its thread): the ground under it, and its way from where the
    // world let it be to where the hands want it - its spheres (its feet's and, for a tall one, its head's) stopped at the
    // first surface; tossed, its flight
    {
        V3 at = v3(H->tgt[0], H->tgt[1], H->tgt[2]);
        // (from over it - and never from under the player's feet level: a body turned in the hands has its root anywhere)
        float up[3] = {at.x, fmaxf(at.y, g_player[1] + 0.5f) + 0.8f, at.z}, dn[3] = {at.x, fminf(at.y, g_player[1]) - 3.0f, at.z}, gp[3], gn[3];
        if (vr_world_cast(c, up, dn, 0.05f, gp, gn, NULL)) H->gw = gp[1] - 0.05f, H->gw_t = t;
        if (H->state == HOLD_TOSS) {
            V3 p0 = H->wprev, p1 = add(p0, mul(H->tv, (float)dt));
            H->tv.y -= GRAVITY * (float)dt;
            bool land = false;
            float a[3] = {p0.x, p0.y + H->rad, p0.z}, b2[3] = {p1.x, p1.y + H->rad, p1.z}, hp[3], hn[3], hf;
            if (dt > 0 && vr_world_cast(c, a, b2, H->rad, hp, hn, &hf)) {
                p1 = v3(hp[0], hp[1] - H->rad, hp[2]);
                V3 n = v3(hn[0], hn[1], hn[2]);
                if (n.y > 0.55f) land = true;  // (ground: it lands)
                else H->tv = sub(H->tv, mul(n, 1.3f * dot(H->tv, n))), H->bumps++;  // (a wall: off it, slower)
            }
            float g = hold_ground(H);
            if (p1.y <= g) p1.y = g, land = true;
            if (t - H->toss_t > 3.0 || H->bumps > 4) land = true;
            pthread_mutex_lock(&g_lock);
            H->x = H->wprev = p1, H->v = H->tv;
            H->tgt[0] = p1.x, H->tgt[1] = p1.y, H->tgt[2] = p1.z;
            pthread_mutex_unlock(&g_lock);
            if (land) {
                VLOG("hold: #%d tossed - landed after %.2f s at %.2f %.2f %.2f (%.2f m from where it was let go, %d bumps)\n", H->species,
                     t - H->toss_t, p1.x, p1.y, p1.z, len(sub(p1, H->toss0)), H->bumps);
                H->state = HOLD_DOWN;  // (lowered the last bit to the ground under it, then the game's)
            }
        } else if (H->state == HOLD_ON) {
            V3 p0 = H->wprev, d = sub(at, p0);
            float best = 1.0f;
            V3 bn = v3(0, 0, 0);
            int ns = H->hgt > 3 * H->rad ? 2 : 1;
            for (int k = 0; k < ns && len(d) > 1e-4f; k++) {
                float off = k ? H->hgt - H->rad : H->rad, a[3] = {p0.x, p0.y + off, p0.z}, b2[3] = {at.x, at.y + off, at.z}, hp[3], hn[3], hf;
                if (vr_world_cast(c, a, b2, H->rad, hp, hn, &hf) && dot(d, v3(hn[0], hn[1], hn[2])) < 0 && hf < best) best = hf, bn = v3(hn[0], hn[1], hn[2]);
            }
            V3 p1 = at;
            if (best < 1.0f) {  // (stopped at the surface; the rest of the way along it)
                V3 rest = mul(d, 1.0f - best);
                p1 = add(add(p0, mul(d, fmaxf(best - 0.002f / fmaxf(len(d), 1e-3f), 0))), sub(rest, mul(bn, dot(rest, bn))));
                static double said;
                if (g_log && t - said > 1.0) said = t, VLOG("hold: #%d meets the world (normal %+.2f %+.2f %+.2f) - held %.3f m short of the hands\n",
                                                          H->species, bn.x, bn.y, bn.z, len(sub(at, p1)));
                pthread_mutex_lock(&g_lock);
                if (g_grab) H->x = add(H->x, sub(p1, at)), H->root = p1;  // (the grab point moved with it)
                else H->x = p1;
                H->v = sub(H->v, mul(bn, fminf(dot(H->v, bn), 0)));
                H->tgt[0] = p1.x, H->tgt[1] = p1.y, H->tgt[2] = p1.z;
                pthread_mutex_unlock(&g_lock);
            }
            H->wprev = p1;
        } else H->wprev = at;
    }
    pthread_mutex_lock(&g_lock);
    const Body *b = NULL;
    for (int i = 0; i < NBODY; i++) if (g_bodies[i].sk == H->sk) b = &g_bodies[i];
    // (its skeleton not posed for 30 presents: gone - an area change; unless what moves it is still there: a held body out
    // of the camera's view isn't drawn, so not posed - held behind the back, the outside views of a test)
    bool mover = H->game_on && (g_za ? (H->proxy ? rd64(H->proxy) == ZA_PROXY_VT : H->node && rd64(H->node) == 0x7003be0d28ull)
                                     : H->cc && rd64(H->cc) == PLA_POKE_CC_VT);
    bool gone = mover ? b && vr_present_count - b->present > 600 : !b || vr_present_count - b->present > 30, battle = g_za && b && in_battle(b);
    float ground = hold_ground(H);
    V3 me = v3(g_player[0], g_player[1], g_player[2]), at = v3(H->tgt[0], H->tgt[1], H->tgt[2]);
    if (H->state == HOLD_ON && t - H->last > 1.0) H->state = HOLD_DOWN, VLOG("hold: the hands not posed for %.2f s - #%d lowered\n", t - H->last, H->species);
    if (H->state == HOLD_DOWN) {
        H->tgt[1] = at.y = fmaxf(at.y - DOWN_SPEED * (float)dt, ground);
        H->x = H->wprev = at;
        if (at.y <= ground + 0.02f) { pthread_mutex_unlock(&g_lock); hold_game_end(c, H, "on its ground"); return; }
    }
    pthread_mutex_unlock(&g_lock);
    const char *why = battle ? "a battle started" : gone ? "its body gone - an area change?" : !g_hold_can ? "a menu, an event or a battle - or not first person" :
                      len(sub(at, me)) > 3.0f ? "the player far from it" : NULL;
    if (why) { hold_game_end(c, H, why); return; }
    if (!H->game_on) {  // (what moves it: found once)
        if (!H->resolve_t0) H->resolve_t0 = t;
        if (!g_za) {
            uint64_t a = pla_anim_at(H->root0, PLA_ANIM_VT), x = a ? rd64(a + 0x1a8) : 0, o2 = x ? rd64(x + 0x18) - 0x50 : 0;
            if (o2 && rd64(o2) == PLA_OWNER_VT) {
                H->cc = pla_comp(o2, PLA_POKE_CC_VT), H->ctrl = pla_comp(o2, PLA_CTRL_VT), H->nav = pla_comp(o2, PLA_NAV_VT);
                uint64_t be[2], list[64];
                if (rd(o2 + 0x1d8, be, 16) && be[1] > be[0] && be[1] - be[0] <= sizeof list && rd(be[0], list, be[1] - be[0])) {
                    char buf[1024];
                    int k = 0;
                    for (size_t i = 0; i < (be[1] - be[0]) / 8 && k < 1000; i++) k += snprintf(buf + k, sizeof buf - k, " %llx", (unsigned long long)rd64(list[i] - 0x48));
                    VLOG("hold: #%d's own object %llx (animation %llx): components%s\n", H->species, (unsigned long long)o2, (unsigned long long)a, buf);
                }
            } else if (!a) scan_ask();
            if (H->cc) {
                if (H->ctrl) H->ctrl_was = *(volatile uint8_t *)(uintptr_t)(H->ctrl + 0x240);
                H->game_on = true;
                VLOG("hold: #%d moved by its physics character %llx (controller %llx, was %d; navigator %llx)\n", H->species,
                     (unsigned long long)H->cc, (unsigned long long)H->ctrl, H->ctrl_was, (unsigned long long)H->nav);
            }
        } else {
            // (Z-A: its proxy, as the physics steps it; a station's Pokemon (a townsperson's partner) has none stepped -
            // its scene node's place (+0xe0) is written instead, nothing else moving it)
            if (!H->proxy && !H->node && t - H->resolve_t0 > 0.5 && H->owner && rd64(H->owner) == 0x7003be0d28ull) {
                H->node = H->owner;
                // (its proxy all the same, not stepped - its presence would block the player where it's carried: one of
                // its node's components points at it)
                uint64_t cb = rd64(H->node + 0x148), ce = rd64(H->node + 0x150), comps[128], q[128], px = 0;
                if (cb && ce > cb && ce - cb <= sizeof comps && rd(cb, comps, ce - cb))
                    for (size_t i = 0; i < (ce - cb) / 8 && !px; i++)
                        if (rd(comps[i], q, sizeof q))
                            for (int k = 1; k < 128 && !px; k++) if (q[k] > 0x10000 && rd64(q[k]) == ZA_PROXY_VT) px = q[k];
                uint64_t recs[4], ids[4];
                int n = px ? (recs[0] = za_presence(px, &ids[0])) != 0 : za_presence_at(H->root0, recs, ids, 4);
                pres_away(H, recs, ids, n);
                VLOG("hold: #%d has no character proxy stepped at its place - moved by its node %llx (its proxy %llx; %d presences there out of the "
                     "player's way)\n", H->species, (unsigned long long)H->node, (unsigned long long)px, H->npres);
            }
            H->game_on = H->proxy != 0 || H->node != 0;
        }
        if (!H->game_on) {
            if (t - H->resolve_t0 > 1.5) { VLOG("hold: #%d - nothing found to move it with\n", H->species); hold_game_end(c, H, "not movable"); }
            return;
        }
    }
    if (!g_za) {
        if (rd64(H->cc) != PLA_POKE_CC_VT) { hold_game_end(c, H, "its physics character gone"); return; }
        if (H->ctrl && rd64(H->ctrl) == PLA_CTRL_VT) *(volatile uint8_t *)(uintptr_t)(H->ctrl + 0x240) = 1;
        if (H->nav && rd64(H->nav) == PLA_NAV_VT && *(volatile uint8_t *)(uintptr_t)(H->nav + 0x240)) gcall(c, PLA_NAV_STOP, H->nav, 0, 0, 0, 0);
        float yaw = atan2f(H->fwd[0], H->fwd[2]);
        V3 ld = hold_lead(H);
        g_warp[0] = ld.x, g_warp[1] = ld.y, g_warp[2] = ld.z, g_warp[3] = 0;
        g_warp[4] = 0, g_warp[5] = sinf(yaw * 0.5f), g_warp[6] = 0, g_warp[7] = cosf(yaw * 0.5f);
        gcall(c, PLA_CC_WARP, H->cc, (uint64_t)(uintptr_t)g_warp, (uint64_t)(uintptr_t)(g_warp + 4), 0, 0);
        g_fwdv[0] = H->fwd[0], g_fwdv[1] = 0, g_fwdv[2] = H->fwd[2], g_fwdv[3] = 0;
        gcall(c, PLA_CC_FORWARD, H->cc, (uint64_t)(uintptr_t)g_fwdv, 0, 0, 0);
    } else if (H->node && !H->proxy) {
        if (rd64(H->node) != 0x7003be0d28ull) { hold_game_end(c, H, "its node gone"); return; }
        float *p = (float *)(uintptr_t)(H->node + 0xe0);
        V3 ld = hold_lead(H);
        p[0] = ld.x, p[1] = ld.y, p[2] = ld.z;
    } else if (!H->pres_done && H->proxy) {
        uint64_t recs[1], ids[1];
        recs[0] = za_presence(H->proxy, &ids[0]);
        pres_away(H, recs, ids, recs[0] != 0);
        VLOG("hold: #%d's proxy %llx - its presence %llx %s\n", H->species, (unsigned long long)H->proxy, (unsigned long long)recs[0],
             H->npres ? "no longer blocks" : "not put away");
    }
    // held up: glad - small ones once, taken; medium ones over their ground now and then, the cry every other time
    bool up = H->state == HOLD_ON && H->tgt[1] > ground + 0.04f;
    if (H->state == HOLD_ON && t >= H->next_glad && (H->lift < 0 ? H->glads == 0 : up) && g_nrq < 8) {
        pthread_mutex_lock(&g_lock);
        bool cry_now = H->glads % 2 == 0;
        g_rq[g_nrq++] = (React){H->owner, H->sk, H->species, H->form, cry_now ? R_PET : R_GLAD, H->kind, at, t};
        pthread_mutex_unlock(&g_lock);
        H->glads++, H->next_glad = t + GLAD_EVERY;
    }
}
// ---- shoving, the game side (vr_collide_game: once a present): each shoved body moved by what's waiting - swept against
// the world first (its feet's sphere: stopped at the first surface, the rest along it), then by the movers picking up
// uses: Arceus Warp on its physics character (a Pokemon's 0x700413ef88, a person's 0x700413cad8 - their own object found
// by their animation as for petting), put on the ground under it; Z-A its character proxy's place, before its step (the
// body hook: vr_collide_body), or a station Pokemon's node. The player pushed back the same way: swept here, its body's
// place moved before its own step (vr_collide_player_push).
#define PLA_NPC_CC_VT 0x700413cad8ull
static void shove_step1(struct Cpu *c);
static void shove_step(struct Cpu *c) {
    static pthread_mutex_t lk = PTHREAD_MUTEX_INITIALIZER;
    static uint64_t last;
    if (vr_present_count == last || pthread_mutex_trylock(&lk)) return;
    if (vr_present_count != last) last = vr_present_count, shove_step1(c);
    pthread_mutex_unlock(&lk);
}
static V3 world_slide(struct Cpu *c, V3 p0, V3 m, float r, float h, bool *met) {  // (a sphere r at height h over p0 moved by m: where the world lets it)
    *met = false;
    if (len(m) < 1e-6f) return p0;
    float a[3] = {p0.x, p0.y + h, p0.z}, b[3] = {p0.x + m.x, p0.y + h + m.y, p0.z + m.z}, hp[3], hn[3], hf;
    if (!vr_world_cast(c, a, b, r, hp, hn, &hf)) return add(p0, m);
    V3 n = v3(hn[0], 0, hn[2]);
    if (dot(m, n) >= 0) return add(p0, m);
    *met = true;
    V3 p1 = add(p0, mul(m, fmaxf(hf - 0.002f / fmaxf(len(m), 1e-3f), 0))), rest = mul(m, 1.0f - hf);
    n = norm(n);
    rest = sub(rest, mul(n, dot(rest, n)));
    float a2[3] = {p1.x, p1.y + h, p1.z}, b2[3] = {p1.x + rest.x, p1.y + h, p1.z + rest.z};
    if (len(rest) > 1e-5f && !vr_world_cast(c, a2, b2, r, hp, hn, &hf)) p1 = add(p1, rest);
    return p1;
}
static void shove_step1(struct Cpu *c) {
    double t = now_s();
    static double tl;
    float dt = tl > 0 ? (float)fmin(t - tl, 0.1) : 0;
    tl = t;
    for (int i = 0; i < NSHOVE; i++) {
        Shove *s = &g_sh[i];
        if (!s->sk) continue;
        pthread_mutex_lock(&g_lock);
        const Body *b = NULL;
        for (int k = 0; k < NBODY; k++) if (g_bodies[k].sk == s->sk && vr_present_count - g_bodies[k].present < 30) b = &g_bodies[k];
        V3 root = b ? b->root : s->at, fwd = b ? b->fwd : v3(0, 0, 1), m = s->pend;
        s->pend = v3(0, 0, 0);
        m = add(m, mul(s->knock, dt));
        s->knock = mul(s->knock, expf(-8.0f * dt));
        if (len(s->knock) < 0.01f) s->knock = v3(0, 0, 0);
        bool can = b && shove_can(b);
        pthread_mutex_unlock(&g_lock);
        if (!b || (t - s->last > 3.0 && len(s->knock) < 0.01f && len(m) < 1e-6f)) {
            if (s->total > 0) VLOG("shove: #%d done - moved %.2f m in all over %.1f s\n", s->species, s->total, s->last - s->t0);
            pthread_mutex_lock(&g_lock);
            if (len(s->zp) < 1e-6f || !b) memset(s, 0, sizeof *s);
            pthread_mutex_unlock(&g_lock);
            continue;
        }
        if (!can) { s->knock = v3(0, 0, 0); continue; }
        if (len(m) < 1e-6f) continue;
        if (!s->game_on) {  // (what moves it: found once)
            if (!s->resolve_t0) s->resolve_t0 = t;
            if (!g_za) {
                uint64_t a = pla_anim_at(root, s->kind == K_HUMAN ? PLA_PERSON_ANIM_VT : PLA_ANIM_VT), x = a ? rd64(a + 0x1a8) : 0, o2 = x ? rd64(x + 0x18) - 0x50 : 0;
                if (!a) scan_ask();
                if (o2 && rd64(o2) == PLA_OWNER_VT) {
                    s->cc = pla_comp(o2, PLA_POKE_CC_VT);
                    if (!s->cc) s->cc = pla_comp(o2, PLA_NPC_CC_VT);
                }
                s->game_on = s->cc != 0;
            } else {
                if (!s->proxy && t - s->resolve_t0 > 0.3 && s->owner && rd64(s->owner) == 0x7003be0d28ull) s->node = s->owner;  // (none stepped: its node, as a station Pokemon's)
                s->game_on = s->proxy || s->node;
            }
            if (s->game_on) VLOG("shove: #%d (%s, %.1f kg, mobility %.2f) moved by its %s %llx\n", s->species, s->kind == K_HUMAN ? "a person" : "a Pokemon", s->kg, s->mob,
                                 s->cc ? "physics character" : s->proxy ? "character proxy" : "node", (unsigned long long)(s->cc ? s->cc : s->proxy ? s->proxy : s->node));
            else {
                if (t - s->resolve_t0 > 2.0) { VLOG("shove: #%d - nothing found to move it with\n", s->species); pthread_mutex_lock(&g_lock); memset(s, 0, sizeof *s); pthread_mutex_unlock(&g_lock); }
                continue;
            }
        }
        bool met;
        V3 p1 = world_slide(c, root, m, s->rad, s->rad + 0.05f, &met), mv = sub(p1, root);
        if (!g_za) {
            if (rd64(s->cc) != PLA_POKE_CC_VT && rd64(s->cc) != PLA_NPC_CC_VT) { memset(s, 0, sizeof *s); continue; }
            float up[3] = {p1.x, p1.y + 0.5f, p1.z}, dn[3] = {p1.x, p1.y - 0.8f, p1.z}, gp[3];
            if (vr_world_cast(c, up, dn, 0.05f, gp, NULL, NULL) && fabsf(gp[1] - 0.05f - p1.y) < 0.4f) p1.y = gp[1] - 0.05f;
            float yaw = atan2f(fwd.x, fwd.z);
            g_warp[0] = p1.x, g_warp[1] = p1.y, g_warp[2] = p1.z, g_warp[3] = 0;
            g_warp[4] = 0, g_warp[5] = sinf(yaw * 0.5f), g_warp[6] = 0, g_warp[7] = cosf(yaw * 0.5f);
            gcall(c, PLA_CC_WARP, s->cc, (uint64_t)(uintptr_t)g_warp, (uint64_t)(uintptr_t)(g_warp + 4), 0, 0);
            pthread_mutex_lock(&g_lock);
            for (int k = 0; k < NBODY; k++) if (g_bodies[k].sk == s->sk) g_bodies[k].root = p1;  // (where it is now: the next shove from there)
            pthread_mutex_unlock(&g_lock);
        } else if (s->node) {
            if (rd64(s->node) != 0x7003be0d28ull) { memset(s, 0, sizeof *s); continue; }
            float *p = (float *)(uintptr_t)(s->node + 0xe0);
            p[0] += mv.x, p[2] += mv.z;
        } else {
            pthread_mutex_lock(&g_lock);
            s->zp = add(s->zp, v3(mv.x, 0, mv.z));
            pthread_mutex_unlock(&g_lock);
        }
        s->total += len(mv), s->n++;
        if (t - s->said > 1.0) {
            s->said = t;
            VLOG("shove: #%d (%s%.1f kg, mobility %.2f) pushed %.3f m this frame (%.2f m/s)%s - %.2f m in all\n", s->species, s->kind == K_HUMAN ? "a person, " : "",
                 s->kg, s->mob, len(mv), dt > 0 ? len(mv) / dt : 0, met ? ", stopped by the world" : "", s->total);
        }
    }
    // the player pushed back
    pthread_mutex_lock(&g_lock);
    V3 m = g_ppend, me = v3(g_player[0], g_player[1], g_player[2]);
    g_ppend = v3(0, 0, 0);
    pthread_mutex_unlock(&g_lock);
    if (len(m) > 1e-6f && g_hold_can && g_shove) {
        bool met;
        V3 p1 = world_slide(c, me, m, 0.25f, 0.6f, &met), mv = sub(p1, me);
        pthread_mutex_lock(&g_lock);
        g_pz = add(g_pz, v3(mv.x, 0, mv.z));
        pthread_mutex_unlock(&g_lock);
        g_pback_total += len(mv);
        if (t - g_pback_said > 1.0)
            g_pback_said = t, VLOG("shove: the player pushed back %.3f m this frame (%.2f m/s)%s - %.2f m since the last line\n", len(mv), dt > 0 ? len(mv) / dt : 0,
                                   met ? ", stopped by the world" : "", g_pback_total), g_pback_total = 0;
    }
}
// camera.c's body hook, the player's body (both games: its place +0x90, before its step): pushed back by what's waiting
void vr_collide_player_push(uint64_t o) {
    if (!g_shove || o <= 0x10000) return;
    pthread_mutex_lock(&g_lock);
    V3 m = g_pz;
    g_pz = v3(0, 0, 0);
    pthread_mutex_unlock(&g_lock);
    if (len(m) < 1e-6f || !g_hold_can) return;
    float *p = (float *)(uintptr_t)(o + 0x90);
    p[0] += m.x, p[2] += m.z;
}

// ---- Z-A's personal space, in first person. The game keeps the player a body's width from a Pokemon: the player's character
// proxy (layer 3) is stopped by the Pokemon's physics presences (layers 4 / 5, as wide as it is - the AI doesn't step back:
// a Gardevoir put 0.45 m away stood still while the player slid back to 1.01 m; its presences' filter None, the player
// stayed - Lua-traced 2026-11-21). Gardevoir ended up 1 m away, Charizard 1.9 m: out of arm's reach. In first person (out
// of events and menus) those presences are left out of the player's own step only - every other body's step still meets
// them (the crowd, the traffic, the Pokemon's own) - and the player stops at the Pokemon's own shape instead (the capsules
// the hands meet), ME_R from its surface at any height the player's body spans: a hand can reach it. Outside first person
// the game's distance as before.
#define ME_R 0.22f   // (m: the player's body, from its middle - a torso's half depth and a little)
#define ME_H 1.7f    // (m: its height)
#define NPROX 64
static struct { uint64_t o; float p[3]; uint64_t present; } g_prox[NPROX];  // (the character proxies stepped lately: where)
static volatile int g_pstep_on;   // (the player's step running with the presences out - another body's step at that moment: counted)
static int g_pstep_overlap, g_pstep_nested, g_pstep_near, g_pstep_n, g_pstep_push;
static volatile pid_t g_pstep_tid;
static double g_pstep_t;          // (LEGENDSVR_COLLIDE_LOG: the time spent around the player's step, per present)
static bool g_personal = true;    // (LEGENDSVR_PERSONAL_SPACE=game: the game's distance in first person too - a test's A/B)
static int body_presences(Body *b) {  // (g_lock held: its presences, found once - its proxy's record and those beside it)
    if (b->npres) {
        int ok = 0;
        for (int i = 0; i < b->npres; i++) ok += rd64(b->pres[i] + 0xb0) == b->pres_id[i];
        if (ok == b->npres) return b->npres;
        b->npres = 0;
    }
    if (vr_present_count < b->pres_tried + 30) return 0;
    b->pres_tried = vr_present_count;
    // (its proxy: the one stepped nearest its shapes' middle, within them - the skeleton's root isn't where the proxy is)
    uint64_t px = 0, me = vr_player_body();
    float bd = 1e9f, cx = 0.5f * (b->lo.x + b->hi.x), cz = 0.5f * (b->lo.z + b->hi.z);
    for (int i = 0; i < NPROX; i++) {
        const float *q = g_prox[i].p;
        if (!g_prox[i].o || g_prox[i].o == me || vr_present_count - g_prox[i].present > 4 || q[0] < b->lo.x - 0.2f || q[0] > b->hi.x + 0.2f ||
            q[2] < b->lo.z - 0.2f || q[2] > b->hi.z + 0.2f || q[1] < b->lo.y - 0.8f || q[1] > b->hi.y)
            continue;
        float d = (q[0] - cx) * (q[0] - cx) + (q[2] - cz) * (q[2] - cz);
        if (d < bd) bd = d, px = g_prox[i].o;
    }
    uint64_t id, r = px ? za_presence(px, &id) : 0;
    if (!r) {
        VLOG("personal space: #%d - %s\n", b->species, px ? "its proxy has no presence" : "no proxy stepped at its place (the game's distance)");
        return 0;
    }
    float at[3];
    if (!rd(r + 0x30, at, 12)) return 0;
    for (int k = -3; k <= 3 && b->npres < 4; k++) {  // (its presences sit side by side in the world's body array)
        uint64_t q = r + (uint64_t)((int64_t)k * 0xc0), qid;
        uint32_t f;
        float p[3];
        if (!rd(q + 0xb0, &qid, 8) || !(qid >> 63) || (qid & 0xffffff) != (id & 0xffffff) + (uint64_t)(int64_t)k || !rd(q + 0x8c, &f, 4) ||
            !rd(q + 0x30, p, 12) || ((f & 0x1f) != 4 && (f & 0x1f) != 5) || fabsf(p[0] - at[0]) + fabsf(p[1] - at[1]) + fabsf(p[2] - at[2]) > 0.05f)
            continue;
        b->pres[b->npres] = q, b->pres_id[b->npres] = qid, b->npres++;
    }
    VLOG("personal space: #%d's presences %d (its proxy %llx) - out of the player's step in first person\n", b->species, b->npres, (unsigned long long)px);
    return b->npres;
}
// (the player's feet p (world) out of near Pokemon's shapes by ME_R across, at the heights it spans: how far it was moved)
static float personal_push(float *p) {
    float moved = 0;
    for (int it = 0; it < 2; it++) {
        V3 best = v3(0, 0, 0);
        float deficit = 0;
        for (int bi = 0; bi < NBODY; bi++) {
            const Body *b = &g_bodies[bi];
            if (!b->sk || vr_present_count - b->present > 4 || b->kind != K_POKE || b->species <= 0 || b->sk == g_hold.sk) continue;
            if (p[0] < b->lo.x - ME_R || p[2] < b->lo.z - ME_R || p[0] > b->hi.x + ME_R || p[2] > b->hi.z + ME_R || b->hi.y < p[1] || b->lo.y > p[1] + ME_H) continue;
            for (int k = 0; k < b->ncap; k++) {
                const Cap *c = &b->cap[k];
                // (the capsule's segment within the player's heights, then the nearest of it across)
                V3 a = c->a, e = c->b;
                float y0 = p[1] - c->r, y1 = p[1] + ME_H + c->r;
                if (fmaxf(a.y, e.y) < y0 || fminf(a.y, e.y) > y1) continue;
                V3 ab = sub(e, a);
                float L2 = ab.x * ab.x + ab.z * ab.z, t = L2 > 1e-8f ? ((p[0] - a.x) * ab.x + (p[2] - a.z) * ab.z) / L2 : 0;
                t = fminf(fmaxf(t, 0), 1);
                V3 q = add(a, mul(ab, t));
                if (q.y < y0 || q.y > y1) continue;
                float r = c->r * fmaxf(c->k, 1), dx = p[0] - q.x, dz = p[2] - q.z, d = sqrtf(dx * dx + dz * dz), need = r + ME_R - d;
                if (need > deficit) deficit = need, best = d > 1e-4f ? v3(dx / d, 0, dz / d) : v3(1, 0, 0);
            }
        }
        if (deficit <= 1e-4f) break;
        p[0] += best.x * deficit, p[2] += best.z * deficit, moved += deficit;
    }
    return moved;
}
// camera.c's body hook, the player's proxy (Z-A): its step run here, the near Pokemon's presences out of it - true: it ran
bool vr_collide_player_step(struct Cpu *c, uint64_t addr, uint64_t o) {
    if (!g_za || !g_on || !g_personal || !g_hold_can || !vr_api->call_original) {
        static int said;
        if (!said++) VLOG("personal space: not now (first person %d, collide %d, on %d)\n", g_hold_can, g_on, g_personal);
        return false;
    }
    double t0 = g_log ? now_s() : 0;
    uint64_t rec[NBODY * 4];
    uint32_t was[NBODY * 4];
    int n = 0;
    pthread_mutex_lock(&g_lock);
    V3 me = v3(g_player[0], g_player[1], g_player[2]);
    for (int bi = 0; bi < NBODY; bi++) {
        Body *b = &g_bodies[bi];
        if (!b->sk || vr_present_count - b->present > 4 || b->kind != K_POKE || b->species <= 0 || b->sk == g_hold.sk) continue;
        V3 d = sub(b->root, me);
        if (d.x * d.x + d.z * d.z > 3.0f * 3.0f) continue;
        for (int i = 0, m = body_presences(b); i < m; i++) {
            uint32_t f = *(volatile uint32_t *)(uintptr_t)(b->pres[i] + 0x8c);
            if ((f & 0x1f) == 0x1f) continue;
            rec[n] = b->pres[i], was[n] = f, n++;
            *(volatile uint32_t *)(uintptr_t)(b->pres[i] + 0x8c) = (f & ~0x1fu) | 0x1f;
        }
    }
    pthread_mutex_unlock(&g_lock);
    if (!n) return false;  // (no Pokemon near: the step as ever)
    double t1 = g_log ? now_s() : 0;
    g_pstep_tid = gettid(), g_pstep_on = 1;
    vr_api->call_original(c, addr);
    g_pstep_on = 0;
    if (g_log) t0 += now_s() - t1;  // (the game's own step isn't ours)
    for (int i = 0; i < n; i++)
        if ((*(volatile uint32_t *)(uintptr_t)(rec[i] + 0x8c) & 0x1f) == 0x1f) *(volatile uint32_t *)(uintptr_t)(rec[i] + 0x8c) = was[i];
    pthread_mutex_lock(&g_lock);
    float *p = (float *)(uintptr_t)(o + 0x90), q[3] = {p[0], p[1], p[2]};
    float moved = personal_push(q);
    if (moved > 0) p[0] = q[0], p[2] = q[2], g_pstep_push++;
    g_pstep_n++;
    if (g_log) g_pstep_t += now_s() - t0;
    pthread_mutex_unlock(&g_lock);
    return true;
}

// Z-A: each character body as the physics steps it (camera.c's body hook, before the step): the held one put there
void vr_collide_body(uint64_t o) {
    Hold *H = &g_hold;
    if (g_za && g_on && o > 0x10000) {  // (where each proxy is: the personal space finds a Pokemon's by it)
        int k = (int)(((o >> 4) * 0x9E3779B97F4A7C15ull) >> 58), free_k = -1;  // (its slot: its own, else a free or stale one near)
        for (int j = 0; j < 8; j++) {
            int q = (k + j) % NPROX;
            if (g_prox[q].o == o) { free_k = q; break; }
            if (free_k < 0 && (!g_prox[q].o || vr_present_count - g_prox[q].present > 4)) free_k = q;
        }
        k = free_k >= 0 ? free_k : k;
        float pp[3];
        bool ok = rd(o + 0x90, pp, 12);
        if (g_pstep_on) {  // (another body's step while the player's runs with the presences out: the log)
            g_pstep_overlap++;
            if (gettid() == g_pstep_tid) g_pstep_nested++;
            float dx = pp[0] - g_player[0], dz = pp[2] - g_player[2];
            if (ok && dx * dx + dz * dz < 4.0f * 4.0f) g_pstep_near++;
        }
        if (ok) g_prox[k].o = o, memcpy(g_prox[k].p, pp, 12), g_prox[k].present = vr_present_count;
    }
    if (g_za && o > 0x10000 && o != vr_player_body()) {  // (shoving: a shoved body's proxy found by its place; its move before its step)
        for (int i = 0; i < NSHOVE; i++) {
            Shove *sv = &g_sh[i];
            if (!sv->sk) continue;
            if (sv->proxy == o) {
                pthread_mutex_lock(&g_lock);
                V3 m = sv->zp;
                sv->zp = v3(0, 0, 0);
                pthread_mutex_unlock(&g_lock);
                if (len(m) > 1e-6f && rd64(o) == ZA_PROXY_VT) {
                    float *p = (float *)(uintptr_t)(o + 0x90);
                    p[0] += m.x, p[2] += m.z;
                }
            } else if (!sv->proxy && !sv->node && rd64(o) == ZA_PROXY_VT) {
                float p[3];
                if (rd(o + 0x90, p, 12) && (p[0] - sv->at.x) * (p[0] - sv->at.x) + (p[2] - sv->at.z) * (p[2] - sv->at.z) < 0.35f * 0.35f && fabsf(p[1] - sv->at.y) < 0.8f)
                    sv->proxy = o;
            }
        }
    }
    if (!g_za || H->state == HOLD_NONE || o <= 0x10000 || rd64(o) != ZA_PROXY_VT) return;
    if (o == H->proxy) {
        float *p = (float *)(uintptr_t)(o + 0x90);
        V3 ld = hold_lead(H);
        p[0] = ld.x, p[1] = ld.y, p[2] = ld.z;
        memset((void *)(uintptr_t)(o + 0xc0), 0, 0x30);  // (its velocity (+0xc0: gravity's pull grew there, 2.45 m/s a quarter second -
        // left, it sank a little more each frame between the writes), and the two after it: still where it's held)
        return;
    }
    if (H->proxy || o == vr_player_body()) return;
    float p[3];  // (its proxy: the one stepped at where it stood when taken)
    if (!rd(o + 0x90, p, 12)) return;
    float dx = p[0] - H->root0.x, dz = p[2] - H->root0.z;
    if (dx * dx + dz * dz < 0.3f * 0.3f && fabsf(p[1] - H->root0.y) < 0.8f) {
        H->proxy = o;
        VLOG("hold: #%d's character proxy %llx (%.2f m from where it stood, layer %u)\n", H->species, (unsigned long long)o, sqrtf(dx * dx + dz * dz),
             (unsigned)(rd64(o + 0x40) & 0x1f));
    }
}

static void collide_game(struct Cpu *c) {
    if (!vr_api->guest_call || vr_api->abi < 4) return;
    {   // (LEGENDSVR_TEST_WAIT3=<present>,<present>: the player's wait_int set to 3 (battle wait) at the first, back to 1 at
        // the second, through the game's own setter - as a battle's start and end set it (tests: a battle's rules without one)
        static long on = -1, off;
        if (on < 0) { const char *e = getenv("LEGENDSVR_TEST_WAIT3"); on = 0; if (e) on = atol(e), off = strchr(e, ',') ? atol(strchr(e, ',') + 1) : 0; }
        uint32_t ix;
        long pc = (long)vr_present_count;
        if (on && g_za && g_player_bb && (pc == on || pc == off) && bb_index(g_player_bb, 0x68, g_wait_hash, &ix)) {
            static long done;
            if (done != pc) done = pc, bb_set(c, ZA_BB_SET_INT, g_player_bb, ix, pc == on ? 3 : 1), VLOG("test: the player's wait_int set to %d\n", pc == on ? 3 : 1);
        }
    }
    if (!g_za) pla_emote_step(c), spc_step(c);
    {
        double h0 = g_log ? now_s() : 0;
        hold_step(c);
        shove_step(c);
        if (g_log && now_s() - h0 > g_hold_cost) g_hold_cost = now_s() - h0;
    }
    double t = now_s();
    for (int i = 0; i < 8; i++) {
        Later *l = &g_later[i];
        if (!l->obj || t < l->due) continue;
        if (g_za && rd64(l->obj) == ZA_BB_VT) bb_set(c, ZA_BB_SET_BOOL, l->obj, l->idx, l->val);
        else if (!g_za) anim_set(c, PLA_SET_BOOL, l->obj, l->name, l->val);
        l->obj = 0;
    }
    if (!g_nrq) return;
    React rq[8];
    int n;
    pthread_mutex_lock(&g_lock);
    n = g_nrq, memcpy(rq, g_rq, sizeof rq), g_nrq = 0;
    pthread_mutex_unlock(&g_lock);
    for (int i = 0; i < n; i++)
        if (!react(c, &rq[i])) {
            pthread_mutex_lock(&g_lock);
            if (g_nrq < 8) g_rq[g_nrq++] = rq[i];
            pthread_mutex_unlock(&g_lock);
        }
}

// Once a present (body.c, the player's pose): the log
void vr_collide_frame(uint64_t present) {
    if (!g_log || present % (uint64_t)g_log) return;
    pthread_mutex_lock(&g_lock);
    int nb = 0;
    for (int i = 0; i < NBODY; i++) {
        const Body *b = &g_bodies[i];
        if (!b->sk || present - b->present > 4) continue;
        nb++;
        const Info *in = &g_info[b->info];
        V3 d = sub(b->root, v3(g_player[0], g_player[1], g_player[2]));
        VLOG("collide: body %llx %s %s #%d, %d shapes (%s %d), at %.2f m (%+.2f %+.2f %+.2f), bounds %.2f %.2f %.2f .. %.2f %.2f %.2f\n", (unsigned long long)b->sk,
             b->kind == K_HUMAN ? "person" : b->species ? "pokemon" : "creature", b->name[0] ? b->name : "-", b->species, b->ncap,
             in->kind == K_HUMAN ? "rig" : in->mesh == 4 ? "mesh" : "bones", in->mesh, len(d), d.x, d.y, d.z, b->lo.x, b->lo.y, b->lo.z, b->hi.x, b->hi.y, b->hi.z);
    }
    VLOG("collide: %d bodies near; cost: record %.1f us a frame (%d records), push %.1f us (%d calls), reactions at most %.1f us (the hold's step %.1f); "
         "the nearest other body %.1f m away\n", nb, g_t_rec * 1e6 / g_log, g_n_rec, g_t_push * 1e6 / g_log, g_n_calls, g_game_max * 1e6, g_hold_cost * 1e6,
         g_nearest);
    if (g_hold.state != HOLD_NONE) {
        const Body *hb = NULL;
        for (int i = 0; i < NBODY; i++) if (g_bodies[i].sk == g_hold.sk) hb = &g_bodies[i];
        float ground = hold_ground(&g_hold);
        VLOG("hold: %s #%d (hands %d) - to %.3f %.3f %.3f (%.3f over its ground, the hands moved %.3f %.3f %.3f by it), its body at %.3f %.3f %.3f (%.3f off)\n",
             g_hold.state == HOLD_ON ? "holding" : g_hold.state == HOLD_TOSS ? "tossed" : "lowering", g_hold.species, g_hold.hands, g_hold.tgt[0], g_hold.tgt[1],
             g_hold.tgt[2], g_hold.tgt[1] - ground, g_hold.dv.x, g_hold.dv.y, g_hold.dv.z, hb ? hb->root.x : 0, hb ? hb->root.y : 0, hb ? hb->root.z : 0,
             hb ? len(sub(hb->root, v3(g_hold.tgt[0], g_hold.tgt[1], g_hold.tgt[2]))) : -1);
        if (g_grab) VLOG("hold: drawn on the hands - the palette at most %.1f cm and %.0f deg off the game's own pose since the last\n",
                         g_hold.res_dmax * 100, g_hold.res_amax);
        g_hold.res_dmax = g_hold.res_amax = 0;
    }
    if (g_za && g_pstep_n)
        VLOG("personal space: %d player steps with the Pokemon's presences out, %d pushed out of a Pokemon's shape, %.1f us a present; "
             "other bodies stepped meanwhile %d (inside it %d, within 4 m %d)\n", g_pstep_n, g_pstep_push, g_pstep_t * 1e6 / g_log, g_pstep_overlap,
             g_pstep_nested, g_pstep_near);
    g_pstep_n = g_pstep_push = g_pstep_overlap = g_pstep_nested = g_pstep_near = 0, g_pstep_t = 0;
    if (g_n_react) VLOG("react: %d bodies' joints asked (%.1f us a frame), %d bodies bent; %s\n", g_n_react, g_t_react * 1e6 / g_log, g_n_bent,
                        g_npcap ? "the player's shape known" : "no player shape");
    for (int i = 0; i < NBODY; i++) {
        const Bends *B = &g_bend[i];
        if (!BUSY(B)) continue;
        char buf[400];
        int k = 0;
        for (int j = 0; j < B->nb && k < 360; j++) k += snprintf(buf + k, sizeof buf - k, " %d:%.0f", B->b[j].bone, len(B->b[j].th) * 57.29578f);
        VLOG("react: skeleton %llx turned (joint:degrees)%s\n", (unsigned long long)B->sk, buf);
    }
    g_t_react = 0, g_n_react = g_n_bent = 0;
    g_t_rec = g_t_push = g_game_max = g_hold_cost = 0, g_n_rec = g_n_calls = 0, g_nearest = 99;
    pthread_mutex_unlock(&g_lock);
    for (int h = 0; h < 2; h++) {
        VrContact c;
        if (vr_collide_contact(h, &c))
            VLOG("collide: hand %d touches %llx (%s, %s, bone %d) at %.3f %.3f %.3f, normal %+.2f %+.2f %+.2f, asked %.1f cm in, pushed %.1f cm, "
                 "%.2f s, %.2f m/s across\n", h, (unsigned long long)c.sk, c.kind == K_HUMAN ? "person" : "pokemon",
                 c.part == PART_HEAD ? "head" : c.part == PART_LIMB ? "limb" : "body", c.bone, c.point[0], c.point[1], c.point[2], c.normal[0],
                 c.normal[1], c.normal[2], c.depth * 100, c.push * 100, c.seconds, c.speed);
    }
}

void vr_collide_install(uint64_t title_id, const int *human_slots) {
    const char *e;
    if ((e = getenv("LEGENDSVR_COLLIDE"))) g_on = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_COLLIDE_MESH"))) g_mesh = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_PET"))) g_pet = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_PUNCH"))) g_punch = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_CRY"))) g_cry = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_PET_PLA"))) g_pla_mode = atoi(e) >= 1 && atoi(e) <= 3 ? atoi(e) : 1;
    if ((e = getenv("LEGENDSVR_COLLIDE_LOG"))) g_log = atoi(e) > 0 ? atoi(e) : 0;
    g_holdtest = !(e = getenv("LEGENDSVR_HOLD")) || atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_HOLD_GRAB"))) g_grab = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_REACT"))) g_react = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_BEND_LOG"))) g_bendlog = atoi(e);
    if ((e = getenv("LEGENDSVR_HOLD_LOG"))) g_holdlog = atoi(e);
    g_wait_hash = vr_fnv64("wait_int", 8);
    if ((e = getenv("LEGENDSVR_PERSONAL_SPACE"))) g_personal = strcmp(e, "game") != 0;
    if ((e = getenv("LEGENDSVR_ZA_BATTLES"))) g_battles = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_SHOVE"))) g_shove = atoi(e) != 0;
    if (title_id == 0x0100F43008C44000ull && vr_api->register_fnhook) vr_api->register_fnhook(ZA_BB_SET_INT, bb_int_hook);  // (Z-A's battles)
    memcpy(g_hslot, human_slots, sizeof g_hslot);
    for (size_t i = 0; i < sizeof k_cgames / sizeof *k_cgames; i++)
        if (k_cgames[i].title == title_id) g_cg = &k_cgames[i];
    g_za = title_id == 0x0100F43008C44000ull;
    VLOG("collide: the hands %s%s%s\n", g_on ? "stop at people and Pokemon" : "go through bodies (LEGENDSVR_COLLIDE=0)",
         g_on && g_pet ? "; petting on" : "", g_on && g_punch ? "; punching on" : "");
}
