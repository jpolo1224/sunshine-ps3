// Which of the game's objects its time goes to, for the log: everything the game runs goes through one function, which
// tells of it here. Each kind's own time, without that of the objects it runs in turn.
#include <algorithm>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/systime.h>
#include "ps3_time.h"
extern "C" void port_log(const char* fmt, ...);
namespace {
struct Part { uint32_t kind, phase, runs; uint64_t spent; };
enum { PARTS = 1024 };
Part s_parts[PARTS], s_rest;
Part* s_now = &s_rest;
uint64_t s_at, s_waited;
uint32_t s_used;
// the wait for the drawing is not the object's
inline void account(Part* next) {
    const uint64_t now = time_base(), waited = gTimeSpent[T_WAITING] + gTimeSpent[T_IDLE];
    const uint64_t took = now - s_at, w = waited - s_waited;
    s_now->spent += took > w ? took - w : 0;
    s_at = now; s_waited = waited;
    s_now = next;
}
}
extern "C" void* port_part_begin(void* kind, uint32_t cue) {
    const uint32_t k = uint32_t(uintptr_t(kind)), phase = cue & 1 ? 0 : cue & 2 ? 1 : 2;
    uint32_t i = (k >> 3) * 3 + phase;
    for (;; i++) {
        Part& p = s_parts[i % PARTS];
        if (p.kind == k && p.phase == phase) { p.runs++; Part* const was = s_now; account(&p); return was; }
        if (!p.kind) {
            if (s_used > PARTS * 3 / 4) return s_now;
            s_used++; p.kind = k; p.phase = phase; i--;
        }
    }
}
extern "C" void port_part_end(void* before) { account(static_cast<Part*>(before)); }

void time_parts(uint32_t pictures) {
    static Part sorted[PARTS];
    static const char kPhase[] = "mad";  // moves, animates, draws
    const double ms = 1000.0 / double(sysGetTimebaseFrequency()) / pictures;
    uint32_t n = 0;
    uint64_t phases[3] = {};
    for (Part& p : s_parts)
        if (p.runs) { sorted[n++] = p; phases[p.phase] += p.spent; p.runs = 0; p.spent = 0; }
    if (!n) return;
    std::sort(sorted, sorted + n, [](const Part& a, const Part& b) { return a.spent > b.spent; });
    char line[700]; int at = 0;
    for (uint32_t i = 0; i < n && i < 24 && at < int(sizeof line) - 40; i++)
        at += snprintf(line + at, sizeof line - at, " %x%c %.2f/%u", unsigned(sorted[i].kind), kPhase[sorted[i].phase], sorted[i].spent * ms, unsigned(sorted[i].runs / pictures));
    port_log("[parts] ms each: moving %.1f, animating %.1f, drawing %.1f, the rest %.1f;%s\n", phases[0] * ms, phases[1] * ms, phases[2] * ms, s_rest.spent * ms, line);
    s_rest.spent = 0;
}
