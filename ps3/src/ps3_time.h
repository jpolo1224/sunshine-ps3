// Where a picture's time goes, for the log. Only the game's own threads use this, and only one of those runs at a time.
#pragma once
#include <stdint.h>
enum TimeSlot { T_GAME, T_LISTS, T_DRAW, T_TEXTURES, T_CHECKS, T_COPIES, T_EVENTS, T_DISC, T_SCREEN, T_IDLE, T_COUNT };
extern uint64_t gTimeSpent[T_COUNT], gTimeAt;
extern int gTimeNow;
extern uint32_t gTimeChecked;  // bytes looked through for changes
static inline uint64_t time_base() { uint64_t t; do __asm__ volatile("mftb %0" : "=r"(t)); while (!(uint32_t)t); return t; }
static inline int time_to(int slot) {
    const uint64_t now = time_base();
    const int was = gTimeNow;
    gTimeSpent[was] += now - gTimeAt;
    gTimeAt = now;
    gTimeNow = slot;
    return was;
}
struct Timed { int was; explicit Timed(int slot) : was(time_to(slot)) {} ~Timed() { time_to(was); } };
void time_picture();            // one is finished
long ps3_refresh_nudge(int64_t at_ns, long period_ns);  // brings the game's clock into step with the screen's
