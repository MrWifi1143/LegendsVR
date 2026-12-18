// LegendsVR: the controllers' buttons and sticks (input.c), for vrmod.c's OpenXR session
#pragma once
#include <math.h>
#include <stdio.h>
#include <vulkan/vulkan.h>
#include <openxr/openxr.h>
#include "xrload.h"

#include "vrmod.h"

// The button and stick actions created in `set`, every profile's bindings suggested with them and the grip and aim
// pose actions (frame_ext: XR_VALVE_frame_controller_interaction is enabled - the Steam Frame's controllers' own profile)
void vr_input_setup(XrInstance inst, XrActionSet set, XrAction grip, XrAction aim, bool frame_ext);
// After xrSyncActions: the buttons and sticks to the game (not focused: nothing held) - or to the height menu while it's
// open - and each hand's fingers for time t in space `base` (into v->fingers; v: the views just located, its hands)
void vr_input_poll(XrSession s, bool focused, XrSpace base, XrTime t, VrViews *v);
// The instance extensions for the fingers this runtime has (hand tracking, its motion range): added to ext[*n]
void vr_fingers_extensions(const XrExtensionProperties *props, uint32_t n, const char **ext, uint32_t *next);
// After the session is made: hand trackers, when the headset's system has hand tracking (instance, system, session)
void vr_fingers_setup(XrInstance inst, XrSystemId sys, XrSession s);
