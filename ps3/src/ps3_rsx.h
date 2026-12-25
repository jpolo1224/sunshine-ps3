// The screen, the command buffer and graphics memory (ps3_rsx.cpp), without the toolkit's headers, which do not
// go together with the game's.
#pragma once
#include <stdint.h>
#include <stddef.h>

extern uint32_t* gRsxAt;                     // where the next command goes; rsx_room() first
extern uint32_t gScreenW, gScreenH, gScreenPitch;
bool rsx_open();
void rsx_room();                             // room for 8192 words
void rsx_submit();                           // lets the RSX start on what is there
void rsx_finish();                           // waits until it has done everything
void rsx_target(uint32_t colour, uint32_t pitch, uint32_t depth, uint32_t depthPitch, uint32_t w, uint32_t h, uint32_t samples = 0);
uint32_t rsx_back_buffer();
void rsx_show(void (*meanwhile)() = nullptr);  // the back buffer, at the next retrace; a new frame begins

// Pixels that pass the depth test between begin and end, kept in one of 2048 slots; end says when it can be asked for
void rsx_count_begin();
uint32_t rsx_count_end(uint32_t slot);
uint32_t rsx_count_get(uint32_t slot, uint32_t when);
// Copies w x h pixels of 4 bytes to main memory. They are there once two more frames have been shown, until the next
// frame begins to draw. NULL: no room this frame.
const uint8_t* rsx_bring_back(uint32_t from, uint32_t pitch, uint32_t w, uint32_t h);

// Graphics memory
void* rsx_alloc(uint32_t bytes, uint32_t* offset);
// Rows laid out in tiles, which the RSX draws into with far fewer trips to memory; read and written as ever. NULL: not to be had
void* rsx_alloc_tiled(uint32_t pitch, uint32_t rows, bool depth, uint32_t* offset);
void rsx_free(void* p);
uint32_t rsx_left();                         // bytes nobody has asked for yet
// This frame's part of a buffer that starts over every other frame. reserve() first, once per draw: when there is
// no room it waits for the RSX and starts over, and the generation changes: what was put there before is gone.
bool rsx_ring_reserve(uint32_t bytes);
void* rsx_ring(uint32_t bytes, uint32_t* offset);  // 128-byte aligned
extern uint32_t gRingGeneration;
// Room for a program that is kept: it can be drawn with for as long as rsx_program_kept says so
struct ProgramPlace { uint32_t offset = 0, block = 0, turn = 0; };
void* rsx_program(uint32_t bytes, ProgramPlace* place);
bool rsx_program_kept(const ProgramPlace& place);
uint32_t rsx_blocks_filled();

static inline void rsx_cmd(uint32_t reg, uint32_t words) { *gRsxAt++ = words << 18 | reg; }
static inline void rsx_word(uint32_t v) { *gRsxAt++ = v; }
static inline void rsx_reg(uint32_t reg, uint32_t v) { rsx_cmd(reg, 1); rsx_word(v); }
