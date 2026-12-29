// What each button of the controller does (ps3_buttons.cpp; changed on the Controls page of the settings).
#pragma once
enum Press { PRESS_CROSS, PRESS_CIRCLE, PRESS_SQUARE, PRESS_TRIANGLE, PRESS_L1, PRESS_R1, PRESS_L2, PRESS_R2, PRESSES };
// The buttons in the order above and what they do in the same order, by what is on them to begin with: there are as many of
// one as of the other, and choosing swaps two, so nothing is ever left without a button.
int button_does(int press);
int stick_soft(void);  // 0 as the game has it, 1 to 3: a small push of a stick does less and less, a full one always all
int move_with(void);  // 0 the left stick, 1 the D-pad (the stick, which may be broken, does nothing), 2 the two swapped
void buttons_start(void);  // reads what was kept
