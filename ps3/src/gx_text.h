// Online play's text over the picture (gx_text.cpp): what gx_rsx.cpp draws as a frame is shown.
#pragma once
#include <stdint.h>
#include <vector>
namespace gx {
struct TextPicture {
    std::vector<uint32_t> argb;
    int w = 0, h = 0, x = 0, y = 0;  // on the screen, in its pixels
    bool changed = false;            // its pixels are not those of the last frame
};
const int TEXTS = 12;                // 4 panels, then 8 names
// The texts to draw now over a game picture `pw` pixels wide in the middle of the screen; one with w 0 is not there.
TextPicture* textPictures(int screenW, int screenH, int pw);
}
