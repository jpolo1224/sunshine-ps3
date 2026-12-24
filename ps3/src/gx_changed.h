// Which of the settings the drawing has come to are not as they were when something was last worked out from them
#pragma once
#include <stdint.h>
namespace gx {
enum : uint32_t { CH_FP = 1, CH_TEV = 2, CH_FOG = 4, CH_ALPHA = 8, CH_INDIRECT = 16, CH_VP = 32, CH_VIEW = 64, CH_PROJ = 128 };
extern uint32_t g_changed;                          // gx_rsx.cpp
void markXfMem(uint32_t addr, uint32_t count);
struct ChangedBy {  // what hangs on each register
    uint8_t bp[256], xf[XF_REG_COUNT];
    ChangedBy() : bp(), xf() {
        auto of = [this](uint32_t from, uint32_t to, uint8_t what) { for (; from <= to; from++) bp[from] |= what; };
        of(BP_GENMODE, BP_GENMODE, CH_FP); of(BP_TEV_COLOR_ENV, BP_TEV_COLOR_ENV + 31, CH_FP); of(BP_TREF, BP_TREF + 7, CH_FP);
        of(BP_TEV_KSEL, BP_TEV_KSEL + 7, CH_FP); of(BP_IND_CMD, BP_IND_CMD + 15, CH_FP); of(BP_RAS1_IREF, BP_RAS1_IREF, CH_FP);
        of(BP_ALPHACOMPARE, BP_ALPHACOMPARE, CH_FP | CH_ALPHA); of(BP_FOG0, BP_FOG_COLOR, CH_FOG); of(BP_FOG3, BP_FOG3, CH_FP);
        of(BP_TEV_REG, BP_TEV_REG + 7, CH_TEV); of(BP_IND_MTX, BP_IND_MTX + 8, CH_INDIRECT); of(BP_RAS1_SS0, BP_RAS1_SS1, CH_INDIRECT);
        of(BP_SCISSOR_TL, BP_SCISSOR_BR, CH_VIEW);
        for (uint32_t i = 0; i < XF_REG_COUNT; i++) xf[i] = CH_VP;
        xf[XFR_MATIDX_A] = xf[XFR_MATIDX_B] = 0;
        for (int i = 0; i < 6; i++) xf[XFR_VIEWPORT + i] = CH_VIEW;
        for (int i = 0; i < 7; i++) xf[XFR_PROJ + i] = CH_PROJ;
        for (int i = 0; i < 2; i++) xf[XFR_AMB0 + i] = xf[XFR_MAT0 + i] = 0;
    }
};
}
