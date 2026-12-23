#pragma once
/* How many locks one thread takes, and from where: for the log */
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
struct ps3_lock_caller { uint32_t from, count; };
extern uint32_t ps3_lock_watch, ps3_lock_count;
extern struct ps3_lock_caller ps3_lock_callers[64];
uint32_t ps3_lock_self(void);
#ifdef __cplusplus
}
#endif
