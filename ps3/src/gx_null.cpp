// The graphics layer's drawing half with nothing behind it: the game runs, its commands are read, nothing is
// drawn. The RSX renderer replaces this file.
#include <atomic>
#include <cstring>
#include <vector>
#include "gx_internal.h"
#include "gx_settings_extra.h"
#include "gx_glthread.h"
#include "sms_gx/gx_pc.h"
extern "C" void port_log(const char* fmt, ...);
unsigned ps3_free_kb(void);

namespace gx {
uint32_t g_displayFrames;
bool g_gxStats;
double g_flushSeconds;
static bool s_ready;
static std::vector<uint8_t> s_verts;
static uint32_t s_prims, s_vertices, s_copies;

bool rendererReady() { return s_ready; }
float efbScale() { return 1.0f; }
void flushBatch() {}
void onStateChange() {}
void markXfMemDirty() {}
PostSettings postSettings() { return PostSettings(); }
void postApply(const PostSettings&) {}
bool rendererResize(float, int) { return false; }
int rendererMsaa() { return 0; }
int rendererMaxSamples() { return 0; }
void rendererEfbSize(int* w, int* h) { *w = 640; *h = 528; }
bool rendererSetWide(float) { return false; }
void rendererSetHudEdges(bool) {}
bool rendererHudEdges() { return false; }
float textureMaxAniso() { return 1.0f; }
float textureAniso() { return 1.0f; }
void textureResetSamplers(float) {}
void textureInvalidateAll() {}
unsigned efbCopyLookup(const void*, int*, int*) { return 0; }

bool platformHasWindow() { return false; }
int platformVsync() { return 1; }
bool platformSetVsync(int) { return true; }
bool platformFullscreen() { return true; }
void platformRequestFullscreen(bool) {}
bool platformExclusive() { return false; }
void platformRequestExclusive(bool) {}
void platformFullscreenSize(int* w, int* h) { *w = *h = 0; }
void platformRequestFullscreenSize(int, int) {}
std::vector<DisplaySize> platformFullscreenSizes(int) { return std::vector<DisplaySize>(); }
int platformDisplayCount() { return 1; }
int platformDisplay() { return 0; }
void platformRequestDisplay(int) {}
bool platformMouseLook() { return false; }
void platformRequestMouseLook(bool) {}
bool platformRawMouse() { return false; }
bool platformRawMouseMatters() { return false; }
void platformRequestRawMouse(bool) {}
bool platformGeometryShaders() { return false; }
int platformFsrModeAtStart() { return -1; }
float platformFsrScale(int) { return 0; }

PrimClass primClass(uint8_t op) { return (op & 0xF8) == 0xB8 ? PRIM_POINTS : (op & 0xF8) >= 0xA8 ? PRIM_LINES : PRIM_TRIS; }
uint8_t* primitiveBegin(uint8_t, uint32_t count, uint32_t, uint32_t stride) {
    if (s_verts.size() < size_t(count) * stride) s_verts.resize(size_t(count) * stride);
    s_prims++;
    s_vertices += count;
    return s_verts.data();
}
void primitiveEnd(uint8_t, uint32_t) {}
uint32_t primitiveIndices(uint8_t, uint32_t, uint32_t, uint32_t*) { return 0; }
void appendDecoded(PrimClass, uint32_t, uint32_t, const uint8_t*, uint32_t count, const uint32_t*, uint32_t) { s_prims++; s_vertices += count; }
bool arenaEnabled() { return false; }
uint32_t arenaGeneration() { return 0; }
bool arenaUpload(const uint8_t*, uint32_t, uint32_t, const uint32_t*, uint32_t, ArenaRef&) { return false; }
void appendArena(PrimClass, uint32_t, uint32_t, const ArenaRef&, uint32_t, uint32_t, const uint8_t*) {}
bool batchUsesArena() { return false; }
void executeCopy(uint32_t exec) {
    s_copies++;
    if (!(exec & 0x4000)) return;  // to a texture; the others go to the screen
    g_displayFrames++;
    if (g_displayFrames <= 5 || g_displayFrames % 300 == 0)
        port_log("[gx] frame %u: %u primitives, %u vertices, %u copies since the last line, %u KB free\n",
                 g_displayFrames, s_prims, s_vertices, s_copies, ps3_free_kb());
    else return;
    s_prims = s_vertices = s_copies = 0;
}
uint32_t peekColor(int, int) { return 0; }
uint32_t peekZ(int, int) { return 0xFFFFFF; }
void pixMetricClear() {}
uint32_t pixMetricRead() { return 0; }

HdrLook hdrLook() { return HdrLook(); }
void hdrSetLook(const HdrLook&) {}
bool hdrActive() { return false; }
bool hdrEnable() { return false; }
void hdrDisable() {}
bool hdrCanEnable() { return false; }
bool hiresActive() { return false; }
void hiresSetActive(bool) {}
bool hiresHasPack() { return false; }
int hiresLoadMode() { return 0; }
void hiresSetLoadMode(int) {}
bool shaderWarmupAvailable() { return false; }
bool shaderWarmupWanted() { return false; }
void shaderSetWarmup(bool) {}

namespace glt {  // no drawing thread: everything queued runs at once
bool onGlThread() { return true; }
void* reserve(Thunk, size_t) { return nullptr; }
void publish() {}
void waitFlag(const std::atomic<int>&) {}
void signalFlag(std::atomic<int>& done) { done.store(1); }
}
}  // namespace gx

extern "C" {
int GXPC_InitAuto(float) {
    if (gx::s_ready) return 1;
    gx::resetState();
    gx::s_ready = true;
    port_log("[gx] ready (nothing is drawn yet)\n");
    return 1;
}
uint32_t GXPC_FrameCount(void) { return gx::g_displayFrames; }
float GXPC_GetWidescreen(void) { return 1.0f; }
void GXPC_SetStretch2D(int) {}
void GXPC_SetWide2D(int) {}
void GXPC_SetNativeCopy(const void*, int, int) {}
void GXPC_SetHud(int) {}
void GXPC_HudPaneBegin(float, float) {}
void GXPC_HudPaneEnd(void) {}
void GXPC_HudPieceBegin(float, float) {}
void GXPC_HudPieceEnd(void) {}
void GXPC_SetRawTextures(int) {}
void GXPC_SettingsMenuOpen(int) {}
void GXPC_SetKeyHook(GXPCKeyHook) {}
int GXPC_KeyFromName(const char*) { return 0; }
const char* GXPC_KeyName(int) { return ""; }
void GXPC_OverlayToggle(void) {}
int GXPC_OverlayVisible(void) { return 0; }
void GXPC_ModLayerSubmit(const GXPCModVertex*, int, const GXPCModBatch*, int, float, float) {}
void GXPC_ModLayerCanvas(float* w, float* h) { *w = 640; *h = 480; }
uint32_t GXPC_ModImageCreate(const uint8_t*, int, int) { return 0; }
uint32_t GXPC_ModImageLoad(const char*, int*, int*) { return 0; }
uint32_t GXPC_ModImageFromBTI(const uint8_t*, size_t, int*, int*) { return 0; }
void GXPC_ModImageFree(uint32_t) {}
}
