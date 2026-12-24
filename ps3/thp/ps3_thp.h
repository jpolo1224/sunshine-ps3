// The movies' decoder for the PS3 (ps3_thp.c): the same pictures as the plain C one, with a table for the codes and
// four numbers at a time.
#ifndef PS3_THP_H
#define PS3_THP_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
void thp_table(int tab, const int32_t* maxCode, const int32_t* valPtr, const uint8_t* values);
// c: a whole word of the stream; cnt: the next bit in it, 1 to 33. Both move on.
void thp_block(const uint8_t** c, uint32_t* cnt, int16_t* block, int dc, int ac, int16_t* pred);
// in, q and out on 16 bytes; stride: one row of 8 x 4 blocks
void thp_idct(const int16_t* in, const float* q, uint8_t* out, uint32_t stride);
#ifdef __cplusplus
}
#endif
#endif
