// LegendsVR: OpenXR for the Legends recomps, as a runtime plugin (runtime/plugin.h in the recomp).
//
// The OpenXR session shares the game's Vulkan device: the plugin hooks give OpenXR its instance / device extensions and
// GPU, and each presented frame is copied into a swapchain image. A thread of its own runs the OpenXR frame loop at the
// headset's rate and keeps submitting the latest images, so head motion stays smooth at the game's 30 fps.
//
// Head-tracked mode (a game whose camera camera.c drives - Legends: Arceus): the game draws from the headset's view
// (one eye per frame, alternating), and each image goes to its eye's swapchain and into a projection layer with the
// pose and field of view it was drawn with: the compositor keeps it fixed in the world while the head moves on.
// A camera update reaches the screen LEGENDSVR_LATENCY presents later (3 in Legends: Arceus, measured with
// LEGENDSVR_TEST_STEP); the views are located that far ahead (measured: measure_delay; LEGENDSVR_PREDICT_MS).
//
// Cinema mode (other games, and while no frame was drawn head-tracked - loading): the game's finished frame on a large
// virtual screen in front of you, a quad layer.
//
// Environment: LEGENDSVR=0 keeps the mod out; LEGENDSVR_CAMERA=0 cinema mode only; LEGENDSVR_STEREO=0 mono;
// LEGENDSVR_SCREEN_M=<width in meters> (default 3.2), LEGENDSVR_DISTANCE_M=<meters> (default 2.2) for the screen.
#include <math.h>
#include <stddef.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vulkan/vulkan.h>
#include <openxr/openxr.h>
#include "xrload.h"
#include <openxr/openxr_platform.h>

#include "vrinput.h"
#include "vrmod.h"
#include "plat.h"

const LarecompPluginApi *vr_api;
volatile uint64_t vr_present_count;

static XrInstance g_inst = XR_NULL_HANDLE;
static XrSystemId g_system = XR_NULL_SYSTEM_ID;
static XrSession g_session = XR_NULL_HANDLE;
static XrSpace g_local = XR_NULL_HANDLE, g_view_space = XR_NULL_HANDLE, g_stage = XR_NULL_HANDLE;
// The controllers: one pose action (the grip: where a hand holds it) for both hands, its space per hand
static XrActionSet g_actions = XR_NULL_HANDLE;
static XrAction g_grip = XR_NULL_HANDLE, g_aim = XR_NULL_HANDLE;  // (aim: where each points - the height menu's laser)
static XrPath g_hand_path[2];
static XrSpace g_hand_space[2], g_aim_space[2];
static bool g_frame_ext;  // XR_VALVE_frame_controller_interaction enabled (the Steam Frame's controllers)
static uint32_t g_rec_h, g_rec_w;  // the headset's recommended eye image height, width
static float g_res = 1.0f; // LEGENDSVR_RESOLUTION: the game's render height x this of what the headset recommends (0: the game's setting)
static XrSessionState g_state = XR_SESSION_STATE_UNKNOWN;
static bool g_running;  // between xrBeginSession and xrEndSession

static VkInstance g_vkinst;
static VkPhysicalDevice g_pd;
static VkDevice g_dev;
static uint32_t g_qfam;
static VkQueue g_queue;

static PFN_xrGetVulkanInstanceExtensionsKHR pGetInstExt;
static PFN_xrGetVulkanDeviceExtensionsKHR pGetDevExt;
static PFN_xrGetVulkanGraphicsDeviceKHR pGetDevice;
static PFN_xrGetVulkanGraphicsRequirementsKHR pGetReq;

// A swapchain per eye, made on first use at the game image's size and format (cinema mode and mono use eye 0's)
typedef struct {
    XrSwapchain sc;
    uint32_t w, h, n;
    VkFormat src_fmt;
    XrSwapchainImageVulkanKHR img[8];
    bool ready;    // an image released: something to show
    VrShot shown;  // what that image was drawn with (not valid: a cinema-mode image)
    bool pending, waited;  // (an image acquired - and waited for - not released yet: kept for the next frame)
    uint32_t pidx;
    // the scene's depth beside it (XR_KHR_composition_layer_depth, LEGENDSVR_DEPTH_LAYER): its own swapchain, an image
    // copied with each color image that had the scene's depth this frame
    XrSwapchain dsc;
    uint32_t dw, dh, dn;
    XrSwapchainImageVulkanKHR dimg[8];
    bool dpending, dwaited, dheld;
    uint32_t dpidx;
    float dnear, dfar, hnear, hfar;  // (held: the distances of depth 0 and 1, meters - shown once released)
    bool dshown;                     // (the image shown has its depth image beside it)
} Eye;
// LEGENDSVR_SWAP_WAIT_MS (100): how long the game's render thread may wait for the compositor to give an eye's image
// back. Shorter (2): a frame whose images aren't free yet isn't handed to the headset - both eyes skipped together, the
// game not held up (the headset shows the last pair); the acquired image is kept for the next frame
static int64_t g_swap_wait_ns = 100000000;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;  // swapchains + session use across the two threads
// (called with g_lock held - let go while waiting: the image frees only once the headset thread submits the next frame,
// and that thread takes g_lock to do it - held through the wait, both waited out the 100 ms timeout)
static bool eye_get(Eye *e, uint32_t *idx) {
    if (!e->pending) {
        vr_api->queue_lock();  // (XR_KHR_vulkan_enable: acquire and release may use the queue - the game submits on it)
        XrResult ar = xrAcquireSwapchainImage(e->sc, NULL, &e->pidx);
        vr_api->queue_unlock();
        if (!XR_SUCCEEDED(ar)) return false;
        e->pending = true, e->waited = false;
    }
    if (!e->waited) {
        XrSwapchainImageWaitInfo wi = {XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO, NULL, g_swap_wait_ns};
        XrSwapchain sc = e->sc;
        pthread_mutex_unlock(&g_lock);
        XrResult r = xrWaitSwapchainImage(sc, &wi);
        pthread_mutex_lock(&g_lock);
        if (sc != e->sc) return false;  // (remade meanwhile: not ours any more)
        if (r != XR_SUCCESS) {  // (XR_TIMEOUT_EXPIRED: not free yet - tried again next frame)
            static unsigned skipped;
            if (++skipped % 300 == 1) VLOG("swapchain: an image not free in time - %u frames not handed over so far\n", skipped);
            return false;
        }
        e->waited = true;
    }
    *idx = e->pidx;
    return true;
}
static Eye g_eye[2];
// The scene's depth to the compositor (XR_KHR_composition_layer_depth): with it a runtime that reprojects by depth -
// Meta's ASW 2.0 over Link, WMR, Virtual Desktop, SteamVR on some headsets - moves near things and far things apart as
// your head moves between the game's frames, instead of shifting the whole picture as one flat sheet. The depth comes
// from the recomp's scene drawing (larecomp_plugin_scene_draw: the scene's depth target, before the interface), copied
// into a buffer there, then into the eye's depth swapchain image with its color image (copy_eye). LEGENDSVR_DEPTH_LAYER=0:
// none. Only head-tracked first-person frames whose depth image is the picture's size.
static int g_depth_on = -1;  // (-1 not decided; 0 off / not offered; 1 the extension enabled)
static struct { VkBuffer buf; VkDeviceMemory mem; uint32_t w, h; bool have; float dn, df; uint64_t present; } g_dcap[2];
static bool g_held[2];  // an eye's image acquired and copied this frame, released after the frame's submit
static VrShot g_held_shot[2];
bool vr_pairs;

static bool g_camera;            // camera.c drives this game's camera
static unsigned g_latency = 3;   // presents from a camera update to its image (LEGENDSVR_LATENCY: assumed, not matched)
static bool g_fixed_latency;
static uint64_t g_log_from;
static bool api_v2(void) { return vr_api->abi >= 2 && vr_api->set_render_height; }
volatile float vr_image_aspect;
static float g_predict_ms = -1;  // LEGENDSVR_PREDICT_MS: how far ahead the views are located (default: measured, below)
// The measured delay from a camera update to its image (frame_shot): presents between the setup a frame drew with and
// its present, times the time between presents - both smoothed. The views are located that far past the headset's
// next display time: a view set up now is seen that much later. (It was a fixed 100 ms, right for 30 fps only: at 60
// and above the world swam a little when the head started or stopped turning.)
static volatile float g_auto_predict_ms = 50.0f;
static void measure_delay(uint64_t present, uint64_t drawn) {
    static uint64_t last_ns;
    static double interval = 16.7, lag = 3.0;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t now = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
    if (last_ns && now - last_ns < 200000000ull) interval += ((double)(now - last_ns) / 1e6 - interval) * 0.05;
    last_ns = now;
    if (drawn && drawn < present && present - drawn < 8) lag += ((double)(present - drawn) - lag) * 0.05;
    g_auto_predict_ms = (float)(lag * interval);
    static uint64_t logged;
    if (present >= logged + 3000) logged = present, VLOG("head prediction %.1f ms (%.2f frames of %.1f ms)\n", lag * interval, lag, interval);
}

static pthread_t g_thread;
static volatile bool g_quit;
static float g_screen_w = 3.2f, g_distance = 2.2f;
static uint64_t g_n_copied, g_n_proj, g_n_quad, g_n_xr, g_n_depth;  // stats: game frames copied, headset frames per layer kind

#define XR_OK(x) xr_ok((x), #x)
static bool xr_ok(XrResult r, const char *what) {
    if (XR_SUCCEEDED(r)) return true;
    char s[XR_MAX_RESULT_STRING_SIZE] = "?";
    if (g_inst) xrResultToString(g_inst, r, s);
    VLOG("%s: %s (%d)\n", what, s, r);
    return false;
}

// "a b c" -> the strings, kept for the runtime to read until the device exists
static uint32_t split_list(char *buf, const char **out, uint32_t max) {
    uint32_t n = 0;
    for (char *p = strtok(buf, " "); p && n < max; p = strtok(NULL, " ")) out[n++] = p;
    return n;
}

static uint32_t hook_instance_ext(const char **out, uint32_t max) {
    static char buf[4096];
    uint32_t len = 0;
    if (!pGetInstExt || !XR_OK(pGetInstExt(g_inst, g_system, 0, &len, NULL)) || len > sizeof buf) return 0;
    if (!XR_OK(pGetInstExt(g_inst, g_system, len, &len, buf))) return 0;
    VLOG("instance extensions for OpenXR: %s\n", buf);
    return split_list(buf, out, max);
}

static VkPhysicalDevice hook_physical_device(VkInstance instance) {
    g_vkinst = instance;
    VkPhysicalDevice pd = VK_NULL_HANDLE;
    if (pGetDevice && XR_OK(pGetDevice(g_inst, g_system, instance, &pd))) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(pd, &p);
        VLOG("OpenXR's GPU: %s\n", p.deviceName);
    }
    return pd;
}

static uint32_t hook_device_ext(VkPhysicalDevice pd, const char **out, uint32_t max) {
    (void)pd;
    static char buf[4096];
    uint32_t len = 0;
    if (!pGetDevExt || !XR_OK(pGetDevExt(g_inst, g_system, 0, &len, NULL)) || len > sizeof buf) return 0;
    if (!XR_OK(pGetDevExt(g_inst, g_system, len, &len, buf))) return 0;
    VLOG("device extensions for OpenXR: %s\n", buf);
    return split_list(buf, out, max);
}

static void *xr_thread(void *arg);

static void hook_vk_ready(VkInstance instance, VkPhysicalDevice pd, VkDevice dev, uint32_t qfam, VkQueue queue) {
    g_vkinst = instance, g_pd = pd, g_dev = dev, g_qfam = qfam, g_queue = queue;
    vr_draw_init(dev, pd, queue);
    XrGraphicsRequirementsVulkanKHR req = {XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR};
    if (pGetReq) XR_OK(pGetReq(g_inst, g_system, &req));  // (required before xrCreateSession)
    XrGraphicsBindingVulkanKHR gb = {XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR, NULL, instance, pd, dev, qfam, 0};
    XrSessionCreateInfo si = {XR_TYPE_SESSION_CREATE_INFO, &gb, 0, g_system};
    if (!XR_OK(xrCreateSession(g_inst, &si, &g_session))) { g_session = XR_NULL_HANDLE; return; }
    XrReferenceSpaceCreateInfo rs = {XR_TYPE_REFERENCE_SPACE_CREATE_INFO, NULL, XR_REFERENCE_SPACE_TYPE_LOCAL,
                                     {{0, 0, 0, 1}, {0, 0, 0}}};
    XR_OK(xrCreateReferenceSpace(g_session, &rs, &g_local));
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    XR_OK(xrCreateReferenceSpace(g_session, &rs, &g_view_space));
    {   // the floor (STAGE: its origin on the floor of your play area) - how tall you stand, for matching your height
        XrReferenceSpaceType types[16];
        uint32_t nt = 0;
        if (XR_SUCCEEDED(xrEnumerateReferenceSpaces(g_session, 16, &nt, types)))
            for (uint32_t i = 0; i < nt; i++)
                if (types[i] == XR_REFERENCE_SPACE_TYPE_STAGE) {
                    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE;
                    if (!XR_SUCCEEDED(xrCreateReferenceSpace(g_session, &rs, &g_stage))) g_stage = XR_NULL_HANDLE;
                }
        VLOG("floor: %s\n", g_stage ? "the runtime's stage space" : "none (your height from legendsvr.ini's height)");
    }
    XrViewConfigurationView vc[2] = {{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
    uint32_t nv = 0;
    if (XR_OK(xrEnumerateViewConfigurationViews(g_inst, g_system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &nv, vc)) && nv) {
        g_rec_h = vc[0].recommendedImageRectHeight, g_rec_w = vc[0].recommendedImageRectWidth;
        VLOG("headset eyes: %ux%u recommended\n", vc[0].recommendedImageRectWidth, vc[0].recommendedImageRectHeight);
    }
    {   // the controllers' grips (no controllers, or a runtime without them: the hands stay not valid)
        XrActionSetCreateInfo ai = {XR_TYPE_ACTION_SET_CREATE_INFO};
        snprintf(ai.actionSetName, sizeof ai.actionSetName, "legendsvr");
        snprintf(ai.localizedActionSetName, sizeof ai.localizedActionSetName, "LegendsVR");
        xrStringToPath(g_inst, "/user/hand/left", &g_hand_path[0]);
        xrStringToPath(g_inst, "/user/hand/right", &g_hand_path[1]);
        if (XR_OK(xrCreateActionSet(g_inst, &ai, &g_actions))) {
            XrActionCreateInfo ac = {XR_TYPE_ACTION_CREATE_INFO, NULL, "", XR_ACTION_TYPE_POSE_INPUT, 2, g_hand_path, ""};
            snprintf(ac.actionName, sizeof ac.actionName, "hand_grip");
            snprintf(ac.localizedActionName, sizeof ac.localizedActionName, "Hand");
            if (XR_OK(xrCreateAction(g_actions, &ac, &g_grip))) {
                snprintf(ac.actionName, sizeof ac.actionName, "hand_aim");
                snprintf(ac.localizedActionName, sizeof ac.localizedActionName, "Pointer");
                if (!XR_SUCCEEDED(xrCreateAction(g_actions, &ac, &g_aim))) g_aim = XR_NULL_HANDLE;
                vr_input_setup(g_inst, g_actions, g_grip, g_aim, g_frame_ext);  // (the buttons too, every profile's bindings)
                XrSessionActionSetsAttachInfo at = {XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO, NULL, 1, &g_actions};
                if (XR_OK(xrAttachSessionActionSets(g_session, &at)))
                    for (int h = 0; h < 2; h++) {
                        XrActionSpaceCreateInfo sc = {XR_TYPE_ACTION_SPACE_CREATE_INFO, NULL, g_grip, g_hand_path[h], {{0, 0, 0, 1}, {0, 0, 0}}};
                        XR_OK(xrCreateActionSpace(g_session, &sc, &g_hand_space[h]));
                        sc.action = g_aim;
                        if (g_aim && !XR_SUCCEEDED(xrCreateActionSpace(g_session, &sc, &g_aim_space[h]))) g_aim_space[h] = XR_NULL_HANDLE;
                    }
            }
        }
    }
    vr_fingers_setup(g_inst, g_system, g_session);
    VLOG("session created\n");
    pthread_create(&g_thread, NULL, xr_thread, NULL);
}

// The swapchain format: the game image's own bytes, as sRGB (the game's final image holds display values)
static VkFormat srgb_of(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB: return VK_FORMAT_R8G8B8A8_SRGB;
    case VK_FORMAT_B8G8R8A8_UNORM: case VK_FORMAT_B8G8R8A8_SRGB: return VK_FORMAT_B8G8R8A8_SRGB;
    default: return f;
    }
}

static bool make_swapchain(Eye *e, VkFormat src_fmt, uint32_t w, uint32_t h) {
    if (e->sc) { xrDestroySwapchain(e->sc); e->sc = XR_NULL_HANDLE; e->ready = false; }
    e->pending = e->waited = false;
    uint32_t nf = 0;
    int64_t fmts[64];
    if (!XR_OK(xrEnumerateSwapchainFormats(g_session, 64, &nf, fmts))) return false;
    int64_t want = srgb_of(src_fmt), pick = 0;
    for (uint32_t i = 0; i < nf; i++) if (fmts[i] == want) pick = want;
    if (!pick) { VLOG("swapchain format %lld not offered\n", (long long)want); return false; }
    XrSwapchainCreateInfo ci = {XR_TYPE_SWAPCHAIN_CREATE_INFO, NULL, 0,
                                XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT,
                                pick, 1, w, h, 1, 1, 1};
    if (!XR_OK(xrCreateSwapchain(g_session, &ci, &e->sc))) { e->sc = XR_NULL_HANDLE; return false; }
    for (int i = 0; i < 8; i++) e->img[i] = (XrSwapchainImageVulkanKHR){XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR};
    XR_OK(xrEnumerateSwapchainImages(e->sc, 8, &e->n, (XrSwapchainImageBaseHeader *)e->img));
    e->w = w, e->h = h, e->src_fmt = src_fmt;
    VLOG("swapchain %d: %ux%u format %lld, %u images\n", (int)(e - g_eye), w, h, (long long)pick, e->n);
    return true;
}

static void barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to, VkAccessFlags sa, VkAccessFlags da) {
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, sa, da, from, to, VK_QUEUE_FAMILY_IGNORED,
                              VK_QUEUE_FAMILY_IGNORED, img, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}

// The setup a presented frame drew with, as its constants showed (or, without a match, by the latency); asks for the
// render height the headset wants for it (render thread, g_lock held)
static uint32_t g_asked_h;  // (the render height last asked for)
static volatile float g_eye_fov_v;  // (the left eye's field of view, top to bottom, radians: locate_views)
static VrShot frame_shot(uint64_t present, uint32_t w, uint32_t h) {
    VrShot shot = {0};
    if (g_camera && !vr_event_active()) {  // (an event: on the virtual screen - no setup, cinema mode)
        uint64_t drawn = vr_camera_drawn();
        measure_delay(present, drawn);
        if (drawn && drawn + 8 > present && drawn < present) vr_camera_shot(drawn, &shot);
        else if (g_fixed_latency && present > g_latency) vr_camera_shot(present - g_latency, &shot);
    }
    vr_image_aspect = (float)w / (float)h;
    if (shot.valid && shot.ry > 0 && g_rec_h && g_res > 0 && api_v2()) {
        // the eye's part of the image as many lines as the headset wants: the whole height when the eye is narrower than
        // the image (16:9 and a near-square eye), more when it's wider
        float hy = fmaxf(shot.fov.u, -shot.fov.d);
        static int es = -1;  // (eye-shaped: the image is the eye's shape, its height the eye's - not first a 16:9 one's)
        if (es < 0) es = !(getenv("LEGENDSVR_EYE_SHAPED") && atoi(getenv("LEGENDSVR_EYE_SHAPED")) == 0) && vr_api->abi >= 7;
        uint32_t want = (uint32_t)(g_rec_h * g_res * (hy > 0 && !es ? shot.ry / hy : 1.0f) + 0.5f);
        if (!g_asked_h || want > g_asked_h * 1.03f || want < g_asked_h * 0.97f) {
            g_asked_h = want;
            vr_api->set_render_height(want);
            VLOG("render height %u (the headset's %u x %.2f)\n", want, g_rec_h, g_res);
        }
    }
    // Cinema mode (Arceus: its title, menus, loading, the scenes without a camera): the picture is a 16:9 screen ~45
    // degrees tall - drawn at the headset's full eye size (3496 lines, square, on a Steam Frame) the compositor shrank it
    // 2.5 times onto the screen and smeared it (text unreadable); now as many lines as the screen covers of the headset's
    // pixels (x1.25), 16:9 - sharp, and the game draws a fraction of it
    bool arceus = vr_api->title_id() == 0x01001F5010DFA000ull;
    if (!shot.valid && arceus && g_rec_h && g_res > 0 && api_v2()) {
        float fv = g_eye_fov_v > 0.3f ? g_eye_fov_v : 1.75f;  // (radians, the eye's height)
        float scr = 2.0f * atanf(g_screen_w * 9.0f / 16.0f * 0.5f / g_distance);
        uint32_t want = (uint32_t)fminf(fmaxf((float)g_rec_h * g_res * scr / fv * 1.25f, 720.0f), (float)g_rec_h * g_res);
        if (!g_asked_h || want > g_asked_h * 1.03f || want < g_asked_h * 0.97f) {
            g_asked_h = want;
            vr_api->set_render_height(want);
            VLOG("render height %u for the screen (%.0f of the eye's %.0f degrees)\n", want, scr * 57.3f, fv * 57.3f);
        }
    }
    // Eye-shaped (plugin interface 7; LEGENDSVR_EYE_SHAPED=0: 16:9): the game's image in the eye's own shape - the headset
    // uses all of it (at 16:9 about half was drawn for nothing: at the Steam Frame's 3053 lines with both eyes, 34.8 ->
    // 68.6 frames a second) - the window then shows that shape, fitted; the 2D overlay is squeezed in it
    static int eye_shaped = -1;
    if (eye_shaped < 0) eye_shaped = !(getenv("LEGENDSVR_EYE_SHAPED") && atoi(getenv("LEGENDSVR_EYE_SHAPED")) == 0);
    // (while an event or a battle is on the virtual screen - Arceus: its interface, letterbox included, is made for 16:9 -
    // the image is 16:9 again: in the eye's shape the letterbox crossed the middle of the screen; Z-A fixes its screen
    // size at the start - a later change stretched its window - so it keeps the eye's shape)
    bool cine = !shot.valid && arceus;  // (cinema mode or an event on the screen: 16:9 for the screen)
    if (eye_shaped && (shot.valid || cine) && vr_api->abi >= 7 && vr_api->set_render_shape) {
        // (the headset's recommended eye size's shape - as asked at the start, which a recomp that fixes its screen size then
        // kept: asking for the field of view's own ratio later stretched Z-A's desktop window)
        float want = cine ? 16.0f / 9.0f : g_rec_w && g_rec_h ? (float)g_rec_w / (float)g_rec_h : 0;
        static float asked;
        if (want > 0 && (!asked || fabsf(want - asked) > 0.02f * asked)) {
            asked = want;
            vr_api->set_render_shape(want);
            VLOG("render shape %.3f (%s)\n", want, cine ? "16:9 for the screen" : "the eye's");
        }
    }
    // the game's interface size in first person (plugin interface 9): its 16:9 box as wide as the eye's image spans
    // the whole field of view, the dialogue's line at the lenses' rim - LEGENDSVR_HUD_SCALE of it, about the middle
    if (vr_api->abi >= 9 && vr_api->set_overlay_scale) {  // (first person only: on the virtual screen - Z-A keeps the eye's
        // shape there - the interface is the screen's whole width again)
        static float want = -1, asked = -1;
        if (want < 0) want = getenv("LEGENDSVR_HUD_SCALE") ? (float)atof(getenv("LEGENDSVR_HUD_SCALE")) : 0.6f;
        float now = shot.valid ? want : 0;
        if (now != asked) {
            asked = now;
            vr_api->set_overlay_scale(now);
            if (now > 0) VLOG("interface: %.2f of the eye's width (hud_scale)\n", now);
        }
    }
    // the 2D overlay's depth (plugin interface 8): drawn alike in both eyes it would sit at infinity, behind everything -
    // eye 1's is moved by the disparity of LEGENDSVR_HUD_DEPTH meters (the eyes' separation x the image's focal length)
    if (shot.valid && shot.pair && shot.rx > 0 && vr_api->abi >= 8 && vr_api->set_overlay_parallax) {
        static float depth = -1, asked = -1;
        if (depth < 0) depth = getenv("LEGENDSVR_HUD_DEPTH") ? (float)atof(getenv("LEGENDSVR_HUD_DEPTH")) : 2.0f;
        float dx = shot.pose1.p[0] - shot.pose.p[0], dy = shot.pose1.p[1] - shot.pose.p[1], dz = shot.pose1.p[2] - shot.pose.p[2];
        float ipd = sqrtf(dx * dx + dy * dy + dz * dz), px = depth > 0 ? (float)w * 0.5f / shot.rx * ipd / depth : 0;
        if (fabsf(px - asked) > 0.5f) {
            asked = px;
            vr_api->set_overlay_parallax(px);
            VLOG("interface %.1f pixels apart in the eyes (%.0f mm between them, %.1f m away)\n", px, ipd * 1000, depth);
        }
    }
    if (g_log_from && present >= g_log_from && present <= g_log_from + 16)  // LEGENDSVR_LOG_EYES=<present>
        VLOG("present %llu: drew the setup of %llu (eye %d%s, its field of view's tangents l %.3f r %.3f u %.3f d %.3f, drawn %.3f x %.3f), image %ux%u\n",
             (unsigned long long)present, (unsigned long long)vr_camera_drawn(), shot.valid ? shot.eye : -2, shot.pair ? " + 1" : "",
             shot.fov.l, shot.fov.r, shot.fov.u, shot.fov.d, shot.rx, shot.ry, w, h);
    return shot;
}

static bool g_scene_done[2];  // (this frame's balls drawn in the scene for that eye: larecomp_plugin_scene_draw, below)

static bool make_depth_swapchain(Eye *e, uint32_t w, uint32_t h) {
    if (e->dsc) { xrDestroySwapchain(e->dsc); e->dsc = XR_NULL_HANDLE; }
    e->dpending = e->dwaited = e->dheld = e->dshown = false;
    uint32_t nf = 0;
    int64_t fmts[64];
    bool ok = false;
    if (XR_OK(xrEnumerateSwapchainFormats(g_session, 64, &nf, fmts)))
        for (uint32_t i = 0; i < nf; i++) ok |= fmts[i] == VK_FORMAT_D32_SFLOAT;
    if (!ok) { VLOG("depth layer: the runtime offers no 32-bit float depth swapchain - off\n"); g_depth_on = 0; return false; }
    XrSwapchainCreateInfo ci = {XR_TYPE_SWAPCHAIN_CREATE_INFO, NULL, 0,
                                XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT,
                                VK_FORMAT_D32_SFLOAT, 1, w, h, 1, 1, 1};
    if (!XR_OK(xrCreateSwapchain(g_session, &ci, &e->dsc))) { e->dsc = XR_NULL_HANDLE; g_depth_on = 0; return false; }
    for (int i = 0; i < 8; i++) e->dimg[i] = (XrSwapchainImageVulkanKHR){XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR};
    XR_OK(xrEnumerateSwapchainImages(e->dsc, 8, &e->dn, (XrSwapchainImageBaseHeader *)e->dimg));
    e->dw = w, e->dh = h;
    VLOG("depth layer: swapchain %d %ux%u (32-bit float), %u images\n", (int)(e - g_eye), w, h, e->dn);
    return true;
}
// (as eye_get, for the depth swapchain; g_lock held, let go while waiting)
static bool depth_get(Eye *e, uint32_t *idx) {
    if (!e->dpending) {
        vr_api->queue_lock();
        XrResult ar = xrAcquireSwapchainImage(e->dsc, NULL, &e->dpidx);
        vr_api->queue_unlock();
        if (!XR_SUCCEEDED(ar)) return false;
        e->dpending = true, e->dwaited = false;
    }
    if (!e->dwaited) {
        XrSwapchainImageWaitInfo wi = {XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO, NULL, g_swap_wait_ns};
        XrSwapchain sc = e->dsc;
        pthread_mutex_unlock(&g_lock);
        XrResult r = xrWaitSwapchainImage(sc, &wi);
        pthread_mutex_lock(&g_lock);
        if (sc != e->dsc || r != XR_SUCCESS) return false;
        e->dwaited = true;
    }
    *idx = e->dpidx;
    return true;
}
// The scene's depth into the eye's depth image, beside its color image (copy_eye; g_lock held)
static void copy_depth(VkCommandBuffer cb, Eye *e, int eye, uint32_t w, uint32_t h) {
    if (g_depth_on != 1 || !g_dcap[eye].have || g_dcap[eye].w != w || g_dcap[eye].h != h || g_dcap[eye].present != vr_present_count) return;
    g_dcap[eye].have = false;
    if ((!e->dsc || e->dw != w || e->dh != h) && !make_depth_swapchain(e, w, h)) return;
    uint32_t idx;
    if (!depth_get(e, &idx)) return;
    VkImage dst = e->dimg[idx].image;
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, dst,
                              {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1}};
    VkBufferMemoryBarrier bb = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                                VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, g_dcap[eye].buf, 0, VK_WHOLE_SIZE};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 1, &bb, 1, &b);
    static VkBufferImageCopy rows[8192];
    bool flip = vr_api->image_origin_lower_left && vr_api->image_origin_lower_left() && h <= 8192;
    if (flip) {  // (stored bottom row first, as the color image: flipped the same way)
        for (uint32_t y = 0; y < h; y++)
            rows[y] = (VkBufferImageCopy){(VkDeviceSize)y * w * 4, w, 1, {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1}, {0, (int32_t)(h - 1 - y), 0}, {w, 1, 1}};
        vkCmdCopyBufferToImage(cb, g_dcap[eye].buf, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, h, rows);
    } else {
        rows[0] = (VkBufferImageCopy){0, w, h, {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1}, {0, 0, 0}, {w, h, 1}};
        vkCmdCopyBufferToImage(cb, g_dcap[eye].buf, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, rows);
    }
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, b.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, b.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    e->dheld = true, e->hnear = g_dcap[eye].dn, e->hfar = g_dcap[eye].df;
    static float sn, sf;  // (said when it changes by a tenth: a scene's own near plane, the first person's)
    if (!sn || fabsf(e->hfar - sf) > 0.1f * sf || (isfinite(e->hnear) != isfinite(sn)) || (isfinite(sn) && fabsf(e->hnear - sn) > 0.1f * sn))
        sn = e->hnear, sf = e->hfar,
        VLOG("depth layer: the scene's depth goes to the compositor with each eye (depth 0 at %.2f m, 1 at %.3f m)\n", e->hnear, e->hfar);
}

// An eye's image into its swapchain's next image, on the frame's own command buffer (released once the frame is
// submitted: hook_frame_submitted). A plain copy keeps the bytes (a blit would convert them for the sRGB format); an
// image stored bottom row first is copied row by row, flipped. (g_lock held)
static void copy_eye(VkCommandBuffer cb, VkImage image, VkFormat fmt, uint32_t w, uint32_t h, int eye, const VrShot *shot, bool in_scene) {
    Eye *e = &g_eye[eye];
    if (g_held[eye]) return;
    if ((!e->sc || w != e->w || h != e->h || fmt != e->src_fmt) && !make_swapchain(e, fmt, w, h)) return;
    uint32_t idx;
    struct timespec ta, tb;
    clock_gettime(CLOCK_MONOTONIC, &ta);
    if (!eye_get(e, &idx)) return;
    {   // (how long the game's render thread waited for the compositor to give an image back: logged every 600 copies)
        clock_gettime(CLOCK_MONOTONIC, &tb);
        static double sum, worst;
        static unsigned n;
        double ms = (double)(tb.tv_sec - ta.tv_sec) * 1e3 + (double)(tb.tv_nsec - ta.tv_nsec) * 1e-6;
        sum += ms, worst = ms > worst ? ms : worst;
        if (++n == 600) VLOG("swapchain waits: %.2f ms an image on average, %.1f at worst\n", sum / n, worst), sum = worst = 0, n = 0;
    }
    VkImage dst = e->img[idx].image;
    barrier(cb, image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    barrier(cb, dst, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
    static VkImageCopy rows[8192];
    if (vr_api->image_origin_lower_left && vr_api->image_origin_lower_left() && h <= 8192) {
        for (uint32_t y = 0; y < h; y++)
            rows[y] = (VkImageCopy){{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, (int32_t)y, 0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                                    {0, (int32_t)(h - 1 - y), 0}, {w, 1, 1}};
        vkCmdCopyImage(cb, image, VK_IMAGE_LAYOUT_GENERAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, h, rows);
    } else {
        rows[0] = (VkImageCopy){{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {w, h, 1}};
        vkCmdCopyImage(cb, image, VK_IMAGE_LAYOUT_GENERAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, rows);
    }
    barrier(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_SHADER_READ_BIT);
    if (!in_scene) vr_draw_balls(cb, dst, srgb_of(fmt), w, h, shot);  // (the belt's balls, over the game's image - unless they're in it)
    vr_draw_menu(cb, dst, srgb_of(fmt), w, h, shot);   // (the height menu, over everything)
    if (eye == 0) vr_draw_shot(cb, dst, w, h, vr_present_count);
    barrier(cb, image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_MEMORY_WRITE_BIT);
    if (shot->valid) copy_depth(cb, e, eye, w, h);
    g_held[eye] = true;
    g_held_shot[eye] = *shot;
    g_n_copied++;
}

// Each presented frame (render thread), one eye per frame: the image to the eye it was drawn for
static void hook_frame(VkCommandBuffer cb, VkImage image, VkFormat fmt, uint32_t w, uint32_t h) {
    uint64_t present = ++vr_present_count;
    pthread_mutex_lock(&g_lock);
    if (g_running) {
        // (with stereo pairs on, a single frame is the recomp's window - its menu or the name entry drawn on it: on the
        // screen, never as an eye's view; the render shape and height left as they are)
        VrShot shot = vr_pairs ? (VrShot){0} : frame_shot(present, w, h);
        copy_eye(cb, image, fmt, w, h, shot.valid && shot.eye == 1 ? 1 : 0, &shot, g_scene_done[0]);
    }
    g_scene_done[0] = false;
    pthread_mutex_unlock(&g_lock);
}

// Stereo pairs (api.set_stereo): each presented frame's eye 0 (as the game drew it), then eye 1 (the recomp's second
// run of it with eye 1's view: camera.c vr_camera_stereo_cbuf) - both go to the compositor together
static VrShot g_pair_shot;
static bool g_pair_skip;  // (this frame's pair not handed over: eye 1's image wasn't free)
static void hook_frame_eye(VkCommandBuffer cb, VkImage image, VkFormat fmt, uint32_t w, uint32_t h, int eye) {
    pthread_mutex_lock(&g_lock);
    if (eye == 0) {
        uint64_t present = ++vr_present_count;
        g_pair_shot = g_running ? frame_shot(present, w, h) : (VrShot){0};
        // (a pair: both eyes' images free, or neither eye handed over - never one eye a frame ahead of the other)
        Eye *e1 = &g_eye[1];
        uint32_t i1;
        if (g_running && g_pair_shot.valid && g_pair_shot.pair && e1->sc && e1->w == w && e1->h == h && e1->src_fmt == fmt &&
            !g_held[1] && !eye_get(e1, &i1))
            g_pair_shot.pair = false, g_pair_skip = true;
        else g_pair_skip = false;
        if (g_running && !g_pair_skip) copy_eye(cb, image, fmt, w, h, 0, &g_pair_shot, g_scene_done[0]);
        g_scene_done[0] = false;
        if (!g_held[0]) g_pair_shot.pair = false;  // (eye 0's image wasn't free: eye 1 isn't handed over alone either)
    } else if (g_running && g_pair_shot.valid && g_pair_shot.pair) {
        VrShot s1 = g_pair_shot;
        s1.eye = 1, s1.pose = s1.pose1, s1.fov = s1.fov1;
        copy_eye(cb, image, fmt, w, h, 1, &s1, g_scene_done[1]);
    }
    if (eye) g_scene_done[1] = false;
    pthread_mutex_unlock(&g_lock);
}

// The recomp's scene drawing (plugin.h larecomp_plugin_scene_draw - Legends Z-A's recomp has it): the belt's balls and
// the ones in hand drawn into the game's own picture where its 3D scene is done and its interface not yet, each tested
// against the scene's depth - a coat's edge, an arm, the fingers in front hide them - instead of over the finished
// picture (copy_eye). Called for each frame drawn (and for its eye 1): a frame it doesn't come for gets them over the
// picture as before, and so does a recomp without it. LEGENDSVR_SCENE_DRAW=0: always over the picture.
// The scene's depth copied out for the depth layer (copy_depth puts it beside the eye's image): its image the picture's
// size, 32-bit float; with the distances of depth 0 and 1 from the frame's projection (g_lock held)
static void capture_depth(const LarecompSceneDraw *sd, int eye, const VrShot *shot) {
    g_dcap[eye].have = false;
    if (!sd->depth || sd->depth_w != sd->color_w || sd->depth_h != sd->color_h ||
        (sd->depth_format != VK_FORMAT_D32_SFLOAT && sd->depth_format != VK_FORMAT_D32_SFLOAT_S8_UINT)) return;
    float dn, df;
    if (!vr_depth_range(shot, sd->depth_minus_one, &dn, &df)) return;
    uint32_t w = sd->depth_w, h = sd->depth_h;
    if (!g_dcap[eye].buf || g_dcap[eye].w != w || g_dcap[eye].h != h) {
        if (g_dcap[eye].buf) vkDestroyBuffer(g_dev, g_dcap[eye].buf, NULL), vkFreeMemory(g_dev, g_dcap[eye].mem, NULL), g_dcap[eye].buf = VK_NULL_HANDLE;
        VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, (VkDeviceSize)w * h * 4,
                                 VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        VkMemoryRequirements mr;
        if (vkCreateBuffer(g_dev, &bi, NULL, &g_dcap[eye].buf) != VK_SUCCESS) { g_dcap[eye].buf = VK_NULL_HANDLE; return; }
        vkGetBufferMemoryRequirements(g_dev, g_dcap[eye].buf, &mr);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size, vr_mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
        if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(g_dev, &ai, NULL, &g_dcap[eye].mem) != VK_SUCCESS) {
            vkDestroyBuffer(g_dev, g_dcap[eye].buf, NULL), g_dcap[eye].buf = VK_NULL_HANDLE;
            VLOG("depth layer: no memory for a %ux%u depth copy - off\n", w, h), g_depth_on = 0;
            return;
        }
        vkBindBufferMemory(g_dev, g_dcap[eye].buf, g_dcap[eye].mem, 0);
        g_dcap[eye].w = w, g_dcap[eye].h = h;
    }
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                              VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, sd->depth,
                              {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(sd->cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    VkBufferImageCopy r = {0, w, h, {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1}, {0, 0, 0}, {w, h, 1}};
    vkCmdCopyImageToBuffer(sd->cb, sd->depth, VK_IMAGE_LAYOUT_GENERAL, g_dcap[eye].buf, 1, &r);
    b.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT, b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier(sd->cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    g_dcap[eye].have = true, g_dcap[eye].dn = dn, g_dcap[eye].df = df;
    // (eye 0: the frame being drawn, counted at its present - copy_eye's; eye 1's run comes after eye 0 was counted)
    g_dcap[eye].present = eye == 0 ? vr_present_count + 1 : vr_present_count;
}

bool vr_belt_in_scene;
static int g_scene_on = -1;
VR_EXPORT void larecomp_plugin_scene_draw(const LarecompSceneDraw *sd) {
    if (g_scene_on < 0) {
        g_scene_on = !(getenv("LEGENDSVR_SCENE_DRAW") && atoi(getenv("LEGENDSVR_SCENE_DRAW")) == 0);
        VLOG("scene drawing: the recomp offers it - the belt's balls %s\n", g_scene_on ? "drawn into the scene, against its depth" : "over the picture (scene_draw off)");
    }
    if ((!g_scene_on && g_depth_on != 1) || !sd || sd->size < offsetof(LarecompSceneDraw, origin_lower_left) + sizeof(int)) return;
    int eye = sd->eye ? 1 : 0;
    pthread_mutex_lock(&g_lock);
    VrShot shot = {0};
    if (g_running && eye == 0 && !vr_pairs) {  // (one eye a frame: the setup this frame draws, as frame_shot will find it)
        uint64_t present = vr_present_count + 1, drawn = vr_camera_drawn();
        if (g_camera && !vr_event_active()) {
            if (drawn && drawn + 8 > present && drawn < present) vr_camera_shot(drawn, &shot);
            else if (g_fixed_latency && present > g_latency) vr_camera_shot(present - g_latency, &shot);
        }
    } else if (g_running && eye == 0) {  // (stereo pairs: eye 0's - hook_frame_eye's g_pair_shot comes after this)
        uint64_t present = vr_present_count + 1, drawn = vr_camera_drawn();
        if (g_camera && !vr_event_active() && drawn && drawn + 8 > present && drawn < present) vr_camera_shot(drawn, &shot);
    } else if (g_running && g_pair_shot.valid && g_pair_shot.pair) {  // (eye 1's run: after eye 0 was handed on)
        shot = g_pair_shot;
        shot.eye = 1, shot.pose = shot.pose1, shot.fov = shot.fov1;
    }
    if (g_scene_on && shot.valid && vr_draw_balls_scene(sd, &shot)) g_scene_done[eye] = true;
    if (g_depth_on == 1 && shot.valid) capture_depth(sd, eye, &shot);
    pthread_mutex_unlock(&g_lock);
}

// The frame's commands are on the queue: its images can go to the compositor
// LEGENDSVR_WAIT_GPU (default: on with SteamVR): before an eye's image goes to the compositor, the GPU work that drew it
// is waited for - SteamVR 2.19.1's compositor reads it without waiting (its own bug, ValveSoftware/SteamVR-for-Linux
// #1046 / #1047): below the headset's rate a Steam Frame's sharp gaze region was an old or half-drawn image
static int g_wait_gpu = -1;
static void hook_frame_submitted(void) {
    vr_draw_shot_submitted();
    if (g_wait_gpu > 0 && (g_held[0] || g_held[1]) && g_queue) {
        // (a barrier after everything on the queue so far - the frame just submitted - and a fence on it, waited for
        // outside the queue lock: the headset thread and the game's other submits aren't held up meanwhile)
        static VkCommandPool pool;
        static VkCommandBuffer wcb;
        static VkFence fence;
        static double total;
        static unsigned n;
        struct timespec a, b;
        clock_gettime(CLOCK_MONOTONIC, &a);
        if (!pool) {
            VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, g_qfam};
            VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, VK_NULL_HANDLE, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
            VkFenceCreateInfo fi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            if (vkCreateCommandPool(g_dev, &pi, NULL, &pool) != VK_SUCCESS) pool = VK_NULL_HANDLE;
            ai.commandPool = pool;
            if (pool && (vkAllocateCommandBuffers(g_dev, &ai, &wcb) != VK_SUCCESS || vkCreateFence(g_dev, &fi, NULL, &fence) != VK_SUCCESS))
                g_wait_gpu = 0, VLOG("wait_gpu: no command buffer / fence - off\n");
        }
        if (pool && wcb && fence) {
            VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
            vkResetCommandBuffer(wcb, 0);
            vkBeginCommandBuffer(wcb, &bi);
            VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
            vkCmdPipelineBarrier(wcb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
            vkEndCommandBuffer(wcb);
            VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &wcb};
            vr_api->queue_lock();
            VkResult r = vkQueueSubmit(g_queue, 1, &si, fence);
            vr_api->queue_unlock();
            if (r == VK_SUCCESS) vkWaitForFences(g_dev, 1, &fence, VK_TRUE, 250000000ull), vkResetFences(g_dev, 1, &fence);
        }
        clock_gettime(CLOCK_MONOTONIC, &b);
        total += (double)(b.tv_sec - a.tv_sec) * 1e3 + (double)(b.tv_nsec - a.tv_nsec) * 1e-6;
        if (++n == 600) VLOG("wait_gpu: %.2f ms a frame waited for the GPU\n", total / n), total = 0, n = 0;
    }
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < 2; i++)
        if (g_held[i]) {
            Eye *e = &g_eye[i];
            vr_api->queue_lock();
            XR_OK(xrReleaseSwapchainImage(e->sc, NULL));
            vr_api->queue_unlock();
            e->pending = e->waited = false;
            e->ready = true;
            e->shown = g_held_shot[i];
            g_held[i] = false;
            e->dshown = false;
            if (e->dheld) {  // (its depth image with it)
                vr_api->queue_lock();
                XR_OK(xrReleaseSwapchainImage(e->dsc, NULL));
                vr_api->queue_unlock();
                e->dpending = e->dwaited = e->dheld = false;
                e->dshown = true, e->dnear = e->hnear, e->dfar = e->hfar;
            }
        }
    pthread_mutex_unlock(&g_lock);
}

static void handle_events(void) {
    XrEventDataBuffer ev = {XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(g_inst, &ev) == XR_SUCCESS) {
        if (ev.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {  // (a recenter - SteamVR's Reset View...)
            const XrEventDataReferenceSpaceChangePending *e = (const XrEventDataReferenceSpaceChangePending *)&ev;
            if (e->referenceSpaceType == XR_REFERENCE_SPACE_TYPE_LOCAL) vr_camera_recenter(), VLOG("recentered\n");
        } else if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            XrEventDataSessionStateChanged *e = (XrEventDataSessionStateChanged *)&ev;
            g_state = e->state;
            VLOG("session state %d\n", g_state);
            if (g_state == XR_SESSION_STATE_READY) {
                XrSessionBeginInfo bi = {XR_TYPE_SESSION_BEGIN_INFO, NULL, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO};
                pthread_mutex_lock(&g_lock);
                if (XR_OK(xrBeginSession(g_session, &bi))) g_running = true;
                pthread_mutex_unlock(&g_lock);
            } else if (g_state == XR_SESSION_STATE_STOPPING) {
                pthread_mutex_lock(&g_lock);
                g_running = false;
                XR_OK(xrEndSession(g_session));
                pthread_mutex_unlock(&g_lock);
            } else if (g_state == XR_SESSION_STATE_EXITING || g_state == XR_SESSION_STATE_LOSS_PENDING) {
                g_quit = true;
            }
        }
        ev = (XrEventDataBuffer){XR_TYPE_EVENT_DATA_BUFFER};
    }
}

// The cinema screen as an image of w x h shows it: LEGENDSVR_SCREEN_M wide at 16:9; a narrower image (the eye's shape)
// as tall, narrower - the quad layer below
void vr_screen_rect(uint32_t w, uint32_t h, float *sw, float *sh, float *dist) {
    float a = h ? (float)w / (float)h : 16.0f / 9.0f, hgt = a >= 16.0f / 9.0f ? g_screen_w / a : g_screen_w * 9.0f / 16.0f;
    *sw = hgt * a, *sh = hgt, *dist = g_distance;
}
bool vr_head_tracked_now(void) { return g_eye[0].ready && g_eye[0].shown.valid; }

static VrPose pose_of(XrPosef p) {
    return (VrPose){{p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w}, {p.position.x, p.position.y, p.position.z}};
}
static XrPosef xr_pose(const VrPose *p) {
    return (XrPosef){{p->q[0], p->q[1], p->q[2], p->q[3]}, {p->p[0], p->p[1], p->p[2]}};
}
static XrFovf xr_fov(const VrFov *f) { return (XrFovf){atanf(f->l), atanf(f->r), atanf(f->u), atanf(f->d)}; }

// The part of an eye's image its field of view covers (the image drew the wider frustum rx x ry; top row first)
// (*fov: that part's exact field of view, the pixels rounded outward)
static XrRect2Di eye_rect(const Eye *e, XrFovf *fov) {
    const VrShot *s = &e->shown;
    float w = (float)e->w, h = (float)e->h;
    *fov = xr_fov(&s->fov);
    if (s->rx <= 0 || s->ry <= 0) return (XrRect2Di){{0, 0}, {(int32_t)e->w, (int32_t)e->h}};
    int x0 = (int)floorf((s->fov.l + s->rx) / (2 * s->rx) * w), x1 = (int)ceilf((s->fov.r + s->rx) / (2 * s->rx) * w);
    int y0 = (int)floorf((s->ry - s->fov.u) / (2 * s->ry) * h), y1 = (int)ceilf((s->ry - s->fov.d) / (2 * s->ry) * h);
    x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0;
    x1 = x1 > (int)e->w ? (int)e->w : x1, y1 = y1 > (int)e->h ? (int)e->h : y1;
    *fov = (XrFovf){atanf((x0 / w * 2 - 1) * s->rx), atanf((x1 / w * 2 - 1) * s->rx), atanf((1 - y0 / h * 2) * s->ry),
                    atanf((1 - y1 / h * 2) * s->ry)};
    return (XrRect2Di){{x0, y0}, {x1 - x0, y1 - y0}};
}

// The headset's views at time t, for the camera hooks
static void locate_views(XrTime t) {
    XrViewLocateInfo li = {XR_TYPE_VIEW_LOCATE_INFO, NULL, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, t, g_local};
    XrViewState vs = {XR_TYPE_VIEW_STATE};
    XrView xv[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    uint32_t n = 0;
    XrSpaceLocation head = {XR_TYPE_SPACE_LOCATION};
    if (!XR_SUCCEEDED(xrLocateViews(g_session, &li, &vs, 2, &n, xv)) || n != 2 ||
        !(vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) ||
        !XR_SUCCEEDED(xrLocateSpace(g_view_space, g_local, t, &head)))
        return;
    VrViews v = {.valid = true, .head = pose_of(head.pose)};
    if (g_stage) {
        XrSpaceLocation st = {XR_TYPE_SPACE_LOCATION};
        // (valid is enough: a runtime may not mark the view as tracked in the stage space - your height then never measured)
        if (XR_SUCCEEDED(xrLocateSpace(g_view_space, g_stage, t, &st)) && (st.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT))
            v.floor_valid = true, v.eye_floor = st.pose.position.y;
    }
    for (int i = 0; i < 2; i++) {
        v.eye[i] = pose_of(xv[i].pose);
        v.fov[i] = (VrFov){tanf(xv[i].fov.angleLeft), tanf(xv[i].fov.angleRight), tanf(xv[i].fov.angleUp), tanf(xv[i].fov.angleDown)};
    }
    g_eye_fov_v = xv[0].fov.angleUp - xv[0].fov.angleDown;
    if (g_grip && g_state == XR_SESSION_STATE_FOCUSED) {  // (the controllers: actions sync only while focused)
        XrActiveActionSet as = {g_actions, XR_NULL_PATH};
        XrActionsSyncInfo si = {XR_TYPE_ACTIONS_SYNC_INFO, NULL, 1, &as};
        if (XR_SUCCEEDED(xrSyncActions(g_session, &si)))
            for (int h = 0; h < 2; h++) {
                XrSpaceVelocity hv = {XR_TYPE_SPACE_VELOCITY};
                XrSpaceLocation hl = {XR_TYPE_SPACE_LOCATION, &hv};
                if (g_hand_space[h] && XR_SUCCEEDED(xrLocateSpace(g_hand_space[h], g_local, t, &hl)) &&
                    (hl.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) && (hl.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)) {
                    v.hand_valid[h] = true, v.hand[h] = pose_of(hl.pose);
                    if (hv.velocityFlags & XR_SPACE_VELOCITY_LINEAR_VALID_BIT)
                        v.vel_valid[h] = true, v.hand_vel[h][0] = hv.linearVelocity.x, v.hand_vel[h][1] = hv.linearVelocity.y,
                        v.hand_vel[h][2] = hv.linearVelocity.z;
                    if (hv.velocityFlags & XR_SPACE_VELOCITY_ANGULAR_VALID_BIT)
                        v.avel_valid[h] = true, v.hand_avel[h][0] = hv.angularVelocity.x, v.hand_avel[h][1] = hv.angularVelocity.y,
                        v.hand_avel[h][2] = hv.angularVelocity.z;
                }
                XrSpaceLocation al = {XR_TYPE_SPACE_LOCATION};
                if (g_aim_space[h] && XR_SUCCEEDED(xrLocateSpace(g_aim_space[h], g_local, t, &al)) &&
                    (al.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) && (al.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT))
                    v.aim_valid[h] = true, v.aim[h] = pose_of(al.pose);
            }
        vr_input_poll(g_session, true, g_local, t, &v);
    } else vr_input_poll(g_session, false, g_local, t, &v);
    vr_camera_set_views(&v);
}

static void *xr_thread(void *arg) {
    (void)arg;
    while (!g_quit) {
        handle_events();
        if (!g_running) { struct timespec ts = {0, 20000000}; nanosleep(&ts, NULL); continue; }
        XrFrameState fs = {XR_TYPE_FRAME_STATE};
        XrFrameWaitInfo fw = {XR_TYPE_FRAME_WAIT_INFO};
        if (!XR_OK(xrWaitFrame(g_session, &fw, &fs))) { struct timespec ts = {0, 10000000}; nanosleep(&ts, NULL); continue; }
        if (g_camera) locate_views(fs.predictedDisplayTime + (XrTime)((g_predict_ms >= 0 ? g_predict_ms : g_auto_predict_ms) * 1e6));
        XrFrameBeginInfo fb = {XR_TYPE_FRAME_BEGIN_INFO};
        pthread_mutex_lock(&g_lock);  // (g_lock, then the queue: the render thread takes them in this order too)
        vr_api->queue_lock();
        XrResult br = xrBeginFrame(g_session, &fb);
        XrCompositionLayerProjection proj = {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        XrCompositionLayerProjectionView pv[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
        XrCompositionLayerDepthInfoKHR di[2] = {{XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR}, {XR_TYPE_COMPOSITION_LAYER_DEPTH_INFO_KHR}};
        XrCompositionLayerQuad quad = {XR_TYPE_COMPOSITION_LAYER_QUAD};
        const XrCompositionLayerBaseHeader *layers[1];
        uint32_t nl = 0;
        Eye *e0 = &g_eye[0], *e1 = &g_eye[1];
        if (XR_SUCCEEDED(br) && fs.shouldRender && e0->ready && e0->sc) {
            if (e0->shown.valid) {  // head-tracked: each eye its latest image (the other eye's while it has none)
                for (int i = 0; i < 2; i++) {
                    Eye *e = (i == 1 && e1->ready && e1->shown.valid && e0->shown.eye >= 0) ? e1 : e0;
                    pv[i].pose = xr_pose(&e->shown.pose);
                    pv[i].subImage.swapchain = e->sc;
                    pv[i].subImage.imageRect = eye_rect(e, &pv[i].fov);
                    if (g_depth_on == 1 && e->dshown && e->dsc && e->dw == e->w && e->dh == e->h) {
                        di[i].subImage.swapchain = e->dsc, di[i].subImage.imageRect = pv[i].subImage.imageRect;
                        di[i].minDepth = 0, di[i].maxDepth = 1, di[i].nearZ = e->dnear, di[i].farZ = e->dfar;
                        pv[i].next = &di[i];
                        g_n_depth++;
                    }
                }
                proj.space = g_local;
                proj.viewCount = 2;
                proj.views = pv;
                layers[nl++] = (const XrCompositionLayerBaseHeader *)&proj;
                g_n_proj++;
            } else {  // cinema mode
                quad.layerFlags = 0;
                quad.space = g_local;
                quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                quad.subImage.swapchain = e0->sc;
                quad.subImage.imageRect = (XrRect2Di){{0, 0}, {(int32_t)e0->w, (int32_t)e0->h}};
                quad.pose = (XrPosef){{0, 0, 0, 1}, {0, 0, -g_distance}};
                {   // (a 16:9 screen LEGENDSVR_SCREEN_M wide; a narrower image - the eye's shape - as tall, narrower: not a wall)
                    float sw, sh, sd;
                    vr_screen_rect(e0->w, e0->h, &sw, &sh, &sd);
                    quad.size = (XrExtent2Df){sw, sh};
                }
                layers[nl++] = (const XrCompositionLayerBaseHeader *)&quad;
                g_n_quad++;
            }
        }
        if (++g_n_xr % 600 == 0)
            VLOG("%llu headset frames (%llu head-tracked, %llu screen), %llu game frames copied%s\n", (unsigned long long)g_n_xr,
                 (unsigned long long)g_n_proj, (unsigned long long)g_n_quad, (unsigned long long)g_n_copied,
                 g_depth_on == 1 ? (g_n_depth ? ", with depth" : ", no depth yet") : "");
        XrFrameEndInfo fe = {XR_TYPE_FRAME_END_INFO, NULL, fs.predictedDisplayTime, XR_ENVIRONMENT_BLEND_MODE_OPAQUE, nl, layers};
        if (XR_SUCCEEDED(br)) XR_OK(xrEndFrame(g_session, &fe));
        vr_api->queue_unlock();
        pthread_mutex_unlock(&g_lock);
    }
    return NULL;
}

static void hook_shutdown(void) {
    g_quit = true;
    if (g_thread) pthread_join(g_thread, NULL);
    if (g_session) xrDestroySession(g_session);
    if (g_inst) xrDestroyInstance(g_inst);
}

VR_EXPORT int larecomp_plugin_init(const LarecompPluginApi *api, LarecompPluginHooks *hooks) {
    vr_api = api;
    if (api->abi < 1) return 1;  // (ABI 1: no controller buttons, the game's own resolution; 2: both)
    vr_config_load(api);  // (legendsvr.ini: before any setting is read)
    const char *e = getenv("LEGENDSVR");
    if (e && !strcmp(e, "0")) { api->log("[vr] LegendsVR " LEGENDSVR_VERSION ": off (LEGENDSVR=0)\n"); return 1; }
    {
        char why[256];
        if (!vr_xr_load(why, sizeof why)) {
            api->log("[vr] LegendsVR " LEGENDSVR_VERSION ": %s - VR off, the game runs as usual (install SteamVR, the Oculus app, WMR or another OpenXR runtime; LEGENDSVR_OPENXR_LOADER=<file> for another loader)\n", why);
            return 1;
        }
    }
    api->log("[vr] LegendsVR " LEGENDSVR_VERSION " (%s)\n", VR_PLATFORM);
    if ((e = getenv("LEGENDSVR_SCREEN_M"))) g_screen_w = (float)atof(e);
    if ((e = getenv("LEGENDSVR_WAIT_GPU"))) g_wait_gpu = atoi(e) != 0;
    if ((e = getenv("LEGENDSVR_SWAP_WAIT_MS")) && atof(e) >= 0) g_swap_wait_ns = (int64_t)(atof(e) * 1e6);
    if ((e = getenv("LEGENDSVR_DISTANCE_M"))) g_distance = (float)atof(e);
    if ((e = getenv("LEGENDSVR_LATENCY"))) g_latency = (unsigned)atoi(e), g_fixed_latency = true;
    if ((e = getenv("LEGENDSVR_PREDICT_MS"))) g_predict_ms = (float)atof(e);
    if ((e = getenv("LEGENDSVR_LOG_EYES"))) g_log_from = strtoull(e, NULL, 10);
    if ((e = getenv("LEGENDSVR_RESOLUTION"))) g_res = (float)atof(e);

    const char *ext[8] = {XR_KHR_VULKAN_ENABLE_EXTENSION_NAME};
    uint32_t next = 1;
    {   // the Steam Frame's controllers have their own profile, behind an extension; hand tracking (input.c)
        uint32_t n = 0;
        static XrExtensionProperties props[256];
        for (uint32_t i = 0; i < 256; i++) props[i] = (XrExtensionProperties){XR_TYPE_EXTENSION_PROPERTIES};
        if (XR_SUCCEEDED(xrEnumerateInstanceExtensionProperties(NULL, 256, &n, props))) {
            for (uint32_t i = 0; i < n; i++)
                if (!strcmp(props[i].extensionName, "XR_VALVE_frame_controller_interaction")) ext[next++] = props[i].extensionName, g_frame_ext = true;
            {
                const char *dl = getenv("LEGENDSVR_DEPTH_LAYER");
                bool want = !(dl && atoi(dl) == 0), have = false;
                for (uint32_t i = 0; i < n; i++) have |= !strcmp(props[i].extensionName, XR_KHR_COMPOSITION_LAYER_DEPTH_EXTENSION_NAME);
                if (want && have) ext[next++] = XR_KHR_COMPOSITION_LAYER_DEPTH_EXTENSION_NAME, g_depth_on = 1;
                else g_depth_on = 0;
                VLOG("depth layer: %s\n", !want ? "off (depth_layer = 0)" : have ? "the runtime takes the scene's depth (XR_KHR_composition_layer_depth)" : "not offered by the runtime");
            }
            vr_fingers_extensions(props, n, ext, &next);  // (hand tracking: the fingers of the Index's and the Frame's controllers)
        }
    }
    XrInstanceCreateInfo ci = {XR_TYPE_INSTANCE_CREATE_INFO};
    snprintf(ci.applicationInfo.applicationName, sizeof ci.applicationInfo.applicationName, "LegendsVR");
    snprintf(ci.applicationInfo.engineName, sizeof ci.applicationInfo.engineName, "LegendsRecomp");
    ci.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    ci.enabledExtensionCount = next;
    ci.enabledExtensionNames = ext;
    if (!XR_OK(xrCreateInstance(&ci, &g_inst))) { VLOG("no OpenXR runtime active (SteamVR / Oculus / WMR / Monado / WiVRn not running or not set as the OpenXR runtime): VR off, the game runs as usual\n"); g_inst = XR_NULL_HANDLE; return 2; }
    XrSystemGetInfo sg = {XR_TYPE_SYSTEM_GET_INFO, NULL, XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY};
    if (!XR_OK(xrGetSystem(g_inst, &sg, &g_system))) {
        VLOG("no headset found by the OpenXR runtime (connect it and start the runtime before the game): VR off, the game runs as usual\n");
        xrDestroyInstance(g_inst);
        g_inst = XR_NULL_HANDLE;
        return 3;
    }
    XrSystemProperties sp = {XR_TYPE_SYSTEM_PROPERTIES};
    if (XR_OK(xrGetSystemProperties(g_inst, g_system, &sp))) VLOG("headset: %s\n", sp.systemName);
    {   // the runtime: SteamVR 2.19's compositor reads a released image without waiting for the work that drew it
        XrInstanceProperties ip = {XR_TYPE_INSTANCE_PROPERTIES};
        if (XR_SUCCEEDED(xrGetInstanceProperties(g_inst, &ip))) {
            VLOG("runtime: %s %u.%u.%u\n", ip.runtimeName, XR_VERSION_MAJOR(ip.runtimeVersion), XR_VERSION_MINOR(ip.runtimeVersion),
                 XR_VERSION_PATCH(ip.runtimeVersion));
            if (g_wait_gpu < 0) g_wait_gpu = strstr(ip.runtimeName, "SteamVR") != NULL;
        }
        if (g_wait_gpu < 0) g_wait_gpu = 0;
        if (g_wait_gpu) VLOG("images handed over once drawn (wait_gpu)\n");
    }
    {   // the headset's eye size, asked for at once: a recomp that fixes its screen size when the game starts (Legends Z-A)
        // takes it from there; others follow frame_shot's finer request later
        XrViewConfigurationView vc[2] = {{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
        uint32_t nv = 0;
        const char *es = getenv("LEGENDSVR_EYE_SHAPED");
        if (XR_SUCCEEDED(xrEnumerateViewConfigurationViews(g_inst, g_system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &nv, vc)) && nv &&
            vc[0].recommendedImageRectHeight) {
            uint32_t h = (uint32_t)(vc[0].recommendedImageRectHeight * g_res + 0.5f);
            if (api->abi >= 2 && api->set_render_height && g_res > 0) api->set_render_height(h);
            if (api->abi >= 7 && api->set_render_shape && !(es && atoi(es) == 0))
                api->set_render_shape((float)vc[0].recommendedImageRectWidth / (float)vc[0].recommendedImageRectHeight);
            VLOG("eyes %ux%u: render height %u asked for at start\n", vc[0].recommendedImageRectWidth, vc[0].recommendedImageRectHeight, h);
        }
    }
    xrGetInstanceProcAddr(g_inst, "xrGetVulkanInstanceExtensionsKHR", (PFN_xrVoidFunction *)&pGetInstExt);
    xrGetInstanceProcAddr(g_inst, "xrGetVulkanDeviceExtensionsKHR", (PFN_xrVoidFunction *)&pGetDevExt);
    xrGetInstanceProcAddr(g_inst, "xrGetVulkanGraphicsDeviceKHR", (PFN_xrVoidFunction *)&pGetDevice);
    xrGetInstanceProcAddr(g_inst, "xrGetVulkanGraphicsRequirementsKHR", (PFN_xrVoidFunction *)&pGetReq);
    uint64_t title = api->title_id();
    g_camera = vr_camera_install(title);
    if (g_camera) vr_throw_install(title), vr_realball_install(title), vr_world_install(title), vr_climb_install(title), vr_mega_install(title);
    VLOG("title %016llx: %s\n", (unsigned long long)title, g_camera ? "head-tracked camera" : "cinema mode (virtual screen)");
    hooks->vk_instance_extensions = hook_instance_ext;
    hooks->vk_physical_device = hook_physical_device;
    hooks->vk_device_extensions = hook_device_ext;
    hooks->vk_ready = hook_vk_ready;
    hooks->frame = hook_frame;
    // stereo pairs: a recomp that draws a frame twice (plugin ABI 6), a head-tracked game, LEGENDSVR_PAIRS not 0
    if (g_camera && api->abi >= 6 && api->set_stereo && !((e = getenv("LEGENDSVR_PAIRS")) && !strcmp(e, "0"))) {
        vr_pairs = true;
        hooks->frame_eye = hook_frame_eye;
        hooks->stereo_cbuf = vr_camera_stereo_cbuf;
        api->set_stereo(1);
        VLOG("stereo pairs: both eyes of each frame (the recomp draws it again for the right eye)\n");
    }
    hooks->frame_submitted = hook_frame_submitted;
    hooks->shutdown = hook_shutdown;
    if (g_camera) hooks->cbuf_bound = vr_camera_cbuf;
    return 0;
}
