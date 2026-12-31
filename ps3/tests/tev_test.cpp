// Runs the generated RSX programs in a small interpreter and compares them with the GameCube's arithmetic.
//   clang++ -std=gnu++17 -O2 -I../src tev_test.cpp ../src/gx_tev.cpp -o /tmp/tev_test && /tmp/tev_test
#include "gx_tev.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
using namespace gxps3;
typedef float V4[4];
static std::mt19937 rng(7);
static uint32_t rnd(uint32_t n) { return rng() % n; }
static float rf(float a, float b) { return a + (b - a) * float(rng() % 100001) / 100000.0f; }

struct FpIn { V4 in[16]; V4 tex[8]; V4 num[FC_COUNT]; };
static float (*s_sample)(float u, float v);  // instead of the fixed texture colours
static bool runFp(const FpCode& code, const FpIn& e, float out[4]) {  // false: discarded
    std::vector<uint32_t> w = code.words;
    for (auto& p : code.patches) for (int i = 0; i < 4; i++) { uint32_t b; memcpy(&b, &e.num[p.id][i], 4); w[p.word + i] = halves(b); }
    V4 r[48]; for (auto& x : r) for (float& f : x) f = 12345.0f;  // nothing may rely on what a register starts with
    float cc[4] = {0, 0, 0, 0};
    for (size_t at = 0; at < w.size();) {
        uint32_t d = halves(w[at]), s[3] = {halves(w[at + 1]), halves(w[at + 2]), halves(w[at + 3])};
        bool konst = false; for (uint32_t x : s) konst |= (x & 3) == 2;
        V4 v[3], c = {0, 0, 0, 0};
        if (konst) for (int i = 0; i < 4; i++) { uint32_t b = halves(w[at + 4 + i]); memcpy(&c[i], &b, 4); }
        const int absBit[3] = {29, 18, 18};
        for (int i = 0; i < 3; i++) {
            const float* src = (s[i] & 3) == 0 ? r[(s[i] >> 2) & 63] : (s[i] & 3) == 1 ? e.in[(d >> 13) & 15] : c;
            for (int k = 0; k < 4; k++) {
                v[i][k] = src[(s[i] >> (9 + 2 * k)) & 3];
                if (s[i] >> absBit[i] & 1) v[i][k] = fabsf(v[i][k]);
                if (s[i] >> 17 & 1) v[i][k] = -v[i][k];
            }
        }
        const int op = (d >> 24) & 63, unit = (d >> 17) & 15, scale = (s[1] >> 28) & 7;
        float o[4] = {0, 0, 0, 0};
        const float *a = v[0], *b = v[1], *g = v[2];
        for (int k = 0; k < 4; k++) switch (op) {
            case 1: o[k] = a[k]; break; case 2: o[k] = a[k] * b[k]; break; case 3: o[k] = a[k] + b[k]; break;
            case 4: o[k] = a[k] * b[k] + g[k]; break;
            case 5: o[k] = a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; break;
            case 6: o[k] = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]; break;
            case 8: o[k] = std::min(a[k], b[k]); break; case 9: o[k] = std::max(a[k], b[k]); break;
            case 10: o[k] = a[k] < b[k]; break; case 11: o[k] = a[k] >= b[k]; break; case 12: o[k] = a[k] <= b[k]; break;
            case 13: o[k] = a[k] > b[k]; break; case 14: o[k] = a[k] != b[k]; break; case 15: o[k] = a[k] == b[k]; break;
            case 16: o[k] = a[k] - floorf(a[k]); break; case 17: o[k] = floorf(a[k]); break;
            case 0x12: { bool kill = false; for (float x : cc) kill |= x <= 0; if (kill) return false; } break;
            case 0x17: case 0x18: o[k] = s_sample ? s_sample(a[0], a[1]) : e.tex[unit][k]; break;
            case 0x1A: o[k] = 1.0f / a[0]; break; case 0x1C: o[k] = exp2f(a[0]); break; case 0x1D: o[k] = log2f(a[0]); break;
            default: printf("unknown op %d\n", op); exit(1);
        }
        static const float sc[8] = {1, 2, 4, 8, 1, 0.5f, 0.25f, 0.125f};
        const int dst = (d >> 1) & 63;
        for (int k = 0; k < 4; k++) {
            o[k] *= sc[scale];
            if (d >> 31) o[k] = std::min(1.0f, std::max(0.0f, o[k]));
            if (!(d >> 30 & 1) && (d >> (9 + k) & 1)) { r[dst][k] = o[k]; if (dst >= int(code.regs)) { puts("register count"); exit(1); } }
            if (d >> 8 & 1) cc[k] = o[k];
        }
        at += konst ? 8 : 4;
        if (d & 1) { if (at != w.size()) { puts("end bit in the middle"); exit(1); } break; }
        if (at >= w.size()) { puts("no end bit"); exit(1); }
    }
    memcpy(out, r[0], 16);
    return true;
}

struct Ref { int reg[4][4], konst[4][4], tex[8][4], ras[2][4], ref[2]; };
static int lerp(int a, int b, int c) { int c2 = c + (c >> 7); return (a * (256 - c2) + b * c2 + 128) >> 8; }
static bool cmp(int f, int a, int b) { switch (f) { case 0: return false; case 1: return a < b; case 2: return a == b; case 3: return a <= b; case 4: return a > b; case 5: return a != b; case 6: return a >= b; } return true; }
static bool gc(const FpKey& k, Ref e, int out[4]) {
    int tex[4] = {255, 255, 255, 255}, cd = 0, ad = 0;
    for (uint32_t s = 0; s < k.numStages; s++) {
        uint32_t ce = k.colorEnv[s], ae = k.alphaEnv[s], ord = k.order[s];
        if (ord >> 6 & 1) for (int i = 0; i < 4; i++) tex[i] = e.tex[ord & 7][(k.swap[(ae >> 2) & 3] >> (2 * i)) & 3];
        int ras[4] = {0, 0, 0, 0}, ch = (ord >> 7) & 7;
        if (ch < 2) for (int i = 0; i < 4; i++) ras[i] = e.ras[ch][(k.swap[ae & 3] >> (2 * i)) & 3];
        static const int k8[8] = {255, 223, 191, 159, 127, 95, 63, 31};
        int kc[4]; uint32_t kcs = k.ksel[s] & 31, kas = (k.ksel[s] >> 5) & 31;
        for (int i = 0; i < 3; i++) kc[i] = kcs < 8 ? k8[kcs] : kcs >= 16 ? e.konst[kcs & 3][(kcs - 16) >> 2] : kcs >= 12 ? e.konst[kcs - 12][i] : 255;
        kc[3] = kas < 8 ? k8[kas] : kas >= 16 ? e.konst[kas & 3][(kas - 16) >> 2] : 255;
        auto ca = [&](int n, int i) { if (n < 8) return e.reg[n >> 1][n & 1 ? 3 : i]; switch (n) { case 8: return tex[i]; case 9: return tex[3]; case 10: return ras[i]; case 11: return ras[3]; case 12: return 255; case 13: return 128; case 14: return kc[i]; } return 0; };
        auto aa = [&](int n) { return n < 4 ? e.reg[n][3] : n == 4 ? tex[3] : n == 5 ? ras[3] : n == 6 ? kc[3] : 0; };
        int A[4], B[4], Cc[4], D[4];
        for (int i = 0; i < 3; i++) { A[i] = ca(ce >> 12 & 15, i) & 255; B[i] = ca(ce >> 8 & 15, i) & 255; Cc[i] = ca(ce >> 4 & 15, i) & 255; D[i] = ca(ce & 15, i); }
        int Aa = aa(ae >> 13 & 7) & 255, Ba = aa(ae >> 10 & 7) & 255, Ca = aa(ae >> 7 & 7) & 255, Da = aa(ae >> 4 & 7);
        auto test = [&](int m, int i) { int n = (m >> 1) == 0 ? 1 : (m >> 1) == 1 ? 2 : 3, x = 0, y = 0; if (m >= 6) { x = i == 3 ? Aa : A[i]; y = i == 3 ? Ba : B[i]; } else for (int j = n - 1; j >= 0; j--) { x = x * 256 + A[j]; y = y * 256 + B[j]; } return m & 1 ? x == y : x > y; };
        auto one = [&](uint32_t env, int i, int a, int b, int c, int d) {
            int bias = env >> 16 & 3, op = env >> 18 & 1, sc = env >> 20 & 3, r;
            if (bias != 3) { r = (op ? d - lerp(a, b, c) : d + lerp(a, b, c)) + (bias == 1 ? 128 : bias == 2 ? -128 : 0); r = sc == 1 ? r * 2 : sc == 2 ? r * 4 : sc == 3 ? r >> 1 : r; }
            else r = d + (test(sc << 1 | op, i) ? c : 0);
            return env >> 19 & 1 ? std::max(0, std::min(255, r)) : std::max(-1024, std::min(1023, r)); };
        int r[4]; for (int i = 0; i < 3; i++) r[i] = one(ce, i, A[i], B[i], Cc[i], D[i]);
        r[3] = one(ae, 3, Aa, Ba, Ca, Da);
        cd = ce >> 22 & 3; ad = ae >> 22 & 3;
        for (int i = 0; i < 3; i++) e.reg[cd][i] = r[i];
        e.reg[ad][3] = r[3];
    }
    for (int i = 0; i < 3; i++) out[i] = e.reg[cd][i] & 255;
    out[3] = e.reg[ad][3] & 255;
    bool a = cmp(k.alphaFunc & 7, out[3], e.ref[0]), b = cmp(k.alphaFunc >> 3 & 7, out[3], e.ref[1]);
    switch (k.alphaFunc >> 6 & 3) { case 0: return a && b; case 1: return a || b; case 2: return a != b; } return a == b;
}

static void fpTests(int stages, bool wild) {
    int n = 60000, bad = 0, kills = 0, shown = 0, size = 0, regs = 0; double worst = 0;
    for (int it = 0; it < n; it++) {
        FpKey k; memset(&k, 0, sizeof k); Ref e; FpIn f; memset(&f, 0, sizeof f);
        k.numStages = 1 + rnd(stages);
        float gain = 1; bool cmpUsed = false;
        for (uint32_t s = 0; s < k.numStages; s++) {
            uint32_t bias = rnd(8) ? rnd(3) : 3, abias = rnd(8) ? rnd(3) : 3;
            if (k.numStages > 1) { bias = rnd(3); abias = rnd(3); }
            cmpUsed |= bias == 3 || abias == 3;
            bool clamp = !wild || rnd(3), last = s + 1 == k.numStages; (void)last;
            k.colorEnv[s] = rnd(65536) | bias << 16 | rnd(2) << 18 | uint32_t(clamp) << 19 | rnd(4) << 20 | rnd(4) << 22;
            k.alphaEnv[s] = (rnd(65536) & 0xFFFF) | abias << 16 | rnd(2) << 18 | uint32_t(clamp) << 19 | rnd(4) << 20 | rnd(4) << 22;
            k.order[s] = rnd(8) | rnd(8) << 3 | (rnd(4) ? 64 : 0) | (rnd(3) == 2 ? 7 : rnd(2)) << 7;
            k.ksel[s] = rnd(32) | rnd(32) << 5;
            gain *= 1 + 4;
        }
        for (auto& s : k.swap) s = rnd(4) ? 0xE4 : rnd(256);
        k.alphaFunc = rnd(3) ? rnd(256) : 0x3F;
        for (int i = 0; i < 4; i++) for (int c = 0; c < 4; c++) {
            e.reg[i][c] = wild && !rnd(4) ? int(rnd(2048)) - 1024 : int(rnd(256));
            if (e.reg[i][c] & ~255) k.wide |= c < 3 ? 1u << i : 16u << i;
            e.konst[i][c] = rnd(256); f.num[FC_TEV + i][c] = e.reg[i][c] / 255.0f; f.num[FC_KONST + i][c] = e.konst[i][c] / 255.0f;
        }
        for (int i = 0; i < 8; i++) for (int c = 0; c < 4; c++) { e.tex[i][c] = rnd(256); f.tex[i][c] = e.tex[i][c] / 255.0f; }
        for (int i = 0; i < 2; i++) for (int c = 0; c < 4; c++) { e.ras[i][c] = rnd(256); f.in[1 + i][c] = e.ras[i][c] / 255.0f; }
        for (int i = 0; i < 2; i++) { e.ref[i] = rnd(256); f.num[FC_ALPHA][i] = alphaThreshold(k.alphaFunc >> (3 * i) & 7, e.ref[i]); }
        int want[4]; float got[4]; bool keep = gc(k, e, want);
        FpCode code; if (!buildFp(k, code)) { puts("too long"); exit(1); }
        size += code.words.size() / 4; regs = std::max(regs, int(code.regs));
        FpKey open = k; open.alphaFunc = 0x3F; FpCode code2; buildFp(open, code2);
        runFp(code2, f, got);
        float err = 0; for (int i = 0; i < 4; i++) { float d = fabsf(got[i] * 255 - want[i]); d = std::min(d, 256 - d); err = std::max(err, d); }
        if (stages == 1) { if (fabsf(got[3] * 255 - want[3]) < 0.4f && runFp(code, f, got) != keep) { kills++; if (shown++ < 3) printf("  kill differs: func %02x alpha %d refs %d %d\n", k.alphaFunc, want[3], e.ref[0], e.ref[1]); } }
        worst = std::max(worst, double(err));
        if (err > (stages == 1 ? 4.01f : 24.0f)) { bad++; if (shown++ < 3) printf("  err %.2f: ce %06x ae %06x order %03x wide %02x got %.2f %.2f %.2f %.2f want %d %d %d %d\n", err, k.colorEnv[0], k.alphaEnv[0], k.order[0], k.wide, got[0]*255, got[1]*255, got[2]*255, got[3]*255, want[0], want[1], want[2], want[3]); }
    }
    printf("colour programs, up to %d stage(s)%s: %d of %d differ (worst %.2f of 255), %d alpha tests differ, %.1f instruction words on average, %d registers at most\n", stages, wild ? ", values out of range" : "", bad, n, worst, kills, double(size) / n, regs);
    if (kills || bad > (stages == 1 && !wild ? 0 : n / 50)) exit(1);
}

// ---- vertex programs
struct VpIn { V4 c[512]; V4 a[16]; };
static void runVp(const VpCode& code, const VpIn& e, V4 out[16]) {
    V4 r[33]; for (auto& x : r) for (float& f : x) f = 12345.0f;
    int ad[2][4] = {};
    for (size_t at = 0; at < code.words.size(); at += 4) {
        const uint32_t* w = &code.words[at];
        uint32_t s[3] = {(w[1] & 255) << 9 | w[2] >> 23, (w[2] >> 6) & 0x1FFFF, (w[2] & 63) << 11 | w[3] >> 21};
        int ci = (w[1] >> 12) & 0x3FF; if (w[3] >> 1 & 1) ci += ad[w[0] >> 24 & 1][w[0] & 3];
        V4 v[3];
        for (int i = 0; i < 3; i++) { const float* p = (s[i] & 3) == 1 ? r[s[i] >> 2 & 63] : (s[i] & 3) == 2 ? e.a[w[1] >> 8 & 15] : e.c[ci];
            for (int k = 0; k < 4; k++) { v[i][k] = p[s[i] >> (14 - 2 * k) & 3]; if (s[i] >> 16 & 1) v[i][k] = -v[i][k]; } }
        const float *a = v[0], *b = v[1], *g = v[2]; int vec = w[1] >> 22 & 31, sc = w[1] >> 27; float o[4];
        if (sc) { float x = sc == 2 ? 1 / g[0] : sc == 4 ? 1 / sqrtf(g[0]) : NAN; for (int k = 0; k < 4; k++) if (w[3] >> (20 - k) & 1) r[w[3] >> 7 & 63][k] = x; }
        if (vec) {
            for (int k = 0; k < 4; k++) switch (vec) { case 1: case 13: o[k] = a[k]; break; case 2: o[k] = a[k] * b[k]; break; case 3: o[k] = a[k] + g[k]; break; case 4: o[k] = a[k] * b[k] + g[k]; break;
                case 5: o[k] = a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; break; case 7: o[k] = a[0]*b[0]+a[1]*b[1]+a[2]*b[2]+a[3]*b[3]; break; case 9: o[k] = std::min(a[k], b[k]); break; case 10: o[k] = std::max(a[k], b[k]); break; case 11: o[k] = a[k] < b[k]; break; case 12: o[k] = a[k] >= b[k]; break; default: printf("vp op %d\n", vec); exit(1); }
            for (int k = 0; k < 4; k++) if (w[3] >> (16 - k) & 1) { if (vec == 13) ad[w[0] >> 15 & 63][k] = int(floorf(o[k])); else if (w[0] >> 30 & 1) out[w[3] >> 2 & 31][k] = o[k]; else r[w[0] >> 15 & 63][k] = o[k]; }
        }
        if (w[3] & 1) { if (at + 4 != code.words.size()) { puts("vp end"); exit(1); } }
    }
}
static float dot3(const float* a, const float* b) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
static void vpTests() {
    int bad = 0, n = 40000, longest = 0;
    for (int it = 0; it < n; it++) {
        VpIn e; for (auto& c : e.c) for (float& x : c) x = rf(-2, 2);
        for (auto& a : e.a) { for (float& x : a) x = rf(0, 1); }
        for (int i = VA_BIN; i <= VA_TAN; i++) e.a[i][3] = 1;
        e.a[0][3] = e.a[1][3] = 1; for (int i = 8; i < 16; i++) { e.a[i][2] = 0; e.a[i][3] = 1; }
        memcpy(e.c[VC_K], kVpK, 16);
        for (int l = 0; l < 8; l++) for (int i = 0; i < 3; i++) e.c[VC_LIGHT + l * 5 + 2][i] = rf(0.1f, 2);
        float idx[9]; for (float& x : idx) x = rnd(30); 
        VpKey k; memset(&k, 0, sizeof k);
        k.fmt = rnd(4096) | rnd(2) << 12; if (!(k.fmt & 1)) k.fmt &= ~2u;
        for (int i = 0; i < 4; i++) { e.c[VC_IDX][i] = idx[i]; e.c[VC_IDX+1][i] = idx[4 + i]; e.a[VA_MTXA][i] = idx[i]; e.a[VA_MTXB][i] = idx[4 + i]; } e.c[VC_IDX+2][0] = idx[8];
        for (int r = 0; r < 3; r++) {
            memcpy(e.c[VC_DRAWPOS + r], e.c[VC_MTX + int(idx[0]) + r], 16);
            memcpy(e.c[VC_DRAWNRM + r], e.c[VC_NRM + int(idx[0]) + r], 16);
            for (int i = 0; i < 8; i++) memcpy(e.c[VC_DRAWTEX + i * 3 + r], e.c[VC_MTX + int(idx[1 + i]) + r], 16);
        }
        k.numTexGens = rnd(9); k.numChans = rnd(3);
        for (int i = 0; i < 4; i++) { k.chan[i] = rnd(0x8000); if (rnd(2)) k.chan[i] &= ~0x7838u; }
        if (rnd(2)) { k.chan[2] = k.chan[0]; k.chan[3] = k.chan[1]; }
        k.scaled = rnd(256);
        for (uint32_t i = 0; i < 8; i++) { uint32_t type = rnd(4) ? 0 : rnd(4); k.texgen[i] = rnd(2) << 1 | rnd(2) << 2 | type << 4 | rnd(13) << 7 | rnd(8) << 12; k.post[i] = rnd(2) ? kNoPost : rnd(61) | rnd(2) << 8; }
        VpCode code; if (!buildVp(k, code)) { printf("vp too long: %zu\n", code.words.size() / 4); continue; }
        longest = std::max(longest, int(code.words.size() / 4));
        V4 out[16] = {}; runVp(code, e, out);
        // the same by hand
        auto row = [&](int r) { return e.c[r]; };
        auto dot4 = [&](const float* a, const float* b) { return dot3(a, b) + a[3]*b[3]; };
        int pm = int(idx[0]); float vp[4] = {0,0,0,1}, N[4], nin[3] = {0,0,1}; if (k.fmt & 1) memcpy(nin, e.a[1], 12);
        for (int r = 0; r < 3; r++) { vp[r] = dot4(e.a[0], row(pm + r)); N[r] = dot3(nin, row(64 + pm + r)); }
        float nl = sqrtf(std::max(dot3(N, N), 1e-20f)); for (int i = 0; i < 3; i++) N[i] /= nl;
        float white[4] = {1,1,1,1}, col[2][4] = {}; const float* vc[2] = {k.fmt & 4 ? e.a[2] : white, k.fmt & 8 ? e.a[3] : white};
        for (uint32_t c = 0; c < k.numChans && c < 2; c++) for (int i = 0; i < 4; i++) {
            uint32_t ct = k.chan[i == 3 ? 2 + c : c]; float mat = ct & 1 ? vc[c][i] : e.c[VC_MAT + c][i];
            if (!(ct & 2)) { col[c][i] = mat; continue; }
            float sum = ct & 64 ? vc[c][i] : e.c[VC_AMB + c][i]; uint32_t lm = (ct >> 2 & 15) | (ct >> 11 & 15) << 4;
            for (int l = 0; l < 8; l++) if (lm >> l & 1) {
                float (*L0)[4] = &e.c[VC_LIGHT + l * 5]; float L[3], d2, d; bool at = ct >> 9 & 1, sp = ct >> 10 & 1; int df = ct >> 7 & 3;
                for (int j = 0; j < 3; j++) L[j] = L0[3][j] - (at && !sp ? 0 : vp[j]);
                d2 = dot3(L, L); d = sqrtf(d2); for (float& x : L) x /= d;
                float a = 1; if (at) { float x = std::max(dot3(sp ? L : N, L0[4]), 0.0f); if (!sp && dot3(N, L) <= 0) x = 0;
                    float t = sp ? d : x; a = std::max(L0[1][0] + L0[1][1]*x + L0[1][2]*x*x, 0.0f) / std::max(L0[2][0] + L0[2][1]*t + L0[2][2]*t*t, 1e-20f); }
                float f = dot3(N, L); if (df == 0) f = 1; else if (df >= 2) f = std::max(f, 0.0f);
                sum += a * f * L0[0][i]; }
            col[c][i] = mat * std::min(1.0f, std::max(0.0f, sum));
        }
        float err = 0; auto chk = [&](float a, float b) { err = std::max(err, fabsf(a - b) / (1 + fabsf(b))); };
        for (int r = 0; r < 4; r++) chk(out[0][r], dot4(vp, row(VC_PROJ + r)));
        for (int c = 0; c < 2; c++) for (int i = 0; i < 4; i++) chk(out[1 + c][i], col[c][i]);
        float tc[8][3];
        for (uint32_t i = 0; i < k.numTexGens; i++) {
            uint32_t tg = k.texgen[i], type = tg >> 4 & 7, rw = tg >> 7 & 31, eb = tg >> 12 & 7; float s[4] = {0,0,1,1};
            if (type == 0) {
                if (rw == 0) memcpy(s, e.a[0], 16); else if (rw == 1) { if (k.fmt & 1) memcpy(s, e.a[1], 16); }
                else if (rw == 2) memcpy(s, vc[0], 16); else if (rw < 5) { if ((k.fmt & 3) == 3) memcpy(s, e.a[rw == 3 ? VA_BIN : VA_TAN], 16); else s[2] = 0; }
                else if (k.fmt >> (4 + rw - 5) & 1) { s[0] = e.a[8 + rw - 5][0]; s[1] = e.a[8 + rw - 5][1]; }
                if (!(tg >> 2 & 1)) s[2] = s[3] = 1; if (rw >= 5) s[2] = s[3] = 1;
                int m = int(idx[1 + i]); tc[i][0] = dot4(s, row(m)); tc[i][1] = dot4(s, row(m + 1)); tc[i][2] = tg >> 1 & 1 ? dot4(s, row(m + 2)) : 1;
                if (k.post[i] != kNoPost) { float q[4] = {tc[i][0], tc[i][1], tc[i][2], 1}; if (k.post[i] & 256) { float l = sqrtf(dot3(q, q)); for (int j = 0; j < 3; j++) q[j] /= l; } for (int j = 0; j < 3; j++) tc[i][j] = dot4(q, row(96 + int(k.post[i] & 63) + j)); }
            } else if (type == 1) { if (eb < i) memcpy(tc[i], tc[eb], 12); else { tc[i][0] = tc[i][1] = 0; tc[i][2] = 1; } }
            else { tc[i][0] = col[type == 3][0]; tc[i][1] = col[type == 3][1]; tc[i][2] = 1; }
            float sc[4] = {1,1,1,1}; if (k.scaled >> i & 1) memcpy(sc, e.c[VC_SCALE + i], 16);
            chk(out[7 + i][0], tc[i][0] * sc[0]); chk(out[7 + i][1], tc[i][1] * sc[1]); chk(out[7 + i][3], tc[i][2] * sc[3]);
        }
        if (!(err < 0.02f)) { if (bad++ < 5) printf("  vp err %g fmt %x chans %u %x %x %x %x texgens %u\n", err, k.fmt, k.numChans, k.chan[0], k.chan[1], k.chan[2], k.chan[3], k.numTexGens); }
    }
    printf("vertex programs: %d of %d differ, the longest has %d instructions\n", bad, n, longest);
    if (bad > n / 200) exit(1);
}
// A row of the screen packed four to a pixel has to come out byte for byte, in the order main memory has them
static void packTest() {
    s_sample = [](float u, float v) { return float((int(floorf(u * 640)) * 7 + int(floorf(v * 528)) * 13) & 255) / 255.0f; };
    FpCode code; buildPackFp(640, code);
    int bad = 0;
    for (int w : {64, 256, 512}) for (int y : {0, 5, 511}) for (int px = 0; px < w / 4; px++) {
        FpIn e = {};
        for (auto& in : e.in) { in[0] = (px + 0.5f) * 4 / 640; in[1] = (y + 0.5f) / 528; }
        float o[4]; runFp(code, e, o);
        const float bytes[4] = {o[3], o[0], o[1], o[2]};
        for (int i = 0; i < 4; i++) if (int(bytes[i] * 255 + 0.5f) != (((px * 4 + i) * 7 + y * 13) & 255)) bad++;
    }
    s_sample = nullptr;
    printf("packing: %d wrong\n", bad); if (bad) exit(1);
}
static void gammaTest() {
    FpCode code; buildShowFp(SHOW_GAMMA, code);
    int bad = 0;
    for (float power : {0.5f, 1 / 1.3f, 2.0f}) for (int i = 0; i < 256; i++) {
        FpIn e = {};
        const float c[4] = {i / 255.0f, (255 - i) / 255.0f, 0.5f, 0.25f};
        memcpy(e.tex[0], c, 16);
        e.num[FC_ALPHA][0] = power;
        float o[4]; runFp(code, e, o);
        for (int j = 0; j < 3; j++) if (fabsf(o[j] - powf(c[j], power)) > (c[j] > 0 ? 0.002f : 0.017f)) bad++;
        if (o[3] != 1.0f) bad++;
    }
    printf("brightness: %d wrong\n", bad); if (bad) exit(1);
}
static void colorTest() {
    FpCode code; buildShowFp(SHOW_COLOR, code);
    int bad = 0;
    for (float sat : {0.0f, 1.0f, 2.0f}) for (float con : {0.5f, 1.0f, 1.5f}) for (int i = 0; i < 256; i++) {
        FpIn e = {};
        const float c[4] = {i / 255.0f, (255 - i) / 255.0f, 0.5f, 0.25f}, grey = c[0] * 0.299f + c[1] * 0.587f + c[2] * 0.114f;
        memcpy(e.tex[0], c, 16);
        e.num[FC_FOG][2] = sat; e.num[FC_FOG][3] = con;
        float o[4]; runFp(code, e, o);
        for (int j = 0; j < 3; j++) if (fabsf(o[j] - (((c[j] - grey) * sat + grey - 0.5f) * con + 0.5f)) > 0.002f) bad++;
        if (o[3] != 1.0f) bad++;
    }
    printf("contrast and saturation: %d wrong\n", bad); if (bad) exit(1);
}
// FXAA against the same steps written plainly, and the crisp enlargement against what it is meant to give
static const int SW = 64, SH = 48;
static float s_scene[SH][SW];
static float bilinear(float u, float v) {
    const float x = u * SW - 0.5f, y = v * SH - 0.5f, fx = x - floorf(x), fy = y - floorf(y);
    auto at = [](int i, int j) { return s_scene[std::min(std::max(j, 0), SH - 1)][std::min(std::max(i, 0), SW - 1)]; };
    const int i = int(floorf(x)), j = int(floorf(y));
    return (at(i, j) * (1 - fx) + at(i + 1, j) * fx) * (1 - fy) + (at(i, j + 1) * (1 - fx) + at(i + 1, j + 1) * fx) * fy;
}
static float plainFxaa(float u, float v) {
    const float px = 1.0f / SW, py = 1.0f / SH;
    const float nw = bilinear(u - px, v - py), ne = bilinear(u + px, v - py), sw = bilinear(u - px, v + py), se = bilinear(u + px, v + py), m = bilinear(u, v);
    const float lo = std::min(m, std::min(std::min(nw, ne), std::min(sw, se))), hi = std::max(m, std::max(std::max(nw, ne), std::max(sw, se)));
    float dx = -((nw + ne) - (sw + se)), dy = (nw + sw) - (ne + se);
    const float by = 1.0f / (std::min(fabsf(dx), fabsf(dy)) + std::max((nw + ne + sw + se) / 32.0f, 1.0f / 128.0f));
    dx = std::min(8.0f, std::max(-8.0f, dx * by)) * px;
    dy = std::min(8.0f, std::max(-8.0f, dy * by)) * py;
    const float a = 0.5f * (bilinear(u - dx / 6, v - dy / 6) + bilinear(u + dx / 6, v + dy / 6));
    const float b = a * 0.5f + 0.25f * (bilinear(u - dx / 2, v - dy / 2) + bilinear(u + dx / 2, v + dy / 2));
    return b < lo || b > hi ? a : b;
}
static void showTest() {
    s_sample = bilinear;
    int bad = 0;
    float before = 0, after = 0;
    for (int scene = 0; scene < 3; scene++) {
        for (int y = 0; y < SH; y++) for (int x = 0; x < SW; x++)
            s_scene[y][x] = scene == 0 ? 0.4f : scene == 1 ? (y * 3 > x ? 0.9f : 0.1f) : float((x * 37 + y * 91) % 256) / 255.0f;
        for (int mode = 0; mode < SHOW_ALL; mode++) {
            FpCode code; buildShowFp(mode, code);
            if (code.regs > 12) bad++;
            for (int y = 0; y < SH; y++) for (int x = 0; x < SW; x++) {
                FpIn e = {};
                for (auto& in : e.in) { in[0] = (x + 0.5f) / SW; in[1] = (y + 0.5f) / SH; }
                const float size[4] = {SW, SH, 1.0f / SW, 1.0f / SH};
                memcpy(e.num[FC_SIZE], size, 16);
                e.num[FC_ALPHA][0] = 0.8f; e.num[FC_ALPHA][1] = 1.5f; e.num[FC_ALPHA][2] = 1.0f; e.num[FC_FOG][0] = 0.5f - 0.5f / 1.5f;
                e.num[FC_FOG][2] = 1.7f; e.num[FC_FOG][3] = 1.2f;
                float o[4]; runFp(code, e, o);
                const float u = (x + 0.5f) / SW, v = (y + 0.5f) / SH;
                float want = mode & SHOW_FXAA ? plainFxaa(u, v) : s_scene[y][x];
                if (scene == 1 && mode == SHOW_FXAA && x && x < SW - 1) { before += fabsf(s_scene[y][x] - s_scene[y][x - 1]) > 0.5f; after += fabsf(o[0] - s_scene[y][x - 1]) > 0.5f; }
                if (mode & SHOW_COLOR) want = (want - 0.5f) * 1.2f + 0.5f;  // the scene is grey: its colours stay
                if (mode & SHOW_GAMMA) want = powf(std::max(want, 1.0f / 4096), 0.8f);
                if (!(scene == 2 && (mode & SHOW_FXAA)) && fabsf(o[0] - want) > 0.004f) bad++;  // noise falls on both sides of the last test
                if (o[3] != 1.0f) bad++;
            }
        }
    }
    // enlarged 3 times: a pixel's middle third and more is its own colour alone
    FpCode code; buildShowFp(SHOW_SHARP, code);
    for (int i = 3; i < 180; i++) {
        FpIn e = {};
        for (auto& in : e.in) { in[0] = (i + 0.5f) / (SW * 3); in[1] = 0.5f / SH; }
        const float size[4] = {SW, SH, 1.0f / SW, 1.0f / SH};
        memcpy(e.num[FC_SIZE], size, 16);
        e.num[FC_ALPHA][1] = e.num[FC_ALPHA][2] = 3.0f;
        e.num[FC_FOG][0] = e.num[FC_FOG][1] = 0.5f - 0.5f / 3.0f;
        float o[4]; runFp(code, e, o);
        if (fabsf(o[0] - s_scene[0][i / 3]) > 0.004f) bad++;
    }
    s_sample = nullptr;
    printf("showing: %d wrong, hard steps on a slanted edge %g before and %g after\n", bad, before, after); if (bad || after >= before) exit(1);
}
int main() { packTest(); gammaTest(); colorTest(); showTest(); fpTests(1, false); fpTests(1, true); fpTests(4, false); fpTests(4, true); vpTests(); puts("ok"); }
