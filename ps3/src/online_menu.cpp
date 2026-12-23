// The Online page of the pause menu's settings.
#include "port_settings.h"
#include "ps3_online.h"
#include <cstdio>
#include <cstdlib>
extern "C" int mpg_role(void);
extern "C" unsigned mp_players(void);

namespace {
int one(void) { return 2; }
int zero(void) { return 0; }
int nothing(int) { return 1; }
int off(void) { return online_state() == ONLINE_OFF; }
int opening(void) { return online_state() == ONLINE_OPENING; }
int hosting(void) { return online_state() == ONLINE_OPEN; }
int coded(void) { return hosting() && online_code()[0]; }
int home(void) { return hosting() && online_home_code()[0]; }
int playing(void) { return mpg_role() != 0; }
int joined(void) { return online_state() == ONLINE_JOINING; }
const char* host_value(int) { return "Start"; }
const char* wait_value(int) { return "One moment"; }
const char* join_value(int) { return "Enter Code"; }
const char* name_value(int) { return online_name(); }
const char* code_value(int) { return online_code(); }
const char* home_value(int) { return online_home_code(); }
const char* stop_value(int) { return "Leave"; }
const char* close_value(int) { return "Close"; }
const char* count_value(int) {
    static char t[8];
    snprintf(t, sizeof t, "%d of 8", __builtin_popcount(mp_players()));
    return t;
}
int single(void) { return 1; }
const char* alone_value(int) { return "Sunshine Only"; }
int host_set(int) { online_host(); return 1; }
int join_set(int) { online_join(); return 1; }
int name_set(int) { online_ask_name(); return 1; }
int leave_set(int) { online_leave(); return 1; }

// no id: what these show is not kept with the other settings
const PortSetting kOnline[] = {
    {NULL, PORT_SETTINGS_PAGE_ONLINE, 10, "Host Game", "Friends play in your game, with your save. This area starts again when it opens.", 0, off, one, host_value, zero, host_set},
    {NULL, PORT_SETTINGS_PAGE_ONLINE, 12, "Host Game", online_note(), 0, opening, single, wait_value, zero, nothing},
    {NULL, PORT_SETTINGS_PAGE_ONLINE, 14, "Invite Code", online_note(), 0, coded, single, code_value, zero, nothing},
    {NULL, PORT_SETTINGS_PAGE_ONLINE, 16, "Same Network Code", "For friends in your home, on the same network as you.", 0, home, single, home_value, zero, nothing},
    {NULL, PORT_SETTINGS_PAGE_ONLINE, 18, "Join Game", "Type the host's invite code. Your own saves stay as they are.", 0, off, one, join_value, zero, join_set},
    {NULL, PORT_SETTINGS_PAGE_ONLINE, 20, "Players", "How many are in this game.", 0, playing, single, count_value, zero, nothing},
    {NULL, PORT_SETTINGS_PAGE_ONLINE, 22, "Your Name", "What other players see above you.", 0, off, one, name_value, zero, name_set},
    {NULL, PORT_SETTINGS_PAGE_ONLINE, 40, "Close Game", "Ends the game for everyone who joined. You play on alone.", 0, hosting, one, close_value, zero, leave_set},
    {NULL, PORT_SETTINGS_PAGE_ONLINE, 42, "Leave Game", "Back to the title screen and your own saves.", 0, joined, one, stop_value, zero, leave_set},
};
const PortSetting kAlone[] = {
    {NULL, PORT_SETTINGS_PAGE_ONLINE, 10, "Online Play", "Super Mario Eclipse is for one player. Choose Super Mario Sunshine when the game starts to play with friends.", 0, off, single, alone_value, zero, nothing},
};
}
extern "C" const PortSetting* ps3_online_settings(int* count) {
    const char* mods = getenv("SMS_CODE_MODS");  // Super Mario Eclipse
    if (mods && *mods == '1') { *count = 1; return kAlone; }
    *count = sizeof kOnline / sizeof kOnline[0];
    return kOnline;
}
