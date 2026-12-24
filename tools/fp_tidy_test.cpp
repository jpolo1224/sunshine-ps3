// Runs random pixels through programs before and after fp_tidy: the results have to be the same to the bit.
// cd ps3/src; clang -O2 -ffp-contract=off -c fp_tidy.c -o /tmp/t.o; clang++ -std=c++17 -O2 -w -ffp-contract=off -I. ../../tools/fp_tidy_test.cpp gx_tev.cpp /tmp/t.o -o /tmp/t; /tmp/t <seed> <programs> [wild]
#include "gx_tev.h"
#include "fp_tidy.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static uint32_t rs = 1; static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static float uf(void) { return (rnd() & 0xffff) / 65535.f; }
static uint32_t hv(uint32_t v) { return v << 16 | v >> 16; }
static float tin[16][4], tnum[64][4]; static int steps;
static float clampf(float x) { return x > 0 ? x < 1 ? x : 1 : 0; }
static int run(const uint32_t *words, int count, const FpNumber *p, int np, int regs, float junk, float *out) {
    static uint32_t w[8192]; float t[64][4], cc[4] = {0}; for (int i = 0; i < 256; i++) t[i / 4][i % 4] = junk ? junk + i : 0; for (int i = 0; i < count; i++) w[i] = hv(words[i]);
    for (int i = 0; i < np; i++) memcpy(&w[p[i].word], tnum[p[i].id], 16); steps = 0;
    for (int i = 0; i < count;) {
        uint32_t *d = w + i; float v[3][4], r[4] = {0}; int k = 0, op = d[0] >> 24 & 63, m = d[0] >> 9 & 15, to = d[0] >> 1 & 63, inputs = 0; steps++;
        for (int j = 0; j < 3; j++) { uint32_t q = d[1 + j]; float *s, kv[4]; switch (q & 3) { case 0: s = t[q >> 2 & 63]; if ((int)(q >> 2 & 63) >= regs) { printf("register %d of %d\n", q >> 2 & 63, regs); return -1; } break; case 1: s = tin[d[0] >> 13 & 15]; inputs = 1; break; case 2: k = 1; memcpy(kv, d + 4, 16); s = kv; break; default: return -1; }
            int ab = j == 0 ? d[1] >> 29 & 1 : q >> 18 & 1; for (int c = 0; c < 4; c++) { float f = s[q >> (9 + 2 * c) & 3]; if (ab) f = fabsf(f); v[j][c] = q >> 17 & 1 ? -f : f; } } (void)inputs;
        float *a = v[0], *b = v[1], *e = v[2];
#define E(x) for (int c = 0; c < 4; c++) r[c] = (x)
        switch (op) {
        case 1: E(a[c]); break; case 2: E(a[c] * b[c]); break; case 3: E(a[c] + b[c]); break; case 4: E(a[c] * b[c] + e[c]); break; case 5: E(a[0] * b[0] + a[1] * b[1] + a[2] * b[2]); break; case 6: E(a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]); break;
        case 8: E(fminf(a[c], b[c])); break; case 9: E(fmaxf(a[c], b[c])); break; case 10: E(a[c] < b[c]); break; case 11: E(a[c] >= b[c]); break; case 12: E(a[c] <= b[c]); break; case 13: E(a[c] > b[c]); break; case 14: E(a[c] != b[c]); break; case 15: E(a[c] == b[c]); break;
        case 16: E(a[c] - floorf(a[c])); break; case 17: E(floorf(a[c])); break;
        case 18: { int x = d[1] >> 18 & 7, dead = 0; for (int c = 0; c < 4; c++) { float q = cc[d[1] >> (21 + 2 * c) & 3]; dead |= (q < 0 && x & 1) || (q == 0 && x & 2) || (q > 0 && x & 4); } if (dead) return 0; break; }
        case 0x17: case 0x18: { float u = a[0], q = a[1]; if (op == 0x18) { u /= a[3]; q /= a[3]; } int id = d[0] >> 17 & 15; E(floorf((sinf(u * (2 + id) + c * 1.7f) * cosf(q * (3 - id * .2f) + c + id) * .5f + .5f) * 255 + .5f) / 255); break; }
        case 0x1A: E(1 / a[0]); break; case 0x1B: E(1 / sqrtf(a[0])); break; case 0x1C: E(exp2f(a[0])); break; case 0x1D: E(log2f(a[0])); break; case 0x23: E(sinf(a[0])); break;
        default: printf("op %x\n", op); return -1;
        }
        static const float sc[8] = {1, 2, 4, 8, 1, .5f, .25f, .125f}; for (int c = 0; c < 4; c++) { r[c] *= sc[d[2] >> 28 & 7]; if (d[0] >> 31) r[c] = clampf(r[c]); }
        for (int c = 0; c < 4; c++) if (m >> c & 1) { if (!(d[0] >> 30 & 1)) { if (to >= regs) return -1; t[to][c] = r[c]; } if (d[0] >> 8 & 1) cc[c] = r[c]; }
        i += k ? 8 : 4; if (d[0] & 1) { memcpy(out, t[0], 16); return i == count ? op == 18 ? 2 : 1 : -1; }
    }
    return -1;
}
static void show(const uint32_t *words, int count, const FpNumber *q, int np) {
    static const char *N[64] = {"NOP","MOV","MUL","ADD","MAD","DP3","DP4","DST","MIN","MAX","SLT","SGE","SLE","SGT","SNE","SEQ","FRC","FLR","KIL"}; N[0x17]="TEX";N[0x18]="TXP";N[0x1a]="RCP";N[0x1b]="RSQ";N[0x1c]="EX2";N[0x1d]="LG2";N[0x23]="SIN";
    for (int i = 0; i < count;) { uint32_t w[8]; int k = 0; for (int j = 0; j < 8 && i + j < count; j++) w[j] = hv(words[i + j]); printf("  %s%s%s", N[w[0] >> 24 & 63], w[0] >> 31 ? "_SAT" : "", w[0] >> 8 & 1 ? "_CC" : ""); if (w[2] >> 28 & 7) printf("*s%d", w[2] >> 28 & 7);
        printf(" r%d.", w[0] >> 1 & 63); for (int c = 0; c < 4; c++) if (w[0] >> (9 + c) & 1) putchar("xyzw"[c]); int op = w[0] >> 24 & 63, m = op == 4 ? 3 : op == 18 ? 0 : (op >= 0x17 || op == 1 || op == 16 || op == 17) ? 1 : 2;
        for (int j = 0; j < m; j++) { uint32_t q = w[1 + j]; int ab = j ? q >> 18 & 1 : q >> 29 & 1; printf(", %s%s", q >> 17 & 1 ? "-" : "", ab ? "|" : ""); if ((q & 3) == 0) printf("r%d", q >> 2 & 63); else if ((q & 3) == 1) printf("in%d", w[0] >> 13 & 15); else { printf("k"); k = 1; } putchar('.'); for (int c = 0; c < 4; c++) putchar("xyzw"[q >> (9 + 2 * c) & 3]); if (ab) putchar('|'); }
        if (op == 0x17 || op == 0x18) printf(" unit %d", w[0] >> 17 & 15); if (k) { int id = -1; for (int p = 0; p < np; p++) if (q[p].word == i + 4) id = q[p].id; if (id >= 0) printf("   {number %d}", id); else { float f[4]; memcpy(f, w + 4, 16); printf("   {%g %g %g %g}", f[0], f[1], f[2], f[3]); } } puts(""); i += k ? 8 : 4; }
}
static long s_n, s_was, s_now, s_rwas, s_rnow, s_bad, s_not, s_px, s_killed, s_junk; static int s_rmax;
static int check_program(const uint32_t *words, int count, const FpNumber *num, int np, uint64_t within, int regs, void (*inputs)(void)) {
    static uint32_t c[8192]; static FpNumber q[512]; int cq = np, r2 = regs; memcpy(c, words, count * 4); if (np) memcpy(q, num, np * sizeof *q);
    int n2 = fp_tidy(c, count, q, &cq, within, &r2); s_n++; if (!n2) { s_not++; return 0; }
    s_rwas += regs; s_rnow += r2; if (r2 > s_rmax) s_rmax = r2; int bad = 0;
    for (int px = 0; px < 24; px++) {
        for (int i = 0; i < 16; i++) for (int j = 0; j < 4; j++) tin[i][j] = i >= 4 ? uf() * 4 - 1 : uf(); for (int i = 0; i < 64; i++) for (int j = 0; j < 4; j++) tnum[i][j] = within >> i & 1 ? uf() : uf() * 4 - 2; if (inputs) inputs();
        float a[4] = {0}, a2[4] = {0}, b[4] = {0}; int x = run(words, count, num, np, 64, 0, a), wa = steps, y; if (x < 0) { printf("the first is no program\n"); return -1; }
        run(words, count, num, np, 64, -3e3f, a2); if (x && memcmp(a, a2, 16)) s_junk++;      // reads a register nothing was written to
        y = run(c, n2, q, cq, r2, 7e5f, b); if (!px) { s_was += wa; s_now += steps; } s_px++; if (x == 0) s_killed++;
        int differ = (x > 0) != (y > 0) || y < 0 || y == 2; for (int j = 0; j < 4 && x > 0; j++) if (!(a[j] == b[j]) && a[j] == a[j] && fabsf(a[j]) < 1e30f) differ = 1;
        if (differ && !bad) { bad = 1; s_bad++; if (s_bad < 6) printf("DIFFERENT %d %d: %g %g %g %g  %g %g %g %g\n", x, y, a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3]); if (getenv("SHOW") && s_bad < 3) { show(words, count, num, np); puts("  --"); show(c, n2, q, cq); } }
    }
    return bad;
}
static int report(const char *what) { double d = s_n - s_not ? s_n - s_not : 1; printf("%s: %ld programs, %ld different, %ld not taken, %ld pixels (%ld killed, %ld junk); steps %.1f -> %.1f, registers %.1f -> %.1f (most %d)\n", what, s_n, s_bad, s_not, s_px, s_killed, s_junk, s_was / d, s_now / d, s_rwas / d, s_rnow / d, s_rmax); return s_bad != 0; }
using namespace gxps3;
int main(int c, char** v) {
    rs = 77 * (c > 1 ? atoi(v[1]) : 1); int many = c > 2 ? atoi(v[2]) : 1; bool wild = c > 3; static FpCode o; uint64_t in = 0; for (int i = 4; i < 8; i++) in |= 1ull << i; in |= 1ull << FC_FOGCOLOR;
    for (int t = 0; t < many; t++) {
        FpKey k; memset(&k, 0, sizeof k); k.numStages = 1 + rnd() % (rnd() % 4 ? 3 : 8); k.numInd = rnd() % 5 ? 0 : 1 + rnd() % 2; for (int i = 0; i < 4; i++) k.swap[i] = rnd() % 4 ? 0xE4 : rnd() & 255;
        for (unsigned s = 0; s < k.numStages; s++) {
            k.colorEnv[s] = rnd() & 0xFFFFFF; k.alphaEnv[s] = rnd() & 0xFFFFFF;
            if (!wild) { if (rnd() % 8) k.colorEnv[s] &= ~(3u << 16); if (rnd() % 8) k.alphaEnv[s] &= ~(3u << 16); k.colorEnv[s] |= 1u << 19; k.alphaEnv[s] |= 1u << 19; if (rnd() % 3) k.colorEnv[s] &= ~(3u << 22); if (rnd() % 3) k.alphaEnv[s] &= ~(3u << 22); if (rnd() % 2) k.colorEnv[s] = (k.colorEnv[s] & ~0xFu) | 15; if (rnd() % 2) k.colorEnv[s] = k.colorEnv[s] | 0xF000; }
            k.order[s] = rnd() & 0x3FF; if ((k.order[s] >> 7 & 7) > 1 && rnd() % 4) k.order[s] &= 0x7F; k.ksel[s] = rnd() & 1023; if (k.numInd && rnd() % 2) k.ind[s] = rnd() & 0x1FFFFF; }
        k.iref = rnd() & 0xFFFFFF; k.alphaFunc = rnd() % 2 ? 0x3F : rnd() & 255; k.fog = rnd() % 3 ? 0 : rnd() & 15; k.proj = rnd() % 3 ? 0 : rnd() & 255; if (wild) k.wide = rnd() & 255;
        if (!buildFp(k, o)) continue; check_program(o.words.data(), o.words.size(), (FpNumber*)o.patches.data(), o.patches.size(), in, o.regs, 0);
    }
    for (int i = 0; i < 128; i++) { buildCopyFp(i, o); check_program(o.words.data(), o.words.size(), (FpNumber*)o.patches.data(), o.patches.size(), 0, o.regs, 0); }
    for (int i = 0; i < 8; i++) { buildShowFp(i, o); check_program(o.words.data(), o.words.size(), (FpNumber*)o.patches.data(), o.patches.size(), 0, o.regs, 0); }
    buildFlatFp(o); check_program(o.words.data(), o.words.size(), 0, 0, 0, o.regs, 0); buildPackFp(640, o); check_program(o.words.data(), o.words.size(), 0, 0, 0, o.regs, 0);
    return report("sunshine");
}
