// What the PC port's start-up code asks of the PS3 (ps3_main.cpp).
#pragma once
#include <stddef.h>
#ifndef PS3_MEM1_MB
#define PS3_MEM1_MB 64
#endif
// The game's own memory, 1 MB aligned, zeroed; NULL when the console has not got it.
void* ps3_game_memory(size_t size);
// Free main memory, in KB, for the log.
unsigned ps3_free_kb(void);
// Big blocks that come and go; NULL without room
void* ps3_pages(size_t size);
void ps3_pages_free(void* p);
