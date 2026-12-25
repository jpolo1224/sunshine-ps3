// The PS3's side of drawing: video mode, command buffer, flips and graphics memory.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>
#include <unistd.h>
#include <unordered_map>
#include <lv2/process.h>
#include <rsx/rsx.h>
#include <rsx/nv40.h>
#include <sysutil/video.h>
#include <sysutil/sysutil.h>
#include <sys/systime.h>
#include "ps3_rsx.h"
#include "ps3_time.h"
extern "C" void port_log(const char* fmt, ...);

enum { LIBRARY_BYTES = 64 << 10, SEGMENTS = 4, SEGMENT_BYTES = 512 << 10, SEGMENT_START = 1 << 20, BACK_START = 3 << 20, BACK_BYTES = 3 << 19, HOST_BYTES = 6 << 20,
       ROOM = 8192, RING_BYTES = 8 << 20, LABEL = 255 };

uint32_t* gRsxAt;
uint32_t gScreenW, gScreenH, gScreenPitch, gRingGeneration = 1;
static gcmContextData* s_ctx;
static uint32_t* s_segment[SEGMENTS];
static uint32_t s_segmentOffset[SEGMENTS], s_segmentLabel[SEGMENTS];
static int s_current = SEGMENTS - 1;
static uint32_t s_label = 1, s_frameLabel[2], s_back;
enum { SCREENS = 4 };
static uint32_t s_colour[SCREENS], s_screens = 2, s_screen = 1;  // s_screen: the one drawn into
static void put_on_screen(void (*meanwhile)());
static uint8_t* s_ring[2];
static uint32_t s_ringOffset[2], s_ringUsed;
static uint8_t* s_host;
static uint32_t s_backUsed;
static volatile bool s_quit;

static void on_event(u64 status, u64, void*) { if (status == SYSUTIL_EXIT_GAME) s_quit = true; }

// The toolkit's own commands go through its context
struct Toolkit {
    Toolkit() { s_ctx->current = gRsxAt; }
    ~Toolkit() { gRsxAt = s_ctx->current; }
};

// What goes to graphics memory is on its way for a while, and the RSX must not be sent to read something that is not there
// yet. Reading a word back from there takes until all that was written before has arrived.
static volatile uint32_t* s_there;
static void flush() {
    if (s_there) { __asm__ volatile("sync"); (void)*s_there; __asm__ volatile("sync"); }
    rsxFlushBuffer(s_ctx);
}
void rsx_submit() { Toolkit t; flush(); }

// the room for the colour programs (rsx_program)
enum { BLOCKS = 8, BLOCK_BYTES = 512 << 10 };
static uint8_t* s_programs;
static uint32_t s_programsOffset, s_block, s_blockUsed, s_blockTurn[BLOCKS] = {1, 1, 1, 1, 1, 1, 1, 1}, s_blockLabel, s_blocksFilled;

static uint32_t put_label() {
    Toolkit t;
    rsxSetWriteBackendLabel(s_ctx, LABEL, ++s_label);
    flush();
    return s_label;
}
static void wait_label(uint32_t v, void (*meanwhile)() = nullptr) {
    volatile uint32_t* label = (volatile uint32_t*)gcmGetLabelAddress(LABEL);
    while ((int32_t)(*label - v) < 0) { if (meanwhile) meanwhile(); usleep(50); }
}
void rsx_finish() { wait_label(put_label()); }

void rsx_count_begin() {
    Toolkit t;
    rsxSetZPixelCountEnable(s_ctx, 1);
    rsxSetClearReport(s_ctx, GCM_ZPASS_PIXEL_CNT);
}
// The label can be there before the count is: a count has come when its time has changed.
static uint64_t s_countTimes[128];
static volatile gcmReportData* report(uint32_t slot) { return (volatile gcmReportData*)gcmGetReportDataAddress(slot); }
uint32_t rsx_count_end(uint32_t slot) {
    s_countTimes[slot & 127] = report(slot)->timer;
    {
        Toolkit t;
        rsxSetReport(s_ctx, GCM_ZPASS_PIXEL_CNT, slot);
        rsxSetZPixelCountEnable(s_ctx, 0);
    }
    return put_label();
}
uint32_t rsx_count_get(uint32_t slot, uint32_t when) {
    wait_label(when);
    volatile gcmReportData* r = report(slot);
    int waits = 0;
    while (r->timer == s_countTimes[slot & 127] && waits < 2000) { usleep(50); waits++; }
    return r->value;
}

const uint8_t* rsx_bring_back(uint32_t from, uint32_t pitch, uint32_t w, uint32_t h) {
    const uint32_t bytes = (pitch * h + 127) & ~127u;
    if (s_backUsed + bytes > BACK_BYTES) return NULL;
    uint8_t* p = s_host + BACK_START + s_back * BACK_BYTES + s_backUsed;
    s_backUsed += bytes;
    u32 to;
    rsxAddressToOffset(p, &to);
    Toolkit t;
    rsxSetTransferImage(s_ctx, GCM_TRANSFER_LOCAL_TO_MAIN, to, pitch, 0, 0, from, pitch, 0, 0, w, h, 4);
    return p;
}

// Commands go through four blocks in turn, switched here before the toolkit notices that one is full
static void next_segment(bool first) {
    const int next = (s_current + 1) % SEGMENTS;
    if (!first) s_segmentLabel[s_current] = put_label();
    if (s_segmentLabel[next]) wait_label(s_segmentLabel[next]);
    rsxSetJumpCommand(s_ctx, s_segmentOffset[next]);
    s_ctx->begin = s_ctx->current = s_segment[next];
    s_ctx->end = s_segment[next] + SEGMENT_BYTES / 4 - 4;
    s_current = next;
    gRsxAt = s_segment[next];
    flush();
}
void rsx_room() { if (s_segment[s_current] + SEGMENT_BYTES / 4 - 4 - gRsxAt < ROOM) next_segment(false); }

static bool set_mode() {
    static const u32 modes[] = {VIDEO_RESOLUTION_720, VIDEO_RESOLUTION_480, VIDEO_RESOLUTION_576, VIDEO_RESOLUTION_1080};
    for (u32 m : modes) {
        videoResolution res;
        if (videoGetResolutionAvailability(VIDEO_PRIMARY, m, VIDEO_ASPECT_AUTO, 0) != 1 || videoGetResolution(m, &res)) continue;
        videoConfiguration c;
        memset(&c, 0, sizeof c);
        c.resolution = m;
        c.format = VIDEO_BUFFER_FORMAT_XRGB;
        c.aspect = VIDEO_ASPECT_AUTO;
        c.pitch = gcmGetTiledPitchSize(res.width * 4);  // 1080 lines need rows a little longer than they are
        if (videoConfigure(VIDEO_PRIMARY, &c, NULL, 0)) continue;
        gScreenW = res.width;
        gScreenH = res.height;
        gScreenPitch = c.pitch;
        return true;
    }
    return false;
}

// The toolkit does not say how much is left
static std::unordered_map<void*, uint32_t> s_sizes;
static uint32_t s_used, s_total;
uint32_t rsx_left() { return s_used < s_total ? s_total - s_used : 0; }

void* rsx_alloc(uint32_t bytes, uint32_t* offset) {
    void* p = rsxMemalign(128, bytes);
    if (!p) return NULL;
    s_used += s_sizes[p] = (bytes + 127) & ~127u;
    u32 o;
    rsxAddressToOffset(p, &o);
    *offset = o;
    return p;
}
// The chip has 15 regions of tiles
enum { REGIONS = 15, TILE = 64 << 10 };
static void* s_region[REGIONS];
void* rsx_alloc_tiled(uint32_t pitch, uint32_t rows, bool depth, uint32_t* offset) {
    static int off = -1;  // debug/no_tiles.txt
    if (off < 0) { FILE* f = fopen("/dev_hdd0/game/SMSPS3001/USRDIR/debug/no_tiles.txt", "r"); off = f != NULL; if (f) fclose(f); }
    int i = 0;
    while (i < REGIONS && s_region[i]) i++;
    if (off || i == REGIONS || !pitch || gcmGetTiledPitchSize(pitch) != pitch) return NULL;
    const uint32_t bytes = (pitch * ((rows + 63) & ~63u) + TILE - 1) & ~uint32_t(TILE - 1);
    void* p = rsxMemalign(TILE, bytes);
    if (!p) return NULL;
    u32 o = 0;
    rsxAddressToOffset(p, &o);
    if (o & (TILE - 1)) { rsxFree(p); return NULL; }
    rsx_finish();
    s32 r = gcmSetTileInfo(i, GCM_LOCATION_RSX, o, bytes, pitch, GCM_COMPMODE_DISABLED, 0, depth ? 2 : 0);
    if (!r) r = gcmBindTile(i);
    if (r) { port_log("[rsx] no tiles for %u x %u rows: %08x\n", pitch, rows, (unsigned)r); rsxFree(p); return NULL; }
    s_region[i] = p;
    s_used += s_sizes[p] = bytes;
    *offset = o;
    return p;
}
void rsx_free(void* p) {
    for (int i = 0; p && i < REGIONS; i++) if (s_region[i] == p) { rsx_finish(); gcmUnbindTile(i); s_region[i] = NULL; }
    auto it = s_sizes.find(p);
    if (it != s_sizes.end()) { s_used -= it->second; s_sizes.erase(it); }
    rsxFree(p);
}

// Finished pictures are shown in turn, one to a refresh. A console tells of a refresh first and of the flip it brought just
// after; an emulator may do it the other way round. So the next flip is asked for at whichever of the two comes second.
struct Shown { uint32_t label, id, screen; };
static Shown s_queue[8];
static volatile uint32_t s_queued, s_shown, s_onScreen, s_flipTo, s_refreshes, s_askedAt, s_flips, s_lost;
static volatile uint32_t s_busy[SCREENS];  // how often each is waiting or on the screen
static volatile bool s_flipping, s_lateDone;
static bool s_late;  // debug/console_flips.txt: flips are told of as late as on a console; with 2 in it, one in 64 never
static void next_flip() {
    if (s_flipping || s_shown == s_queued) return;
    const Shown& q = s_queue[(s_shown + 1) & 7];
    if ((int32_t)(*(volatile uint32_t*)gcmGetLabelAddress(LABEL) - q.label) < 0 || gcmSetFlipImmediate(q.id)) return;
    s_flipTo = q.screen; s_flipping = true; s_askedAt = s_refreshes; s_shown = s_shown + 1;
}
static void flip_done() {
    if (!s_flipping) return;
    const uint32_t was = s_onScreen;
    s_onScreen = s_flipTo;
    if (s_busy[was]) __sync_fetch_and_sub(&s_busy[was], 1);
    s_flipping = false; s_flips = s_flips + 1;
    if (s_refreshes != s_askedAt) next_flip();
}
static bool s_lose;

// The game counts refreshes on a clock of its own. Left alone it drifts against the screen's, and at times a picture is
// shown twice and the next one not at all: so it is moved along, a little at each step, to tick just after the screen does
static volatile int64_t s_refreshAt;
static volatile int32_t s_refreshEvery;  // on average, in ns
static int64_t time_ns() { u64 sec = 0, nsec = 0; sysGetCurrentTime(&sec, &nsec); return int64_t(sec) * 1000000000 + int64_t(nsec); }
static void note_refresh() {
    const int64_t now = time_ns(), since = now - s_refreshAt;
    if (since > 0 && since < 40000000) s_refreshEvery = s_refreshEvery ? s_refreshEvery + (int32_t(since) - s_refreshEvery) / 32 : int32_t(since);
    s_refreshAt = now;
}
long ps3_refresh_nudge(int64_t at, long period) {
    const int64_t last = s_refreshAt;
    const int32_t every = s_refreshEvery;
    if (!last || every < 16300000 || every > 17100000 || period < 16300000 || period > 17100000) return 0;  // a 50 Hz screen, or none yet
    int64_t off = (at - last - 1000000) % every;
    if (at - last > 200000000) return 0;
    if (off < 0) off += every;
    if (off > every / 2) off -= every;
    off /= 8;
    return -long(off > 100000 ? 100000 : off < -100000 ? -100000 : off);
}
static void on_flip(const u32) {
    if (s_lose && (s_flips & 63) == 63 && s_flipping) return;
    if (s_late) s_lateDone = true; else flip_done();
}
static void on_refresh(const u32) {
    s_refreshes = s_refreshes + 1;
    note_refresh();
    // not told of for half a second: it never will be (the PS button's menu takes the screen, and the word can get lost)
    if (s_flipping && s_refreshes - s_askedAt > 30) { s_lost = s_lost + 1; flip_done(); }
    next_flip();
    if (s_lateDone) { s_lateDone = false; flip_done(); }
}
static int free_screen() { for (uint32_t i = 1; i <= s_screens; i++) if (!s_busy[(s_screen + i) % s_screens]) return (s_screen + i) % s_screens; return -1; }
static void open_screen() {
    if (FILE* f = fopen("/dev_hdd0/game/SMSPS3001/USRDIR/debug/console_flips.txt", "r")) {
        int how = 0; s_late = true; s_lose = fscanf(f, "%d", &how) == 1 && how == 2; fclose(f); port_log("[rsx] flips are told of late, as asked%s\n", s_lose ? ", and some never" : "");
    }
    s_onScreen = 0; s_busy[0] = 1; s_screen = 1;
    gcmSetFlipHandler(on_flip);
    gcmSetVBlankHandler(on_refresh);
}

bool rsx_open() {
    if (s_host) return true;
    void* host = memalign(1 << 20, HOST_BYTES);
    if (!host) return false;
    s_host = (uint8_t*)host;
    rsxInit(&s_ctx, LIBRARY_BYTES, HOST_BYTES, host);
    if (!s_ctx) return false;
    gcmConfiguration config;
    gcmGetConfiguration(&config);
    s_total = config.localSize;
    for (int i = 0; i < SEGMENTS; i++) {
        s_segment[i] = (uint32_t*)((uint8_t*)host + SEGMENT_START + i * SEGMENT_BYTES);
        u32 o;
        rsxAddressToOffset(s_segment[i], &o);
        s_segmentOffset[i] = o;
    }
    next_segment(true);
    if (!set_mode()) return false;
    gcmSetFlipMode(GCM_FLIP_VSYNC);
    for (int i = 0; i < 2; i++) {
        s_ring[i] = (uint8_t*)rsx_alloc(RING_BYTES, &s_ringOffset[i]);
        if (!s_ring[i]) return false;
    }
    if (!(s_programs = (uint8_t*)rsx_alloc(BLOCKS * BLOCK_BYTES, &s_programsOffset))) return false;
    s_there = (volatile uint32_t*)s_programs;
    for (int i = 0; i < SCREENS; i++) {
        void* picture = rsx_alloc_tiled(gScreenPitch, gScreenH, false, &s_colour[i]);
        if (!picture) picture = rsx_alloc(gScreenPitch * ((gScreenH + 63) & ~63), &s_colour[i]);
        if (!picture) { if (i < 2) return false; break; }  // two will do
        memset(picture, 0, gScreenPitch * gScreenH);
        gcmSetDisplayBuffer(i, s_colour[i], gScreenPitch, gScreenW, gScreenH);
        s_screens = i + 1;
    }
    sysUtilRegisterCallback(0, on_event, NULL);
    gcmResetFlipStatus();
    open_screen();
    port_log("[rsx] %ux%u, %u screen buffers%s\n", gScreenW, gScreenH, s_screens, s_region[0] ? " in tiles" : "");
    return true;
}

void rsx_target(uint32_t colour, uint32_t pitch, uint32_t depth, uint32_t depthPitch, uint32_t w, uint32_t h, uint32_t samples) {
    gcmSurface s;
    memset(&s, 0, sizeof s);
    s.colorFormat = GCM_SURFACE_A8R8G8B8;
    s.colorTarget = GCM_SURFACE_TARGET_0;
    for (int c = 0; c < 4; c++) { s.colorLocation[c] = GCM_LOCATION_RSX; s.colorPitch[c] = 64; }
    s.colorOffset[0] = colour;
    s.colorPitch[0] = pitch;
    s.depthFormat = GCM_SURFACE_ZETA_Z24S8;
    s.depthLocation = GCM_LOCATION_RSX;
    s.depthOffset = depth;
    s.depthPitch = depthPitch;
    s.type = GCM_SURFACE_TYPE_LINEAR;
    s.antiAlias = samples == 4 ? GCM_SURFACE_SQUARE_ROTATED_4 : samples == 2 ? GCM_SURFACE_DIAGONAL_CENTERED_2 : GCM_SURFACE_CENTER_1;
    s.width = w;
    s.height = h;
    Toolkit t;
    rsxSetSurface(s_ctx, &s);
    rsxSetAntialiasingControl(s_ctx, samples ? 1 : 0, 0, 0, 0xFFFF);
}
uint64_t gTimeSpent[T_COUNT], gTimeAt[2] = {time_base(), time_base()};
int gTimeNow[2] = {T_GAME, T_REST};
uint32_t gTimeChecked;
uint32_t gPartsDue;  // the game's side writes its own line
void time_picture() {
    static const char* const kNames[T_COUNT] = {"game", "waiting for the drawing", "events", "disc", "idle", "| drawing: resting", "commands", "lists", "draw", "textures", "checks", "copies", "screen"};
    static uint64_t last[T_COUNT], sum[T_COUNT], bad[T_COUNT], worst;
    static uint32_t pictures, over, twice, checked, badChecked;
    static const double ms = 1000.0 / double(sysGetTimebaseFrequency());
    time_to(gTimeNow[1]);
    uint64_t now[T_COUNT], work = 0, drawing = 0;
    for (int i = 0; i < T_COUNT; i++) { now[i] = gTimeSpent[i] - last[i]; last[i] = gTimeSpent[i]; sum[i] += now[i]; if (i == T_GAME || i == T_EVENTS || i == T_DISC) work += now[i]; else if (i > T_REST && i < T_SCREEN) drawing += now[i]; }
    if (drawing > work) work = drawing;
    if (work > worst) { worst = work; memcpy(bad, now, sizeof bad); badChecked = gTimeChecked; }
    over += work * ms > 16.6; twice += work * ms > 33.3;
    checked += gTimeChecked >> 10; gTimeChecked = 0;
    if (++pictures < 600) return;
    char line[400]; int n = 0;
    for (int i = 0; i < T_COUNT; i++) n += snprintf(line + n, sizeof line - n, "%s %.1f%s", kNames[i], double(sum[i]) * ms / pictures, i + 1 < T_COUNT ? ", " : "");
    port_log("[time] %u pictures, %u took over 16.6 ms, %u over 33.3; ms each: %s; %u KB checked\n", pictures, over, twice, line, checked / pictures);
    n = 0;
    for (int i = 0; i < T_COUNT; i++) n += snprintf(line + n, sizeof line - n, "%s %.1f%s", kNames[i], double(bad[i]) * ms, i + 1 < T_COUNT ? ", " : "");
    port_log("[time] the longest, %.1f ms: %s; %u KB checked\n", double(worst) * ms, line, badChecked >> 10);
    gPartsDue = pictures;
    memset(sum, 0, sizeof sum); worst = 0; pictures = over = twice = checked = 0;
}

uint32_t rsx_back_buffer() { return s_colour[s_screen]; }

static void put_on_screen(void (*meanwhile)()) {
    int id;
    rsx_room();  // while a question is open nothing is drawn, and nothing else would go on to the next block: it was full after a minute
    { Toolkit t; id = gcmSetPrepareFlip(s_ctx, s_screen); }
    s_frameLabel[s_back] = put_label();
    if (id >= 0 && id < 8) {
        __sync_fetch_and_add(&s_busy[s_screen], 1);
        s_queue[(s_queued + 1) & 7] = {s_label, uint32_t(id), s_screen};
        __asm__ volatile("lwsync" ::: "memory");
        s_queued = s_queued + 1;
    }
    // One is on the screen, one is on its way there, one may wait for its turn, and the next is drawn into the fourth. A quarter of a second is far
    // more than that ever takes: then the PS button's menu keeps the screen for itself, and nothing here may stand still
    int next = -1;
    for (int i = 0; (next = free_screen()) < 0 && i < 2500; i++) { if (meanwhile) meanwhile(); usleep(100); }
    s_screen = next >= 0 ? uint32_t(next) : (s_onScreen + 1) % s_screens;
    static uint32_t said;
    if (s_refreshes - said >= 1200) {
        static uint32_t flips; port_log("[rsx] %u refreshes, %u pictures shown, %u never told of\n", s_refreshes - said, s_flips - flips, s_lost);
        said = s_refreshes; flips = s_flips;
    }
}

// `meanwhile` runs again and again while this waits for the screen: most of a frame when there is little to draw
void rsx_show(void (*meanwhile)()) {
    time_picture();
    Timed t(T_SCREEN);
    put_on_screen(meanwhile);
    s_back ^= 1;
    if (s_frameLabel[s_back]) wait_label(s_frameLabel[s_back], meanwhile);  // the RSX may still read what this half of the ring holds
    s_ringUsed = s_backUsed = 0;
    gRingGeneration++;
    sysUtilCheckCallback();
    if (s_quit) {
        port_log("[ps3] closing\n");
        rsx_finish();
        fflush(stderr);
        sysProcessExit(0);
    }
}

bool rsx_ring_reserve(uint32_t bytes) {
    if (bytes > RING_BYTES) return false;
    if (s_ringUsed + bytes > RING_BYTES) {
        rsx_finish();
        s_ringUsed = 0;
        gRingGeneration++;
    }
    return true;
}
void* rsx_ring(uint32_t bytes, uint32_t* offset) {
    void* p = s_ring[s_back] + s_ringUsed;
    *offset = s_ringOffset[s_back] + s_ringUsed;
    s_ringUsed += (bytes + 127) & ~127u;
    return p;
}

// Colour programs with their numbers in them. Each is written once and stays where it is, as most are the same in every
// picture; a new one never goes where another was a moment ago. The blocks are filled in turn, and the one after the block
// being filled is given up early: by the time it is needed, the RSX has long finished with it.
uint32_t rsx_blocks_filled() { return s_blocksFilled; }
bool rsx_program_kept(const ProgramPlace& p) { return p.turn == s_blockTurn[p.block]; }
void* rsx_program(uint32_t bytes, ProgramPlace* place) {
    bytes = (bytes + 127) & ~127u;
    if (s_blockUsed + bytes > BLOCK_BYTES) {
        if (s_blockLabel) wait_label(s_blockLabel);
        s_block = (s_block + 1) % BLOCKS;
        s_blockUsed = 0;
        s_blocksFilled++;
        s_blockTurn[(s_block + 1) % BLOCKS]++;
        s_blockLabel = put_label();
        rsx_reg(NV40TCL_TEX_CACHE_CTL, 1);  // the RSX may remember what was here
    }
    void* p = s_programs + s_block * BLOCK_BYTES + s_blockUsed;
    place->offset = s_programsOffset + s_block * BLOCK_BYTES + s_blockUsed;
    place->block = s_block;
    place->turn = s_blockTurn[s_block];
    s_blockUsed += bytes;
    return p;
}
