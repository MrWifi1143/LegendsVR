// LegendsVR: shared state between the OpenXR side (vrmod.c) and the per-game camera hooks (camera.c).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include <vulkan/vulkan.h>

#include "plugin.h"

#define LEGENDSVR_VERSION "0.1.0-alpha"  // (the release; legendsvr.ini and the log say it)

extern const LarecompPluginApi *vr_api;
extern volatile uint64_t vr_present_count;  // presented game frames (counted in vrmod.c's frame hook)
#define VLOG(...) vr_api->log("[vr] " __VA_ARGS__)

// Poses are in the LOCAL reference space: origin where the head was at the start, +y up, -z forward, meters
typedef struct {
    float q[4];  // orientation quaternion x, y, z, w
    float p[3];  // position
} VrPose;

// A field of view as the tangents of its four half-angles (left and down negative)
typedef struct { float l, r, u, d; } VrFov;

// A hand's fingers: how much each joint bends toward the palm (radians) - thumb, index, middle, ring, pinky; each from
// the knuckle out (input.c: from the controllers' grip / trigger / touch, or every joint from hand tracking)
typedef struct {
    bool valid, tracked;  // (tracked: from hand tracking, each joint its own)
    float bend[5][3];
    float grip;           // (the grip's pull, 0..1: the belt)
    float trigger;        // (the trigger's, 0..1: the belt's recall)
    bool wrist_valid;     // (hand tracking: the real wrist - its place, and the palm's turn: -z the fingers, -y out of
    VrPose wrist;         // the palm - in the views' space; the hand is put there rather than guessed from the grip)
} VrFingers;

// The headset's latest views (vrmod.c's frame loop, predicted for when a frame set up now will be seen)
typedef struct {
    bool valid;
    VrPose head;
    VrPose eye[2];  // 0 left, 1 right
    VrFov fov[2];
    bool hand_valid[2];  // (the controllers' grip poses: 0 left, 1 right - where they are held)
    VrPose hand[2];
    float hand_vel[2][3];  // (their velocity, m/s, when the runtime gives it)
    bool vel_valid[2];
    float hand_avel[2][3]; // (their turning, rad/s, when the runtime gives it)
    bool avel_valid[2];
    VrFingers fingers[2];
    bool floor_valid;      // (the eyes' height over the floor - the runtime's STAGE space - for your height)
    float eye_floor;
    bool aim_valid[2];     // (the controllers' aim poses: -z where they point - the height menu's laser)
    VrPose aim[2];
} VrViews;

// What the game camera of one frame was set up with: which eye (-1: both, mono), from where, the eye's field of view
// (the compositor is told this one), and the frustum the game drew: symmetric, the tangents of its half-angles rx, ry,
// in the shape of the game's image (rx / ry its aspect) and around the eye's field of view. The desktop window shows
// the whole image, undistorted (a wider view than the eye's); the headset is given the part the eye sees.
typedef struct {
    bool valid;
    int eye;
    VrPose pose;
    VrFov fov;
    float rx, ry;
    bool pair;        // stereo pairs (the recomp draws the frame again for eye 1, api.set_stereo): eye 1's view below
    VrPose pose1;
    VrFov fov1;
    VrPose head;      // (the head and the controllers' grips when this setup was made - the belt's balls drawn with it)
    VrPose hand[2];
    bool hand_ok[2];
    float unit;       // (world units per meter of the headset's space as this setup drew: the game's distances / ours)
    bool has_proj;    // (the projection the frame's draws read - its per-view constants: the scene's depth from it)
    float proj[16];
} VrShot;
// Stereo pairs: both eyes of one moment - the game draws eye 0 (left), the recomp draws the same frame again with eye
// 1's view (camera.c vr_camera_stereo_cbuf). Without it (an older recomp, LEGENDSVR_PAIRS=0): one eye per frame.
extern bool vr_pairs;

// vrmod.c -> camera.c: the game image's width / height (the frustum drawn has this shape)
extern volatile float vr_image_aspect;

// camera.c: per-game hooks; returns true when this game's camera is driven by the headset
bool vr_camera_install(uint64_t title_id);
// input.c -> camera.c: snap turns - whether this game's free camera can take them, and one step (+1 right, -1 left)
bool vr_camera_can_snap(void);
// camera.c: an event (a cutscene, a talk) runs and is shown on the virtual screen (LEGENDSVR_CUTSCENE=screen)
bool vr_event_active(void);
void vr_camera_snap(int dir);
// vrmod.c -> camera.c: the views the next game frames should render
void vr_camera_set_views(const VrViews *v);
// vrmod.c -> camera.c: the headset's space moved (a recenter): where your head is next becomes the character's head
void vr_camera_recenter(void);
// camera.c -> vrmod.c: the setup of the frame whose camera was set while vr_present_count was `present`
bool vr_camera_shot(uint64_t present, VrShot *out);
// runtime -> camera.c: a constant buffer read by a draw (finds which setup the frame being recorded draws with)
void vr_camera_cbuf(int stage, uint64_t addr, uint32_t size);
// camera.c -> vrmod.c: the present count of that setup (0: none seen)
uint64_t vr_camera_drawn(void);
// runtime -> camera.c (stereo pairs): a constant buffer as eye 0's draw read it; eye 1's view put in out (returns 1)
int vr_camera_stereo_cbuf(int stage, uint64_t addr, uint32_t size, const void *in, void *out);

// The player character as the upper body's IK sees it (camera.c -> body.c, each scene camera update), in game world
// units: where it stands, which way the view faces (yaw: atan2 of the forward direction's x, z), where your head and
// hands are now and how the hands are turned (their x, y, z axes), the world's scale (units per meter), first person
typedef struct {
    bool valid, first;
    float feet[3], yaw, head[3], scale;  // (scale: world units per meter of your movement - your height matched)
    float head_joint[3];  // (the character's head joint as the eyes were put on it: the hands are placed from it)
    float lean[3];        // (your head's move from the character's: world units - the body follows it)
    bool hand_valid[2];
    float hand[2][3], hand_rot[2][9];
    VrFingers fingers[2];
    bool wrist_valid[2];  // (hand tracking: the wrist's place and the palm's axes, world: the hand put there)
    float wrist[2][3], wrist_rot[2][9];
    float user_height;    // (your height, meters - the arm reach's auto)
    float eye_off[3];     // (the eyes from the character's head joint, world units: left, up, forward)
    float head_fwd[3], head_up[3];  // (where your head looks and its up, world: the body faces and leans with it)
    bool seated;          // (seated: your crouch isn't the body's)
    bool stand_eye;       // (the eyes kept at the standing head's height: the game crouched for your crouch - camera.c)
} VrBody;
void vr_body_install(uint64_t title_id);

// config.c: legendsvr.ini in the game folder -> the settings' environment variables (not overriding set ones)
void vr_config_load(const LarecompPluginApi *api);
// config.c: those settings written back (the height menu): each key's line replaced - or its commented default taken
// in - else added; every other line kept. Locked: the key was set by the environment (it wins: the menu can't change it)
bool vr_config_save(int n, const char *const *keys, const char *const *values);
bool vr_config_locked(const char *key);

// The height menu (menu.c): an in-headset panel for your height, the floor, your arms' reach, seated or standing, and a
// T-pose calibration. vrmod.c's headset thread, each frame (input.c, after the controllers are read): the menu's
// controls; it returns VR_MENU_TAKES while it has the controllers (the game gets nothing), VR_MENU_PLUS when a short
// press of + goes to the game
typedef struct {
    bool plus, sticks;   // (+ held; both stick buttons held - the Valve Index has no menu button)
    bool b;              // (B: back - closes it)
    float trigger[2];
    float stick[2][2];   // (each hand's stick: x right, y up)
} VrMenuIn;
#define VR_MENU_TAKES 1
#define VR_MENU_PLUS 2
int vr_menu_input(const VrViews *v, const VrMenuIn *in);
bool vr_menu_is_open(void);
// The panel for draw.c: open, where it is (local space: its middle, right and up - unit - and size in meters; screen:
// on the cinema screen, drawn flat into its image), its pixels' version, the pointer on it, the laser (local space)
#define VR_MENU_TW 1024
#define VR_MENU_TH 720
typedef struct {
    bool open, screen;
    float c[3], r[3], u[3], w, h;
    unsigned ver;
    bool hit;
    float hu, hv;
    bool ray;
    float ro[3], re[3];
} VrMenuView;
bool vr_menu_view(VrMenuView *out);
unsigned vr_menu_pixels(uint8_t *dst, unsigned have);  // (its RGBA pixels into dst when newer than `have`: their version)
// Tests (LEGENDSVR_TEST_MENU=<script>[@<present>]): made-up controllers and presses from the script (menu.c says the
// format) - into v and in, and the game's buttons it presses (returned); its outside view (camera.c: SV_*, 0 the eye),
// its shots (draw.c: a file name)
uint64_t vr_menu_test(VrViews *v, VrMenuIn *in);
int vr_menu_test_view(void);
float vr_menu_test_pitch(void);  // (degrees: the views pitched - looking down at the body)
float vr_test_eye_feet(void);    // (camera.c: the eye over the character's feet, meters, as last drawn)
bool vr_menu_shot(uint64_t present, char *name, size_t n);
// camera.c: the measures the menu changes - your height (cm, 0 auto), the floor's correction (m, + raises it), seated;
// your eyes over the floor now (corrected; 0 not known), the height in use (m), recenter here (your facing is ahead)
float vr_height_cm(void);
void vr_set_height_cm(float cm);
float vr_floor_offset(void);
void vr_set_floor_offset(float m);
bool vr_seated(void);
void vr_set_seated(bool on);
float vr_eye_over_floor(void);
float vr_user_height(void);
void vr_camera_recenter_here(void);
// body.c: the arm reach - its setting (<= 0 auto), the one in use, your arm span (m, controller to controller; 0 not
// measured: from your height)
float vr_arm_scale_cfg(void);
void vr_set_arm_scale(float s);
float vr_arm_scale_now(void);
float vr_arm_span(void);
void vr_set_arm_span(float m);
// vrmod.c: the cinema screen as an image of w x h shows it (meters: its width, height, distance); whether the headset
// shows head-tracked images now (not the screen)
void vr_screen_rect(uint32_t w, uint32_t h, float *sw, float *sh, float *dist);
bool vr_head_tracked_now(void);
void vr_draw_menu(VkCommandBuffer cb, VkImage dst, VkFormat fmt, uint32_t w, uint32_t h, const VrShot *s);

// The Poke Ball belt (throw.c): the hands each scene camera update, world units (camera.c)
typedef struct {
    uint64_t present;
    float dt;                     // (seconds since the last)
    float head[3], up[3], forward[3], scale;  // (forward: where you look, level; scale: world units per meter)
    bool hand_valid[2], vel_valid[2];
    float hand[2][3], hand_vel[2][3], grip[2];
    bool avel_valid[2];
    float hand_avel[2][3], hand_dir[2][3], trigger[2];  // (turning rad/s; where the hand points: the grip's -z; trigger)
    float hand_rot[2][9];         // (the grips' x, y, z axes, world: the ball's socket is given in them)
    float feet[3];                // (the player's, from the game)
} VrThrowIn;
// The belt's party balls: slot k at BELT_A0 - BELT_STEP k degrees from straight ahead (toward the dominant side),
// BELT_R m out, BELT_DROP m below the eyes (real balls are ~12 cm across: 34 degrees at 0.22 m keeps them apart)
#define BELT_A0 85.0f
#define BELT_STEP 34.0f
#define BELT_R 0.22f
#define BELT_DROP 0.62f
void vr_throw_install(uint64_t title_id);
bool vr_throw_head(float head[3], float fwd[3]);
float vr_throw_feet_y(void);
void vr_press(uint64_t buttons);  // (throw.c: one press of those button bits - 1 << 1: B - through its queue)
bool vr_input_left_idle(void);    // (input.c: the left stick near its middle)
float vr_user_size(void);  // (camera.c: your eye height over an average adult's, 1.63 m - the belt's size on you)
float vr_body_eye_height(void);  // (body.c: the character's eyes over its feet standing, world units; 0 not known yet)  // (throw.c: the head in the game's world, its level forward)
void vr_realball_install(uint64_t title_id);       // (realball.c: the game's own balls placed in the world - Arceus)
void vr_realball_want(int n, const float (*pos)[3], const uint16_t *item, const bool *visible);
bool vr_realball_release(int slot, const float v[3], int tag);  // (that slot's ball let go, flown from v; tag: what it was)
int vr_realball_pick(const float p[3], float r);  // (a let-go ball within r of p taken back: its tag, -1 none)
bool vr_realball_take(float pos[3], float vel[3]);     // (the let-go ball's place and velocity now, it hidden: the game's thrown one takes over)  // (n balls at pos[i]: item ids, shown - or NULL)
bool vr_realball_on(void);
void vr_realball_drawn_offset(float off[3]);  // (realball.c: an Arceus ball is drawn at its body's place + this)
bool vr_realball_is(uint64_t ball);
void vr_throw_update(const VrThrowIn *in);
uint64_t vr_throw_buttons(void);  // (input.c: the game's buttons the belt holds)
uint64_t vr_throw_mask(void);     // (input.c: and those it keeps from the game)
bool vr_throw_holding(int hand);  // (camera.c: that hand holds a ball)
bool vr_throw_stick(int hand, float x);
// A ball to draw (draw.c): its center (local space, meters), radius, where its button faces, its top half's color
typedef struct {
    float p[3], r, face[3], up[3], top[3], highlight;
    int species, form;  // (its icon on top; 0 none)
    bool shiny;
    int model;          // (the game's ball model k - Arceus' item_100 + k; -1: the plain one, colored top)
} VrBall;
bool vr_ball_mesh(const char *dir, const char *name, float **verts, uint32_t *nv, uint32_t **idx, uint32_t *ni);
bool vr_ball_mesh_mem(const uint8_t *msh, size_t mn, const uint8_t *mbf, size_t bn, float **verts, uint32_t *nv, uint32_t **idx, uint32_t *ni);
bool vr_material_albedo(const uint8_t *mtr, size_t n, char *out, size_t outn);
uint8_t *vr_game_file(const char *rel, size_t *n);  // (romfs.c: a file of the game's RomFS - romfs.bin or the loose folder; malloc'd)
const uint8_t *vr_romfs_get(const char *path, size_t *n);  // (romfs.c: Z-A's files, Arceus' Pokemon models - NULL until read)
bool vr_romfs_failed(const char *path);
void vr_romfs_drop(const char *path);  // (a file not needed any more: its bytes freed)
void vr_romfs_pump(struct Cpu *c);
int vr_model_stem(int species, int form, char *out, size_t outn);  // (romfs.c: a Pokemon's .trmdl, no extension: 1 there, 0 not read yet, -1 not catalogued)
uint64_t vr_fnv64(const char *s, size_t n);
void vr_bc7_block(const uint8_t *src, uint8_t out[64]);
bool vr_icon_color(const uint8_t *blocks, uint32_t w, uint32_t h, float out[3]);  // (the color an icon shows most, sRGB)
int vr_belt_balls(const VrShot *s, VrBall *out, int max);
// body.c: belt slot k on the body as drawn - meters from your head along its level forward, right, up (false: no body known -
// the belt as before, from the head); throw.c: the dominant hand is the right
bool vr_body_belt(int k, float fru[3]);
bool vr_body_belt_arm(int h, int i, float fru[3]);  // (body.c: your drawn arm's shoulder, elbow, wrist, fingers' end - the same frame)
bool vr_throw_dominant_right(void);  // (throw.c: the belt's balls and those in hand for this setup)
void vr_draw_balls(VkCommandBuffer cb, VkImage dst, VkFormat fmt, uint32_t w, uint32_t h, const VrShot *s);
// draw.c: the same into the game's own picture before its interface, against the scene's depth (the recomp's
// larecomp_plugin_scene_draw, plugin.h) - false: not drawn there (copy_eye draws them over the picture instead)
bool vr_draw_balls_scene(const void *scene_draw, const VrShot *s);
bool vr_depth_range(const VrShot *s, int minus_one, float *d0, float *d1);  // (the depth layer: meters of stored depth 0 / 1)
uint32_t vr_mem_type(uint32_t bits, VkMemoryPropertyFlags want);
extern bool vr_belt_in_scene;  // (vrmod.c: drawing in the scene now - throw.c: no arm stopgap, the depth hides them)
void vr_draw_shot(VkCommandBuffer cb, VkImage dst, uint32_t w, uint32_t h, uint64_t present);
void vr_draw_shot_submitted(void);
void vr_draw_init(VkDevice dev, VkPhysicalDevice pd, VkQueue queue);  // (input.c: that hand's stick across - true: the belt took it)
// input.c: a buzz in a controller (hand 0 left, 1 right; amplitude 0..1, seconds) - any thread, sent with the next poll
void vr_haptic(int hand, float amplitude, float seconds);
// camera.c -> body.c: the player character's body object (position at +0x90, rotation matrix at +0x60), 0 not found
uint64_t vr_player_body(void);
void vr_body_set(const VrBody *b);
// body.c -> camera.c: the player character's head joint as last drawn (world), its forward and up; false: not known
bool vr_body_head(float p[3], float fwd[3], float up[3]);
// body.c -> camera.c: the character's head joint over its feet as the game animates it (world units; 0 not known) - its
// crouch, whatever the drawn legs do
float vr_body_game_head(void);
// body.c -> throw.c: where a ball held in hand h sits - the hand's attach joint as drawn - from that controller's grip pose
// (meters, along its x, y, z axes), and k: your meters per unit of the character's model (its sizes as you see them);
// false: not known (no posed hand lately: the ball goes by the controller)
bool vr_body_socket(int h, float rel[3], float *k);
bool vr_body_facing(float f[3]);
bool vr_in_event(void);  // (camera.c: a cutscene, a talk or a battle runs - whatever is shown for it)  // (body.c: where the player's body faces, level, world)
// camera.c's IK pose sweep (LEGENDSVR_TEST_POSES): the pose at a present (-1 none; measure: check it now - body.c), whether
// the body is seen from outside then (its head drawn), and a shot due (draw.c: its file name)
int vr_sweep_pose(uint64_t present, const char **name, bool *measure);
bool vr_sweep_outside(uint64_t present);
bool vr_sweep_shot(uint64_t present, char *name, size_t n);

// collide.c: the hands meet other bodies (people, Pokémon) - body.c hands it the skeletons it sees made a palette
// (vr_collide_record: not the player's), where the player is (vr_collide_player), and asks for each posed hand's way
// out of them (vr_collide_hand: sample points, world, with radii -> a shift, world); vr_collide_contact: what that hand
// touches now (kind 1 a person, 2 a Pokémon; part 0 body, 1 head, 2 a limb)
typedef struct {
    uint64_t sk;
    int kind, part, bone;
    float point[3], normal[3];  // (world: on the surface; its outward normal)
    float depth;                // (how far the hand was asked into it, world units)
    float seconds;              // (how long it has touched it)
    float speed;                // (the hand's speed across the surface, world units a second)
    float push;                 // (how far the hand was moved out this frame)
} VrContact;
void vr_collide_install(uint64_t title_id, const int *human_slots);
uint64_t vr_collide_owner(struct Cpu *c);
void vr_collide_player(const float pos[3], uint64_t present, uint64_t owner);  // (owner: its game object, as vr_collide_owner found it; 0 not known)
void vr_collide_record(uint64_t sk, uint64_t skinning, int n, const float *bones, const int16_t *par, const float *inv,
                       const int16_t *slots, const float *wm, uint64_t present);
bool vr_collide_hand(int h, const float (*pts)[3], const float *rads, int npts, float shift[3]);
bool vr_collide_contact(int h, VrContact *out);
// holding (collide.c): each hand's grip point (the palm's middle) and turn (fingers, palm; world) as its controller puts it -
// a hand holding a body is drawn where this says instead (true); the drawn grip point after (the gap check); the held body's
// palette made from its bones turned and moved onto the hands (true: out has them); the grabbed shape's radius (the fingers)
bool vr_collide_hold_hand(int h, const float p[3], const float f[3], const float pa[3], const float sh[3], float reach, float rmin, float op[3], float of[3],
                          float opa[3]);  // (sh, reach, rmin: the arm's shoulder (world), the most and least the grip point goes from it; 0 no arm)
void vr_collide_hand_drawn(int h, const float p[3]);
bool vr_collide_held(uint64_t sk);
bool vr_collide_held_palette(uint64_t sk, int n, const float *bones, const float *wm, float *out);
float vr_collide_hold_wrap(int h);
bool vr_collide_aim(float mid[3], float half[3]);  // (tests - the pose sweep's at=: the nearest Pokemon's middle and half size, world)
void vr_collide_frame(uint64_t present);
void vr_collide_game(struct Cpu *c);  // (camera.c, a game thread: petting / punching reactions run)
// picking up: the grips (0..1), the view's yaw (VrBody's) and whether a hold may begin / go on (first person, no menu,
// no event or battle) - camera.c, each scene camera update; Z-A's character bodies as the physics steps them (camera.c's
// body hook: a held one is put where the hands hold it); the game's L / R kept from it while a hand takes hold (input.c)
void vr_collide_input(const float grip[2], float yaw, bool can);
float vr_collide_grip(int h);  // (the grip as last given to vr_collide_input: tests)
void vr_collide_body(uint64_t body);
bool vr_collide_player_step(struct Cpu *c, uint64_t addr, uint64_t body);  // (camera.c, Z-A: the player's step run there - true: it ran)
uint64_t vr_collide_mask(uint64_t buttons);  // (input.c: the game's L / R kept from it - a grip taking hold of a Pokemon or holding one)
// world.c: the hands meet the world's static geometry (the game's own queries, on a game thread: camera.c's scene camera
// update) - vr_world_hands moves the hands' places in b where they'd go into it; vr_world_cast: a sphere of radius r from a
// to b (world) - where its middle stops, the surface's normal there, the fraction of the way (true: it met something)
void vr_world_install(uint64_t title_id);
void vr_world_hands(struct Cpu *c, VrBody *b);
bool vr_world_cast(struct Cpu *c, const float a[3], const float b[3], float r, float p[3], float n[3], float *f);
bool vr_world_touch(int h, float n[3], float *depth);
// the ground under a spot (world; body.c's planted feet): 1 known (its height, its normal), 0 asked (known in a frame or
// two), -1 nothing there / off - asked once per spot, kept
int vr_world_ground(const float p[3], float *gy, float n[3]);
// The arms against the world and bodies: body.c's last posed arm (0 left, 1 right; world): its shoulder, elbow, wrist,
// the elbow where it would be with nothing in the way (ef), the upper arm's and forearm's radii - world.c sweeps them
// on the game thread and keeps the surfaces met near each arm (vr_world_arm_planes: a point on each and its normal,
// world - body.c's swivel keeps the elbow and forearm out of them)
typedef struct { bool ok; uint64_t present; float s[3], e[3], w[3], ef[3], ru, rf; } VrArmPose;
bool vr_body_arm_pose(int arm, VrArmPose *out);
bool vr_body_mounted(void);  // (body.c: riding - the player's skeleton well over its body's place, which is the mount's)
int vr_world_arm_planes(int arm, float (*p)[3], float (*n)[3], int max);
// collide.c: the shapes of the bodies near a place (world; not the one held) - capsules a..b, radius r, elliptic ones k
// times wider along e (a torso)
typedef struct { float a[3], b[3], e[3], r, k; uint64_t sk; } VrCapsule;
int vr_collide_caps_near(const float c[3], float rad, VrCapsule *out, int max);
float vr_collide_mesh_gap(const float p[3]);
int vr_collide_mesh_near(const float c[3], float rad, float (*out)[3], int max);  // (the Pokemon's drawn mesh near: vertex samples, world)  // (tests: a point's distance from the nearest Pokemon's drawn mesh)
int vr_collide_caps_hand(const float c[3], float rad, VrCapsule *out, int max);  // (... the held one's too, as drawn: the fingers)
// the surface under a hand resting on the world or anchored to it (world.c, sampled once at rest): points and normals, world
int vr_world_hand_surface(int h, float (*p)[3], float (*n)[3], int max);
// bodies yield (collide.c): the player's shape (body.c: head, neck, chest, pelvis, arms - world capsules, each pose); a body
// whose palette collide.c makes (held, or joints turned away from the player): vr_collide_palette's out has its bones
void vr_collide_player_shape(const VrCapsule *c, int n);
bool vr_collide_shaped(uint64_t sk);
bool vr_collide_palette(uint64_t sk, int n, const float *bones, const int16_t *par, const float *wm, float *out);
// shoving (collide.c): an arm (body.c: as you hold it) into a body - that body pushed; the player's body pushed back by a
// heavy one it leans on (camera.c's body hook, before the player's step: its place +0x90)
void vr_collide_arm_push(int arm, uint64_t sk, const float n[3], float depth);
void vr_collide_player_push(uint64_t body);
// model.c: skinned meshes (collide.c): a .trmdl's first mesh's file name, a .trmsh's buffer's, every shape's
// positions, joints (palette slots) and weights
bool vr_trmdl_mesh(const uint8_t *mdl, size_t n, char *out, size_t outn);
bool vr_trmsh_buffer(const uint8_t *msh, size_t n, char *out, size_t outn);
bool vr_skin_mesh_mem(const uint8_t *msh, size_t mn, const uint8_t *mbf, size_t bn, float **pos, uint8_t **jnt, float **wt, uint32_t *nv);
bool vr_skin_mesh_tagged(const uint8_t *msh, size_t mn, const uint8_t *mbf, size_t bn, float **pos, uint8_t **jnt, float **wt, uint8_t **tag,
                         uint32_t *nv);  // (tag: each vertex's shape - VR_TAG_*)
#define VR_TAG_SHAPE 0x3f    // (its shape's index)
#define VR_TAG_BELT 0x40     // (a belt / band / obi / sash by its name)
#define VR_TAG_HIDDEN 0x80   // (a shape normally hidden by another part: "hide_")
// outfit.c: the outfit worn now (the save's dress-up, live) - its body-shaped parts' vertices as modelled (bind pose, model
// space; joints = palette slots); *gen changes with the outfit. false: not known / not read yet (body.c: the belt's band)
void vr_outfit_install(uint64_t title_id);
bool vr_outfit_mesh(uint64_t *gen, const float **pos, const uint8_t **jnt, const float **wt, const uint8_t **tag, uint32_t *nv,
                    const char **desc);  // (tag: vr_skin_mesh_tagged's)
// climb.c: pulling yourself along the world - a grip with a hand resting on it anchors that hand; the controller's move
// moves the player the other way (its proxy's velocity before each step: camera.c's body hook)
void vr_climb_install(uint64_t title_id);
bool vr_climb_anchor(int h, float p[3], float n[3]);  // (world.c: that hand anchored - drawn there, its surface's normal)
void vr_climb_frame(struct Cpu *c, const VrBody *b, const float want[2][3], const bool ok[2], const float rest[2][3],
                    const bool touch[2], const float tn[2][3], bool busy);  // (world.c, each camera update's hands)
bool vr_climb_body(struct Cpu *c, uint64_t body);  // (camera.c: the player's proxy before its step - true: climbing, run the step
void vr_climb_after(uint64_t body);                // and call this after it)
uint64_t vr_climb_mask(uint64_t buttons);  // (input.c: the game's L / R kept from it - an anchoring squeeze)
bool vr_climb_stick(void);   // (input.c: climbing - the left stick kept from the game)
bool vr_climbing(void);
bool vr_collide_busy(int h);       // (collide.c: that hand on a body, or holding one - picking up's, not climbing's)
bool vr_collide_in_battle(void);   // (collide.c: Z-A - the player's battle on: its own wait_int 3, or a Pokemon fighting within 12 m)
// body.c: the Mega Ring as drawn on your left wrist (world: its middle, the forearm's way there) and the right index
// fingertip (Legends Z-A; false while not known) - mega.c
bool vr_body_mega(float ring[3], float axis[3], float tip[3]);
// mega.c: Mega Evolution by tapping the ring (Legends Z-A) - its hook; each posing's ring and fingertip (world, world
// units per meter)
void vr_mega_install(uint64_t title_id);
void vr_mega_step(const float ring[3], const float axis[3], const float tip[3], float scale);
uint64_t vr_mega_ready_present(void);  // (since when Mega has been ready: 0 not now - the tap test)
