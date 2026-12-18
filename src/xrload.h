// LegendsVR: the OpenXR loader opened at run time (xrload.c), not linked: the plugin loads without it (a player with no
// VR software gets a log line and the game as usual), and on Windows openxr_loader.dll is found next to the plugin.
// Included right after <openxr/openxr.h>, built with XR_NO_PROTOTYPES: every xr* call goes through a pointer.
#pragma once
#include <stdbool.h>
#include <openxr/openxr.h>

#define VR_XR_FUNCS(X)                                                                                                  \
    X(xrGetInstanceProcAddr) X(xrEnumerateInstanceExtensionProperties) X(xrCreateInstance) X(xrDestroyInstance)         \
    X(xrGetInstanceProperties) X(xrResultToString) X(xrStringToPath) X(xrPathToString) X(xrGetSystem)                    \
    X(xrGetSystemProperties) X(xrEnumerateViewConfigurationViews) X(xrCreateSession) X(xrDestroySession)                \
    X(xrBeginSession) X(xrEndSession) X(xrEnumerateReferenceSpaces) X(xrCreateReferenceSpace) X(xrLocateSpace)          \
    X(xrEnumerateSwapchainFormats) X(xrCreateSwapchain) X(xrDestroySwapchain) X(xrEnumerateSwapchainImages)             \
    X(xrAcquireSwapchainImage) X(xrWaitSwapchainImage) X(xrReleaseSwapchainImage) X(xrWaitFrame) X(xrBeginFrame)        \
    X(xrEndFrame) X(xrLocateViews) X(xrPollEvent) X(xrCreateActionSet) X(xrCreateAction) X(xrCreateActionSpace)         \
    X(xrSuggestInteractionProfileBindings) X(xrAttachSessionActionSets) X(xrSyncActions) X(xrGetActionStateBoolean)     \
    X(xrGetActionStateFloat) X(xrGetActionStateVector2f) X(xrApplyHapticFeedback)

#define VR_XR_DECL(f) extern PFN_##f vr_##f;
VR_XR_FUNCS(VR_XR_DECL)
#undef VR_XR_DECL

#ifndef VR_XRLOAD_IMPL
#define xrGetInstanceProcAddr vr_xrGetInstanceProcAddr
#define xrEnumerateInstanceExtensionProperties vr_xrEnumerateInstanceExtensionProperties
#define xrCreateInstance vr_xrCreateInstance
#define xrDestroyInstance vr_xrDestroyInstance
#define xrGetInstanceProperties vr_xrGetInstanceProperties
#define xrResultToString vr_xrResultToString
#define xrStringToPath vr_xrStringToPath
#define xrPathToString vr_xrPathToString
#define xrGetSystem vr_xrGetSystem
#define xrGetSystemProperties vr_xrGetSystemProperties
#define xrEnumerateViewConfigurationViews vr_xrEnumerateViewConfigurationViews
#define xrCreateSession vr_xrCreateSession
#define xrDestroySession vr_xrDestroySession
#define xrBeginSession vr_xrBeginSession
#define xrEndSession vr_xrEndSession
#define xrEnumerateReferenceSpaces vr_xrEnumerateReferenceSpaces
#define xrCreateReferenceSpace vr_xrCreateReferenceSpace
#define xrLocateSpace vr_xrLocateSpace
#define xrEnumerateSwapchainFormats vr_xrEnumerateSwapchainFormats
#define xrCreateSwapchain vr_xrCreateSwapchain
#define xrDestroySwapchain vr_xrDestroySwapchain
#define xrEnumerateSwapchainImages vr_xrEnumerateSwapchainImages
#define xrAcquireSwapchainImage vr_xrAcquireSwapchainImage
#define xrWaitSwapchainImage vr_xrWaitSwapchainImage
#define xrReleaseSwapchainImage vr_xrReleaseSwapchainImage
#define xrWaitFrame vr_xrWaitFrame
#define xrBeginFrame vr_xrBeginFrame
#define xrEndFrame vr_xrEndFrame
#define xrLocateViews vr_xrLocateViews
#define xrPollEvent vr_xrPollEvent
#define xrCreateActionSet vr_xrCreateActionSet
#define xrCreateAction vr_xrCreateAction
#define xrCreateActionSpace vr_xrCreateActionSpace
#define xrSuggestInteractionProfileBindings vr_xrSuggestInteractionProfileBindings
#define xrAttachSessionActionSets vr_xrAttachSessionActionSets
#define xrSyncActions vr_xrSyncActions
#define xrGetActionStateBoolean vr_xrGetActionStateBoolean
#define xrGetActionStateFloat vr_xrGetActionStateFloat
#define xrGetActionStateVector2f vr_xrGetActionStateVector2f
#define xrApplyHapticFeedback vr_xrApplyHapticFeedback
#endif

// Opens the loader and takes every function above; false (and *why says what's missing): no VR this run.
// LEGENDSVR_OPENXR_LOADER=<path>: that loader file first.
bool vr_xr_load(char *why, int whylen);
