// The PS3's side of drawing: video mode, command buffer, flips and graphics memory.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>
#include <unistd.h>
#include <unordered_map>
#include <lv2/process.h>
#include <rsx/rsx.h>
#include <sysutil/video.h>
#include <sysutil/sysutil.h>
#include "ps3_rsx.h"
extern "C" void port_log(const char* fmt, ...);

enum { LIBRARY_BYTES = 64 << 10, SEGMENTS = 4, SEGMENT_BYTES = 512 << 10, SEGMENT_START = 1 << 20, BACK_START = 3 << 20, BACK_BYTES = 3 << 19, HOST_BYTES = 6 << 20,
       ROOM = 8192, RING_BYTES = 8 << 20, LABEL = 255 };

uint32_t* gRsxAt;
uint32_t gScreenW, gScreenH, gRingGeneration = 1;
static gcmContextData* s_ctx;
static uint32_t* s_segment[SEGMENTS];
static uint32_t s_segmentOffset[SEGMENTS], s_segmentLabel[SEGMENTS];
static int s_current = SEGMENTS - 1;
static uint32_t s_label = 1, s_frameLabel[2], s_back;
static uint32_t s_colour[2];
static uint8_t* s_ring[2];
static uint32_t s_ringOffset[2], s_ringUsed;
static uint8_t* s_host;
static uint32_t s_backUsed;
static bool s_flipPending;
static volatile bool s_quit;

static void on_event(u64 status, u64, void*) { if (status == SYSUTIL_EXIT_GAME) s_quit = true; }

// The toolkit's own commands go through its context
struct Toolkit {
    Toolkit() { s_ctx->current = gRsxAt; }
    ~Toolkit() { gRsxAt = s_ctx->current; }
};

void rsx_submit() { Toolkit t; rsxFlushBuffer(s_ctx); }

static uint32_t put_label() {
    Toolkit t;
    rsxSetWriteBackendLabel(s_ctx, LABEL, ++s_label);
    rsxFlushBuffer(s_ctx);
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
    const uint32_t n = r->value;
    static int said;
    if (waits && said < 40) { said++; port_log("[count] %u came %d waits after the label%s\n", slot, waits, waits == 2000 ? ": given up" : ""); }
    return n;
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
    rsxFlushBuffer(s_ctx);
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
        c.pitch = res.width * 4;
        if (videoConfigure(VIDEO_PRIMARY, &c, NULL, 0)) continue;
        gScreenW = res.width;
        gScreenH = res.height;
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
void rsx_free(void* p) {
    auto it = s_sizes.find(p);
    if (it != s_sizes.end()) { s_used -= it->second; s_sizes.erase(it); }
    rsxFree(p);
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
        void* picture = rsx_alloc(gScreenW * 4 * ((gScreenH + 63) & ~63), &s_colour[i]);
        if (!picture || !s_ring[i]) return false;
        memset(picture, 0, gScreenW * 4 * gScreenH);
        gcmSetDisplayBuffer(i, s_colour[i], gScreenW * 4, gScreenW, gScreenH);
    }
    sysUtilRegisterCallback(0, on_event, NULL);
    gcmResetFlipStatus();
    port_log("[rsx] %ux%u\n", gScreenW, gScreenH);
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
uint32_t rsx_back_buffer() { return s_colour[s_back]; }

// `meanwhile` runs again and again while this waits for the screen: most of a frame when there is little to draw
void rsx_show(void (*meanwhile)()) {
    if (s_flipPending) while (gcmGetFlipStatus()) { if (meanwhile) meanwhile(); usleep(100); }
    gcmResetFlipStatus();
    s_frameLabel[s_back] = put_label();
    {
        Toolkit t;
        gcmSetFlip(s_ctx, s_back);
        rsxFlushBuffer(s_ctx);
        gcmSetWaitFlip(s_ctx);
    }
    s_flipPending = true;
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
