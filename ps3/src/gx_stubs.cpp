// The parts of the graphics layer the PS3 has no use for: windows, texture packs, HDR, menus of the PC port.
#include <atomic>
#include <vector>
#include "gx_internal.h"
#include "gx_settings_extra.h"
#include "gx_glthread.h"
#include "sms_gx/gx_pc.h"

namespace gx {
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
