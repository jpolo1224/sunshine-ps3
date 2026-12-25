// The way from the game to the drawing, put into gx_fifo.cpp by tools/patch-port.py in place of its write-gather pipe.
// The game's thread only writes commands down, block by block; a thread of its own reads and draws them, on the PS3's
// other hardware thread. What the game asks back about its settings comes from `gGame`, the copy its calls keep, as the
// SDK's own does; `g` belongs to the drawing. Calls that are no commands of the GameCube go along in the same stream.
static uint8_t* s_redirect = nullptr;
}  // namespace gx
#include "sms_gx/gx_pc.h"
// the block being written, its length and how far the inline writers may fill it (gx_pc.h)
extern "C" {
struct GXPC_PipeState GXPC_Pipe = {};
void port_irq_check(void);
void port_log(const char* fmt, ...);
}
#include <pthread.h>
#include <vector>
#include <ppu-lv2.h>
#include <unistd.h>
#include <cstdio>
#include "sms_gx/gx_pc.h"
#include "gx_game.h"
namespace gx {
State gGame;
enum : uint32_t { BLOCK = 16u << 10, FRONT = 2u << 10, BLOCKS = 48, SOME = 2u << 10 };
struct Block { uint8_t front[FRONT], data[BLOCK]; };  // `front`: room for the head of a command that the block before cut in two
alignas(128) static Block s_blocks[BLOCKS];
static uint32_t s_sizes[BLOCKS];
static std::atomic<uint32_t> s_put{0}, s_got{0}, s_shown{0};
uint32_t g_pictures;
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
static uint32_t s_slower;  // debug/slow_draw.txt: so many microseconds more for each block, to have the drawing fall behind the game
static void* drawing(void*) {
    for (;;) {
        while (s_got.load(std::memory_order_relaxed) != s_put.load(std::memory_order_acquire)) {
            Timed timed(T_COMMANDS);
            if (s_slower) usleep(s_slower);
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
    if (FILE* f = fopen("/dev_hdd0/game/SMSPS3001/USRDIR/debug/slow_draw.txt", "r")) {
        unsigned n = 0;
        if (fscanf(f, "%u", &n) == 1) s_slower = n;
        fclose(f);
        port_log("[gx] the drawing takes %u us more for each block\n", s_slower);
    }
    if (!s_work.make() || !s_done.make()) { port_log("[gx] no semaphore, the game's thread draws\n"); return; }
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 512u << 10);
    s_threaded = pthread_create(&s_thread, &a, drawing, nullptr) == 0;
    pthread_attr_destroy(&a);
    port_log("[gx] %s\n", s_threaded ? "a thread of its own draws" : "no thread, the game's draws");
}

// ---- the game's side
extern uint32_t g_formats;
static void pipeFastUpdate() {
    GXPC_PipeFast = s_redirect ? 0 : BLOCK;
    GXPC_Pipe.most = s_redirect || !GXPC_PipeBuf ? 0 : BLOCK - SOME;
}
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
static GXPC_PipeState s_kept;  // while commands go into a buffer to be looked at (gx_again.inc)
static bool s_capturing, s_captureLost;
static void submit() {
    if (s_capturing) { s_captureLost = true; GXPC_PipeLen = 0; return; }
    if (!GXPC_PipeBuf) { newBlock(); return; }
    if (!GXPC_PipeLen) return;
    const uint32_t at = s_put.load(std::memory_order_relaxed);
    s_sizes[at % BLOCKS] = GXPC_PipeLen;
    s_put.store(at + 1, std::memory_order_release);
    if (s_threaded) s_work.ring();
    else consumeNext();
    newBlock();
}
// Commands start at multiples of eight bytes and are written eight at a time; the zeros between are no commands. What
// there is goes over here when the drawing has nothing to do, and in gameRoom when the block is nearly full.
void gameRoom() {
    if (!GXPC_PipeBuf || GXPC_PipeLen >= BLOCK - SOME) submit();
    while (GXPC_PipeLen & 7) GXPC_PipeBuf[GXPC_PipeLen++] = 0;
}
static inline void hurry() {
    if (GXPC_PipeLen >= SOME && !s_capturing && (!s_threaded || s_work.waiting.load(std::memory_order_relaxed))) submit();
}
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
void captureBegin(uint8_t* buffer, uint32_t size) {
    s_kept = GXPC_Pipe;
    s_capturing = true; s_captureLost = false;
    GXPC_Pipe.buf = buffer; GXPC_Pipe.len = 0; GXPC_Pipe.fast = size; GXPC_Pipe.most = size - 128;
}
uint32_t captureEnd() {  // the bytes there are; far too many when it did not go well
    const uint32_t n = s_captureLost ? ~0u : GXPC_Pipe.len;
    GXPC_Pipe = s_kept;
    s_capturing = false;
    return n;
}
void drawingCall(DrawingFn fn, uint32_t a, uint32_t b, uint32_t c) {
    if (onDrawing()) { fn(a, b, c); return; }
    hurry();
    uint32_t* const p = reinterpret_cast<uint32_t*>(gameNext(24));
    p[0] = OP_CALL; p[1] = uint32_t(uintptr_t(fn));
    p[2] = a; p[3] = b; p[4] = c; p[5] = 0;
}
// The lists a material is drawn with, when the game makes them again. The drawing may be a picture behind, and most have no
// second buffer: written where they are, they would change what is still to be drawn. So they are written here, and the
// drawing puts them in their place when it gets there.
enum : uint32_t { LISTS = 256u << 10 };
struct ListHead { uint32_t to, bytes, end, unused[5]; };
static_assert(sizeof(ListHead) == 32, "what follows it starts at a multiple of 32");
alignas(128) static uint8_t s_lists[LISTS];
static uint32_t s_listPut, s_listAt;  // counted on and on
static void* s_listTo;
static std::atomic<uint32_t> s_listGot{0};
static struct { uint32_t list, at, end; } s_last[4096];
static void listArrives(uint32_t at, uint32_t, uint32_t) {
    const ListHead& h = *reinterpret_cast<const ListHead*>(s_lists + at % LISTS);
    void* const to = reinterpret_cast<void*>(uintptr_t(h.to));
    if (memcmp(to, &h + 1, h.bytes)) { memcpy(to, &h + 1, h.bytes); memoryWritten(to, h.bytes); }
    s_listGot.store(h.end, std::memory_order_release);
}
extern "C" void port_gx_lists_wait(void) {
    if (s_listGot.load(std::memory_order_acquire) != s_listPut) gameSync();
}
extern "C" void* port_gx_list_begin(void* list, unsigned capacity) {
    const uint32_t need = sizeof(ListHead) + ((capacity + 31) & ~31u);
    s_listTo = nullptr;
    if (onDrawing()) return list;
    if (s_capturing) { s_captureLost = true; return list; }
    if (need > LISTS / 4) { gameSync(); return list; }
    uint32_t at = s_listPut;
    if (at % LISTS + need > LISTS) at += LISTS - at % LISTS;
    if (at + need - s_listGot.load(std::memory_order_acquire) > LISTS) gameSync();
    s_listAt = at;
    s_listTo = list;
    return s_lists + at % LISTS + sizeof(ListHead);
}
extern "C" void port_gx_list_end(unsigned bytes) {
    if (!s_listTo) return;
    ListHead& h = *reinterpret_cast<ListHead*>(s_lists + s_listAt % LISTS);
    h.to = uint32_t(uintptr_t(s_listTo));
    h.bytes = bytes;
    h.end = s_listPut = s_listAt + sizeof(ListHead) + ((bytes + 31) & ~31u);
    s_last[h.to >> 5 & 4095] = {h.to, s_listAt, h.end};
    s_listTo = nullptr;
    drawingCall(listArrives, s_listAt, 0, 0);
}
// For testing: where what the game last wrote for a list is now
uint32_t listPlace(uint32_t list) {
    const auto& l = s_last[list >> 5 & 4095];
    return l.list == list && int32_t(l.end - s_listGot.load(std::memory_order_acquire)) > 0 ? uint32_t(uintptr_t(s_lists + l.at % LISTS + 32)) : list;
}
// The formats of the vertices go over when something is drawn, as in the SDK
void gameFormats() {
    const uint32_t d = g_formats;
    g_formats = 0;
    if (d & 0x100) { gameCP(CP_VCD_LO, gGame.cpVcdLo); gameCP(CP_VCD_HI, gGame.cpVcdHi); }
    for (uint32_t i = 0; i < 8; i++)
        if (d >> i & 1) {
            gameCP(uint8_t(CP_VAT_A + i), gGame.cpVatA[i]);
            gameCP(uint8_t(CP_VAT_B + i), gGame.cpVatB[i]);
            gameCP(uint8_t(CP_VAT_C + i), gGame.cpVatC[i]);
        }
}
uint32_t g_formats;
void gameReset() {
    gameSync();
    resetState();
    gGame = g;
    g_formats = 0;
}
// A picture is complete. The game may be one ahead of the screen, not more; meanwhile its other threads go on.
static void shownNow(uint32_t, uint32_t, uint32_t) { s_shown.fetch_add(1, std::memory_order_release); }
uint32_t gamePicture() {
    drawingCall(shownNow);
    submit();
    g_pictures++;
    auto ahead = [] { return int32_t(g_pictures - s_shown.load(std::memory_order_acquire)) > 1; };
    if (ahead()) {
        Timed timed(T_WAITING);
        while (ahead()) {
            port_irq_check();
            s_done.wait(500, ahead);
        }
    }
    return g_pictures;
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

