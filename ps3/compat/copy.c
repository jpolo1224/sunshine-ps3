// memcpy, memmove and memcmp for the PS3. The toolkit's own go one byte at a time unless both sides are at multiples of 8,
// and most of what a game hands to the RSX is at multiples of 4. These write 16 bytes at once wherever the source is.
#include <stddef.h>
#include <stdint.h>
#ifdef COPY_TEST
#include COPY_TEST
#else
#include <altivec.h>
#endif
typedef uint32_t __attribute__((may_alias)) W;
typedef vector unsigned char V;
#define PLAIN __attribute__((optimize("no-tree-loop-distribute-patterns")))     // or the compiler makes a call to memcpy of its loops
// Forwards: also right for two places that overlap, where `to` is the lower one: everything is read before it is written over
PLAIN void *memcpy(void *restrict to, const void *restrict from, size_t n) {
    uint8_t *d = to; const uint8_t *s = from;
    if (n >= 32) {
        while ((uintptr_t)d & 3) { *d++ = *s++; n--; }
        if (!((uintptr_t)s & 3)) while ((uintptr_t)d & 15) { *(W *)d = *(const W *)s; d += 4; s += 4; n -= 4; }
        else while ((uintptr_t)d & 15) { *d++ = *s++; n--; }
        if (!((uintptr_t)s & 15)) {
            for (; n >= 64; n -= 64, s += 64, d += 64) {
                __builtin_prefetch(s + 384); V a = vec_ld(0, s), b = vec_ld(16, s), c = vec_ld(32, s), e = vec_ld(48, s);
                vec_st(a, 0, d); vec_st(b, 16, d); vec_st(c, 32, d); vec_st(e, 48, d);
            }
            for (; n >= 16; n -= 16, s += 16, d += 16) vec_st(vec_ld(0, s), 0, d);
        } else if (n >= 16) {
            V by = vec_lvsl(0, s), last = vec_ld(0, s);          // s + 16 is never past the block with the last byte wanted
            for (; n >= 64; n -= 64, s += 64, d += 64) {
                __builtin_prefetch(s + 384); V a = vec_ld(16, s), b = vec_ld(32, s), c = vec_ld(48, s), e = vec_ld(64, s);
                vec_st(vec_perm(last, a, by), 0, d); vec_st(vec_perm(a, b, by), 16, d); vec_st(vec_perm(b, c, by), 32, d); vec_st(vec_perm(c, e, by), 48, d); last = e;
            }
            for (; n >= 16; n -= 16, s += 16, d += 16) { V a = vec_ld(16, s); vec_st(vec_perm(last, a, by), 0, d); last = a; }
        }
    }
    if (!(((uintptr_t)d | (uintptr_t)s) & 3)) for (; n >= 4; n -= 4, d += 4, s += 4) *(W *)d = *(const W *)s;
    while (n) { *d++ = *s++; n--; }
    return to;
}
PLAIN void *memmove(void *to, const void *from, size_t n) {
    if ((uintptr_t)to - (uintptr_t)from >= n) return memcpy(to, from, n);        // apart, or `to` the lower one
    uint8_t *d = (uint8_t *)to + n; const uint8_t *s = (const uint8_t *)from + n;
    if (!(((uintptr_t)d ^ (uintptr_t)s) & 3)) { while (n && (uintptr_t)d & 3) { *--d = *--s; n--; } for (; n >= 4; n -= 4) { d -= 4; s -= 4; *(W *)d = *(const W *)s; } }
    while (n) { *--d = *--s; n--; }
    return to;
}
PLAIN int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *p = a, *q = b;
    if (!(((uintptr_t)p | (uintptr_t)q) & 3)) for (; n >= 4 && *(const W *)p == *(const W *)q; n -= 4) { p += 4; q += 4; }
    for (; n; n--, p++, q++) if (*p != *q) return *p - *q;
    return 0;
}
