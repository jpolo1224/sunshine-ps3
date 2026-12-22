#pragma once
/* No shared libraries on PS3: every lookup finds nothing, but for SDL's sound (ps3_io.cpp). */
#include <string.h>
#ifdef __cplusplus
extern "C"
#endif
void *ps3_sdl(const char *name);
#define RTLD_NOW 0
#define RTLD_LAZY 0
#define RTLD_LOCAL 0
#define RTLD_GLOBAL 0
#define RTLD_DEFAULT ((void *)0)
typedef struct { const char *dli_fname; void *dli_fbase; const char *dli_sname; void *dli_saddr; } Dl_info;
static inline void *dlopen(const char *n, int f) { (void)f; return n && !strncmp(n, "libSDL2", 7) ? (void *)ps3_sdl : 0; }
static inline void *dlsym(void *h, const char *n) { return h ? ps3_sdl(n) : 0; }
static inline int dlclose(void *h) { (void)h; return 0; }
static inline const char *dlerror(void) { return "not on PS3"; }
static inline int dladdr(const void *a, Dl_info *i) { (void)a; (void)i; return 0; }
