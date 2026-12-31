// The GameCube's transform, lighting and colour-combining state as RSX programs, built on the console.
// What each GX setting means follows the GLSL generator of sms-pc-port (MIT, platform/gx/src/gx_shader.cpp).
#pragma once
#include <stdint.h>
#include <vector>

namespace gxps3 {

// ---- where the vertex program finds its numbers
enum { VC_MTX = 0, VC_NRM = 64, VC_POST = 96, VC_LIGHT = 160 /* colour, a, k, position, direction; for each of 8 */,
       VC_PROJ = 200, VC_AMB = 204, VC_MAT = 206, VC_IDX = 208, VC_SCALE = 211, VC_K = 219,
       // the matrices of a draw whose vertices do not choose their own: position, normal, one for each coordinate
       VC_DRAWPOS = 220, VC_DRAWNRM = 223, VC_DRAWTEX = 226, VC_COUNT = 250 };
enum { VA_POS = 0, VA_NRM = 1, VA_CLR0 = 2, VA_CLR1 = 3, VA_BIN = 4, VA_TAN = 5, VA_MTXA = 6, VA_MTXB = 7, VA_TEX0 = 8 };
extern const float kVpK[4];

struct VpKey {
    uint32_t fmt;             // gx::VtxFmtBits
    uint32_t numTexGens, numChans;
    uint32_t texgen[8];
    uint32_t post[8];         // kNoPost, or the matrix's row and 0x100 for "normalise first"
    uint32_t chan[4];         // colour 0, colour 1, alpha 0, alpha 1
    uint32_t scaled;          // bit per coordinate with a scale of its own (VC_SCALE)
};
const uint32_t kNoPost = 0xFFFF;
struct VpCode {
    std::vector<uint32_t> words;  // 4 per instruction
    uint32_t inputs = 0;
    uint32_t outputs = 0;
};
bool buildVp(const VpKey& k, VpCode& out);
void buildBlitVp(VpCode& out);  // attribute 0: x, y in clip space; attribute 8: u, v

// ---- the fragment program's changing numbers, written into a copy of its code
enum { FC_TEV = 0, FC_KONST = 4, FC_FOG = 8 /* A, B, C */, FC_FOGCOLOR = 9, FC_ALPHA = 10 /* thresholds */,
       FC_SIZE = 11 /* w, h, 1/w, 1/h; for each of 8 maps */, FC_INDROW = 19 /* 2 rows for each of 3 matrices */,
       FC_INDSCALE = 25 /* for each of 4 lookups */, FC_COUNT = 29 };

struct FpKey {
    uint32_t numStages, numInd;
    uint32_t colorEnv[16], alphaEnv[16], order[16], ksel[16], ind[16];
    uint32_t swap[4];
    uint32_t iref, alphaFunc;
    uint32_t fog;   // type, and 8 for an orthographic projection
    uint32_t proj;  // bit per coordinate that has to be divided
    uint32_t wide;  // registers that start outside 0..255: bit i the colour of i, bit 4 + i its alpha
};
struct FpPatch { uint16_t word, id; };
struct FpCode {
    std::vector<uint32_t> words;  // as the RSX reads them from big-endian memory
    std::vector<FpPatch> patches;
    uint32_t regs = 2;
    uint32_t used = 0;  // bit per FC_ number
    bool kill = false;
};
bool buildFp(const FpKey& k, FpCode& out);
void buildFlatFp(FpCode& out);  // writes 0: for depth alone
// A copy of the screen as the texture of a copy format: bits 0-3 the format, 16 intensity, 32 depth, 64 no alpha
void buildCopyFp(uint32_t mode, FpCode& out);
// Four of the screen's reds, side by side, as the four bytes of one pixel; the screen is `width` pixels wide
void buildPackFp(float width, FpCode& out);
void buildPackFourthFp(float width, FpCode& out);
// The finished screen on its way to the display. FC_SIZE: its size and 1 / it; FC_ALPHA: the power each colour is raised
// to, and how many times larger it is shown across and down (n); FC_FOG: 0.5 - 0.5 / n for both, where a pixel is all its own, then
// how strong the colours are and how far apart light and dark
enum { SHOW_SHARP = 1 /* its pixels stay crisp */, SHOW_FXAA = 2, SHOW_GAMMA = 4, SHOW_COLOR = 8, SHOW_ALL = 16 };
void buildShowFp(uint32_t mode, FpCode& out);
// The value alpha is compared with for a GX comparison and reference, half a step off so that rounding is harmless
float alphaThreshold(uint32_t func, uint32_t ref);

inline uint32_t halves(uint32_t v) { return v << 16 | v >> 16; }

}  // namespace gxps3
