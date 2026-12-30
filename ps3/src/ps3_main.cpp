// Entry point on PS3: the log, where things are kept, and the thread the game runs on.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>
#include <pthread.h>
#include <sys/process.h>
#include <sys/memory.h>
#include <sys/stat.h>
#include <sysutil/sysutil.h>
#include "ps3_buttons.h"
#include "ps3_import.h"
#include "ps3_language.h"
#include "ps3_port.h"

SYS_PROCESS_PARAM(1001, 0x100000);

extern void SMS_main(void);
extern "C" void port_init(int argc, char** argv);
extern "C" void port_log(const char* fmt, ...);

#define USRDIR "/dev_hdd0/game/SMSPS3001/USRDIR"

unsigned ps3_free_kb(void) {
    struct { u32 total, avail; } m = {0, 0};
    lv2syscall1(352, (u64)(uintptr_t)&m);
    return m.avail >> 10;
}
// Memory straight from the system, in pages of 64 KB: given back, it is all there again. What the heap gets it keeps, and
// blocks of many MB, each of another size, leave it full of holes.
void* ps3_pages(size_t size) {
    u32 at = 0;
    lv2syscall3(348, (size + 0xFFFF) & ~(size_t)0xFFFF, 0x200, (u64)(uintptr_t)&at);
    const s32 r = (s32)p1;
    return r ? NULL : (void*)(uintptr_t)at;
}
void ps3_pages_free(void* p) { lv2syscall1(349, (u64)(uintptr_t)p); }
static s32 lv2_allocate_address(u64 size, u64 flags, u64 align, u32* at) {
    lv2syscall4(330, size, flags, align, (u64)(uintptr_t)at);
    return_to_user_prog(s32);
}
static s32 lv2_allocate_shared(u64 key, u64 size, u64 flags, u32* id) {
    lv2syscall4(332, key, size, flags, (u64)(uintptr_t)id);
    return_to_user_prog(s32);
}
static s32 lv2_map_shared(u32 at, u32 id, u64 flags) {
    lv2syscall3(334, at, id, flags);
    return_to_user_prog(s32);
}
// The game reads and writes a few fixed addresses at the bottom of a GameCube's memory (0x80000028 is its size),
// and turns addresses into offsets from 0x80000000 itself. So its memory goes exactly there: the system picks the
// place, but only 0x80000000 has the alignment asked for.
void* ps3_game_memory(size_t size) {
    u32 at = 0, id = 0;
    size = (size + 0xFFFFF) & ~(size_t)0xFFFFF;
    int r = lv2_allocate_address(0x10000000, 0x400 | 0xF, 0x80000000u, &at);  // 1 MB pages, open to the RSX and SPUs
    if (r || at != 0x80000000u) { port_log("[ps3] no address space at 0x80000000: %x, got %x\n", r, at); return NULL; }
    r = lv2_allocate_shared(0xFFFF000000000000ull, size, 0x400, &id);  // no key: ours alone
    if (r) { port_log("[ps3] no memory for the game (%u KB): %x\n", (unsigned)(size >> 10), r); return NULL; }
    r = lv2_map_shared(at, id, 0x40000);  // to read and write
    if (r) { port_log("[ps3] cannot map the game's memory: %x\n", r); return NULL; }
    void* p = (void*)(uintptr_t)at;
    memset(p, 0, size);
    return p;
}

void parts_last_words();  // ps3_parts.cpp
static volatile bool s_returned;
static void* run_game(void*) {
    static Discs d;
    if (!import_files(&d)) { s_returned = true; return NULL; }
    port_log("[ps3] %s, disc image %s\n", d.eclipse ? "Eclipse" : "Sunshine", d.disc);
    setenv("SMS_DISC_IMAGE", d.disc, 1);
    setenv("SMS_CODE_MODS", d.eclipse ? "1" : "0", 1);  // Eclipse's code is in the program, and asleep for Sunshine
    if (d.eclipse) {
        setenv("SMS_PAUSE_TRACKER", "0", 1);  // it has its own
        setenv("SMS_ECLIPSE_SUNSHINE_MOVIES", d.sunshine, 1);
    }
    if (!d.eclipse) language_start();  // the packs are for Sunshine's own text
    static char name[] = "sunshine";
    static char* argv[] = {name, NULL};
    port_init(1, argv);
    port_log("[ps3] %u KB free, entering the game\n", ps3_free_kb());
    SMS_main();
    port_log("[ps3] the game returned\n");
    s_returned = true;
    return NULL;
}

// Every thread has a stderr of its own here, and only this one's is the file: port_log() writes to it from all of them
extern "C" { FILE* ps3_log; }

int main(int, char**) {
    freopen(USRDIR "/log.txt", "w", stderr);
    setvbuf(stderr, NULL, _IOLBF, 1024);
    ps3_log = stderr;
    port_log("[ps3] Sunshine for PS3, %u KB free\n", ps3_free_kb());
    setenv("SMS_SAVE_DIR", USRDIR "/save", 1);
    setenv("SMS_SETTINGS", USRDIR "/settings.txt", 1);
    setenv("SMS_SETTINGS_SAVE", USRDIR "/menu.txt", 1);
    buttons_start();
    setenv("SMS_FRAME_RATE", "30", 0);
    mkdir(USRDIR "/save", 0777);
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 1 << 20);
    pthread_t t;
    if (pthread_create(&t, &a, run_game, NULL) != 0) { port_log("[ps3] cannot start the game's thread\n"); return 1; }
    pthread_join(t, NULL);
    if (!s_returned) parts_last_words();  // a PS3 ends a thread that does what it may not
    return 0;
}
