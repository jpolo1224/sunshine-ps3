// The drawing's own thread (gx_pipe.inc)
#pragma once
#include <stdint.h>
namespace gx {
struct State;
extern State gGame;                      // what the game has set; `g` is what the drawing has come to
enum : uint8_t { OP_CALL = 0xC1 };       // in the stream: a function and three numbers, called where the drawing gets there
typedef void (*DrawingFn)(uint32_t, uint32_t, uint32_t);
void drawingCall(DrawingFn fn, uint32_t a = 0, uint32_t b = 0, uint32_t c = 0);
bool onDrawing();                        // whether this is the drawing's thread
void drawingStart();
void gameSync(bool events = false);      // until all there is has been drawn; with `events` the game's other threads go on
void gameFlush();
void captureBegin(uint8_t* buffer, uint32_t size);
uint32_t captureEnd();
void gameReset();
extern uint32_t g_pictures;             // the game has completed so many
uint32_t gamePicture();                  // one is complete: how many so far
}
