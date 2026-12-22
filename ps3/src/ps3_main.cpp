// Entry point on PS3: the log, the disc image's place, and the thread the game runs on.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>
#include <pthread.h>
#include <sys/process.h>
#include <sys/memory.h>
#include <sys/stat.h>
#include <sysutil/sysutil.h>
#include "ps3_port.h"

SYS_PROCESS_PARAM(1001, 0x100000);

extern void SMS_main(void);
extern "C" void port_init(int argc, char** argv);
extern "C" void port_log(const char* fmt, ...);
extern "C" int port_setenv(const char* name, const char* value, int overwrite);

#define USRDIR "/dev_hdd0/game/SMSPS3001/USRDIR"

unsigned ps3_free_kb(void) {
    struct { u32 total, avail; } m = {0, 0};
    lv2syscall1(352, (u64)(uintptr_t)&m);
    return m.avail >> 10;
}
void* ps3_game_memory(size_t size) {
    sys_mem_addr_t at = 0;
    if (sysMemoryAllocate((size + 0xFFFFF) & ~(size_t)0xFFFFF, SYS_MEMORY_PAGE_SIZE_1M, &at) != 0) return NULL;
    void* p = (void*)(uintptr_t)at;
    memset(p, 0, size);
    return p;
}

static void* run_game(void*) {
    static char name[] = "sunshine";
    static char* argv[] = {name, NULL};
    port_init(1, argv);
    port_log("[ps3] %u KB free, entering the game\n", ps3_free_kb());
    SMS_main();
    port_log("[ps3] the game returned\n");
    return NULL;
}

int main(int, char**) {
    freopen(USRDIR "/log.txt", "w", stderr);
    setvbuf(stderr, NULL, _IOLBF, 1024);
    port_log("[ps3] Sunshine for PS3, %u KB free\n", ps3_free_kb());
    static const char* const names[] = {"sunshine.iso", "GMSE01.iso", "sunshine.gcm", "GMSE01.gcm", "sunshine.ciso", "GMSE01.ciso"};
    char path[256] = "";
    for (const char* n : names) {
        struct stat st;
        snprintf(path, sizeof path, USRDIR "/%s", n);
        if (stat(path, &st) == 0) break;
        path[0] = 0;
    }
    if (!path[0]) { port_log("[ps3] no disc image: put yours at " USRDIR "/sunshine.iso\n"); return 1; }
    port_log("[ps3] disc image %s\n", path);
    port_setenv("SMS_DISC_IMAGE", path, 1);
    port_setenv("SMS_SAVE_DIR", USRDIR "/save", 1);
    port_setenv("SMS_SETTINGS", USRDIR "/settings.txt", 1);
    port_setenv("SMS_FRAME_RATE", "30", 0);
    mkdir(USRDIR "/save", 0777);
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 1 << 20);
    pthread_t t;
    if (pthread_create(&t, &a, run_game, NULL) != 0) { port_log("[ps3] cannot start the game's thread\n"); return 1; }
    pthread_join(t, NULL);
    return 0;
}
