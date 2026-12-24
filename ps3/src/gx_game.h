// The game's side of its graphics commands: one written down is one or two stores. With gx_internal.h and gx_pc.h.
#pragma once
#include "gx_thread.h"
namespace gx {
void gameRoom();     // makes room, and starts at a multiple of eight again
void gameFormats();  // sends the vertex formats that were set
extern uint32_t g_formats;  // which ones: a bit for each, 0x100 for the descriptor
static inline uint8_t* gameNext(uint32_t bytes) {  // a multiple of eight, 72 at most
    if (__builtin_expect((GXPC_Pipe.len >= GXPC_Pipe.most) | (GXPC_Pipe.len & 7), 0)) gameRoom();
    uint8_t* const p = GXPC_Pipe.buf + GXPC_Pipe.len;
    GXPC_Pipe.len += bytes;
    return p;
}
static inline void gameBP(uint32_t value) {
    *reinterpret_cast<uint64_t*>(gameNext(8)) = uint64_t(0x61) << 32 | value;
    State& s = gGame;
    const uint32_t reg = value >> 24, mask = s.bpMask;
    uint32_t data = value & 0xFFFFFF;
    if (__builtin_expect(reg == BP_MASK, 0)) { s.bpMask = data; return; }
    if (__builtin_expect(mask != 0xFFFFFF, 0)) { data = (s.bp[reg] & ~mask) | (data & mask); s.bpMask = 0xFFFFFF; }
    if (__builtin_expect(reg - BP_TEV_REG < 8u && (data & 0x800000), 0)) { s.kreg[reg & 7] = data; return; }
    s.bp[reg] = data;
}
static inline void gameCP(uint8_t reg, uint32_t value) {
    *reinterpret_cast<uint64_t*>(gameNext(8)) = uint64_t(0x0800u | reg) << 32 | value;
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
static inline void gameXF(uint16_t addr, uint32_t count, const uint32_t* words) {
    uint32_t* const p = reinterpret_cast<uint32_t*>(gameNext(8 + ((count * 4 + 7) & ~7u)));
    *reinterpret_cast<uint64_t*>(p) = uint64_t(0x10) << 32 | (count - 1) << 16 | addr;
    for (uint32_t i = 0; i < count; i++) p[2 + i] = words[i];
    if (count & 1) p[2 + count] = 0;
    if (addr >= XF_REG_BASE)
        for (uint32_t i = 0; i < count && addr + i < XF_REG_BASE + XF_REG_COUNT; i++) gGame.xfReg[addr + i - XF_REG_BASE] = words[i];
}
}
