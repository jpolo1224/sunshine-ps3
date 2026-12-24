#include "fp_tidy.h"
#include <math.h>
#include <string.h>
enum { MOV = 1, MUL, ADD, MAD, DP3, DP4, MIN = 8, MAX, SLT, SGE, SLE, SGT, SNE, SEQ, FRC, FLR, KIL, TEX = 0x17, TXP, RCP = 0x1A, RSQ, EX2, LG2, COS = 0x22, SIN };
#ifndef FP_TIDY_MOST
#define FP_TIDY_MOST 640    // instructions in a program
#endif
enum { ALL = 15, REGS = 48, MOST = FP_TIDY_MOST, SAME = 0xE4 };
typedef struct { int from, to, same, reg; } Span;
typedef struct { int type, reg, swz, neg, abs; } Src;   // type 0 a register, 1 an input, 2 a number
// The program taken apart: its words, the changing number it reads (or -1), and whether it is not needed
static uint32_t w[MOST][8]; static int num_of[MOST], n, changes; static uint8_t gone[MOST], live[MOST + 1][REGS]; static uint64_t s_within;
static uint32_t halves(uint32_t v) { return v << 16 | v >> 16; }
static int top_of(Span *s, int i) { while (s[i].same != i) i = s[i].same = s[s[i].same].same; return i; }
#define OP(i) ((int)(w[i][0] >> 24 & 63))
#define TO(i) ((int)(w[i][0] >> 1 & 63))
#define MASK(i) ((int)(w[i][0] >> 9 & 15))
#define NOWHERE(i) (w[i][0] >> 30 & 1)
#define SAT(i) (w[i][0] >> 31)
#define SETS_CC(i) (w[i][0] >> 8 & 1)
#define SCALE(i) (w[i][2] >> 28 & 7)
static int operands(int op) {   // -1: not known here
    switch (op) {
    case KIL: return 0; case MOV: case TEX: case TXP: case RCP: case RSQ: case EX2: case LG2: case COS: case SIN: case FRC: case FLR: return 1; case MAD: return 3;
    case MUL: case ADD: case DP3: case DP4: case MIN: case MAX: case SLT: case SGE: case SLE: case SGT: case SNE: case SEQ: return 2;
    }
    return -1;
}
// Of two that become one the finer precision stays: bit 22 is for 16 bits
static void finer(int to, int other) { w[to][0] &= w[other][0] | ~(1u << 22); }
static int by_part(int op) { return op == MOV || op == FRC || op == FLR || (op != DP3 && op != DP4 && operands(op) >= 2); }     // each part of the result comes from the same part of what it reads
// which places of an operand count
static int places(int op, int m) {
    switch (op) { case KIL: return 0; case DP3: return 7; case DP4: return 15; case RCP: case RSQ: case LG2: case EX2: case COS: case SIN: return 1; case TEX: return 3; case TXP: return 11; } return m;
}
static uint8_t parts_read(int op, uint32_t a, int m) { int at = places(op, m), r = 0; for (int c = 0; c < 4; c++) if (at >> c & 1) r |= 1 << (a >> (9 + 2 * c) & 3); return r; }
static Src get(int i, int j) { uint32_t v = w[i][1 + j]; return (Src){ v & 3, v >> 2 & 63, v >> 9 & 255, v >> 17 & 1, j ? v >> 18 & 1 : v >> 29 & 1 }; }
static void set_src(int i, int j, Src s) { uint32_t a = j ? 1u << 18 : 1u << 29; w[i][1 + j] = (w[i][1 + j] & ~(0x3ffffu | a)) | (uint32_t)s.type | (uint32_t)(s.type ? 0 : s.reg) << 2 | (uint32_t)s.swz << 9 | (uint32_t)s.neg << 17 | (s.abs ? a : 0); }
static const Src kNone = { 0, 0, SAME, 0, 0 };
static int through(int first, int then) { int z = 0; for (int c = 0; c < 4; c++) z |= (first >> 2 * (then >> 2 * c & 3) & 3) << 2 * c; return z; }
static int has_type(int i, int t) { for (int j = 0; j < operands(OP(i)); j++) if ((int)(w[i][1 + j] & 3) == t) return 1; return 0; }
static int input_of(int i) { return w[i][0] >> 13 & 15; }
static void take_input(int to, int from) { w[to][0] = (w[to][0] & ~(15u << 13)) | (uint32_t)input_of(from) << 13; w[to][3] |= w[from][3] & 0x3FF80000u; }   // with how it is addressed
static int writes(int i, int r) { return gone[i] || OP(i) == KIL || NOWHERE(i) || TO(i) != r ? 0 : MASK(i); }
static int reads(int i, int r) { int m = 0; if (gone[i]) return 0; for (int j = 0; j < operands(OP(i)); j++) if (!(w[i][1 + j] & 3) && (int)(w[i][1 + j] >> 2 & 63) == r) m |= parts_read(OP(i), w[i][1 + j], MASK(i)); return m; }
static int spoils(int k, int i) { return gone[k] || OP(k) == KIL || NOWHERE(k) ? 0 : writes(k, TO(k)) & reads(i, TO(k)); }     // k writes what i reads
static int same_constant(int a, int b) { return num_of[a] == num_of[b] && (num_of[a] >= 0 || !memcmp(w[a] + 4, w[b] + 4, 16)); }
static void take_constant(int to, int from) { memcpy(w[to] + 4, w[from] + 4, 16); num_of[to] = num_of[from]; }
static int fits(int i, int j) { return !(has_type(i, 1) && has_type(j, 1) && input_of(i) != input_of(j)) && !(has_type(i, 2) && has_type(j, 2) && !same_constant(i, j)); }     // an instruction reads one input and one constant
static float number(int i, int c) { float v; memcpy(&v, &w[i][4 + c], 4); return v; }
static void set_op(int i, int op) { w[i][0] = (w[i][0] & ~(63u << 24)) | (uint32_t)op << 24; for (int j = operands(op); j < 3; j++) set_src(i, j, kNone); changes++; }
// backwards: which parts of which registers are still read. The result is register 0
static void find_live(void) {
    memset(live[n], 0, REGS); live[n][0] = ALL;
    for (int i = n - 1; i >= 0; i--) {
        memcpy(live[i], live[i + 1], REGS); if (gone[i]) continue; int m = MASK(i), d = TO(i), sets = SETS_CC(i);
        if (OP(i) != KIL && !NOWHERE(i)) {
            int need = m & live[i + 1][d]; if (!need && !sets) { gone[i] = 1; changes++; continue; }
            if (!sets) { if (m != need) changes++; m = need; w[i][0] = (w[i][0] & ~(15u << 9)) | (uint32_t)m << 9; } live[i][d] &= ~m;
        }
        for (int j = 0, q = operands(OP(i)); j < q; j++) if (!(w[i][1 + j] & 3)) live[i][w[i][1 + j] >> 2 & 63] |= parts_read(OP(i), w[i][1 + j], m);
    }
}
// What is read before anything was written to it is 0, not what another pixel left there
static void start_at_zero(void) {
    int first[REGS], k = 0; for (int r = 0; r < REGS; r++) if (live[0][r]) first[k++] = r; if (!k || n + k >= MOST - 2) return;
    uint8_t part[REGS]; memcpy(part, live[0], REGS); memmove(w[k], w[0], n * sizeof w[0]); memmove(num_of + k, num_of, n * sizeof num_of[0]); memmove(gone + k, gone, n); n += k;
    for (int i = 0; i < k; i++) { memset(w[i], 0, sizeof w[i]); w[i][0] = (uint32_t)MOV << 24 | (uint32_t)part[first[i]] << 9 | (uint32_t)first[i] << 1; for (int j = 0; j < 3; j++) set_src(i, j, kNone); set_src(i, 0, (Src){ 2, 0, SAME, 0, 0 }); w[i][1] |= 7u << 18 | (uint32_t)SAME << 21; num_of[i] = -1; gone[i] = 0; }
    find_live();
}
static void close_up(void) {
    int to = 0; for (int i = 0; i < n; i++) { if (gone[i]) continue; if (to != i) { memcpy(w[to], w[i], sizeof w[i]); num_of[to] = num_of[i]; gone[to] = 0; } to++; }
    if (to != n) { n = to; find_live(); }
}
// Constants that are not the same share an instruction's four numbers where there are no more than four different ones
static int share(int k, int j, Src u, int from) {
    if (num_of[k] >= 0 || num_of[from] >= 0) return 0;
    uint32_t v[4]; int c4 = 0, q = operands(OP(k)), at = places(OP(k), MASK(k)); Src s[3];
    for (int o = 0; o < q; o++) {
        s[o] = o == j ? u : get(k, o); if (s[o].type != 2) continue; const uint32_t *f = o == j ? w[from] + 4 : w[k] + 4; int z = 0;
        for (int c = 0; c < 4; c++) { if (!(at >> c & 1)) continue; uint32_t x = f[s[o].swz >> 2 * c & 3]; int e = 0; while (e < c4 && v[e] != x) e++; if (e == c4) { if (c4 == 4) return 0; v[c4++] = x; } z |= e << 2 * c; }
        s[o].swz = z;
    }
    for (int o = 0; o < q; o++) if (s[o].type == 2) set_src(k, o, s[o]);
    while (c4 < 4) { v[c4] = v[0]; c4++; } memcpy(w[k] + 4, v, 16); return 1;
}
// what reads a copy reads what was copied
static void read_through(void) {
    for (int i = 0; i < n; i++) {
        if (gone[i] || OP(i) != MOV || SAT(i) || SCALE(i) || SETS_CC(i) || NOWHERE(i)) continue;
        Src s = get(i, 0); int d = TO(i), m = MASK(i); if (!s.type && s.reg == d) continue;
        for (int k = i + 1; k < n && m; k++) {
            if (gone[k]) continue;
            for (int j = 0, q = operands(OP(k)); j < q; j++) {
                Src t = get(k, j); if (t.type || t.reg != d || parts_read(OP(k), w[k][1 + j], MASK(k)) & ~m) continue;
                if (s.type == 1 && has_type(k, 1) && input_of(k) != input_of(i)) continue; if (s.type == 2 && (OP(k) == TEX || OP(k) == TXP)) continue;
                Src u = { s.type, s.reg, through(s.swz, t.swz), t.abs ? t.neg : t.neg ^ s.neg, t.abs | s.abs };
                if (s.type == 2 && has_type(k, 2) && !same_constant(k, i)) { if (share(k, j, u, i)) changes++; continue; }
                set_src(k, j, u); changes++; if (s.type == 1) take_input(k, i); if (s.type == 2) take_constant(k, i);
            }
            m &= ~writes(k, d); if (!s.type) { int over = writes(k, s.reg); for (int c = 0; c < 4; c++) if (over >> (s.swz >> 2 * c & 3) & 1) m &= ~(1 << c); }
        }
    }
}
// times 0 or 1, plus 0, and sums of numbers that are known
static int all_are(int i, int j, float want) {
    Src s = get(i, j); if (s.type != 2 || num_of[i] >= 0) return 0;
    for (int c = 0; c < 4; c++) if (MASK(i) >> c & 1) { float v = number(i, s.swz >> 2 * c & 3); if (s.abs) v = fabsf(v); if (s.neg) v = -v; if (v != want) return 0; } return 1;
}
static void work_out(void) {
    static const float kScale[8] = { 1, 2, 4, 8, 1, .5f, .25f, .125f };
    for (int i = 0; i < n; i++) {
        if (gone[i] || !(OP(i) >= MOV && OP(i) <= MAD)) continue; int op = OP(i), q = operands(op), known = num_of[i] < 0; Src s[3]; for (int j = 0; j < q; j++) { s[j] = get(i, j); if (s[j].type != 2) known = 0; }
        if (known && (op != MOV || SAT(i) || SCALE(i) || s[0].neg || s[0].abs)) {
            float r[4] = { 0, 0, 0, 0 };
            for (int c = 0; c < 4; c++) { if (!(MASK(i) >> c & 1)) continue; float v[3] = { 0, 0, 0 }; for (int j = 0; j < q; j++) { v[j] = number(i, s[j].swz >> 2 * c & 3); if (s[j].abs) v[j] = fabsf(v[j]); if (s[j].neg) v[j] = -v[j]; }
                float x = op == MOV ? v[0] : op == MUL ? v[0] * v[1] : op == ADD ? v[0] + v[1] : v[0] * v[1] + v[2]; x *= kScale[SCALE(i)]; if (SAT(i)) x = x > 0 ? x < 1 ? x : 1 : 0; r[c] = x; }
            memcpy(w[i] + 4, r, 16); w[i][0] &= ~(1u << 31); w[i][2] &= ~(7u << 28); set_op(i, MOV); set_src(i, 0, (Src){ 2, 0, SAME, 0, 0 }); continue;
        }
        if (op == MUL || op == MAD) {
            int zero = all_are(i, 0, 0) || all_are(i, 1, 0), one = -1, sign = 0; for (int j = 0; j < 2; j++) { if (all_are(i, j, 1)) one = j, sign = 0; if (all_are(i, j, -1)) one = j, sign = 1; }
            if (zero && op == MAD) { set_op(i, MOV); set_src(i, 0, s[2]); continue; }
            if (zero) { set_op(i, MOV); set_src(i, 0, (Src){ 2, 0, s[all_are(i, 0, 0) ? 0 : 1].swz, 0, 0 }); continue; }
            if (one >= 0) { Src o = s[1 - one]; o.neg ^= sign; set_op(i, op == MAD ? ADD : MOV); set_src(i, 0, o); if (op == MAD) set_src(i, 1, s[2]); continue; }
            if (op == MAD && all_are(i, 2, 0)) { set_op(i, MUL); continue; }
        }
        if (op == ADD) for (int j = 0; j < 2; j++) if (all_are(i, j, 0)) { set_op(i, MOV); set_src(i, 0, s[1 - j]); break; }
    }
}
// what is between 0 and 1 already does not have to be kept there
static void drop_limits(void) {
    uint8_t in[REGS]; memset(in, 0, sizeof in);
    for (int i = 0; i < n; i++) {
        if (gone[i] || OP(i) == KIL) continue; int op = OP(i), part[2] = { 0, 0 };
        for (int j = 0; j < 2 && j < operands(op); j++) {
            Src s = get(i, j); int m = 0; if (!s.type) m = in[s.reg]; else if (s.type == 2) { if (num_of[i] >= 0) m = s_within >> num_of[i] & 1 ? ALL : 0; else for (int c = 0; c < 4; c++) { float v = number(i, c); if (v >= 0 && v <= 1) m |= 1 << c; } }
            if (!s.neg) for (int c = 0; c < 4; c++) if (m >> (s.swz >> 2 * c & 3) & 1) part[j] |= 1 << c;
        }
        int good = op == TEX || op == TXP ? ALL : op == MOV ? part[0] : op == MUL || op == MIN || op == MAX ? part[0] & part[1] : op >= SLT && op <= SEQ ? ALL : 0; if (SCALE(i) && SCALE(i) < 5) good = 0;
        if (SAT(i) && !(MASK(i) & ~good)) { w[i][0] &= ~(1u << 31); changes++; } if (SAT(i)) good = ALL;
        if (!NOWHERE(i)) in[TO(i)] = (in[TO(i)] & ~MASK(i)) | (MASK(i) & good);
    }
}
// two that do the same to different parts of a register become one
static int join(int a, int b, int to) {
    if (OP(a) != OP(b) || TO(a) != TO(b) || MASK(a) & MASK(b) || SAT(a) != SAT(b) || SCALE(a) != SCALE(b) || SETS_CC(a) || SETS_CC(b) || NOWHERE(a) || NOWHERE(b)) return 0;
    int op = OP(a), q = operands(op), order[3] = { 0, 1, 2 }, m = MASK(a) | MASK(b), other = to == a ? b : a; if (!by_part(op)) return 0;
    if (op == MOV && (w[a][1] & 3) == 2 && (w[b][1] & 3) == 2 && num_of[a] < 0 && num_of[b] < 0) {     // two sets of numbers
        float v[4] = { 0, 0, 0, 0 }; Src x = get(a, 0), y = get(b, 0); if (x.neg | x.abs | y.neg | y.abs) return 0;
        for (int c = 0; c < 4; c++) if (m >> c & 1) v[c] = MASK(a) >> c & 1 ? number(a, x.swz >> 2 * c & 3) : number(b, y.swz >> 2 * c & 3);
        memcpy(w[to] + 4, v, 16); set_src(to, 0, (Src){ 2, 0, SAME, 0, 0 }); w[to][0] = (w[to][0] & ~(15u << 9)) | (uint32_t)m << 9; finer(to, other); gone[other] = 1; changes++; return 1;
    }
    if (!fits(a, b)) return 0;
    for (int turn = 0; turn < 2; turn++) {
        int ok = 1; if (turn) { if (!(op == MUL || op == ADD || op == MAD || op == MIN || op == MAX)) return 0; order[0] = 1; order[1] = 0; }
        for (int j = 0; j < q; j++) { Src x = get(a, j), y = get(b, order[j]); if (x.type != y.type || (!x.type && x.reg != y.reg) || x.neg != y.neg || x.abs != y.abs) ok = 0; }
        if (!ok) continue;
        Src r[3]; for (int j = 0; j < q; j++) { Src x = get(a, j), y = get(b, order[j]); r[j] = x; for (int c = 0; c < 4; c++) if (MASK(b) >> c & 1) r[j].swz = (r[j].swz & ~(3 << 2 * c)) | (y.swz & 3 << 2 * c); }
        for (int j = 0; j < q; j++) set_src(to, j, r[j]); w[to][0] = (w[to][0] & ~(15u << 9)) | (uint32_t)m << 9; finer(to, other); gone[other] = 1; changes++; return 1;
    }
    return 0;
}
static void join_parts(void) {
    for (int i = 0; i < n; i++) for (int j = i + 1; j < n && !gone[i]; j++) {
        if (gone[j] || TO(j) != TO(i) || OP(j) != OP(i) || OP(i) == KIL) continue; int d = TO(i), up = !spoils(i, j), down = !(reads(j, d) & MASK(i));
        for (int k = i + 1; k < j && (up || down); k++) { if (gone[k]) continue; if (spoils(k, j) || (reads(k, d) | writes(k, d)) & MASK(j)) up = 0; if (spoils(k, i) || (reads(k, d) | writes(k, d)) & MASK(i)) down = 0; }
        if (up) join(i, j, i); else if (down) join(i, j, j);
    }
}
// a product that is only added to something: one instruction
static void join_sums(void) {
    for (int j = 0; j < n; j++) {
        if (gone[j] || OP(j) != ADD) continue;
        for (int q = 0; q < 2; q++) {
            Src s = get(j, q), other = get(j, 1 - q); if (s.type || s.abs) continue; int c = parts_read(ADD, w[j][1 + q], MASK(j)), i = j - 1; while (i >= 0 && !(writes(i, s.reg) & c)) i--;
            if (i < 0 || OP(i) != MUL || c & ~MASK(i) || SAT(i) || SCALE(i) || SETS_CC(i) || !fits(i, j) || (!other.type && other.reg == s.reg && parts_read(ADD, w[j][2 - q], MASK(j)) & c)) continue;
            int ok = !(live[j + 1][s.reg] & c & ~writes(j, s.reg)) && !spoils(i, i); for (int k = i + 1; k < j; k++) if (spoils(k, i) || reads(k, s.reg) & c) ok = 0; if (!ok) continue;
            Src a = get(i, 0), b = get(i, 1); a.swz = through(a.swz, s.swz); b.swz = through(b.swz, s.swz); a.neg ^= s.neg;
            if (has_type(i, 1)) take_input(j, i); if (has_type(i, 2)) take_constant(j, i);
            w[j][0] = (w[j][0] & ~(63u << 24)) | (uint32_t)MAD << 24; finer(j, i); set_src(j, 0, a); set_src(j, 1, b); set_src(j, 2, other); changes++; find_live(); break;
        }
    }
}
// a copy, kept between 0 and 1 or not, or one that only sets the condition: done by what made the value
static void join_copies(void) {
    for (int j = 0; j < n; j++) {
        if (gone[j] || OP(j) != MOV || SCALE(j) || NOWHERE(j) || !(SAT(j) | SETS_CC(j))) continue;
        Src s = get(j, 0); if (s.type || s.abs || s.neg) continue; int c = parts_read(MOV, w[j][1], MASK(j)), i = j - 1; while (i >= 0 && !(writes(i, s.reg) & c)) i--;
        if (i < 0 || c & ~MASK(i) || SETS_CC(i) || live[j + 1][s.reg] & c & ~writes(j, s.reg)) continue; int op = OP(i), d = TO(j), m = MASK(j);
        if (!by_part(op) && !(op == DP3 || op == DP4 || (op >= RCP && op <= LG2) || op == COS || op == SIN)) continue;
        int ok = !(c & ~MASK(i)) && !(live[j][s.reg] & MASK(i) & ~c); for (int k = i + 1; k < j; k++) if (!gone[k] && (reads(k, s.reg) & MASK(i) || spoils(k, i) || writes(k, d) & m || reads(k, d) & m || OP(k) == KIL)) ok = 0;
        if (!ok) continue;
        // done where the copy was, so that nothing in between can be in the way
        uint32_t cc = w[j][0] & (1u << 31 | 1u << 8); memcpy(w[j], w[i], sizeof w[j]); num_of[j] = num_of[i]; gone[i] = 1;
        w[j][0] = (w[j][0] & ~(63u << 1 | 15u << 9)) | (uint32_t)d << 1 | (uint32_t)m << 9 | cc; if (by_part(op)) for (int o = 0; o < operands(op); o++) { Src x = get(j, o); x.swz = through(x.swz, s.swz); set_src(j, o, x); }
        changes++; find_live();
    }
}
// The last instruction has to be one that writes: what is after it, for one that takes pixels away
static int end_well(void) {
    int l = n - 1; while (l >= 0 && gone[l]) l--; if (l < 0) return 0; if (OP(l) != KIL && !NOWHERE(l)) return 1;
    for (int p = l - 1; p >= 0; p--) {
        if (gone[p] || OP(p) == KIL || NOWHERE(p) || SETS_CC(p)) continue; int ok = TO(p) == 0;
        for (int k = p + 1; ok && k < l; k++) if (!gone[k] && (reads(k, TO(p)) & MASK(p) || writes(k, TO(p)) & MASK(p) || spoils(k, p))) ok = 0;
        if (!ok) continue; memcpy(w[n], w[p], sizeof w[n]); num_of[n] = num_of[p]; gone[p] = 1; gone[n++] = 0; return 1;
    }
    memset(w[n], 0, sizeof w[n]); w[n][0] = (uint32_t)MOV << 24 | ALL << 9; for (int j = 0; j < 3; j++) set_src(n, j, kNone); w[n][1] |= 7u << 18 | (uint32_t)SAME << 21; num_of[n] = -1; gone[n++] = 2; return 1;    // 2: stays
}
int fp_tidy(uint32_t *words, int count, FpNumber *numbers, int *how_many, uint64_t within, int *regs) {
    static int in[MOST][3], out[MOST]; static Span sp[MOST * 2 + REGS]; int ns = 0, p = 0, patches = how_many ? *how_many : 0; n = 0; s_within = within;
    for (int i = 0; i < count; n++) {
        if (n >= MOST - 2 || i + 4 > count) return 0;
        int k = 0; memset(w[n], 0, sizeof w[n]); for (int j = 0; j < 4; j++) { w[n][j] = halves(words[i + j]); if (j && (w[n][j] & 3) == 2) k = 1; } if (k && i + 8 > count) return 0; if (k) for (int j = 4; j < 8; j++) w[n][j] = halves(words[i + j]);
        int op = OP(n), q = operands(op); gone[n] = 0; num_of[n] = p < patches && numbers[p].word == i + 4 ? numbers[p++].id : -1; i += k ? 8 : 4;
        // registers of 16 bits, numbers of 12, and instructions that depend on the condition: not here
        if (q < 0 || w[n][0] >> 7 & 1 || w[n][0] >> 23 & 1 || w[n][2] >> 31 || w[n][3] >> 30 || TO(n) >= REGS || (op != KIL && (w[n][1] >> 18 & 7) != 7)) return 0;
        for (int j = 0; j < 3; j++) { uint32_t v = w[n][1 + j]; if ((v & 3) == 3 || (!(v & 3) && (v >> 8 & 1 || (v >> 2 & 63) >= REGS))) return 0; if (j >= q) set_src(n, j, kNone); }
    }
    if (!n || p != patches) return 0;
    w[n - 1][0] &= ~1u; find_live(); start_at_zero(); close_up();
    for (int t = 0; t < 8; t++) { changes = 0; read_through(); work_out(); find_live(); close_up(); drop_limits(); join_parts(); find_live(); join_sums(); join_copies(); close_up(); if (!changes) break; }
    if (!end_well()) return 0; int added = gone[n - 1] == 2; if (added) gone[n - 1] = 0; find_live();
    // forwards: a span is from where a register is first written to where nothing in it is needed any more
    int cur[REGS]; for (int r = 0; r < REGS; r++) { cur[r] = -1; if (live[0][r]) { sp[ns] = (Span){ -1, -1, ns, -1 }; cur[r] = ns++; } }
    for (int i = 0; i < n; i++) {
        if (gone[i]) continue;
        for (int j = 0, q = operands(OP(i)); j < q; j++) { in[i][j] = -1; if (!(w[i][1 + j] & 3)) { int r = w[i][1 + j] >> 2 & 63; if (cur[r] < 0) { sp[ns] = (Span){ -1, i, ns, -1 }; cur[r] = ns++; } in[i][j] = cur[r]; sp[cur[r]].to = i; } }
        out[i] = -1; if (OP(i) == KIL || NOWHERE(i)) continue;
        int d = TO(i); if (!live[i][d] || !(live[i + 1][d] & ~MASK(i))) { sp[ns] = (Span){ i, i, ns, -1 }; cur[d] = ns++; }  // nothing of it is needed, or all that is needed later is written here
        out[i] = cur[d]; if (sp[cur[d]].to < i) sp[cur[d]].to = i;
    }
    if (cur[0] < 0) return 0; sp[cur[0]].to = n; int result = cur[0];
    // a copy of something not needed after it: one register for both
    for (int i = 0; i < n; i++) {
        if (gone[i] || (added && i == n - 1) || OP(i) != MOV || w[i][1] & 3 || SAT(i) || SETS_CC(i) || w[i][1] >> 17 & 1 || w[i][1] >> 29 & 1 || SCALE(i) || out[i] < 0) continue;
        int m = MASK(i), ok = 1; for (int c = 0; c < 4; c++) if (m >> c & 1 && (int)(w[i][1] >> (9 + 2 * c) & 3) != c) ok = 0;
        int a = top_of(sp, in[i][0]), b = top_of(sp, out[i]); if (!ok || (a != b && (sp[a].to != i || sp[b].from != i))) continue;
        int last = 1; for (int j = i + 1; j < n; j++) if (!gone[j]) last = 0;
        if (last) { int e = i - 1; while (e >= 0 && gone[e]) e--; if (e < 0 || OP(e) == KIL || NOWHERE(e)) continue; }
        if (a != b) { sp[a].to = sp[b].to; sp[b].same = a; } gone[i] = 1;
    }
    static int order[MOST * 2 + REGS]; int no = 0; result = top_of(sp, result); sp[result].reg = 0;
    for (int i = 0; i < ns; i++) if (sp[i].same == i && i != result) { int j = no++; while (j && sp[order[j - 1]].from > sp[i].from) { order[j] = order[j - 1]; j--; } order[j] = i; }
    for (int x = 0; x < no; x++) {
        Span *s = &sp[order[x]]; uint64_t taken = (s->to > sp[result].from && s->from < sp[result].to) || s->from == sp[result].from;
        for (int y = 0; y < x; y++) { Span *t = &sp[order[y]]; if ((s->to > t->from && s->from < t->to) || s->from == t->from) taken |= 1ull << t->reg; }
        s->reg = 0; while (taken >> s->reg & 1) s->reg++;
    }
    int size = 0, top = 1; for (int i = 0; i < n; i++) if (!gone[i]) size += has_type(i, 2) ? 8 : 4;
    if (size > count) return 0;     // room for as much as there was
    int to = 0, np = 0, end = 0;
    for (int i = 0; i < n; i++) {
        if (gone[i]) continue; int k = has_type(i, 2);
        if (out[i] >= 0) { int r = sp[top_of(sp, out[i])].reg; w[i][0] = (w[i][0] & ~(63u << 1)) | (uint32_t)r << 1; if (r > top) top = r; }
        for (int j = 0, q = operands(OP(i)); j < 3; j++) { if (w[i][1 + j] & 3) continue; int r = j < q ? sp[top_of(sp, in[i][j])].reg : 0; w[i][1 + j] = (w[i][1 + j] & ~(63u << 2)) | (uint32_t)r << 2; if (r > top) top = r; }
        if (k && num_of[i] >= 0) { numbers[np].word = to + 4; numbers[np++].id = num_of[i]; }
        end = to; for (int j = 0; j < (k ? 8 : 4); j++) words[to++] = halves(w[i][j]);
    }
    if (how_many) *how_many = np; words[end] |= halves(1); *regs = (top + 2) & ~1; return to;
}
