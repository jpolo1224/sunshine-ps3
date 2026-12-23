// Playing online: the console's side (ps3_online.cpp), the pause menu's page (online_menu.cpp) and what the game asks
// for (the lines patch-port.py adds to ext/multiplayer).
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
enum { ONLINE_NOTHING, ONLINE_HOST, ONLINE_JOIN, ONLINE_LEAVE };
enum { ONLINE_OFF, ONLINE_OPENING, ONLINE_OPEN, ONLINE_JOINING };

// the menu
int online_state(void);
void online_host(void);           // finds the way in from the internet, then the game may open
void online_join(void);           // asks for a code, then whether to go
void online_leave(void);
void online_ask_name(void);
const char* online_name(void);
const char* online_code(void);    // for friends anywhere, "" when the public address is not known
const char* online_home_code(void); // for friends on the same network
const char* online_note(void);

// the game
int online_wants(void);           // ONLINE_*, until it is begun or ended
void online_taken(void);          // what is wanted is on its way
void online_begin(void);          // the settings mp_config_from_env reads
void online_end(const char* why); // over; why (may be empty) is told to the player

// the controllers' side: called once a frame. 1 while the console's own keyboard or a question has them
int online_update(void);
#ifdef __cplusplus
}
#endif
