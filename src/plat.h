// LegendsVR: the few things Linux and Windows do differently - reading game memory that may not be there, a symbol of the
// recomp itself, environment variables, replacing a file.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#ifdef _WIN32
#include <windows.h>
#undef near  // (windows.h's old macros: names in the code)
#undef far
#define gettid() ((int)GetCurrentThreadId())
// (a read that fails on an address that isn't mapped, never a crash)
static inline bool vr_read_mem(uint64_t a, void *o, size_t n) {
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), (LPCVOID)(uintptr_t)a, o, n, &got) && got == n;
}
// (the recomp exports its functions from the .exe)
static inline void *vr_host_sym(const char *name) { return (void *)GetProcAddress(GetModuleHandleA(NULL), name); }
static inline int vr_setenv(const char *k, const char *v) { return _putenv_s(k, v); }
static inline int vr_replace_file(const char *from, const char *to) { return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING) ? 0 : -1; }
#else
#include <dlfcn.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>
static inline bool vr_read_mem(uint64_t a, void *o, size_t n) {  // (process_vm_readv on ourselves; as a syscall: no _GNU_SOURCE needed)
    struct iovec l = {o, n}, r = {(void *)(uintptr_t)a, n};
    return syscall(SYS_process_vm_readv, (long)getpid(), &l, 1L, &r, 1L, 0L) == (long)n;
}
static inline void *vr_host_sym(const char *name) { return dlsym(RTLD_DEFAULT, name); }
static inline int vr_setenv(const char *k, const char *v) { return setenv(k, v, 0); }
static inline int vr_replace_file(const char *from, const char *to) { return rename(from, to); }
#endif

#ifdef _WIN32
#define VR_EXPORT __declspec(dllexport)
#define VR_PLATFORM "Windows x64"
#else
#define VR_EXPORT __attribute__((visibility("default")))
#if defined(__aarch64__)
#define VR_PLATFORM "Linux arm64"
#else
#define VR_PLATFORM "Linux x64"
#endif
#endif
