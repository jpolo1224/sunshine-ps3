// An RSX fragment program made shorter, and with as few registers as it can do with: the RSX works on fewer pixels at a
// time the more registers a program has, whether they are in use at once or not.
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct { uint16_t word, id; } FpNumber;     // four words of the program that are filled in for each draw, and with which number
// `words` as the RSX reads them from big-endian memory, `count` of them; numbers in the order of their words, with room for
// count / 8 of them, as one can end up in more places than before. Those with
// their bit set in `within` are always between 0 and 1. Works in place, for one thread at a time. Returns how many words are left;
// 0: something in it is not known here, and nothing was changed. `regs` becomes the number of registers, always even.
int fp_tidy(uint32_t *words, int count, FpNumber *numbers, int *how_many, uint64_t within, int *regs);
#ifdef __cplusplus
}
#endif
