// The way from the game to the drawing, put into gx_fifo.cpp by tools/patch-port.py in place of its write-gather pipe.
// The game's thread only writes commands down, block by block; a thread of its own reads and draws them, on the PS3's
// other hardware thread. What the game asks back about its settings comes from `gGame`, the copy its calls keep, as the
// SDK's own does; `g` belongs to the drawing. Calls that are no commands of the GameCube go along in the same stream.
static uint8_t* s_redirect = nullptr;
}  // namespace gx
// the block being written, its length and how far the inline writers may fill it (gx_pc.h)
extern "C" {
uint8_t* GXPC_PipeBuf = nullptr;
uint32_t GXPC_PipeLen = 0, GXPC_PipeFast = 0;
void port_irq_check(void);
void port_log(const char* fmt, ...);
}
#include <pthread.h>
#include <vector>
#include <ppu-lv2.h>
#include <unistd.h>
#include "gx_thread.h"
namespace gx {
State gGame;
enum : uint32_t { BLOCK = 16u << 10, FRONT = 2u << 10, BLOCKS = 48, SOME = 2u << 10 };
struct Block { uint8_t front[FRONT], data[BLOCK]; };  // `front`: room for the head of a command that the block before cut in two
alignas(128) static Block s_blocks[BLOCKS];
static uint32_t s_sizes[BLOCKS];
static std::atomic<uint32_t> s_put{0}, s_got{0}, s_shown{0};
static uint32_t s_sent;
static bool s_threaded;
static pthread_t s_thread;

struct Bell {  // one lv2 semaphore: nobody spins
    uint32_t id = 0;
    std::atomic<bool> waiting{false};
    bool make() {
        struct { uint32_t protocol, shared; uint64_t key; int32_t flags; uint32_t pad; char name[8]; } a = {2, 0x200, 0, 0, 0, "gx"};
        lv2syscall4(90, uint64_t(uintptr_t(&id)), uint64_t(uintptr_t(&a)), 0, 1);
        return int32_t(p1) == 0;
    }
    void ring() {
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (waiting.load(std::memory_order_relaxed)) { lv2syscall2(94, id, 1); }
    }
    template <class F> void wait(uint64_t us, F still) {
        waiting.store(true);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (still()) { lv2syscall2(92, id, us); }
        waiting.store(false);
    }
};
static Bell s_work, s_done;  // for the drawing, for the game

// ---- the drawing's side
static uint8_t s_tail[FRONT];
static uint32_t s_tailSize;
static std::vector<uint8_t> s_long;  // a command longer than a block, while it is put together
static void consume(uint8_t* p, uint32_t n) {
    if (!s_long.empty()) {
        s_long.insert(s_long.end(), p, p + n);
        p = s_long.data(); n = uint32_t(s_long.size());
    } else if (s_tailSize) {
        p -= s_tailSize; n += s_tailSize;
        memcpy(p, s_tail, s_tailSize);
        s_tailSize = 0;
    }
    uint32_t need = 1;
    const uint32_t used = parse(p, n, &need), left = n - used;
    if (!s_long.empty()) { s_long.erase(s_long.begin(), s_long.begin() + used); return; }
    if (left > FRONT) s_long.assign(p + used, p + n);
    else if (left) { memcpy(s_tail, p + used, left); s_tailSize = left; }
}
static void consumeNext() {
    const uint32_t at = s_got.load(std::memory_order_relaxed);
    consume(s_blocks[at % BLOCKS].data, s_sizes[at % BLOCKS]);
    s_got.store(at + 1, std::memory_order_release);
}
static void* drawing(void*) {
    for (;;) {
        while (s_got.load(std::memory_order_relaxed) != s_put.load(std::memory_order_acquire)) {
            Timed timed(T_COMMANDS);
            consumeNext();
            s_done.ring();
        }
        s_work.wait(20000, [] { return s_got.load(std::memory_order_relaxed) == s_put.load(std::memory_order_acquire); });
    }
    return nullptr;
}
bool onDrawing() { return s_threaded && pthread_equal(pthread_self(), s_thread); }
void drawingStart() {
    const char* e = getenv("SMS_DRAW_THREAD");
    if (s_threaded || (e && e[0] == '0')) { port_log("[gx] the game's thread draws\n"); return; }
    if (!s_work.make() || !s_done.make()) { port_log("[gx] no semaphore, the game's thread draws\n"); return; }
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 512u << 10);
    s_threaded = pthread_create(&s_thread, &a, drawing, nullptr) == 0;
    pthread_attr_destroy(&a);
    port_log("[gx] %s\n", s_threaded ? "a thread of its own draws" : "no thread, the game's draws");
}

// ---- the game's side
static void pipeFastUpdate() { GXPC_PipeFast = s_redirect ? 0 : BLOCK; }
static void newBlock() {
    const uint32_t at = s_put.load(std::memory_order_relaxed);
    if (at - s_got.load(std::memory_order_acquire) >= BLOCKS) {
        Timed timed(T_WAITING);
        while (at - s_got.load(std::memory_order_acquire) >= BLOCKS)
            s_done.wait(1000, [at] { return at - s_got.load(std::memory_order_acquire) >= BLOCKS; });
    }
    GXPC_PipeBuf = s_blocks[at % BLOCKS].data;
    GXPC_PipeLen = 0;
    pipeFastUpdate();
}
static void submit() {
    if (!GXPC_PipeBuf) { newBlock(); return; }
    if (!GXPC_PipeLen) return;
    const uint32_t at = s_put.load(std::memory_order_relaxed);
    s_sizes[at % BLOCKS] = GXPC_PipeLen;
    s_put.store(at + 1, std::memory_order_release);
    if (s_threaded) s_work.ring();
    else consumeNext();
    newBlock();
}
// Before a command: what there is goes over when the drawing has nothing to do, or the block is nearly full
static inline uint8_t* command(uint32_t bytes) {
    if (GXPC_PipeLen >= SOME && (GXPC_PipeLen + bytes > BLOCK - SOME || !s_threaded || s_work.waiting.load(std::memory_order_relaxed))) submit();
    if (!GXPC_PipeBuf) newBlock();
    uint8_t* const p = GXPC_PipeBuf + GXPC_PipeLen;
    GXPC_PipeLen += bytes;
    return p;
}
static inline void put32(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }
static bool drawn(uint32_t upTo) { return int32_t(s_got.load(std::memory_order_acquire) - upTo) >= 0; }
void gameSync(bool events) {
    if (onDrawing()) return;
    submit();
    const uint32_t upTo = s_put.load(std::memory_order_relaxed);
    if (drawn(upTo)) return;
    Timed timed(T_WAITING);
    while (!drawn(upTo)) {
        if (events) port_irq_check();
        s_done.wait(500, [upTo] { return !drawn(upTo); });
    }
}
void gameFlush() { submit(); }
void drawingCall(DrawingFn fn, uint32_t a, uint32_t b, uint32_t c) {
    if (onDrawing()) { fn(a, b, c); return; }
    uint8_t* const p = command(17);
    p[0] = OP_CALL;
    put32(p + 1, uint32_t(uintptr_t(fn)));
    put32(p + 5, a); put32(p + 9, b); put32(p + 13, c);
}
void gameBP(uint32_t value) {
    uint8_t* const p = command(5);
    p[0] = 0x61;
    put32(p + 1, value);
    const uint32_t reg = value >> 24;
    uint32_t data = value & 0xFFFFFF;
    if (reg == BP_MASK) { gGame.bpMask = data; return; }
    if (gGame.bpMask != 0xFFFFFF) { data = (gGame.bp[reg] & ~gGame.bpMask) | (data & gGame.bpMask); gGame.bpMask = 0xFFFFFF; }
    if (reg >= BP_TEV_REG && reg < BP_TEV_REG + 8 && (data & 0x800000)) { gGame.kreg[reg & 7] = data; return; }
    gGame.bp[reg] = data;
}
void gameCP(uint8_t reg, uint32_t value) {
    uint8_t* const p = command(6);
    p[0] = 0x08; p[1] = reg;
    put32(p + 2, value);
    switch (reg & 0xF0) {
    case CP_MATIDX_A: gGame.cpMatA = value; break;
    case CP_MATIDX_B: gGame.cpMatB = value; break;
    case CP_VCD_LO: gGame.cpVcdLo = value; break;
    case CP_VCD_HI: gGame.cpVcdHi = value; break;
    case CP_VAT_A: gGame.cpVatA[reg & 7] = value; break;
    case CP_VAT_B: gGame.cpVatB[reg & 7] = value; break;
    case CP_VAT_C: gGame.cpVatC[reg & 7] = value; break;
    default: break;
    }
}
void gameXF(uint16_t addr, uint32_t count, const uint32_t* words) {
    uint8_t* const p = command(5 + count * 4);
    p[0] = 0x10;
    put32(p + 1, (count - 1) << 16 | addr);
    memcpy(p + 5, words, count * 4);
    if (addr >= XF_REG_BASE)
        for (uint32_t i = 0; i < count && addr + i < XF_REG_BASE + XF_REG_COUNT; i++) gGame.xfReg[addr + i - XF_REG_BASE] = words[i];
}
void gameReset() {
    gameSync();
    resetState();
    gGame = g;
}
// A picture is complete. The game may be one ahead of the screen, not more; meanwhile its other threads go on.
static void shownNow(uint32_t, uint32_t, uint32_t) { s_shown.fetch_add(1, std::memory_order_release); }
uint32_t gamePicture() {
    drawingCall(shownNow);
    submit();
    s_sent++;
    auto ahead = [] { return int32_t(s_sent - s_shown.load(std::memory_order_acquire)) > 1; };
    if (ahead()) {
        Timed timed(T_WAITING);
        while (ahead()) {
            port_irq_check();
            s_done.wait(500, ahead);
        }
    }
    return s_sent;
}

// Writes through a redirected pipe go to memory directly (uncached on the GameCube, so the game flushes nothing): stamp
// them when the redirect ends.
static uint8_t* s_redirectStart = nullptr;
void setPipeRedirect(uint8_t* dest) {
    if (s_redirectStart && s_redirect > s_redirectStart) memoryWritten(s_redirectStart, size_t(s_redirect - s_redirectStart));
    s_redirect = s_redirectStart = dest;
    pipeFastUpdate();
}
uint8_t* getPipeRedirect() { return s_redirect; }
bool pipeIdle() { return true; }
static inline void pipePut(const uint8_t* bytes, uint32_t n) {
    if (s_redirect) { memcpy(s_redirect, bytes, n); s_redirect += n; return; }
    if (!GXPC_PipeBuf || GXPC_PipeLen + n > BLOCK) submit();
    memcpy(GXPC_PipeBuf + GXPC_PipeLen, bytes, n);
    GXPC_PipeLen += n;
}
void pipeWrite(const uint8_t* bytes, uint32_t n) { pipePut(bytes, n); }

}  // namespace gx

