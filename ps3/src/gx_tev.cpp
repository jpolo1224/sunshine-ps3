#include "gx_tev.h"
#include "fp_tidy.h"
#include <math.h>
#include <string.h>

namespace gxps3 {

// ================================================================= vertex programs
const float kVpK[4] = {0.0f, 1.0f, 1.0e-20f, 0.0f};

namespace {
enum { V_MOV = 1, V_MUL, V_ADD, V_MAD, V_DP3, V_DP4 = 7, V_MIN = 9, V_MAX, V_SLT, V_SGE, V_ARL };
enum { S_RCP = 2, S_RSQ = 4 };
enum { T = 1, IN = 2, C = 3 };
enum { MX = 8, MY = 4, MZ = 2, MW = 1, MXYZ = 14, MALL = 15 };
enum { O_POS = 0, O_COL0 = 1, O_COL1 = 2, O_TC0 = 7 };

constexpr uint8_t sw(int x, int y, int z, int w) { return uint8_t(x << 6 | y << 4 | z << 2 | w); }
constexpr uint8_t ID = sw(0, 1, 2, 3);
constexpr uint8_t all(int c) { return sw(c, c, c, c); }

struct VSrc {
    uint8_t type, swz;
    uint16_t index;
    bool neg;
    int8_t rel;  // address register component 0..7 (a0.xyzw, a1.xyzw), -1 none
};
VSrc t(int i, uint8_t s = ID) { return VSrc{T, s, uint16_t(i), false, -1}; }
VSrc in(int i, uint8_t s = ID) { return VSrc{IN, s, uint16_t(i), false, -1}; }
VSrc c(int i, uint8_t s = ID, int rel = -1) { return VSrc{C, s, uint16_t(i), false, int8_t(rel)}; }
VSrc neg(VSrc s) { s.neg = !s.neg; return s; }

struct Vp {
    VpCode& o;
    static uint32_t bits(const VSrc& s) {
        return s.type | (s.type == T ? uint32_t(s.index) << 2 : 0) | uint32_t(s.swz & 3) << 8 | uint32_t(s.swz >> 2 & 3) << 10 |
               uint32_t(s.swz >> 4 & 3) << 12 | uint32_t(s.swz >> 6 & 3) << 14 | uint32_t(s.neg) << 16;
    }
    void emit(int vec, int sca, int temp, int out, int mask, VSrc a, VSrc b, VSrc d) {
        const VSrc s[3] = {a, b, d};
        uint32_t input = 0, constant = 0, rel = 0, swz = 0, a1 = 0;
        for (const VSrc& x : s) {
            if (x.type == IN && x.index) input = x.index;
            if (x.type == C) {
                constant = x.index;
                if (x.rel >= 0) { rel = 1; swz = uint32_t(x.rel & 3); a1 = uint32_t(x.rel >> 2); }
            }
        }
        const uint32_t s0 = bits(a), s1 = bits(b), s2 = bits(d);
        const uint32_t w[4] = {
            swz | 3u << 2 | 2u << 4 | 1u << 6 | 7u << 10 | uint32_t(vec && out < 0 ? temp : 0x3F) << 15 | a1 << 24 |
                uint32_t(vec && out >= 0) << 30,
            s0 >> 9 | input << 8 | constant << 12 | uint32_t(vec) << 22 | uint32_t(sca) << 27,
            s2 >> 11 | s1 << 6 | (s0 & 0x1FF) << 23,
            rel << 1 | uint32_t(out >= 0 ? out : 0x1F) << 2 | uint32_t(sca ? temp : 0x3F) << 7 | uint32_t(mask) << (sca ? 17 : 13) |
                (s2 & 0x7FF) << 21};
        o.words.insert(o.words.end(), w, w + 4);
    }
    static VSrc none() { return in(0); }
    void mov(int d, int m, VSrc a) { emit(V_MOV, 0, d, -1, m, a, none(), none()); }
    void op(int f, int d, int m, VSrc a, VSrc b) { emit(f, 0, d, -1, m, a, b, none()); }
    void add(int d, int m, VSrc a, VSrc b) { emit(V_ADD, 0, d, -1, m, a, none(), b); }
    void mad(int d, int m, VSrc a, VSrc b, VSrc e) { emit(V_MAD, 0, d, -1, m, a, b, e); }
    void sca(int f, int d, int m, VSrc a) { emit(0, f, d, -1, m, none(), none(), a); }
    void arl(int reg, int m, VSrc a) { emit(V_ARL, 0, reg, -1, m, a, none(), none()); }
    void out(int f, int d, int m, VSrc a, VSrc b) { emit(f, 0, 0, d, m, a, b, none()); }
    // d.xyz = normalised d, its length squared left in d.w and one over the length in `inv`.x
    void normalise(int d, int inv) {
        op(V_DP3, d, MW, t(d), t(d));
        op(V_MAX, d, MW, t(d, all(3)), c(VC_K, all(2)));
        sca(S_RSQ, inv, MX, t(d, all(3)));
        op(V_MUL, d, MXYZ, t(d), t(inv, all(0)));
    }
};

enum { R_VPOS = 0, R_N, R_SV, R_L, R_AT, R_SUM, R_X, R_COL0, R_COL1, R_TC0 /* .. +7 */ };

// One light, added to R_SUM
void light(Vp& v, uint32_t ctrl, int mask, int l) {
    const int base = VC_LIGHT + l * 5;
    const uint32_t diff = (ctrl >> 7) & 3;
    const bool attn = (ctrl >> 9) & 1, spot = (ctrl >> 10) & 1;
    if (attn && !spot) {
        v.mov(R_L, MXYZ, c(base + 3));
        v.normalise(R_L, R_X);
    } else {
        v.add(R_L, MXYZ, c(base + 3), neg(t(R_VPOS)));
        v.normalise(R_L, R_X);  // R_L.w: distance squared, R_X.x: 1 / distance
    }
    if (attn) {
        if (spot) {
            v.op(V_DP3, R_AT, MY, t(R_L), c(base + 4));
            v.op(V_MAX, R_AT, MY, t(R_AT, all(1)), c(VC_K, all(0)));
        } else {
            v.op(V_DP3, R_AT, MY, t(R_N), c(base + 4));
            v.op(V_MAX, R_AT, MY, t(R_AT, all(1)), c(VC_K, all(0)));
            v.op(V_DP3, R_AT, MW, t(R_N), t(R_L));
            v.op(V_SLT, R_AT, MW, c(VC_K, all(0)), t(R_AT, all(3)));
            v.op(V_MUL, R_AT, MY, t(R_AT, all(1)), t(R_AT, all(3)));
        }
        v.mov(R_AT, MX, c(VC_K, all(1)));
        v.op(V_MUL, R_AT, MZ, t(R_AT, all(1)), t(R_AT, all(1)));
        if (spot) {  // 1, distance, distance squared
            v.mov(R_X, MZ, t(R_L, all(3)));
            v.op(V_MUL, R_X, MY, t(R_L, all(3)), t(R_X, all(0)));
            v.mov(R_X, MX, c(VC_K, all(1)));
            v.op(V_DP3, R_X, MX, t(R_X), c(base + 2));
        } else {
            v.op(V_DP3, R_X, MX, t(R_AT), c(base + 2));
        }
        v.op(V_DP3, R_AT, MX, t(R_AT), c(base + 1));
        v.op(V_MAX, R_AT, MX, t(R_AT, all(0)), c(VC_K, all(0)));
        v.op(V_MAX, R_X, MX, t(R_X, all(0)), c(VC_K, all(2)));
        v.sca(S_RCP, R_X, MX, t(R_X, all(0)));
        v.op(V_MUL, R_AT, MX, t(R_AT, all(0)), t(R_X, all(0)));
    }
    if (diff) {
        v.op(V_DP3, R_X, MY, t(R_N), t(R_L));
        if (diff != 1) v.op(V_MAX, R_X, MY, t(R_X, all(1)), c(VC_K, all(0)));
        if (attn) v.op(V_MUL, R_AT, MX, t(R_AT, all(0)), t(R_X, all(1)));
        else v.mov(R_AT, MX, t(R_X, all(1)));
    }
    if (attn || diff) v.mad(R_SUM, mask, t(R_AT, all(0)), c(base), t(R_SUM));
    else v.add(R_SUM, mask, t(R_SUM), c(base));
}
const uint32_t F_NRM = 1, F_NBT = 2, F_CLR0 = 4, F_TEX0 = 16, F_MTX = 1u << 12;
}  // namespace

bool buildVp(const VpKey& k, VpCode& o) {
    o = VpCode();
    Vp v{o};
    const bool perVertex = (k.fmt & F_MTX) != 0;
    bool lit = false, texMtx = false;
    for (uint32_t ch = 0; ch < k.numChans && ch < 2; ch++) lit |= ((k.chan[ch] | k.chan[2 + ch]) & 2) != 0;
    for (uint32_t i = 0; i < k.numTexGens; i++) texMtx |= ((k.texgen[i] >> 4) & 7) == 0;
    if (perVertex) {
        v.arl(0, texMtx ? MALL : MX, in(VA_MTXA));
        if (texMtx && k.numTexGens > 3) v.arl(1, MALL, in(VA_MTXB));
    }
    o.inputs |= 1u << VA_POS;
    if (perVertex) o.inputs |= 1u << VA_MTXA | 1u << VA_MTXB;

    v.mov(R_SV, MALL, in(VA_POS));  // the only instructions that read attribute 0 do nothing else with attributes
    for (int r = 0; r < 3; r++) v.op(V_DP4, R_VPOS, MX >> r, t(R_SV), perVertex ? c(VC_MTX + r, ID, 0) : c(VC_DRAWPOS + r));
    v.mov(R_VPOS, MW, c(VC_K, all(1)));
    for (int r = 0; r < 4; r++) v.out(V_DP4, O_POS, MX >> r, t(R_VPOS), c(VC_PROJ + r));
    if (lit) {
        if (k.fmt & F_NRM) { v.mov(R_X, MXYZ, in(VA_NRM)); o.inputs |= 1u << VA_NRM; }
        else v.mov(R_X, MXYZ, c(VC_K, sw(0, 0, 1, 1)));
        for (int r = 0; r < 3; r++) v.op(V_DP3, R_N, MX >> r, t(R_X), perVertex ? c(VC_NRM + r, ID, 0) : c(VC_DRAWNRM + r));
        v.normalise(R_N, R_X);
    }

    // the two colours; what a vertex does not have is white
    auto vertexColour = [&](int i) {
        if (!(k.fmt & (F_CLR0 << i))) return c(VC_K, all(1));
        o.inputs |= 1u << (VA_CLR0 + i);
        return in(VA_CLR0 + i);
    };
    for (uint32_t ch = 0; ch < 2; ch++) {
        const int col = R_COL0 + int(ch);
        if (ch >= k.numChans) { v.mov(col, MALL, c(VC_K, all(0))); continue; }
        const uint32_t cc = k.chan[ch], ac = k.chan[2 + ch];
        const int parts = cc == ac ? 1 : 2;
        for (int part = 0; part < parts; part++) {
            const uint32_t ctrl = part ? ac : cc;
            const int mask = parts == 1 ? MALL : part ? MW : MXYZ;
            const VSrc mat = (ctrl & 1) ? vertexColour(int(ch)) : c(VC_MAT + int(ch));
            if (!(ctrl & 2)) { v.mov(col, mask, mat); continue; }
            v.mov(R_SUM, mask, (ctrl & 64) ? vertexColour(int(ch)) : c(VC_AMB + int(ch)));
            const uint32_t lights = ((ctrl >> 2) & 15) | ((ctrl >> 11) & 15) << 4;
            for (int l = 0; l < 8; l++) if (lights & (1u << l)) light(v, ctrl, mask, l);
            v.op(V_MAX, R_SUM, mask, t(R_SUM), c(VC_K, all(0)));
            v.op(V_MIN, R_SUM, mask, t(R_SUM), c(VC_K, all(1)));
            v.op(V_MUL, col, mask, t(R_SUM), mat);
        }
    }
    v.out(V_MOV, O_COL0, MALL, t(R_COL0), v.none());
    v.out(V_MOV, O_COL1, MALL, t(R_COL1), v.none());
    o.outputs = 3;

    // texture coordinates: x, y, and what they are divided by in w
    for (uint32_t i = 0; i < k.numTexGens; i++) {
        const uint32_t tg = k.texgen[i];
        const uint32_t proj = (tg >> 1) & 1, form = (tg >> 2) & 1, type = (tg >> 4) & 7, row = (tg >> 7) & 31, emb = (tg >> 12) & 7;
        const int tc = R_TC0 + int(i);
        if (type == 0) {
            VSrc s = c(VC_K, all(1));
            if (row == 0) { v.mov(R_SV, MALL, in(VA_POS)); s = t(R_SV); }
            else if (row == 1) { if (k.fmt & F_NRM) { s = in(VA_NRM); o.inputs |= 1u << VA_NRM; } else s = c(VC_K, sw(0, 0, 1, 1)); }
            else if (row == 2) s = vertexColour(0);
            else if (row == 3 || row == 4) {
                if ((k.fmt & (F_NRM | F_NBT)) == (F_NRM | F_NBT)) { s = in(row == 3 ? VA_BIN : VA_TAN); o.inputs |= 1u << s.index; }
                else s = c(VC_K, sw(0, 0, 0, 1));
            } else {
                const uint32_t n = (row - 5) & 7;
                if (k.fmt & (F_TEX0 << n)) { s = in(VA_TEX0 + int(n), sw(0, 1, 3, 3)); o.inputs |= 1u << s.index; }
                else s = c(VC_K, sw(0, 0, 1, 1));
            }
            if (form == 0 && row < 5) {  // z and w are 1
                v.mov(R_SV, MALL, s);
                v.mov(R_SV, MZ | MW, c(VC_K, all(1)));
                s = t(R_SV);
            }
            if (s.type == C) { v.mov(R_SV, MALL, s); s = t(R_SV); }
            int a = int(i) + 1;  // a0.y .. a1.w
            if (i == 7 && perVertex) { v.arl(1, MX, c(VC_IDX + 2)); a = 4; }
            auto row = [&](int r) { return perVertex ? c(VC_MTX + r, ID, a) : c(VC_DRAWTEX + int(i) * 3 + r); };
            v.op(V_DP4, tc, MX, s, row(0));
            v.op(V_DP4, tc, MY, s, row(1));
            if (proj) v.op(V_DP4, tc, MZ, s, row(2));
            else v.mov(tc, MZ, c(VC_K, all(1)));
            if (k.post[i] != kNoPost) {
                const int p = VC_POST + int(k.post[i] & 63);
                if (k.post[i] & 0x100) v.normalise(tc, R_X);
                v.mov(R_SV, MXYZ, t(tc));
                v.mov(R_SV, MW, c(VC_K, all(1)));
                for (int r = 0; r < 3; r++) v.op(V_DP4, tc, MX >> r, t(R_SV), c(p + r));
            }
        } else if (type == 1) {
            v.mov(tc, MXYZ, emb < i ? t(R_TC0 + int(emb)) : c(VC_K, sw(0, 0, 1, 1)));
        } else {
            v.mov(tc, MXYZ, t(type == 3 ? R_COL1 : R_COL0));
            v.mov(tc, MZ, c(VC_K, all(1)));
        }
        if (k.scaled & (1u << i)) v.out(V_MUL, O_TC0 + int(i), MALL, t(tc, sw(0, 1, 2, 2)), c(VC_SCALE + int(i)));
        else v.out(V_MOV, O_TC0 + int(i), MALL, t(tc, sw(0, 1, 2, 2)), v.none());
        o.outputs |= 1u << (14 + i);
    }
    o.words.back() |= 1;
    return o.words.size() <= 512 * 4;
}

void buildBlitVp(VpCode& o) {
    o = VpCode();
    Vp v{o};
    v.out(V_MOV, O_POS, MALL, in(VA_POS), v.none());
    v.out(V_MOV, O_TC0, MALL, in(VA_TEX0), v.none());
    o.inputs = 1u << VA_POS | 1u << VA_TEX0;
    o.outputs = 1u << 14;
    o.words.back() |= 1;
}

// ================================================================= fragment programs
namespace {
enum { MOV = 1, MUL, ADD, MAD, DP3, DP4, MIN = 8, MAX, SLT, SGE, SLE, SGT, SNE, SEQ, FRC, FLR, KIL, TEX = 0x17, TXP, RCP = 0x1A, EX2 = 0x1C, LG2 };
enum { FT, FI, FK };
enum { X = 1, Y = 2, Z = 4, W = 8, XY = 3, XYZ = 7, XYZW = 15 };
enum { I_WPOS = 0, I_COL0 = 1, I_TC0 = 4 };
enum { R_OUT = 0, R_REG = 1 /* previous, 0, 1, 2 */, R_TEX = 5, R_A, R_B, R_S0, R_S1, R_IND /* .. +3 */ = 10, R_PREV = 14, R_BUMP, R_UV, R_WA, R_WB, R_WC, R_COND };
const float STEP = 1.0f / 255.0f, HALF = 0.5f / 255.0f;

struct Src {
    uint8_t type = FK, index = 0, swz = 0xE4;
    bool neg = false, abs = false, wide = false;
    int16_t id = -1;       // a changing number (FC_), or -1 and the value in v
    float v[4] = {0, 0, 0, 0};
    bool is(float x) const {
        if (type != FK || id >= 0) return false;
        for (int i = 0; i < 3; i++) if (v[(swz >> (2 * i)) & 3] != x) return false;
        return true;
    }
    bool sameNumbers(const Src& o) const { return id == o.id && (id >= 0 || !memcmp(v, o.v, sizeof v)); }
    bool same(const Src& o) const {
        return type == o.type && index == o.index && swz == o.swz && neg == o.neg && abs == o.abs && (type != FK || sameNumbers(o));
    }
};
Src reg(int i) { Src s; s.type = FT; s.index = uint8_t(i); return s; }
Src fin(int i) { Src s; s.type = FI; s.index = uint8_t(i); return s; }
Src k4(float a, float b, float c, float d) { Src s; s.v[0] = a; s.v[1] = b; s.v[2] = c; s.v[3] = d; return s; }
Src k(float a) { return k4(a, a, a, a); }
Src num(int id) { Src s; s.id = int16_t(id); return s; }
Src neg(Src s) { s.neg = !s.neg; return s; }
Src mag(Src s) { s.abs = true; s.neg = false; return s; }
Src swz(Src s, int a, int b, int c, int d) {
    const int n[4] = {a, b, c, d};
    uint8_t o = 0;
    for (int i = 0; i < 4; i++) o |= uint8_t(((s.swz >> (2 * n[i])) & 3) << (2 * i));
    s.swz = o;
    return s;
}
Src one(Src s, int c) { return swz(s, c, c, c, c); }

struct Fp {
    FpCode& o;
    size_t last = 0;
    void emit(int op, int d, int m, const Src* s, int n, int tex = 0, bool sat = false, int scale = 0, bool cc = false, bool killLe = false) {
        Src v[3];
        for (Src& x : v) { x = reg(0); }
        for (int i = 0; i < n; i++) v[i] = s[i];
        // one constant and one input to an instruction: the others go through a register first
        int spare = R_S0;
        for (int kind = FI; kind <= FK; kind++) {
            int first = -1;
            for (int i = 0; i < n; i++) {
                if (v[i].type != kind) continue;
                if (first < 0) { first = i; continue; }
                if (kind == FI ? v[i].index == v[first].index : v[i].sameNumbers(v[first])) continue;
                Src from = v[i];
                from.neg = from.abs = false;
                emit(MOV, spare, XYZW, &from, 1);
                const bool ng = v[i].neg, ab = v[i].abs;
                v[i] = reg(spare++);
                v[i].neg = ng; v[i].abs = ab;
            }
        }
        const Src* constant = nullptr;
        uint32_t input = 0;
        for (int i = 0; i < n; i++) {
            if (v[i].type == FK) constant = &v[i];
            if (v[i].type == FI) input = v[i].index;
            if (v[i].type == FT && v[i].index >= o.regs) o.regs = v[i].index + 1u;
        }
        if (d >= int(o.regs)) o.regs = uint32_t(d) + 1;
        auto bits = [](const Src& x) {
            return uint32_t(x.type) | uint32_t(x.type == FT ? x.index : 0) << 2 | uint32_t(x.swz) << 9 | uint32_t(x.neg) << 17;
        };
        uint32_t w[8] = {
            uint32_t(d < 0 ? 0 : d) << 1 | uint32_t(cc) << 8 | uint32_t(m) << 9 | input << 13 | uint32_t(tex) << 17 | uint32_t(op) << 24 |
                uint32_t(d < 0) << 30 | uint32_t(sat) << 31,
            bits(v[0]) | (killLe ? 3u : 7u) << 18 | 0xE4u << 21 | uint32_t(v[0].abs) << 29,
            bits(v[1]) | uint32_t(v[1].abs) << 18 | uint32_t(scale) << 28,
            bits(v[2]) | uint32_t(v[2].abs) << 18, 0, 0, 0, 0};
        last = o.words.size();
        if (constant) {
            if (constant->id >= 0) {
                o.patches.push_back(FpPatch{uint16_t(last + 4), uint16_t(constant->id)});
                o.used |= 1u << constant->id;
            } else memcpy(&w[4], constant->v, 16);
        }
        for (int i = 0; i < (constant ? 8 : 4); i++) o.words.push_back(halves(w[i]));
    }
    void op1(int op, int d, int m, Src a, bool sat = false, int scale = 0) { emit(op, d, m, &a, 1, 0, sat, scale); }
    void op2(int op, int d, int m, Src a, Src b, bool sat = false, int scale = 0) { Src s[2] = {a, b}; emit(op, d, m, s, 2, 0, sat, scale); }
    void mad(int d, int m, Src a, Src b, Src c, bool sat = false, int scale = 0) { Src s[3] = {a, b, c}; emit(MAD, d, m, s, 3, 0, sat, scale); }
    void tex(int d, int unit, Src uv, bool divide = false) { emit(divide ? TXP : TEX, d, XYZW, &uv, 1, unit); }
    void end() {
        o.words[last] |= halves(1);
        static_assert(sizeof(FpPatch) == sizeof(FpNumber), "the same two halves");
        const uint64_t within = 15ull << FC_KONST | 1ull << FC_FOGCOLOR;
        int numbers = int(o.patches.size()), regs = int(o.regs);
        const size_t had = o.patches.size();
        o.patches.resize(o.words.size() / 8 + 1);
        const int left = fp_tidy(o.words.data(), int(o.words.size()), reinterpret_cast<FpNumber*>(o.patches.data()), &numbers, within, &regs);
        if (left) { o.words.resize(size_t(left)); o.patches.resize(size_t(numbers)); o.regs = uint32_t(regs); }
        else { o.patches.resize(had); o.regs = (o.regs + 1) & ~1u; }
    }
};

struct Tev {
    Fp& f;
    const FpKey& key;
    bool written[4][2] = {}, wide[4][2] = {};
    Src texel = k(1.0f);

    // a value outside 0..255 is cut to its low 8 bits where it goes into a, b or c
    Src low8(Src s, int r, int m) {
        if (!s.wide) return s;
        const Src c = k4(255.0f, 0.5f, 1.0f / 256.0f, STEP);
        f.mad(r, m, s, one(c, 0), one(c, 1));
        f.op1(FLR, r, m, reg(r));
        f.op2(MUL, r, m, reg(r), one(c, 2));
        f.op1(FRC, r, m, reg(r));
        f.op2(MUL, r, m, reg(r), k(256.0f * STEP));
        return reg(r);
    }
    Src part(int i, int alpha) {
        Src s = written[i][alpha] ? reg(R_REG + i) : num(FC_TEV + i);
        if (alpha) s = one(s, 3);
        s.wide = wide[i][alpha];
        return s;
    }
    static Src swapped(Src s, uint32_t t) { return swz(s, t & 3, (t >> 2) & 3, (t >> 4) & 3, (t >> 6) & 3); }
    static Src konst(uint32_t sel, bool alpha) {
        static const int fixed[8] = {255, 223, 191, 159, 127, 95, 63, 31};
        if (sel < 8) return k(float(fixed[sel]) / 255.0f);
        if (!alpha && sel >= 12 && sel < 16) return num(FC_KONST + int(sel) - 12);
        if (sel >= 16) return one(num(FC_KONST + int(sel & 3)), int(sel - 16) >> 2);
        return k(1.0f);
    }
    // whether a > b or a == b, as 1 or 0, in register r
    void compare(uint32_t mode, Src a, Src b, int r, int mask) {
        const bool eq = mode & 1;
        float half = HALF;
        if (mode >= 2 && mode < 6) {
            const Src c = k4(255.0f, 0.5f, 0, 0);
            f.mad(R_A, XYZ, a, one(c, 0), one(c, 1));
            f.mad(R_B, XYZ, b, one(c, 0), one(c, 1));
            f.op1(FLR, R_A, XYZ, reg(R_A));
            f.op1(FLR, R_B, XYZ, reg(R_B));
            f.op2(ADD, R_A, XYZ, reg(R_A), neg(reg(R_B)));
            f.op2(DP3, r, mask, reg(R_A), k4(1.0f, 256.0f, mode >= 4 ? 65536.0f : 0.0f, 0));
            half = 0.5f;
        } else {
            f.op2(ADD, r, mask, mode < 2 ? one(a, 0) : a, neg(mode < 2 ? one(b, 0) : b));
        }
        if (eq) f.op2(SLT, r, mask, mag(reg(r)), k(half));
        else f.op2(SGT, r, mask, reg(r), k(half));
    }
    // An unclamped result still stops at -1024 and 1023.
    void hold(int r, int mask) {
        f.op2(MIN, r, mask, reg(r), k(1023.0f * STEP));
        f.op2(MAX, r, mask, reg(r), k(-1024.0f * STEP));
    }
    // d +- lerp(a, b, c) + bias, scaled
    void combine(int dst, int alpha, int mask, Src a, Src b, Src c, Src d, uint32_t bias, bool minus, uint32_t scale, bool clamp) {
        static const int kScale[4] = {0, 1, 2, 5};
        const int sc = kScale[scale];
        Src p, q, add;          // p * q + add
        bool product = false, sum = true;
        if (c.is(0) || a.same(b)) add = a;
        else if (c.is(1)) add = b;
        else if (b.is(0)) { product = true; p = neg(a); q = c; add = a; }
        else if (a.is(0)) { product = true; p = b; q = c; }
        else {
            f.op2(ADD, R_A, mask, b, neg(a));
            product = true; p = reg(R_A); q = c; add = a;
        }
        sum = !add.is(0);
        const bool base = !d.is(0);
        const float bv = bias == 1 ? 128.0f / 255.0f : bias == 2 ? -128.0f / 255.0f : 0.0f;
        const bool known = !base && !bias && (scale == 0 || scale == 3) && !minus;  // stays in 0..255
        bool inRange = known;
        if (product && sum && (base || bias || minus)) {  // three terms: the lerp first
            f.mad(R_B, mask, p, q, add);
            product = false;
            add = reg(R_B);
        }
        if (minus) { if (product) p = neg(p); else if (sum) add = neg(add); }
        if (product) {
            const Src e = sum ? add : base ? d : k(bv);
            const bool more = !sum && base && bias;
            if (more) {
                f.mad(R_B, mask, p, q, d);
                f.op2(ADD, dst, mask, reg(R_B), k(bv), clamp, sc);
            } else if (e.is(0)) f.op2(MUL, dst, mask, p, q, clamp, sc);
            else f.mad(dst, mask, p, q, e, clamp, sc);
        } else {
            if (!sum && !base) f.op1(MOV, dst, mask, k(bv), clamp, sc);
            else if (sum && base) {
                if (bias) { f.op2(ADD, R_B, mask, d, add); f.op2(ADD, dst, mask, reg(R_B), k(bv), clamp, sc); }
                else f.op2(ADD, dst, mask, d, add, clamp, sc);
            } else {
                const Src s = sum ? add : d;
                if (bias) f.op2(ADD, dst, mask, s, k(bv), clamp, sc);
                else {
                    f.op1(MOV, dst, mask, s, clamp, sc);
                    inRange = !minus && !s.wide && (scale == 0 || scale == 3);
                }
            }
        }
        written[dst - R_REG][alpha] = true;
        wide[dst - R_REG][alpha] = !clamp && !inRange;
        if (!clamp && !inRange && (d.wide || scale == 1 || scale == 2)) hold(dst, mask);
    }
    Src colourArg(uint32_t i, Src ras, Src kst) {
        switch (i) {
        case 0: case 2: case 4: case 6: return part(int(i >> 1), 0);
        case 1: case 3: case 5: case 7: return part(int(i >> 1), 1);
        case 8: return texel;
        case 9: return one(texel, 3);
        case 10: return ras;
        case 11: return one(ras, 3);
        case 12: return k(1.0f);
        case 13: return k(128.0f / 255.0f);
        case 14: return kst;
        default: return k(0.0f);
        }
    }
    Src alphaArg(uint32_t i, Src ras, Src kst) {
        switch (i) {
        case 0: case 1: case 2: case 3: return part(int(i), 1);
        case 4: return one(texel, 3);
        case 5: return one(ras, 3);
        case 6: return one(kst, 3);
        default: return k(0.0f);
        }
    }
    // coordinate i after its division, in a register
    Src divided(uint32_t i, int r) {
        const Src s = fin(I_TC0 + int(i));
        if (!(key.proj & (1u << i))) return s;
        f.op1(RCP, r, W, one(s, 3));
        f.op2(MUL, r, XY, s, one(reg(r), 3));
        return reg(r);
    }
    void indirect(uint32_t ind, uint32_t coord, uint32_t map) {
        const uint32_t bt = ind & 3, fmt = (ind >> 2) & 3, bias = (ind >> 4) & 7, bs = (ind >> 7) & 3, mid = (ind >> 9) & 15,
                       wraps[2] = {(ind >> 13) & 7, (ind >> 16) & 7}, again = (ind >> 20) & 1;
        const Src it = swz(reg(R_IND + int(bt < key.numInd ? bt : 0)), 3, 2, 1, 0);  // alpha, blue, green
        if (bs) {
            f.op2(MUL, R_BUMP, X, one(it, int(bs) - 1), k(255.0f / 8.0f + 0.001f));
            f.op1(FLR, R_BUMP, X, reg(R_BUMP));
            f.op2(MUL, R_BUMP, XYZW, one(reg(R_BUMP), 0), k(8.0f * STEP));
        }
        const bool moved = mid >= 1 && mid <= 3;
        if (moved) {
            if (fmt == 0) f.op2(MUL, R_A, XYZ, it, k(255.0f));
            else {
                const float size = fmt == 1 ? 32.0f : fmt == 2 ? 16.0f : 8.0f;
                const Src c = k4(255.0f, 0.5f, 1.0f / size, size);
                f.mad(R_A, XYZ, it, one(c, 0), one(c, 1));
                f.op1(FLR, R_A, XYZ, reg(R_A));
                f.op2(MUL, R_A, XYZ, reg(R_A), one(c, 2));
                f.op1(FRC, R_A, XYZ, reg(R_A));
                f.op2(MUL, R_A, XYZ, reg(R_A), one(c, 3));
            }
            const float bv = fmt == 0 ? -128.0f : 1.0f;
            if (bias) f.op2(ADD, R_A, XYZ, reg(R_A), k4(bias & 1 ? bv : 0, bias & 2 ? bv : 0, bias & 4 ? bv : 0, 0));
            f.op2(DP3, R_B, X, reg(R_A), num(FC_INDROW + int(mid - 1) * 2));
            f.op2(DP3, R_B, Y, reg(R_A), num(FC_INDROW + int(mid - 1) * 2 + 1));
        }
        const Src size = num(FC_SIZE + int(map));
        f.op2(MUL, R_UV, XY, divided(coord, R_UV), size);  // in texels
        static const float wrapSize[8] = {0, 256, 128, 64, 32, 16, 0, 0};
        for (int a = 0; a < 2; a++) {
            const uint32_t wr = wraps[a];
            if (wr == 6) f.op1(MOV, R_UV, 1 << a, k(0.0f));
            else if (wr && wrapSize[wr] > 0) {
                f.op2(MUL, R_UV, 1 << a, one(reg(R_UV), a), k(1.0f / wrapSize[wr]));
                f.op1(FRC, R_UV, 1 << a, one(reg(R_UV), a));
                f.op2(MUL, R_UV, 1 << a, one(reg(R_UV), a), k(wrapSize[wr]));
            }
        }
        if (moved) f.op2(ADD, R_UV, XY, reg(R_UV), reg(R_B));
        if (again) f.op2(ADD, R_UV, XY, reg(R_UV), reg(R_PREV));
        f.op1(MOV, R_PREV, XY, reg(R_UV));
        f.op2(MUL, R_UV, XY, reg(R_UV), swz(size, 2, 3, 2, 3));
        f.tex(R_TEX, int(map), reg(R_UV));
    }

    void stage(uint32_t st) {
        const uint32_t ord = key.order[st], map = ord & 7, coord = (ord >> 3) & 7, chan = (ord >> 7) & 7;
        const uint32_t ce = key.colorEnv[st], ae = key.alphaEnv[st];
        if ((ord >> 6) & 1) {
            if (key.ind[st]) indirect(key.ind[st], coord, map);
            else f.tex(R_TEX, int(map), fin(I_TC0 + int(coord)), (key.proj >> coord) & 1);
            texel = swapped(reg(R_TEX), key.swap[(ae >> 2) & 3]);
        }
        Src ras = k(0.0f);
        if (chan < 2) ras = swapped(fin(I_COL0 + int(chan)), key.swap[ae & 3]);
        else if (chan == 5) ras = reg(R_BUMP);
        else if (chan == 6) { f.op2(MUL, R_COND, XYZW, reg(R_BUMP), k(255.0f / 248.0f)); ras = reg(R_COND); }

        const Src ck = konst(key.ksel[st] & 31, false), ak = konst((key.ksel[st] >> 5) & 31, true);
        Src A = colourArg((ce >> 12) & 15, ras, ck), B = colourArg((ce >> 8) & 15, ras, ck), Cc = colourArg((ce >> 4) & 15, ras, ck),
            D = colourArg(ce & 15, ras, ck);
        A = low8(A, R_WA, XYZ);
        B = low8(B, R_WB, XYZ);
        const bool acmp = ((ae >> 16) & 3) == 3;
        const uint32_t amode = ((ae >> 20) & 3) << 1 | ((ae >> 18) & 1);
        if (acmp && amode < 6) compare(amode, A, B, R_COND + 1, X);  // on this stage's colours, before they change
        {
            const uint32_t bias = (ce >> 16) & 3, op = (ce >> 18) & 1, scale = (ce >> 20) & 3, dest = (ce >> 22) & 3;
            const bool clamp = (ce >> 19) & 1;
            Cc = low8(Cc, R_WC, XYZ);
            if (bias != 3) combine(R_REG + int(dest), 0, XYZ, A, B, Cc, D, bias, op, scale, clamp);
            else {
                compare(scale << 1 | op, A, B, R_COND + 2, XYZ);
                f.mad(R_REG + int(dest), XYZ, reg(R_COND + 2), Cc, D, clamp);
                written[dest][0] = true;
                wide[dest][0] = !clamp;
                if (!clamp && D.wide) hold(R_REG + int(dest), XYZ);
            }
        }
        {
            const uint32_t bias = (ae >> 16) & 3, op = (ae >> 18) & 1, scale = (ae >> 20) & 3, dest = (ae >> 22) & 3;
            const bool clamp = (ae >> 19) & 1;
            Src a = low8(alphaArg((ae >> 13) & 7, ras, ak), R_WA, W), b = low8(alphaArg((ae >> 10) & 7, ras, ak), R_WB, W),
                c = low8(alphaArg((ae >> 7) & 7, ras, ak), R_WC, W), d = alphaArg((ae >> 4) & 7, ras, ak);
            if (bias != 3) combine(R_REG + int(dest), 1, W, a, b, c, d, bias, op, scale, clamp);
            else {
                const int r = R_COND + 1;
                if (amode >= 6) compare(amode, a, b, r, W);
                f.mad(R_REG + int(dest), W, one(reg(r), amode >= 6 ? 3 : 0), c, d, clamp);
                written[dest][1] = true;
                wide[dest][1] = !clamp;
                if (!clamp && d.wide) hold(R_REG + int(dest), W);
            }
        }
    }
};

// 1 always, 0 never, -1 it depends: then above zero in register r's component where the comparison holds
int alphaPart(Fp& f, uint32_t func, int i, int r) {
    if (func == 0 || func == 7) return func == 7;
    const Src a = one(reg(R_OUT), 3), th = one(num(FC_ALPHA), i);
    switch (func) {
    case 1: case 3: f.op2(ADD, r, 1 << i, neg(a), th); break;           // less, less or equal
    case 4: case 6: f.op2(ADD, r, 1 << i, a, neg(th)); break;           // greater, greater or equal
    default:                                                            // equal, not equal
        f.op2(ADD, r, 1 << i, a, neg(th));
        if (func == 2) f.op2(ADD, r, 1 << i, neg(mag(one(reg(r), i))), k(HALF));
        else f.op2(ADD, r, 1 << i, mag(one(reg(r), i)), k(-HALF));
        break;
    }
    return -1;
}

void alphaTest(Fp& f, uint32_t func) {
    const uint32_t op = (func >> 6) & 3;
    const int a = alphaPart(f, func & 7, 0, R_A), b = alphaPart(f, (func >> 3) & 7, 1, R_A);
    Src s = k(1.0f);
    if (op < 2) {
        const int stop = op == 0 ? 0 : 1;  // "never" decides an AND, "always" an OR
        if (a == stop || b == stop) s = k(stop ? 1.0f : -1.0f);
        else if (a >= 0 && b >= 0) s = k(stop ? -1.0f : 1.0f);
        else if (a >= 0) s = one(reg(R_A), 1);
        else if (b >= 0) s = one(reg(R_A), 0);
        else { f.op2(op == 0 ? MIN : MAX, R_A, X, one(reg(R_A), 0), one(reg(R_A), 1)); s = one(reg(R_A), 0); }
        if (s.type == FK && s.v[0] > 0) return;
    } else {
        const int known[2] = {a, b};
        for (int i = 0; i < 2; i++) {
            if (known[i] < 0) f.op2(SGT, R_A, 1 << i, one(reg(R_A), i), k(0.0f));
            else f.op1(MOV, R_A, 1 << i, k(known[i] ? 1.0f : 0.0f));
        }
        f.op2(op == 2 ? SNE : SEQ, R_A, X, one(reg(R_A), 0), one(reg(R_A), 1));
        f.op2(ADD, R_A, X, one(reg(R_A), 0), k(-0.5f));
        s = one(reg(R_A), 0);
    }
    f.emit(MOV, R_B, XYZW, &s, 1, 0, false, 0, true);
    f.emit(KIL, -1, 0, nullptr, 0, 0, false, 0, false, true);
    f.o.kill = true;
}
}  // namespace

float alphaThreshold(uint32_t func, uint32_t ref) {
    const float r = float(ref);
    switch (func) {
    case 1: case 6: return (r - 0.5f) / 255.0f;
    case 3: case 4: return (r + 0.5f) / 255.0f;
    default: return r / 255.0f;
    }
}

bool buildFp(const FpKey& key, FpCode& o) {
    o = FpCode();
    Fp f{o};
    Tev tev{f, key};
    for (int i = 0; i < 4; i++) { tev.wide[i][0] = (key.wide >> i) & 1; tev.wide[i][1] = (key.wide >> (4 + i)) & 1; }
    bool prev = false, bump = false;
    for (uint32_t s = 0; s < key.numStages; s++) {
        prev |= ((key.ind[s] >> 20) & 1) != 0;
        bump |= ((key.order[s] >> 7) & 7) >= 5;
    }
    if (prev) f.op1(MOV, R_PREV, XYZW, k(0.0f));
    if (bump) f.op1(MOV, R_BUMP, XYZW, k(0.0f));
    for (uint32_t i = 0; i < key.numInd; i++) {
        const uint32_t map = (key.iref >> (6 * i)) & 7, coord = (key.iref >> (6 * i + 3)) & 7;
        f.op2(MUL, R_UV, XY, tev.divided(coord, R_UV), num(FC_INDSCALE + int(i)));
        f.tex(R_IND + int(i), int(map), reg(R_UV));
    }
    for (uint32_t s = 0; s < key.numStages; s++) tev.stage(s);
    // The last stage's result keeps its low 8 bits, as on the console: an unclamped one can wrap.
    const uint32_t n = key.numStages - 1, cd = (key.colorEnv[n] >> 22) & 3, ad = (key.alphaEnv[n] >> 22) & 3;
    f.op1(MOV, R_OUT, XYZ, tev.low8(tev.part(int(cd), 0), R_WA, XYZ));
    f.op1(MOV, R_OUT, W, tev.low8(tev.part(int(ad), 1), R_WB, W));
    alphaTest(f, key.alphaFunc);
    if (const uint32_t type = key.fog & 7) {
        const Src fog = num(FC_FOG), z = one(fin(I_WPOS), 2);
        if (key.fog & 8) f.mad(R_A, X, z, one(fog, 0), neg(one(fog, 2)), true);
        else {
            f.op2(ADD, R_A, X, neg(z), one(fog, 1));
            f.op1(RCP, R_A, X, one(reg(R_A), 0));
            f.mad(R_A, X, one(reg(R_A), 0), one(fog, 0), neg(one(fog, 2)), true);
        }
        const Src x = one(reg(R_A), 0);
        if (type >= 6) f.op2(ADD, R_A, X, neg(x), k(1.0f));
        if (type == 5 || type == 7) f.op2(MUL, R_A, X, x, x);
        if (type >= 4) {
            f.op2(MUL, R_A, X, x, k(-8.0f));
            f.op1(EX2, R_A, X, x);
            if (type < 6) f.op2(ADD, R_A, X, neg(x), k(1.0f));
        }
        f.op2(ADD, R_B, XYZ, num(FC_FOGCOLOR), neg(reg(R_OUT)));
        f.mad(R_OUT, XYZ, reg(R_B), x, reg(R_OUT));
    }
    f.end();
    return o.words.size() <= 512 * 4;
}

void buildFlatFp(FpCode& o) {
    o = FpCode();
    Fp f{o};
    f.op1(MOV, R_OUT, XYZW, k(0.0f));
    f.end();
}

void buildCopyFp(uint32_t mode, FpCode& o) {
    o = FpCode();
    Fp f{o};
    const uint32_t fmt = mode & 15;
    const Src c = reg(R_TEX);
    auto cut = [&](int m, Src s, float a, float b, float g, float al) {  // to so many steps for each part
        f.mad(R_OUT, m, s, k4(a, b, g, al), k(0.5f));
        f.op1(FLR, R_OUT, m, reg(R_OUT));
        f.op2(MUL, R_OUT, m, reg(R_OUT), k4(1 / a, 1 / b, 1 / g, 1 / al));
    };
    auto put = [&](int a, int b, int g, int al) { f.op1(MOV, R_OUT, XYZW, swz(c, a, b, g, al)); };
    f.tex(R_TEX, 0, fin(I_TC0));
    if (mode & 32) {  // depth, read as a colour: its bytes from the top are in alpha, red, green
        switch (fmt) {
        case 3: case 11: put(0, 0, 0, 3); break;
        case 6: put(3, 0, 1, 3); f.op1(MOV, R_OUT, W, k(1.0f)); break;
        case 0: cut(XYZW, one(c, 3), 15, 15, 15, 15); break;
        case 9: put(0, 0, 0, 0); break;
        case 10: put(1, 1, 1, 1); break;
        case 12: put(1, 1, 1, 0); break;
        default: put(3, 3, 3, 3); break;
        }
        f.end();
        return;
    }
    if (mode & 64) f.op1(MOV, R_TEX, W, k(1.0f));
    if (mode & 16) {
        if (fmt <= 3) {
            f.op2(DP3, R_TEX, X, c, k4(0.257f, 0.504f, 0.098f, 0));
            f.op2(ADD, R_TEX, X, one(c, 0), k(16.0f / 255.0f), true);
        }
    }
    switch (fmt) {
    case 0: cut(XYZW, one(c, 0), 15, 15, 15, 15); break;
    case 1: if (mode & 16) put(0, 0, 0, 0); else put(0, 1, 2, 3); break;
    case 2: cut(XYZW, swz(c, 0, 0, 0, 3), 15, 15, 15, 15); break;
    case 3: put(0, 0, 0, 3); break;
    case 4: if (mode & 16) { put(0, 1, 2, 3); break; } cut(XYZ, c, 31, 63, 31, 1); f.op1(MOV, R_OUT, W, k(1.0f)); break;
    case 5:
        if ((mode & 16) || (mode & 64)) { if (mode & 16) put(0, 1, 2, 3); else { cut(XYZ, c, 31, 31, 31, 1); f.op1(MOV, R_OUT, W, k(1.0f)); } break; }
        cut(XYZ, c, 31, 31, 31, 1);
        f.op1(MOV, R_A, XYZ, reg(R_OUT));
        f.op1(MOV, R_A, W, k(1.0f));
        cut(XYZW, c, 15, 15, 15, 7);
        f.op2(SGT, R_B, X, one(c, 3), k(0.99f));
        f.op2(ADD, R_A, XYZW, reg(R_A), neg(reg(R_OUT)));
        f.mad(R_OUT, XYZW, reg(R_A), one(reg(R_B), 0), reg(R_OUT));
        break;
    case 7: put(3, 3, 3, 3); break;
    case 8: put(0, 0, 0, 0); break;
    case 9: put(1, 1, 1, 1); break;
    case 10: put(2, 2, 2, 2); break;
    case 11: put(1, 1, 1, 0); break;
    case 12: put(2, 2, 2, 1); break;
    default: put(0, 1, 2, 3); break;
    }
    f.end();
}

void buildShowFp(uint32_t mode, FpCode& o) {
    o = FpCode();
    Fp f{o};
    enum { UV = 1, T, L, STEP_ /* 1 / size, the middle's brightness */, RANGE, A, B, E = 10 };
    const Src uv = mode ? reg(UV) : fin(I_TC0), grey = k4(0.299f, 0.587f, 0.114f, 0.0f), size = num(FC_SIZE);
    if (mode) f.op1(MOV, UV, XYZW, fin(I_TC0));
    if (mode & SHOW_SHARP) {  // to the middle of the pixel, but for the last step to the next one
        f.op2(MUL, A, XY, reg(UV), size);
        f.op1(FLR, B, XY, reg(A));
        f.op2(ADD, A, XY, reg(A), neg(reg(B)));
        f.op2(ADD, A, XY, reg(A), k(-0.5f));
        f.op2(MIN, T, XY, reg(A), num(FC_FOG));
        f.op2(MAX, T, XY, reg(T), neg(num(FC_FOG)));
        f.op2(ADD, A, XY, reg(A), neg(reg(T)));
        f.op2(MUL, A, XY, reg(A), swz(num(FC_ALPHA), 1, 2, 2, 2));
        f.op2(ADD, A, XY, reg(A), reg(B));
        f.op2(ADD, A, XY, reg(A), k(0.5f));
        f.op2(MUL, UV, XY, reg(A), swz(size, 2, 3, 3, 3));
    }
    f.tex(T, 0, uv);
    if (mode & SHOW_FXAA) {  // the short form of Timothy Lottes' FXAA: along the edge, unless that leaves the brightness around it
        f.op1(MOV, STEP_, XY, swz(size, 2, 3, 3, 3));
        f.op2(DP3, STEP_, Z, reg(T), grey);
        static const float corner[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
        for (int i = 0; i < 4; i++) {
            f.mad(A, XY, reg(STEP_), k4(corner[i][0], corner[i][1], 0, 0), reg(UV));
            f.tex(A, 0, reg(A));
            f.op2(DP3, L, 1 << i, reg(A), grey);
        }
        f.op2(MIN, A, XY, reg(L), swz(reg(L), 2, 3, 3, 3));
        f.op2(MIN, A, X, one(reg(A), 0), one(reg(A), 1));
        f.op2(MIN, RANGE, X, one(reg(A), 0), one(reg(STEP_), 2));
        f.op2(MAX, A, XY, reg(L), swz(reg(L), 2, 3, 3, 3));
        f.op2(MAX, A, X, one(reg(A), 0), one(reg(A), 1));
        f.op2(MAX, RANGE, Y, one(reg(A), 0), one(reg(STEP_), 2));
        f.op2(DP4, A, X, reg(L), k4(-1, -1, 1, 1));
        f.op2(DP4, A, Y, reg(L), k4(1, -1, 1, -1));
        f.op2(DP4, A, Z, reg(L), k(1.0f / 32.0f));
        f.op2(MAX, A, Z, one(reg(A), 2), k(1.0f / 128.0f));
        f.op2(MIN, A, W, mag(one(reg(A), 0)), mag(one(reg(A), 1)));
        f.op2(ADD, A, W, one(reg(A), 3), one(reg(A), 2));
        f.op1(RCP, A, W, one(reg(A), 3));
        f.op2(MUL, A, XY, reg(A), one(reg(A), 3));
        f.op2(MIN, A, XY, reg(A), k(8.0f));
        f.op2(MAX, A, XY, reg(A), k(-8.0f));
        f.op2(MUL, A, XY, reg(A), reg(STEP_));
        f.mad(B, XY, reg(A), k(-1.0f / 6.0f), reg(UV));
        f.tex(T, 0, reg(B));
        f.mad(B, XY, reg(A), k(1.0f / 6.0f), reg(UV));
        f.tex(B, 0, reg(B));
        f.op2(ADD, T, XYZ, reg(T), reg(B));
        f.op2(MUL, T, XYZ, reg(T), k(0.5f));
        f.mad(B, XY, reg(A), k(-0.5f), reg(UV));
        f.tex(E, 0, reg(B));
        f.mad(B, XY, reg(A), k(0.5f), reg(UV));
        f.tex(B, 0, reg(B));
        f.op2(ADD, E, XYZ, reg(E), reg(B));
        f.op2(ADD, E, XYZ, reg(E), neg(reg(T)));
        f.op2(ADD, E, XYZ, reg(E), neg(reg(T)));  // half of this is how far the wider mix is from the narrow one
        f.op2(MUL, E, XYZ, reg(E), k(0.25f));
        f.op2(ADD, B, XYZ, reg(T), reg(E));
        f.op2(DP3, B, X, reg(B), grey);
        f.op2(SGE, B, Y, one(reg(B), 0), one(reg(RANGE), 0));
        f.op2(SLE, B, Z, one(reg(B), 0), one(reg(RANGE), 1));
        f.op2(MUL, B, Y, one(reg(B), 1), one(reg(B), 2));
        f.mad(T, XYZ, reg(E), one(reg(B), 1), reg(T));
    }
    if (mode & SHOW_COLOR) {
        f.op2(DP3, L, X, reg(T), grey);
        f.op2(ADD, A, XYZ, reg(T), neg(one(reg(L), 0)));
        f.mad(T, XYZ, reg(A), one(num(FC_FOG), 2), one(reg(L), 0));
        f.op2(ADD, T, XYZ, reg(T), k(-0.5f));
        f.op2(MUL, T, XYZ, reg(T), one(num(FC_FOG), 3));
        f.op2(ADD, T, XYZ, reg(T), k(0.5f));
    }
    if (mode & SHOW_GAMMA) {
        f.op2(MAX, T, XYZ, reg(T), k(1.0f / 4096.0f));  // 0 has no logarithm
        for (int i = 0; i < 3; i++) {
            f.op1(LG2, A, X, one(reg(T), i));
            f.op2(MUL, A, X, reg(A), one(num(FC_ALPHA), 0));
            f.op1(EX2, B, 1 << i, one(reg(A), 0));
        }
        f.op1(MOV, T, XYZ, reg(B));
    }
    f.op1(MOV, T, W, k(1.0f));
    f.op1(MOV, R_OUT, XYZW, reg(T));
    f.end();
}

// Every fourth again, those that go in alpha above: two to a pixel, in red and green
void buildPackFourthFp(float width, FpCode& o) {
    o = FpCode();
    Fp f{o};
    for (int i = 0; i < 2; i++) {
        f.op2(ADD, R_A, XYZW, fin(I_TC0), k4((float(i) * 4.0f - 3.5f) / width, 0, 0, 0));
        f.tex(R_TEX, 0, reg(R_A));
        f.op1(MOV, R_OUT, i ? Y : X, one(reg(R_TEX), 0));
    }
    f.op1(MOV, R_OUT, Z | W, k(1.0f));
    f.end();
}

void buildPackFp(float width, FpCode& o) {
    o = FpCode();
    Fp f{o};
    static const int part[4] = {W, X, Y, Z};  // in the order of the bytes in memory
    for (int i = 0; i < 4; i++) {
        f.op2(ADD, R_A, XYZW, fin(I_TC0), k4((float(i) - 1.5f) / width, 0, 0, 0));
        f.tex(R_TEX, 0, reg(R_A));
        f.op1(MOV, R_OUT, part[i], one(reg(R_TEX), 0));
    }
    f.end();
}

}  // namespace gxps3
