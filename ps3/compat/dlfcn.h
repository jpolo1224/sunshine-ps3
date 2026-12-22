#pragma once
/* No shared libraries on PS3: every lookup finds nothing. */
#define RTLD_NOW 0
#define RTLD_LAZY 0
#define RTLD_LOCAL 0
#define RTLD_GLOBAL 0
#define RTLD_DEFAULT ((void *)0)
typedef struct { const char *dli_fname; void *dli_fbase; const char *dli_sname; void *dli_saddr; } Dl_info;
static inline void *dlopen(const char *n, int f) { (void)n; (void)f; return 0; }
static inline void *dlsym(void *h, const char *n) { (void)h; (void)n; return 0; }
static inline int dlclose(void *h) { (void)h; return 0; }
static inline const char *dlerror(void) { return "not on PS3"; }
static inline int dladdr(const void *a, Dl_info *i) { (void)a; (void)i; return 0; }
