// Horizon has no dynamic loader for homebrew: PCSX2's common/DynamicLibrary.cpp compiles against these, and every
// library it would open (Vulkan, shaderc) is linked into STAR.nro instead (VKLoader.cpp, VKShaderCache.cpp: __SWITCH__).
#pragma once
#define RTLD_NOW 2
#define RTLD_LOCAL 0
static inline void *dlopen(const char *, int) { return 0; }
static inline void *dlsym(void *, const char *) { return 0; }
static inline int dlclose(void *) { return 0; }
static inline const char *dlerror(void) { return "no dynamic libraries on Horizon"; }
