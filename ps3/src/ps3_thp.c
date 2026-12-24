// See ps3_thp.h. The arithmetic is that of sms-pc-port's port_thp_idct (MIT, decomp-patches/thp-01), step for step and
// never fused, so that every pixel comes out the same.
#include "../thp/ps3_thp.h"
#include <math.h>
#include <string.h>
#ifdef __ALTIVEC__
#include <altivec.h>
#endif

enum { LOOK = 10 };
static struct { uint16_t quick[1 << LOOK]; const int32_t *maxCode, *valPtr; const uint8_t* values; } s_tab[4];
static const uint8_t s_order[80] = {
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
    63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63};

// Every start of LOOK bits: the code's length and what it stands for; 0 when the code is longer
void thp_table(int tab, const int32_t* maxCode, const int32_t* valPtr, const uint8_t* values) {
    uint16_t* q = s_tab[tab].quick;
    uint32_t at = 0;
    s_tab[tab].maxCode = maxCode; s_tab[tab].valPtr = valPtr; s_tab[tab].values = values;
    while (at < 1u << LOOK) {
        uint32_t l = 1, n = 1;
        uint16_t e = 0;
        for (; l <= LOOK; l++) {
            const int32_t code = at >> (LOOK - l);
            if (code <= maxCode[l]) { e = l << 8 | values[code + valPtr[l]]; n = 1u << (LOOK - l); break; }
        }
        for (; n && at < 1u << LOOK; n--) q[at++] = e;
    }
}

static inline uint32_t word(const uint8_t* p) {
#ifdef __ALTIVEC__
    return *(const uint32_t*)p;
#else
    return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
#endif
}

typedef struct { uint64_t bits; int n; const uint8_t* next; } Bits;  // the next bit is the highest; at least 32 are there
#define FILL(b) do { if ((b).n < 32) { (b).bits |= (uint64_t)word((b).next) << (32 - (b).n); (b).next += 4; (b).n += 32; } } while (0)
#define SKIP(b, k) ((b).bits <<= (k), (b).n -= (k))

static uint32_t longCode(Bits* b, int tab) {
    int l;
    for (l = LOOK + 1; l <= 16; l++) {
        const int32_t code = (int32_t)(b->bits >> (64 - l));
        if (code <= s_tab[tab].maxCode[l]) { SKIP(*b, l); return s_tab[tab].values[code + s_tab[tab].valPtr[l]]; }
    }
    SKIP(*b, 16);
    return 0;
}
#define CODE(b, tab, s) do { const uint32_t e_ = s_tab[tab].quick[(b).bits >> (64 - LOOK)]; \
    if (e_) { SKIP(b, e_ >> 8); s = e_ & 255; } else s = longCode(&(b), tab); } while (0)

static inline int32_t value(Bits* b, uint32_t s) {
    const int32_t v = (int32_t)(b->bits >> (64 - s)), low = (int32_t)((b->bits >> 63) - 1);  // all ones when negative
    SKIP(*b, s);
    return v + (low & (1 - (1 << s)));
}

void thp_block(const uint8_t** c, uint32_t* cnt, int16_t* block, int dc, int ac, int16_t* pred) {
    const uint32_t skip = *cnt - 1;
    Bits b = {(uint64_t)word(*c) << 32 | word(*c + 4), 64, *c + 8};
    uint32_t s, k, at;
    b.bits = skip ? b.bits << skip : b.bits;
    b.n -= skip;
    memset(block, 0, 128);
    CODE(b, dc, s);
    if (s) { FILL(b); *pred = (int16_t)(*pred + value(&b, s & 15)); }
    block[0] = *pred;
    for (k = 1; k < 64; k++) {
        FILL(b);
        CODE(b, ac, s);
        k += s >> 4;
        if (s & 15) block[s_order[k]] = (int16_t)value(&b, s & 15);
        else if (s != 0xF0) break;
    }
    at = (uint32_t)(b.next - *c) * 8 - b.n;
    *c += at >> 5 << 2;
    *cnt = (at & 31) + 1;
}

typedef float Four __attribute__((vector_size(16)));
static inline Four all(float f) { const Four v = {f, f, f, f}; return v; }

// One pass over four columns
static inline __attribute__((always_inline)) void pass(Four* w) {
    const Four r2 = all(1.414213562f), a = all(1.847759065f), b = all(1.082392200f), c = all(-2.613125930f);
    Four t0 = w[0], t1 = w[2], t2 = w[4], t3 = w[6], t4 = w[1], t5 = w[3], t6 = w[5], t7 = w[7];
    Four t10 = t0 + t2, t11 = t0 - t2, t13 = t1 + t3, t12 = (t1 - t3) * r2 - t13, z5, z10, z11, z12, z13;
    t0 = t10 + t13; t3 = t10 - t13; t1 = t11 + t12; t2 = t11 - t12;
    z13 = t6 + t5; z10 = t6 - t5; z11 = t4 + t7; z12 = t4 - t7;
    t7 = z11 + z13;
    t11 = (z11 - z13) * r2;
    z5 = (z10 + z12) * a;
    t10 = b * z12 - z5;
    t12 = c * z10 + z5;
    t6 = t12 - t7; t5 = t11 - t6; t4 = t10 + t5;
    w[0] = t0 + t7; w[7] = t0 - t7; w[1] = t1 + t6; w[6] = t1 - t6;
    w[2] = t2 + t5; w[5] = t2 - t5; w[4] = t3 + t4; w[3] = t3 - t4;
}

static inline __attribute__((always_inline)) void turn(Four* a, Four* b, Four* c, Four* d) {
#ifdef __ALTIVEC__
    const vector float p = vec_mergeh((vector float)*a, (vector float)*c), q = vec_mergel((vector float)*a, (vector float)*c),
                       r = vec_mergeh((vector float)*b, (vector float)*d), s = vec_mergel((vector float)*b, (vector float)*d);
    *a = (Four)vec_mergeh(p, r); *b = (Four)vec_mergel(p, r); *c = (Four)vec_mergeh(q, s); *d = (Four)vec_mergel(q, s);
#else
    const Four p = *a, q = *b, r = *c, s = *d;
    int i;
    for (i = 0; i < 4; i++) { Four* o = i == 0 ? a : i == 1 ? b : i == 2 ? c : d; (*o)[0] = p[i]; (*o)[1] = q[i]; (*o)[2] = r[i]; (*o)[3] = s[i]; }
#endif
}
// Eight rows of two halves, l and r, on their side
static inline __attribute__((always_inline)) void side(Four* l, Four* r) {
    int i;
    turn(&l[0], &l[1], &l[2], &l[3]); turn(&l[4], &l[5], &l[6], &l[7]);
    turn(&r[0], &r[1], &r[2], &r[3]); turn(&r[4], &r[5], &r[6], &r[7]);
    for (i = 0; i < 4; i++) { const Four t = l[4 + i]; l[4 + i] = r[i]; r[i] = t; }
}

void thp_idct(const int16_t* in, const float* q, uint8_t* out, uint32_t stride) {
    Four l[8], r[8];
    int i;
    uint64_t any = 0;
    const uint64_t* w = (const uint64_t*)in;
    uint16_t rest[4];
    for (i = 2; i < 16; i++) any |= w[i];
    memcpy(rest, w, 8);
    any |= w[1] | (uint64_t)(rest[1] | rest[2] | rest[3]);
    if (!any) {  // one colour
        const float o = in[0] * q[0] * 0.125f + 128.0f;
        const long v = o <= 0 ? 0 : o >= 255 ? 255 : lrintf(o);
        const uint64_t p = (uint64_t)v * 0x0101010101010101ull;
        for (i = 0; i < 8; i++) *(uint64_t*)(out + (i >> 2) * stride + (i & 3) * 8) = p;
        return;
    }
    for (i = 0; i < 8; i++) {
#ifdef __ALTIVEC__
        const vector signed short v = vec_ld(i * 16, in);
        l[i] = (Four)vec_ctf(vec_unpackh(v), 0) * (Four)vec_ld(i * 32, q);
        r[i] = (Four)vec_ctf(vec_unpackl(v), 0) * (Four)vec_ld(i * 32 + 16, q);
#else
        int k;
        for (k = 0; k < 4; k++) { l[i][k] = in[i * 8 + k] * q[i * 8 + k]; r[i][k] = in[i * 8 + 4 + k] * q[i * 8 + 4 + k]; }
#endif
    }
    pass(l); pass(r);
    side(l, r);
    pass(l); pass(r);
    side(l, r);
    for (i = 0; i < 8; i++) { l[i] = l[i] * all(0.125f) + all(128.0f); r[i] = r[i] * all(0.125f) + all(128.0f); }
    for (i = 0; i < 8; i += 2) {
        uint8_t* const o = out + (i >> 2) * stride + (i & 2) * 8;
#ifdef __ALTIVEC__
#define WHOLE(x) vec_cts(vec_round((vector float)(x)), 0)
        vec_st(vec_packsu(vec_packs(WHOLE(l[i]), WHOLE(r[i])), vec_packs(WHOLE(l[i + 1]), WHOLE(r[i + 1]))), 0, o);
#else
        int k;
        for (k = 0; k < 16; k++) {
            const long v = lrintf((k & 4 ? r : l)[i + (k >> 3)][k & 3]);
            o[k] = v < 0 ? 0 : v > 255 ? 255 : v;
        }
#endif
    }
}
