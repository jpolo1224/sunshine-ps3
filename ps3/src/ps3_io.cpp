// Controllers and sound. The port asks SDL for both; these are the few calls it makes, on the PS3's own libraries.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <pthread.h>
#include <unistd.h>
#include <audio/audio.h>
#include <sysutil/msg.h>
#include <io/pad.h>
#include <lv2/thread.h>
#include <sys/thread.h>
extern "C" void port_log(const char* fmt, ...);
#include "ps3_buttons.h"
#include "ps3_online.h"

// ---------------------------------------------------------------- controllers, as SDL's events

union SDL_Event;
namespace {
enum { AXIS = 0x650, DOWN = 0x651, UP = 0x652, REMOVED = 0x654 };
struct AxisEvent { uint32_t type, time; int32_t which; uint8_t axis, p[3]; int16_t value; uint16_t p4; };
struct ButtonEvent { uint32_t type, time; int32_t which; uint8_t button, state, p[2]; };
struct DeviceEvent { uint32_t type, time; int32_t which; };

enum { PADS = 4, BUTTONS = 15 };
struct Pad {
    bool here, pressed, light;  // light: its triggers have shown how far they are pressed
    padData data;
    int16_t axis[6];
    bool button[BUTTONS];
} s_pad[PADS];
void (*s_send)(const SDL_Event*);
int s_last, s_connected;
int s_motor = -1;

void send(const void* e) { s_send((const SDL_Event*)e); }

int16_t stick(unsigned v) {
    const int a = ((int)(v & 255) - 128) * 257;
    return a > 32767 ? 32767 : a < -32767 ? -32767 : a;
}
// A trigger counts as all the way down a little before the end: a DualShock 3 needs real force to reach it
int16_t trigger(Pad& p, bool down, unsigned pressure) {
    pressure &= 255;
    if (pressure) p.light = true;
    if (!p.light) return down ? 32767 : 0;
    const int v = (int)pressure * 32767 / 200;
    return v > 32767 ? 32767 : v;
}
void put_axis(int i, int axis, int16_t v) {
    if (s_pad[i].axis[axis] == v) return;
    s_pad[i].axis[axis] = v;
    AxisEvent e;
    memset(&e, 0, sizeof e);
    e.type = AXIS; e.which = i; e.axis = axis; e.value = v;
    if (v > 16000 || v < -16000) s_last = i;
    send(&e);
}
void put_button(int i, int button, bool down) {
    if (s_pad[i].button[button] == down) return;
    s_pad[i].button[button] = down;
    ButtonEvent e;
    memset(&e, 0, sizeof e);
    e.type = down ? DOWN : UP; e.which = i; e.button = button; e.state = down;
    if (down) s_last = i;
    send(&e);
}
// Stick Sensitivity: behind the game's own dead middle (15 of 100) a push counts for less, by a curve that ends at a full one
void soften(int& x, int& y) {
    static const float bend[] = {1.0f, 1.5f, 2.0f, 2.6f}; constexpr float DEAD = 0.15f; const int s = stick_soft(); if (!s) return;
    const float r = sqrtf(float(x) * x + float(y) * y) / 32767.0f; if (r <= DEAD || r >= 1.0f) return;
    const float k = (DEAD + (1.0f - DEAD) * powf((r - DEAD) / (1.0f - DEAD), bend[s])) / r; x = int(x * k); y = int(y * k);
}
void put_pad(int i) {
    Pad& p = s_pad[i];
    const padData& d = p.data;
    // Each does what the player has chosen for it: the port hears of the button that does this by itself
    const bool down[PRESSES] = {d.BTN_CROSS != 0, d.BTN_CIRCLE != 0, d.BTN_SQUARE != 0, d.BTN_TRIANGLE != 0, d.BTN_L1 != 0, d.BTN_R1 != 0, d.BTN_L2 != 0, d.BTN_R2 != 0};
    bool does[PRESSES] = {}; int16_t far[PRESSES] = {};
    for (int b = 0; b < PRESSES; b++) {
        const int to = button_does(b);
        does[to] = down[b];
        far[to] = b == PRESS_L2 ? trigger(p, d.BTN_L2, d.PRE_L2) : b == PRESS_R2 ? trigger(p, d.BTN_R2, d.PRE_R2) : down[b] ? 32767 : 0;
    }
    put_button(i, 0, does[PRESS_CROSS]); put_button(i, 1, does[PRESS_CIRCLE]); put_button(i, 2, does[PRESS_SQUARE]); put_button(i, 3, does[PRESS_TRIANGLE]);
    put_button(i, 4, d.BTN_SELECT); put_button(i, 6, d.BTN_START); put_button(i, 7, d.BTN_L3); put_button(i, 8, d.BTN_R3);
    put_button(i, 9, does[PRESS_L1]); put_button(i, 10, does[PRESS_R1]);
    int x = stick(d.ANA_L_H), y = stick(d.ANA_L_V), cx = stick(d.ANA_R_H), cy = stick(d.ANA_R_V); soften(x, y); soften(cx, cy); bool up = d.BTN_UP, dn = d.BTN_DOWN, left = d.BTN_LEFT, right = d.BTN_RIGHT;
    if (move_with()) {  // the D-pad pushes the stick all the way; what the stick itself does is nothing, or the D-pad's
        const int h = right - left, v = dn - up, far = h && v ? 23170 : 32767, was_x = x, was_y = y; const bool swapped = move_with() == 2;
        x = h * far; y = v * far;
        left = swapped && was_x < -16000; right = swapped && was_x > 16000; up = swapped && was_y < -16000; dn = swapped && was_y > 16000;
    }
    put_button(i, 11, up); put_button(i, 12, dn); put_button(i, 13, left); put_button(i, 14, right);
    put_axis(i, 0, x); put_axis(i, 1, y);
    put_axis(i, 2, cx); put_axis(i, 3, cy);
    put_axis(i, 4, far[PRESS_L2]); put_axis(i, 5, far[PRESS_R2]);
}
void let_go(int i) {
    for (int k = 0; k < BUTTONS; k++) put_button(i, k, false);
    for (int k = 0; k < 6; k++) put_axis(i, k, 0);
}
}  // namespace

extern "C" {
void sms_gx_set_event_callback(void (*cb)(const SDL_Event*)) {
    s_send = cb;
    const int r = ioPadInit(7);
    port_log("[pad] controllers: %x\n", r);
}

// QUIT GAME in the pause menu: asks, and then does what holding B, X and START does on a GameCube, back to the title.
// The PS button is there to leave the game itself.
extern uint16_t gResetFlag __asm__("_ZN13TMarioGamePad10mResetFlagE");
static volatile bool s_asking;
static int s_settle;  // the press that answered is not the game's
static void answered(msgButton b, void*) {
    s_asking = false;
    s_settle = 20;
    if (b == MSG_DIALOG_BTN_YES) { port_log("[pad] back to the title\n"); gResetFlag |= 15; }
}
void ps3_to_title(void) { gResetFlag |= 15; }
int GXPC_RequestQuit(void) {
    if (s_asking) return 1;
    s_asking = true;
    const msgType type = msgType(MSG_DIALOG_NORMAL | MSG_DIALOG_BTN_TYPE_YESNO | MSG_DIALOG_DEFAULT_CURSOR_NO);
    if (msgDialogOpen2(type, "Go back to the title screen?\nAnything you have not saved will be lost.", answered, NULL, NULL)) {
        port_log("[pad] the question could not be shown\n");
        s_asking = false;
    }
    return 1;
}

// The system's own bar, for a wait that would otherwise look like a hang. percent below 0: gone again.
void ps3_progress(const char* text, int percent) {
    static bool open;
    static int at;
    if (percent < 0) {
        if (open) { msgDialogAbort(); s_settle = 20; }
        open = false;
        return;
    }
    if (!open) {
        if (s_asking || msgDialogOpen2(msgType(MSG_DIALOG_MUTE_ON | MSG_DIALOG_SINGLE_PROGRESSBAR | MSG_DIALOG_DISABLE_CANCEL_ON), text, NULL, NULL, NULL)) return;
        open = true;
        at = 0;
    }
    if (percent > at) { msgDialogProgressBarInc(MSG_PROGRESSBAR_INDEX0, percent - at); at = percent; }
}

void sms_gx_pump_events(void) {
    if (!s_send) return;
    static padInfo info;
    if (ioPadGetInfo(&info)) return;
    if (s_settle) s_settle--;
    const bool online = online_update();
    const bool taken = online || (info.info & 1) || s_asking || s_settle;  // the PS button's menu is open, or the question is
    s_connected = 0;
    for (int i = 0; i < PADS; i++) {
        Pad& p = s_pad[i];
        const bool here = info.status[i] & 1;
        if (here && !p.here) {
            memset(&p, 0, sizeof p);
            p.here = true;
            p.pressed = ioPadSetPressMode(i, PAD_PRESS_MODE_ON) == 0;
            port_log("[pad] controller %d is here%s\n", i + 1, p.pressed ? "" : " (no pressure)");
        } else if (!here && p.here) {
            let_go(i);
            p.here = false;
            DeviceEvent e = {REMOVED, 0, i};
            send(&e);
            port_log("[pad] controller %d is gone\n", i + 1);
        }
        if (!here) continue;
        s_connected++;
        static padData now;
        const bool fresh = ioPadGetData(i, &now) == 0 && now.len > 0;  // a length of 0: nothing changed
        if (fresh) p.data = now;
        if (taken) let_go(i);
        else if (p.data.len > 0) put_pad(i);
    }
}

int sms_gx_rumble(unsigned short strength) {
    if (!s_pad[s_last].here) return 0;
    const int v = strength >> 8;
    if (v == s_motor) return 1;
    s_motor = v;
    padActParam act;
    memset(&act, 0, sizeof act);
    act.large_motor = v;
    ioPadSetActDirect(s_last, &act);
    return 1;
}
void sms_gx_rumble_shutdown(void) { sms_gx_rumble(0); }
int GXPC_ControllerCount(void) { return s_connected; }
int GXPC_ControllerType(int) { return 3; }  // SDL's number for a PS3 controller
}

// ---------------------------------------------------------------- sound, as SDL's audio device

namespace {
struct AudioSpec {
    int freq;
    uint16_t format;
    uint8_t channels, silence;
    uint16_t samples, padding;
    uint32_t size;
    void (*callback)(void* user, uint8_t* stream, int len);
    void* user;
};
AudioSpec s_spec;
audioPortConfig s_config;
volatile bool s_paused = true;
char s_error[64] = "none";
enum { AHEAD = 4, MOST = 1024 };  // blocks of 256 frames kept ready of the port's 8
int16_t s_in[MOST + 1][2];        // the last frame of the buffer before, then a buffer

// The port plays 48000 frames a second, the game makes 32000: frames between two of the game's are blended
void* play(void*) {
    sys_ppu_thread_t self;
    sysThreadGetId(&self);
    sysThreadSetPriority(self, 200);
    float* data = (float*)(uintptr_t)s_config.audioDataStart;
    const uint32_t blocks = s_config.numBlocks, size = s_spec.samples, step = (uint64_t)s_spec.freq * 65536 / 48000;
    volatile uint64_t* read = (volatile uint64_t*)(uintptr_t)s_config.readIndex;
    uint32_t block = ((uint32_t)*read + 1) % blocks, at = size << 16;
    for (;;) {
        const uint32_t ready = (block + blocks - (uint32_t)*read) % blocks;
        if (ready > AHEAD) { usleep(1000); continue; }
        float* out = data + block * AUDIO_BLOCK_SAMPLES * 2;
        if (s_paused) memset(out, 0, AUDIO_BLOCK_SAMPLES * 2 * sizeof(float));
        else for (int i = 0; i < AUDIO_BLOCK_SAMPLES; i++, at += step) {
            if (at >= size << 16) {
                at -= size << 16;
                memcpy(s_in[0], s_in[size], 4);
                s_spec.callback(s_spec.user, (uint8_t*)s_in[1], size * 4);
            }
            const int16_t *a = s_in[at >> 16], *b = s_in[(at >> 16) + 1];
            const float t = (at & 0xFFFF) / 65536.0f;
            out[i * 2] = (a[0] + (b[0] - a[0]) * t) / 32768.0f;
            out[i * 2 + 1] = (a[1] + (b[1] - a[1]) * t) / 32768.0f;
        }
        block = (block + 1) % blocks;
    }
    return NULL;
}

int sdl_init(uint32_t) { return 0; }
uint32_t sdl_open(const char*, int, const AudioSpec* want, AudioSpec* have, int) {
    uint32_t port;
    audioPortParam param;
    memset(&param, 0, sizeof param);
    param.numChannels = AUDIO_PORT_2CH;
    param.numBlocks = AUDIO_BLOCK_8;
    param.level = 1.0f;
    s_spec = *want;
    if (s_spec.samples > MOST) s_spec.samples = MOST;
    const char* step = "audioInit";
    int r = audioInit();
    if (!r) { step = "audioPortOpen"; r = audioPortOpen(&param, &port); }
    if (!r) { step = "audioGetPortConfig"; r = audioGetPortConfig(port, &s_config); }
    if (!r) { step = "audioPortStart"; r = audioPortStart(port); }
    pthread_t t;
    if (!r) { step = "a thread"; r = pthread_create(&t, NULL, play, NULL); }
    if (r) { snprintf(s_error, sizeof s_error, "%s: %x", step, r); return 0; }
    pthread_detach(t);
    if (have) *have = s_spec;
    return 1;
}
void sdl_pause(uint32_t, int on) { s_paused = on; }
void sdl_close(uint32_t) { s_paused = true; }
const char* sdl_error(void) { return s_error; }
}  // namespace

extern "C" void* ps3_sdl(const char* name) {
    static const struct { const char* name; void* fn; } calls[] = {
        {"SDL_InitSubSystem", (void*)sdl_init}, {"SDL_OpenAudioDevice", (void*)sdl_open}, {"SDL_PauseAudioDevice", (void*)sdl_pause},
        {"SDL_CloseAudioDevice", (void*)sdl_close}, {"SDL_GetError", (void*)sdl_error}};
    for (const auto& c : calls) if (!strcmp(c.name, name)) return c.fn;
    return NULL;
}
