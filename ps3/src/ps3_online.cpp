#include "ps3_online.h"
#include "ps3_invite.h"
#include "ps3_router.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <pthread.h>
#include <unistd.h>
#include <sys/memory.h>
#include <net/net.h>
#include <net/netctl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sysmodule/sysmodule.h>
#include <sysutil/msg.h>
#include <sysutil/osk.h>
#include <sysutil/sysutil.h>
#define FILE_NAME "/dev_hdd0/game/SMSPS3001/USRDIR/online.txt"
extern "C" void ps3_to_title(void);

namespace {
const unsigned PORT = 24002;
volatile int s_state, s_wants;
volatile bool s_stop;       // hosting was given up while the way in was still being looked for
Router s_router;
char s_code[16], s_home[16], s_note[96], s_ready[96], s_name[24];
uint32_t s_to;
unsigned s_toPort;

// ---------------------------------------------------------------- the network

bool net_start() {
    static bool done, ok;
    if (done) return ok;
    done = true;
    const int m = sysModuleLoad(SYSMODULE_NET), n = netInitialize(), c = netCtlInit();
    port_log("[online] network: module %x, sockets %x, info %x\n", m, n, c);
    return ok = n >= 0;
}
uint32_t info(int what) {
    union net_ctl_info i;
    in_addr a;
    memset(&i, 0, sizeof i);
    if (netCtlGetInfo(what, &i) || !inet_aton(i.ip_address, &a)) return 0;  // the gateway is text in the same place
    return ntohl(a.s_addr);
}

void* open_thread(void*) {
    const uint32_t self = info(NET_CTL_INFO_IP_ADDRESS);
    s_code[0] = s_home[0] = 0;
    if (!self) {
        s_state = ONLINE_OFF;
        s_wants = ONLINE_NOTHING;
        online_end("There is no network connection.");
        return NULL;
    }
    invite_make(s_home, self, PORT);
    const bool opened = router_open(&s_router, self, info(NET_CTL_INFO_DEFAULT_ROUTE), PORT);
    uint32_t outside = public_address();
    const bool second = opened && outside && s_router.outside && outside != s_router.outside;  // another router beyond it
    port_log("[online] the router %s, public address %s%s\n", opened ? "lets us through" : "was not asked or said no", outside ? "known" : "not known",
             second ? ", behind a second router" : "");
    if (!outside && !address_private(s_router.outside)) outside = s_router.outside;
    if (outside) invite_make(s_code, outside, opened ? s_router.opened : PORT);
    if (!outside) snprintf(s_ready, sizeof s_ready, "Only friends on your own network can join: the internet did not answer.");
    else if (opened && !second) snprintf(s_ready, sizeof s_ready, "Friends join your game with this code. Everything is ready.");
    else if (second) snprintf(s_ready, sizeof s_ready, "Forward UDP port %u on your internet provider's router so friends can join.", s_router.opened);
    else snprintf(s_ready, sizeof s_ready, "Forward UDP port %u on your router to %u.%u.%u.%u so friends can join.", PORT, self >> 24, self >> 16 & 255, self >> 8 & 255, self & 255);
    if (s_stop) {
        router_close(&s_router);
        s_state = ONLINE_OFF;
        return NULL;
    }
    // the way in only needs a word when the player has to do something
    if (opened && !second && outside) snprintf(s_note, sizeof s_note, "Ready. Close this menu to open your game to friends.");
    else snprintf(s_note, sizeof s_note, "%s", s_ready);
    s_wants = ONLINE_HOST;
    s_state = ONLINE_OPEN;
    return NULL;
}
void* close_thread(void*) { router_close(&s_router); s_state = ONLINE_OFF; return NULL; }
bool start(void* (*f)(void*)) {
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 128 << 10);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_t t;
    return pthread_create(&t, &a, f, NULL) == 0;
}

// ---------------------------------------------------------------- the console's messages and keyboard

char s_say[256];
volatile bool s_sayWaits, s_message;
int s_hold;                 // frames the press that answered is still kept from the game
void message_done(msgButton b, void* join) {
    s_message = false;
    s_hold = 20;
    if (join && b == MSG_DIALOG_BTN_YES) {
        s_state = ONLINE_JOINING;
        s_wants = ONLINE_JOIN;
        ps3_to_title();
    }
}
void say(const char* text) { snprintf(s_say, sizeof s_say, "%s", text); s_sayWaits = true; }

enum { IDLE, OPEN, CLOSING };
enum { CHARS = 32 };
int s_keys;
bool s_forCode;
volatile bool s_keysDone, s_keysGone;
sys_mem_container_t s_keysMemory;
u16 s_title[40], s_first[CHARS + 1], s_typed[CHARS + 1];
oskCallbackReturnParam s_result;
void on_event(u64 status, u64, void*) {
    if (status == SYSUTIL_OSK_DONE) s_keysDone = true;
    else if (status == SYSUTIL_OSK_UNLOADED) s_keysGone = true;
}
void widen(u16* out, int size, const char* in) { int n = 0; for (; in[n] && n < size - 1; n++) out[n] = (uint8_t)in[n]; out[n] = 0; }

void keyboard(bool code, const char* title, const char* first, int most) {
    if (s_keys != IDLE || s_message) return;
    static bool asked;
    if (!asked) asked = sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT1, on_event, NULL) == 0;
    s_forCode = code;
    widen(s_title, 40, title);
    widen(s_first, CHARS + 1, first);
    oskParam p;
    oskInputFieldInfo f;
    memset(&p, 0, sizeof p);
    memset(&f, 0, sizeof f);
    p.allowedPanels = p.firstViewPanel = OSK_PANEL_TYPE_DEFAULT_NO_JAPANESE;
    p.prohibitFlags = OSK_PROHIBIT_RETURN;
    f.message = s_title;
    f.startText = s_first;
    f.maxLength = most;
    s_keysDone = s_keysGone = false;
    // A console's keyboard likes to have 8 MB. With less, only its full layout is asked for
    int r = -1, mb = 8;
    for (; mb >= 4; mb--) if (!(r = sysMemContainerCreate(&s_keysMemory, mb << 20))) break;
    if (!r) {
        oskSetInitialInputDevice(OSK_DEVICE_PAD);
        oskSetKeyLayoutOption(mb == 8 ? OSK_10KEY_PANEL | OSK_FULLKEY_PANEL : OSK_FULLKEY_PANEL);
        oskSetInitialKeyLayout(OSK_INITIAL_FULLKEY_PANEL);
        oskSetLayoutMode(OSK_LAYOUTMODE_HORIZONTAL_ALIGN_CENTER | OSK_LAYOUTMODE_VERTICAL_ALIGN_CENTER);
        r = oskLoadAsync(s_keysMemory, &p, &f);
        if (r) sysMemContainerDestroy(s_keysMemory);
    }
    if (r) { port_log("[online] the keyboard did not open: %x\n", r); say("The keyboard could not be opened. Free some memory by turning HD textures off."); }
    else s_keys = OPEN;
}

void load() {
    if (s_name[0]) return;
    if (FILE* f = fopen(FILE_NAME, "rb")) {
        char line[64];
        while (fgets(line, sizeof line, f)) if (!strncmp(line, "name=", 5)) { line[strcspn(line, "\r\n")] = 0; snprintf(s_name, sizeof s_name, "%s", line + 5); }
        fclose(f);
    }
    if (!s_name[0]) {
        char user[SYSUTIL_SYSTEMPARAM_CURRENT_USERNAME_SIZE + 1] = "";
        sysUtilGetSystemParamString(SYSUTIL_SYSTEMPARAM_ID_CURRENT_USERNAME, user, SYSUTIL_SYSTEMPARAM_CURRENT_USERNAME_SIZE);
        int n = 0;
        for (const char* c = user; *c && n < 16; c++) if (*c >= ' ' && *c <= '~' && !strchr("%<>@#+", *c)) s_name[n++] = *c;  // some are pictures of buttons in the game's font
        s_name[n] = 0;
        if (!n) strcpy(s_name, "Player");
    }
}
void typed() {
    char text[CHARS + 1];
    int n = 0;
    for (int i = 0; i < CHARS && s_typed[i]; i++) if (s_typed[i] >= ' ' && s_typed[i] <= '~') text[n++] = (char)s_typed[i];
    while (n && text[n - 1] == ' ') n--;
    text[n] = 0;
    const char* from = text;
    while (*from == ' ') from++;
    if (!*from) return;
    if (s_forCode) {
        switch (invite_read(from, &s_to, &s_toPort)) {
        case 1: {
            const msgType yesno = msgType(MSG_DIALOG_NORMAL | MSG_DIALOG_BTN_TYPE_YESNO | MSG_DIALOG_DEFAULT_CURSOR_NO);
            s_message = true;
            if (msgDialogOpen2(yesno, "Join this game?\nAnything you have not saved will be lost. Your own save files stay as they are.", message_done, (void*)1, NULL)) s_message = false;
            break; }
        case -1: say("That code has a mistake in it. Check it with the host."); break;
        default: say("That is not an invite code. A code has 12 letters and digits, such as ABCD-EFGH-JKMN.");
        }
        return;
    }
    char name[24];
    for (n = 0; *from && n < 16; from++) if (!strchr("%<>@#+", *from)) name[n++] = *from;
    name[n] = 0;
    if (!n) return;
    strcpy(s_name, name);
    if (FILE* f = fopen(FILE_NAME, "wb")) { fprintf(f, "name=%s\n", s_name); fclose(f); }
}
}

extern "C" {
int online_state(void) { return s_state; }
int online_wants(void) { return s_wants; }
void online_taken(void) { s_wants = ONLINE_NOTHING; }
const char* online_code(void) { return s_code; }
const char* online_home_code(void) { return s_home; }
const char* online_note(void) { return s_note; }
const char* online_name(void) { load(); return s_name; }

void online_host(void) {
    if (s_state != ONLINE_OFF) return;
    snprintf(s_note, sizeof s_note, "Finding the way in from the internet. This takes a few seconds.");
    s_stop = false;
    s_state = ONLINE_OPENING;
    if (!net_start() || !start(open_thread)) { s_state = ONLINE_OFF; say("The network could not be started."); }
}
void online_join(void) { if (s_state == ONLINE_OFF) keyboard(true, "Invite code", "", 24); }
void online_ask_name(void) { load(); keyboard(false, "Your name", s_name, 16); }
void online_leave(void) {
    if (s_state == ONLINE_OPENING) { s_stop = true; return; }
    if (s_wants == ONLINE_NOTHING && s_state != ONLINE_OFF) s_wants = ONLINE_LEAVE;
    else if (s_state == ONLINE_OPEN) online_end("");  // it had not begun
}

void online_begin(void) {
    const bool host = s_state == ONLINE_OPEN;
    char port[8], to[32];
    load();
    if (!net_start()) port_log("[online] no network\n");
    setenv("SMS_MULTIPLAYER", host ? "host" : "join", 1);
    snprintf(port, sizeof port, "%u", host ? PORT : s_toPort);
    setenv("SMS_MULTIPLAYER_PORT", port, 1);
    snprintf(to, sizeof to, "%u.%u.%u.%u", s_to >> 24, s_to >> 16 & 255, s_to >> 8 & 255, s_to & 255);
    setenv("SMS_MULTIPLAYER_ADDRESS", to, 1);
    setenv("SMS_MULTIPLAYER_NAME", s_name, 1);
    setenv("SMS_MULTIPLAYER_VERSIONS", "drift", 1);  // PCs too, whatever their build, when they speak the same protocol
    if (host) snprintf(s_note, sizeof s_note, "%s", s_ready);
    s_wants = ONLINE_NOTHING;
    port_log("[online] %s\n", host ? "hosting" : "joining");
}
void online_end(const char* why) {
    port_log("[online] over: %s\n", why);
    setenv("SMS_MULTIPLAYER", "off", 1);
    s_wants = ONLINE_NOTHING;
    if (why[0]) say(why);
    s_state = ONLINE_OPENING;
    snprintf(s_note, sizeof s_note, "Closing the game.");
    if (!s_router.opened || !start(close_thread)) s_state = ONLINE_OFF;
}

int online_update(void) {
    if (s_keys == OPEN && s_keysDone) {
        memset(&s_result, 0, sizeof s_result);
        memset(s_typed, 0, sizeof s_typed);
        s_result.len = CHARS;
        s_result.str = s_typed;
        s_keys = CLOSING;
        const int r = oskUnloadAsync(&s_result);
        if (r) { port_log("[online] the keyboard did not close: %x\n", r); s_result.res = OSK_ABORT; s_keysGone = true; }
    } else if (s_keys == CLOSING && s_keysGone) {
        sysMemContainerDestroy(s_keysMemory);
        s_keys = IDLE;
        s_hold = 20;
        if (s_result.res == OSK_OK) typed();
    }
    if (s_sayWaits && !s_message && s_keys == IDLE) {
        s_message = true;
        if (msgDialogOpen2(msgType(MSG_DIALOG_NORMAL | MSG_DIALOG_BTN_TYPE_OK), s_say, message_done, NULL, NULL)) s_message = false;  // another is open: again next frame
        else s_sayWaits = false;
    }
    if (s_hold) s_hold--;
    return s_keys != IDLE || s_message || s_hold;
}
}
