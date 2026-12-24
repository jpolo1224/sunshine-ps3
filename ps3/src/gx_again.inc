
// ================================================================== the game's big resets, as one command
// J3DSys::drawInit and ReInitializeGX make some two hundred calls to set the same things, many times a picture. What one
// comes to is found out once: it is run into a buffer of its own from settings that are all zeros and again from all
// ones. A bit that is the same after both is set by it, one that differs is left as it was. From then on only that is
// done, at the game's side to its own copy and at the drawing's to what is really different.
namespace {
struct AgainReg { uint32_t reg, keep, set; };
struct Again {
    void (*fn)(void);
    bool plain;  // it does something this does not know: run as it is
    uint32_t bps, xfs, cps, kregs, restBytes, formats, cullMode;
    uint8_t lineWidth, pointSize;
    bool sentCp[28];
    AgainReg bp[256], xf[XF_REG_COUNT], cp[28], kreg[8];
    alignas(16) uint8_t rest[4096];
};
struct Seen { uint32_t formats; bool bp[256], xf[XF_REG_COUNT], cp[2], kreg[8]; uint32_t bpV[256], xfV[XF_REG_COUNT], cpV[2], kregV[8]; uint32_t restBytes; alignas(16) uint8_t rest[4096]; };
Again* s_agains[4];

bool look(const uint8_t* p, uint32_t n, Seen& s) {
    memset(&s, 0, sizeof s);
    auto keep = [&s](const uint8_t* from, uint32_t bytes) {  // as gx_game.h writes them, to start at a multiple of eight
        if (s.restBytes + bytes + 8 > sizeof s.rest) return false;
        memcpy(s.rest + s.restBytes, from, bytes);
        s.restBytes += (bytes + 7) & ~7u;
        return true;
    };
    auto word = [](const uint8_t* at) { uint32_t v; memcpy(&v, at, 4); return v; };
    for (uint32_t i = 0; i < n;) {
        const uint8_t op = p[i];
        const uint32_t left = n - i;
        if (op == 0x00) { i++; continue; }
        if (op == 0x61 && left >= 5) {
            const uint32_t v = word(p + i + 1), r = v >> 24, d = v & 0xFFFFFF;
            // no copies, tokens, palettes or masks in here
            if (r == BP_MASK || r == BP_COPY_EXEC || r == BP_PE_TOKEN || r == BP_PE_TOKEN_INT || r == BP_DRAWDONE || r == BP_LOADTLUT0 ||
                r == BP_LOADTLUT1 || r == BP_TEXINVALIDATE || r == BP_COPY_DST) return false;
            if (r >= BP_TEV_REG && r < BP_TEV_REG + 8 && (d & 0x800000)) { s.kreg[r & 7] = true; s.kregV[r & 7] = d; }
            else { s.bp[r] = true; s.bpV[r] = d; }
            i += 5;
        } else if (op == 0x08 && left >= 6) {
            const uint8_t r = p[i + 1];
            const uint32_t kind = r & 0xF0;
            // the formats of the vertices go over again before the next drawing
            if (kind == CP_VCD_LO || kind == CP_VCD_HI) s.formats |= 0x100;
            else if (kind == CP_VAT_A || kind == CP_VAT_B || kind == CP_VAT_C) s.formats |= 1u << (r & 7);
            else if (kind == CP_MATIDX_A || kind == CP_MATIDX_B) { const int k = kind == CP_MATIDX_B; s.cp[k] = true; s.cpV[k] = word(p + i + 2); }
            else return false;
            i += 6;
        } else if (op == 0x10 && left >= 5) {
            const uint32_t h = word(p + i + 1), count = (h >> 16) + 1, addr = h & 0xFFFF, bytes = 5 + count * 4;
            if (left < bytes) return false;
            if (addr >= XF_REG_BASE) {
                if (addr + count > XF_REG_BASE + XF_REG_COUNT) return false;
                for (uint32_t k = 0; k < count; k++) { s.xf[addr - XF_REG_BASE + k] = true; s.xfV[addr - XF_REG_BASE + k] = word(p + i + 5 + k * 4); }
            } else {
                uint8_t whole[8 + 64 + 8] = {};
                if (count > 16) return false;
                whole[3] = 0x10;
                memcpy(whole + 4, p + i + 1, 4 + count * 4);
                if (!keep(whole, 8 + count * 4)) return false;
            }
            i += bytes;
        } else if (op == OP_CALL && left >= 17) {
            uint8_t whole[24] = {};
            whole[3] = OP_CALL;
            memcpy(whole + 4, p + i + 1, 16);
            if (!keep(whole, 24)) return false;
            i += 17;
        } else return false;
    }
    return true;
}
bool put(AgainReg* list, uint32_t& n, uint32_t reg, uint32_t a, uint32_t b, uint32_t all) {
    const uint32_t keep = (a ^ b) & all;
    if (a & keep) return false;  // turned over: neither set nor left
    list[n++] = AgainReg{reg, keep, a & ~keep};
    return true;
}
uint32_t* cpWords(State& s) { return &s.cpMatA; }  // cpMatA to cpVatC, one after the other

bool findOut(Again& a) {
    static State before, after[2];
    static Seen seen[2];
    static uint8_t buffer[16u << 10] __attribute__((aligned(16)));
    static_assert(offsetof(State, cpVatC) + sizeof(before.cpVatC) - offsetof(State, cpMatA) == 28 * 4, "one after the other");
    before = gGame;
    const uint32_t formats = g_formats;
    uint32_t dirty[2];
    bool good = true;
    for (int pass = 0; pass < 2; pass++) {
        const uint32_t fill = pass ? ~0u : 0;
        gGame = before;
        for (uint32_t& v : gGame.bp) v = fill & 0xFFFFFF;
        for (uint32_t& v : gGame.xfReg) v = fill;
        for (int i = 0; i < 28; i++) cpWords(gGame)[i] = fill;
        gGame.bpMask = 0xFFFFFF;
        gGame.cullMode = fill; gGame.lineWidth = gGame.pointSize = uint8_t(fill);
        g_formats = 0;
        captureBegin(buffer, sizeof buffer);
        a.fn();
        const uint32_t n = captureEnd();
        dirty[pass] = g_formats;
        after[pass] = gGame;
        good = good && n < sizeof buffer && look(buffer, n, seen[pass]);
    }
    gGame = before;
    g_formats = formats;
    if (!good || dirty[0] != dirty[1] || seen[0].restBytes != seen[1].restBytes || memcmp(seen[0].rest, seen[1].rest, seen[0].restBytes)) return false;
    for (const State& s : after)
        if (s.bpMask != 0xFFFFFF || memcmp(s.projection, before.projection, sizeof s.projection) || memcmp(s.viewport, before.viewport, sizeof s.viewport) ||
            memcmp(s.scissor, before.scissor, sizeof s.scissor)) return false;
    // both have to say what the culling and sizes are
    if (after[0].cullMode != after[1].cullMode) return false;
    a.cullMode = after[0].cullMode;
    a.lineWidth = after[0].lineWidth; a.pointSize = after[0].pointSize;
    if (after[0].lineWidth != after[1].lineWidth || after[0].pointSize != after[1].pointSize) a.lineWidth = a.pointSize = 0;  // left alone
    if (seen[0].formats != seen[1].formats) return false;
    a.formats = dirty[0] | seen[0].formats;
    for (uint32_t r = 0; r < 256; r++) {
        if (seen[0].bp[r] != seen[1].bp[r]) return false;
        if (seen[0].bp[r] && !put(a.bp, a.bps, r, seen[0].bpV[r], seen[1].bpV[r], 0xFFFFFF)) return false;
    }
    for (uint32_t r = 0; r < XF_REG_COUNT; r++) {
        if (seen[0].xf[r] != seen[1].xf[r]) return false;
        if (seen[0].xf[r] && !put(a.xf, a.xfs, r, seen[0].xfV[r], seen[1].xfV[r], ~0u)) return false;
    }
    for (uint32_t r = 0; r < 8; r++) {
        if (seen[0].kreg[r] != seen[1].kreg[r] || seen[0].kregV[r] != seen[1].kregV[r]) return false;
        if (seen[0].kreg[r]) a.kreg[a.kregs++] = AgainReg{r, 0, seen[0].kregV[r]};
    }
    for (uint32_t r = 0; r < 28; r++) {
        const uint32_t x = cpWords(after[0])[r], y = cpWords(after[1])[r];
        if (x == 0 && y == ~0u) continue;
        a.sentCp[a.cps] = r < 2 && seen[0].cp[r];
        if (!put(a.cp, a.cps, r, x, y, ~0u)) return false;
    }
    a.restBytes = seen[0].restBytes;
    memcpy(a.rest, seen[0].rest, a.restBytes);
    return true;
}
void drawAgain(uint32_t which, uint32_t, uint32_t) {
    const Again& a = *reinterpret_cast<const Again*>(uintptr_t(which));
    for (uint32_t i = 0; i < a.bps; i++) {
        const AgainReg& r = a.bp[i];
        const uint32_t was = g.bp[r.reg], v = (was & r.keep) | r.set;
        if (v != was) writeBP(r.reg << 24 | v);
    }
    for (uint32_t i = 0; i < a.kregs; i++)
        if (g.kreg[a.kreg[i].reg] != a.kreg[i].set) writeBP((BP_TEV_REG + a.kreg[i].reg) << 24 | a.kreg[i].set);
    for (uint32_t i = 0; i < a.xfs; i++) {
        const AgainReg& r = a.xf[i];
        const uint32_t was = g.xfReg[r.reg], v = (was & r.keep) | r.set;
        if (v != was) writeXF(uint16_t(XF_REG_BASE + r.reg), 1, &v);
    }
    for (uint32_t i = 0; i < a.cps; i++)
        if (a.sentCp[i]) { uint32_t& w = cpWords(g)[a.cp[i].reg]; w = (w & a.cp[i].keep) | a.cp[i].set; }
    if (a.restBytes) runCommands(a.rest, a.restBytes);
}
}
extern "C" void port_log(const char* fmt, ...);
extern "C" void port_gx_again(void (*fn)(void)) {
    if (s_recording || getPipeRedirect() || onDrawing()) { fn(); return; }  // from the drawing's own thread: as it is
    Again* a = nullptr;
    for (Again*& p : s_agains) {
        if (!p) {
            p = new Again();
            p->fn = fn;
            p->plain = !findOut(*p);
            port_log("[gx] a reset of %u + %u + %u settings, %u bytes besides: %s\n", unsigned(p->bps), unsigned(p->xfs), unsigned(p->cps),
                     unsigned(p->restBytes), p->plain ? "run as it is" : "one command from now on");
        }
        if (p->fn == fn) { a = p; break; }
    }
    if (!a || a->plain) { fn(); return; }
    State& s = gGame;
    for (uint32_t i = 0; i < a->bps; i++) { uint32_t& w = s.bp[a->bp[i].reg]; w = (w & a->bp[i].keep) | a->bp[i].set; }
    for (uint32_t i = 0; i < a->xfs; i++) { uint32_t& w = s.xfReg[a->xf[i].reg]; w = (w & a->xf[i].keep) | a->xf[i].set; }
    for (uint32_t i = 0; i < a->cps; i++) { uint32_t& w = cpWords(s)[a->cp[i].reg]; w = (w & a->cp[i].keep) | a->cp[i].set; }
    for (uint32_t i = 0; i < a->kregs; i++) s.kreg[a->kreg[i].reg] = a->kreg[i].set;
    s.cullMode = a->cullMode;
    if (a->lineWidth) { s.lineWidth = a->lineWidth; s.pointSize = a->pointSize; }
    g_formats |= a->formats;
    drawingCall(drawAgain, uint32_t(uintptr_t(a)));
}
// The numbers of a shape's matrices, for the vertices and for the lights: as written by hand, the game's side does not note them
extern "C" int port_gx_matrices(uint32_t a, uint32_t b) {
    if (s_recording || getPipeRedirect()) return 0;
    uint64_t* const p = reinterpret_cast<uint64_t*>(gameNext(32));
    p[0] = uint64_t(0x0800u | CP_MATIDX_A) << 32 | a;
    p[1] = uint64_t(0x0800u | CP_MATIDX_B) << 32 | b;
    p[2] = uint64_t(0x10) << 32 | 1u << 16 | (XF_REG_BASE + XFR_MATIDX_A);
    p[3] = uint64_t(a) << 32 | b;
    return 1;
}
