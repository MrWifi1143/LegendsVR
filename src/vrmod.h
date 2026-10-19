// LegendsVR: shared state between the OpenXR side (vrmod.c) and the per-game camera hooks (camera.c).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "plugin.h"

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

// The headset's latest views (vrmod.c's frame loop, predicted for when a frame set up now will be seen)
typedef struct {
    bool valid;
    VrPose head;
    VrPose eye[2];  // 0 left, 1 right
    VrFov fov[2];
} VrViews;

// What the game camera of one frame was set up with: which eye (-1: both, mono), from where, and the field of view
// rendered (the tangents of the symmetric frustum the game drew; the compositor is told exactly this)
typedef struct {
    bool valid;
    int eye;
    VrPose pose;
    VrFov fov;
} VrShot;

// camera.c: per-game hooks; returns true when this game's camera is driven by the headset
bool vr_camera_install(uint64_t title_id);
// vrmod.c -> camera.c: the views the next game frames should render
void vr_camera_set_views(const VrViews *v);
// camera.c -> vrmod.c: the setup of the frame whose camera was set while vr_present_count was `present`
bool vr_camera_shot(uint64_t present, VrShot *out);
// runtime -> camera.c: a constant buffer read by a draw (finds which setup the frame being recorded draws with)
void vr_camera_cbuf(int stage, uint64_t addr, uint32_t size);
// camera.c -> vrmod.c: the present count of that setup (0: none seen)
uint64_t vr_camera_drawn(void);
