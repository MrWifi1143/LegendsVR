// LegendsVR: the OpenXR loader, opened at run time (xrload.h). Where it's looked for:
//   LEGENDSVR_OPENXR_LOADER=<path> first; then
//   Windows: plugins\legendsvr\openxr_loader.dll (the release zip puts it there), next to the plugin, then next to the game
//   (and the usual DLL search);
//   Linux: libopenxr_loader.so.1 (the system's - Monado, WiVRn, SteamVR all work through it), then the copy SteamVR ships.
#define VR_XRLOAD_IMPL
#ifndef _GNU_SOURCE
#define _GNU_SOURCE  // (dladdr)
#endif
#include "xrload.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#define VR_XR_DEF(f) PFN_##f vr_##f;
VR_XR_FUNCS(VR_XR_DEF)
#undef VR_XR_DEF

static void *open_lib(const char *p) {
#ifdef _WIN32
    return (void *)LoadLibraryExA(p, NULL, strchr(p, '\\') || strchr(p, '/') ? LOAD_WITH_ALTERED_SEARCH_PATH : 0);
#else
    return dlopen(p, RTLD_NOW | RTLD_LOCAL);
#endif
}
static void *lib_sym(void *h, const char *n) {
#ifdef _WIN32
    return (void *)GetProcAddress((HMODULE)h, n);
#else
    return dlsym(h, n);
#endif
}

bool vr_xr_load(char *why, int whylen) {
    static void *h;
    if (h) return true;
    const char *tried[12];
    char buf[12][1100];
    int n = 0;
    const char *e = getenv("LEGENDSVR_OPENXR_LOADER");
    if (e && *e) snprintf(buf[n], sizeof buf[n], "%s", e), tried[n] = buf[n], n++;
#ifdef _WIN32
    {   // (next to this plugin: plugins\openxr_loader.dll)
        HMODULE self = NULL;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)(void *)vr_xr_load, &self)) {
            char p[1024];
            DWORD k = GetModuleFileNameA(self, p, sizeof p);
            if (k && k < sizeof p) {
                char *s = strrchr(p, '\\');
                if (!s) s = strrchr(p, '/');
                if (s) {  // (plugins\legendsvr\openxr_loader.dll - out of the start screen's plugin list -, then plugins\)
                    s[1] = 0;
                    snprintf(buf[n], sizeof buf[n], "%slegendsvr\\openxr_loader.dll", p), tried[n] = buf[n], n++;
                    snprintf(buf[n], sizeof buf[n], "%sopenxr_loader.dll", p), tried[n] = buf[n], n++;
                }
            }
        }
    }
    tried[n++] = "openxr_loader.dll";
#else
    {   // (next to this plugin, or in plugins/legendsvr/: a loader shipped with it)
        Dl_info di;
        if (dladdr((void *)vr_xr_load, &di) && di.dli_fname) {
            const char *sl = strrchr(di.dli_fname, '/');
            int dl = sl ? (int)(sl - di.dli_fname) + 1 : 0;
            snprintf(buf[n], sizeof buf[n], "%.*slegendsvr/libopenxr_loader.so.1", dl, di.dli_fname), tried[n] = buf[n], n++;
            snprintf(buf[n], sizeof buf[n], "%.*slibopenxr_loader.so.1", dl, di.dli_fname), tried[n] = buf[n], n++;
        }
    }
    tried[n++] = "libopenxr_loader.so.1";
    tried[n++] = "libopenxr_loader.so";
    {   // (SteamVR's own copy: a SteamOS / Steam Deck / Steam Frame with no system loader)
        const char *home = getenv("HOME");
#if defined(__aarch64__)
        tried[n++] = "/opt/steamvr/bin/linuxarm64/libopenxr_loader.so";
        if (home) snprintf(buf[n], sizeof buf[n], "%s/.steam/steam/steamapps/common/SteamVR/bin/linuxarm64/libopenxr_loader.so", home), tried[n] = buf[n], n++;
#else
        if (home) snprintf(buf[n], sizeof buf[n], "%s/.steam/steam/steamapps/common/SteamVR/bin/linux64/libopenxr_loader.so", home), tried[n] = buf[n], n++;
#endif
    }
#endif
    for (int i = 0; i < n && !h; i++) h = open_lib(tried[i]);
    if (!h) {
        snprintf(why, whylen, "no OpenXR loader (%s%s)", tried[0], n > 1 ? " and others" : "");
        return false;
    }
#define VR_XR_GET(f)                                                                     \
    if (!(vr_##f = (PFN_##f)lib_sym(h, #f))) {                                           \
        snprintf(why, whylen, "the OpenXR loader has no %s (too old)", #f);              \
        h = NULL;                                                                        \
        return false;                                                                    \
    }
    VR_XR_FUNCS(VR_XR_GET)
#undef VR_XR_GET
    return true;
}
