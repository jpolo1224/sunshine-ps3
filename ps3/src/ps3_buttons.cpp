// Choosing what the controller's buttons do. See ps3_buttons.h.
#include "ps3_buttons.h"
#include "../../ext/sms-pc-port/src/port_include/port_settings.h"
#include <cstdio>
extern "C" void port_log(const char* fmt, ...);
#ifndef BUTTONS_FILE
#define BUTTONS_FILE "/dev_hdd0/game/SMSPS3001/USRDIR/buttons.txt"
#endif

namespace {
int s_does[PRESSES] = {0, 1, 2, 3, 4, 5, 6, 7}, s_move, s_soft;
const char* const kMoves[] = {"Left Stick", "D-Pad", "D-Pad, Swapped"};
const char* const kSoft[] = {"Standard", "Lower", "Low", "Lowest"};
const char* const kDoes[PRESSES] = {"Jump", "Dive and Grab", "Switch Nozzle", "Look Around", "Spray Running", "Map", "Center Camera", "Spray Standing"};

void keep() {
    if (FILE* f = fopen(BUTTONS_FILE, "w")) { for (int d : s_does) fprintf(f, "%d ", d); fprintf(f, "%d %d\n", s_move, s_soft); fclose(f); }
}
int always(void) { return 1; }
int all(void) { return PRESSES; }
const char* does_value(int v) { return v >= 0 && v < PRESSES ? kDoes[v] : ""; }
template <int B> int get(void) { return s_does[B]; }
template <int B> int set(int v) {
    if (v < 0 || v >= PRESSES) return 0;
    for (int& d : s_does) if (d == v) { d = s_does[B]; break; }
    s_does[B] = v;
    keep();
    return 1;
}
bool standard() { for (int i = 0; i < PRESSES; i++) if (s_does[i] != i) return false; return true; }
int layout_count(void) { return standard() ? 1 : 2; }
const char* layout_value(int v) { return v ? "Your Own" : "Standard"; }
int layout_get(void) { return standard() ? 0 : 1; }
int layout_set(int v) { if (!v) { for (int i = 0; i < PRESSES; i++) s_does[i] = i; keep(); } return 1; }

int moves(void) { return 3; }
const char* move_value(int v) { return v >= 0 && v < 3 ? kMoves[v] : ""; }
int move_get(void) { return s_move; }
int move_set(int v) { if (v < 0 || v > 2) return 0; s_move = v; keep(); return 1; }

int softs(void) { return 4; }
const char* soft_value(int v) { return v >= 0 && v < 4 ? kSoft[v] : ""; }
int soft_get(void) { return s_soft; }
int soft_set(int v) { if (v < 0 || v > 3) return 0; s_soft = v; keep(); return 1; }

// no id: kept in a file of its own, as a change moves two buttons at once
#define PRESS(B, order, name) {NULL, PORT_SETTINGS_PAGE_CONTROLS, order, name, "What the button does. The one that did it before takes over this one's.", 0, always, all, does_value, get<B>, set<B>}
const PortSetting kButtons[] = {
    {NULL, PORT_SETTINGS_PAGE_CONTROLS, 900, "Button Layout", "Standard puts every button back. Pictures in the game show the standard buttons.", 0, always, layout_count, layout_value, layout_get, layout_set},
    PRESS(PRESS_CROSS, 901, "Cross"), PRESS(PRESS_CIRCLE, 902, "Circle"), PRESS(PRESS_SQUARE, 903, "Square"), PRESS(PRESS_TRIANGLE, 904, "Triangle"),
    PRESS(PRESS_L1, 905, "L1"), PRESS(PRESS_R1, 906, "R1"), PRESS(PRESS_L2, 907, "L2"), PRESS(PRESS_R2, 908, "R2"),
    {NULL, PORT_SETTINGS_PAGE_CONTROLS, 909, "Move With", "D-Pad: the left stick does nothing. Swapped: the left stick does what the D-pad did.", 0, always, moves, move_value, move_get, move_set},
    {NULL, PORT_SETTINGS_PAGE_CONTROLS, 910, "Stick Sensitivity", "Lower: small pushes of the sticks do less. A full push stays the same.", 0, always, softs, soft_value, soft_get, soft_set},
};
}  // namespace

int button_does(int press) { return s_does[press]; }
int move_with(void) { return s_move; }
int stick_soft(void) { return s_soft; }
void buttons_start(void) {
    FILE* f = fopen(BUTTONS_FILE, "r");
    if (!f) return;
    int d[PRESSES]; unsigned seen = 0; bool good = true;
    for (int& v : d) { good = good && fscanf(f, "%d", &v) == 1 && v >= 0 && v < PRESSES; if (good) seen |= 1u << v; }
    int m; if (good && fscanf(f, "%d", &m) == 1 && m >= 0 && m <= 2) s_move = m;  // not in files of 1.3 and before
    if (good && fscanf(f, "%d", &m) == 1 && m >= 0 && m <= 3) s_soft = m;  // nor this in those of 1.4
    fclose(f);
    if (!good || seen != (1u << PRESSES) - 1) { port_log("[pad] buttons.txt can not be used\n"); return; }
    for (int i = 0; i < PRESSES; i++) s_does[i] = d[i];
}
extern "C" const PortSetting* ps3_button_settings(int* n) { *n = sizeof kButtons / sizeof kButtons[0]; return kButtons; }
