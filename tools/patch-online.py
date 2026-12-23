# Playing online (part of patch-port.py). On a PC the launcher starts the game to host or to join; here the pause menu
# does, while the game runs.
M = 'ext/multiplayer/'
shutil.copy(os.path.dirname(os.path.abspath(__file__)) + '/../ps3/src/ps3_online.h', P + '/src/port_include/ps3_online.h')
# Both sides name the same build: the PC port's commit, and its date for a version
def git(*a): return subprocess.run(['git', '-C', src, '-c', 'safe.directory=*', *a], capture_output=True, text=True).stdout.strip()
commit, date = git('rev-parse', 'HEAD')[:12], git('log', '-1', '--format=%cd', '--date=format:%Y.%m.%d')
if len(commit) != 12: sys.exit('the port has no commit to name')
edit(M + 'sync/mp_controller.cpp', ('#define SMS_GAME_BUILD "dev"', '#define SMS_GAME_BUILD "%s"' % commit), ('#define SMS_GAME_VERSION ""', '#define SMS_GAME_VERSION "%s"' % date),
     ('notice("Hosting on port " + std::to_string(cfg.port) + ". Players who join come to the level you are in.");',
      'notice("Your game is open. The invite code is in the pause menu, under Settings, Online.");'),
     ('extern "C" int mpg_role(void) { return g.role; }\n', '''extern "C" int mpg_role(void) { return g.role; }
// PS3: over, and ready for another
extern "C" void mpg_end(void)
{
	std::lock_guard<std::mutex> hold(g_lock);
	mp_stop();
	g.~Controller();
	new (&g) Controller();
	mpg_undress_all();
}
extern "C" int mpg_had_slot(void) { return g.role == MPG_ROLE_CLIENT && g.hadSlot; }
'''))
edit(M + 'net/mp_net.cpp',
     # the console's clock: this toolkit's C++ one may count whole seconds only
     ('\tstatic const Clock::time_point start = Clock::now();\n\treturn (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();\n',
      '\ttimespec t;\n\tclock_gettime(CLOCK_MONOTONIC, &t);\n\treturn (uint32_t)((uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000);\n'),
     ('std::random_device{}()', 'ps3_seed()'), ('std::random_device seed;', 'auto seed = ps3_seed;'),
     ('#include <random>\n', '#include <random>\nextern "C" int ps3_random(void* buf, size_t size);\nstatic uint32_t ps3_seed() { uint32_t v = 0; ps3_random(&v, 4); return v; }\n'),
     # an address is not shown on the screen, nor written to the log
     ('joined from %s as player %d\\n", p.name, from.text().c_str(), slot + 1', 'joined as player %d\\n", p.name, slot + 1'),
     ('"Connected to %s as player %d", s.hostAddr.text().c_str(), slot + 1', '"Connected as player %d", slot + 1'),
     ('''"No game answered at %s. Check the address and port, and that the host has started "
			         "Host Game and forwarded the port.",
			         s.hostAddr.text().c_str()''', '''"No game answered. Check the code with the host, and that their game is still open. "
			         "On the same network, use the Same Network Code."'''),
     ('"Connecting to " + s->hostAddr.text() + "..."', '"Connecting to the host..."'))
# The console's network has no IPv6, and asking for a socket of it is an error that ends the game
edit(M + 'net/mp_socket.cpp', ('loopbackOnly ? MP_BAD_SOCKET : socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);', 'MP_BAD_SOCKET;'),
     ('const int family = ((const sockaddr*)to.storage)->sa_family;', 'const int family = AF_INET;'))
# Numbers go over the network in a PC's order
O = '''// PS3: numbers are sent in a PC's order
static void ps3_turn(void* p, int k) { u8* b = (u8*)p; for (int i = 0; i < k / 2; i++) { u8 t = b[i]; b[i] = b[k - 1 - i]; b[k - 1 - i] = t; } }
'''
edit(M + 'game/mp_boss.cpp', ('struct Out {\n', O + 'struct Out {\n'),
     ('void s16_(s16 v) { bytes(&v, 2); }', 'void s16_(s16 v) { ps3_turn(&v, 2); bytes(&v, 2); }'), ('void f32_(f32 v) { bytes(&v, 4); }', 'void f32_(f32 v) { ps3_turn(&v, 4); bytes(&v, 4); }'),
     ('\t\tbytes(&v, 2);\n', '\t\tbytes(&v, 2);\n\t\tps3_turn(&v, 2);\n'), ('\t\tbytes(&v, 4);\n', '\t\tbytes(&v, 4);\n\t\tps3_turn(&v, 4);\n'),
     ('\tconst u32 flags = b->mLiveFlag & kWigglerFlags;\n', '\tu32 flags = b->mLiveFlag & kWigglerFlags;\n\tps3_turn(&flags, 4);\n'), ('\tin.bytes(&flags, 4);\n', '\tin.bytes(&flags, 4);\n\tps3_turn(&flags, 4);\n'),
     ('\to.bytes(&e->mEMDoing, 2);\n', '\to.s16_((s16)e->mEMDoing);\n'), ('\tin.bytes(&doing, 2);\n', '\tdoing = (u16)in.s16_();\n'))
edit(M + 'game/mp_mirror.cpp', ('struct Put {\n', O + '''static void ps3_words(void* p, int n) { for (int i = 0; i < n; i++) ps3_turn((u8*)p + 4 * i, 4); }
struct Put {
'''),
     ('void f(f32 v) { raw(&v, 4); }', 'void f(f32 v) { ps3_turn(&v, 4); raw(&v, 4); }'), ('void i(s32 v) { raw(&v, 4); }', 'void i(s32 v) { ps3_turn(&v, 4); raw(&v, 4); }'),
     ('void h(s16 v) { raw(&v, 2); }', 'void h(s16 v) { ps3_turn(&v, 2); raw(&v, 2); }'),
     ('\t\tf32 v;\n\t\traw(&v, 4);\n', '\t\tf32 v;\n\t\traw(&v, 4);\n\t\tps3_turn(&v, 4);\n'), ('\t\ts32 v;\n\t\traw(&v, 4);\n', '\t\ts32 v;\n\t\traw(&v, 4);\n\t\tps3_turn(&v, 4);\n'),
     ('\t\ts16 v;\n\t\traw(&v, 2);\n', '\t\ts16 v;\n\t\traw(&v, 2);\n\t\tps3_turn(&v, 2);\n'),
     ('\t\to.raw(&s->unk170[i], sizeof s->unk170[i]);\n', '\t\to.h(s->unk170[i].r), o.h(s->unk170[i].g), o.h(s->unk170[i].b), o.h(s->unk170[i].a);\n'),
     ('\t\tg.raw(&lights[i], sizeof lights[i]);\n', '\t\tlights[i].r = g.h(), lights[i].g = g.h(), lights[i].b = g.h(), lights[i].a = g.h();\n'),
     ('\tmemcpy(&n.at, data + size - 4, 4);\n\tmemcpy(n.v, data, k.smooth * 4);\n', '\tmemcpy(&n.at, data + size - 4, 4);\n\tmemcpy(n.v, data, k.smooth * 4);\n\tps3_turn(&n.at, 4);\n\tps3_words(n.v, k.smooth);\n'),
     ('\tmemcpy(now, v, m.kind->smooth * 4);\n', '\tmemcpy(now, v, m.kind->smooth * 4);\n\tps3_words(now, m.kind->smooth);\n'),
     ('\t\t\t\tmemcpy(stamped + n, &now, 4);\n', '\t\t\t\tmemcpy(stamped + n, &now, 4);\n\t\t\t\tps3_turn(stamped + n, 4);\n'))
# Hosting and joining while the game runs
edit(M + 'game/mp_game.cpp',
     ('\tif (statusOn && (paused || s_statusFrames > 0)) {\n', '\tif (statusOn && paused) {\n'),
     ('\t\t\tmemcpy(data + 12, &e->mRotation.y, 4);\n', '\t\t\tmemcpy(data + 12, &e->mRotation.y, 4);\n\t\t\tps3_words(data, 4);\n'),
     ('\tmemcpy(&yawDeg, d + 12, 4);\n', '\tmemcpy(&yawDeg, d + 12, 4);\n\tps3_words(&at.x, 3);\n\tps3_words(&yawDeg, 1);\n'),
     ('\tmemcpy(buf + n, values, sizeof values); // the same build on both sides: the same float layout\n', '\tmemcpy(buf + n, values, sizeof values);\n\tps3_words(buf + n, 8);\n'),
     ('\tmemcpy(buf + n, &f, 4);\n', '\tmemcpy(buf + n, &f, 4);\n\tps3_words(buf + n, 1);\n'),
     ('\t\tmemcpy(values, buf + 2 + len, sizeof values);\n', '\t\tmemcpy(values, buf + 2 + len, sizeof values);\n\t\tps3_words(values, 8);\n'),
     ('\t\tmemcpy(&frames, buf + 2 + len + sizeof values, 4);\n', '\t\tmemcpy(&frames, buf + 2 + len + sizeof values, 4);\n\t\tps3_words(&frames, 1);\n'),
     ('extern "C" int port_skip_intro;\n', '''extern "C" int port_skip_intro;
static void ps3_words(void* p, int n)
{
	u8* b = (u8*)p;
	for (int i = 0; i < n; i++, b += 4) {
		u8 t = b[0]; b[0] = b[3]; b[3] = t;
		t = b[1]; b[1] = b[2]; b[2] = t;
	}
}
#include "ps3_online.h"
extern "C" void mpg_end(void);
extern "C" int mpg_had_slot(void);
extern "C" void mp_link_message(char* out, size_t size);
extern "C" void ps3_card_guest(int on);
extern "C" void port_coop_online(int on);
'''),
     ('void frame()\n{\n', '''// What the pause menu asked for. The host's area starts again as the game opens: the other players' characters are made
// as an area loads. A guest goes through the title screen, and nothing it saves is written over its own files.
bool s_inHostGame;

void onlineOver(const char* why)
{
	if (s_spectating && gpMarioOriginal) {
		gpMarioOriginal->offFlag(MARIO_FLAG_IS_PERFORMING);
		gpMarioOriginal->offHitFlag(HIT_FLAG_NO_COLLISION);
	}
	s_spectating = s_inHostGame = false;
	s_leaveFrames = -1;
	s_titleFrames = 0;
	mpg_end();
	s_role = MPG_ROLE_OFF;
	s_readyDir = nullptr;
	port_coop_online(0);
	GXPC_ExtOverlayLabels(nullptr, 0);
	overlay(OVERLAY_NOTICE, "");
	overlay(OVERLAY_STATUS, "");
	s_notice[0] = 0;
	online_end(why);
}

void online()
{
	const bool title  = gpApplication.mCurrArea.getStage() == 15;
	TMarDirector* dir = director();
	if (s_role == MPG_ROLE_CLIENT) {
		if (!title && mpg_had_slot())
			s_inHostGame = true;
		if (title && s_inHostGame) {
			char why[sizeof s_leftWhy];
			snprintf(why, sizeof why, "%s", s_leftWhy);
			onlineOver(why);
		} else if (!s_inHostGame && mpg_link_over()) {
			char why[256];
			mp_link_message(why, sizeof why);
			onlineOver(why);
		}
	}
	ps3_card_guest(s_role == MPG_ROLE_CLIENT && s_inHostGame);
	switch (online_wants()) {
	case ONLINE_HOST:
		if (s_role != MPG_ROLE_OFF || title || !dir || !gpMarioOriginal || dir->mState != TMarDirector::STATE_UNK4 || dir->isDemoModeNow()
		    || dir->checkFlag(TMarDirector::DIRECTOR_FLAG_STAGE_TRANSITION_PENDING))
			break;
		online_begin();
		port_coop_online(1);
		s_role = mpg_start();
		if (mpg_role() == MPG_ROLE_HOST && !mpg_hosting()) {
			char why[256];
			mp_link_message(why, sizeof why);
			onlineOver(why);
			break;
		}
		dir->setNextStage((u16)(((gpApplication.mCurrArea.getStage() + 1) << 8) | gpApplication.mCurrArea.getScenario()), nullptr);
		break;
	case ONLINE_JOIN:
		port_skip_intro = 1;
		if (s_role != MPG_ROLE_OFF || !title)
			break;
		s_leftWhy[0] = 0;
		online_begin();
		port_coop_online(1);
		s_role = mpg_start();
		break;
	case ONLINE_LEAVE:
		if (s_role == MPG_ROLE_CLIENT && s_inHostGame) {
			extern void ps3_leave();
			ps3_leave();
		} else if (s_role > MPG_ROLE_OFF)
			onlineOver("");
		break;
	}
}

void frame()
{
'''),
     ('\t\t\tport_skip_intro = 1; // joinCovered\n\t}\n', '\t\t\tport_skip_intro = 1; // joinCovered\n\t}\n\tonline();\n'))
edit(M + 'game/mp_game.cpp', ('\t\t\textern void ps3_leave();\n\t\t\tps3_leave();\n', '\t\t\ts_leftWhy[0] = 0;\n\t\t\tonline_taken();\n\t\t\tps3_to_title();\n'),
     ('extern "C" void ps3_card_guest(int on);\n', 'extern "C" void ps3_card_guest(int on);\nextern "C" void ps3_to_title(void);\nextern "C" int mpg_hosting(void);\n'))
edit(M + 'sync/mp_controller.cpp', ('extern "C" int mpg_had_slot(void)', 'extern "C" int mpg_hosting(void) { return mp_link() == MP_LINK_CONNECTED; }\nextern "C" int mpg_had_slot(void)'))
# Luigi's green only where Mario is red: not in his hair and on his shoes, as Wario's yellow already does
edit(M + 'mp_recolour.h', ('if (r > 80 && r > g * 2 && r > b * 2) {', 'if (marioRed(r, g, b)) {'))
# Split screen is for one console alone
edit('platform/pad/pad.cpp', ('extern "C" int port_coop_enabled(void) { return g_coop; }\n', '''extern "C" int port_coop_enabled(void) { return g_coop; }
extern "C" void port_coop_leave(void);
extern "C" void port_coop_online(int on)
{
	if (on && g_p2 != kNoCtl)
		port_coop_leave();
	g_coop = !on;
}
'''))
edit('platform/misc/port_character.cpp', ('static const int alone = [] {', 'const int alone = [] {'))
# In a host's game the card is the player's own to read, and what is written to it stays in memory
edit('platform/card/card.cpp', ('bool g_loaded;\n', 'bool g_loaded, g_guest;\n'),
     ('{\n\tconst std::string tmp = path + ".tmp";\n\tFILE* fp ', '{\n\tif (g_guest)\n\t\treturn true;\n\tconst std::string tmp = path + ".tmp";\n\tFILE* fp '),
     ('\t\t\tremove((b + ".dat").c_str());\n\t\t\tremove((b + ".stat").c_str());\n', '\t\t\tif (!g_guest) remove((b + ".dat").c_str());\n\t\t\tif (!g_guest) remove((b + ".stat").c_str());\n'),
     ('\tstd::string b = card_dir() + "/" + disk_name(g_files[fileNo]);\n\tremove((b + ".dat").c_str());\n\tremove((b + ".stat").c_str());\n',
      '\tstd::string b = card_dir() + "/" + disk_name(g_files[fileNo]);\n\tif (!g_guest) remove((b + ".dat").c_str());\n\tif (!g_guest) remove((b + ".stat").c_str());\n'),
     ('extern "C" void CARDInit(void) {}\n', '''extern "C" void ps3_card_guest(int on)
{
	if ((on != 0) == g_guest)
		return;
	if (on)
		load(); // before: nothing is put in order on the disk while it is only looked at
	g_guest = on != 0;
	port_log("[card] %s\\n", on ? "a guest: nothing is saved" : "the player's own again");
	if (on)
		return;
	for (int i = 0; i < kMaxFiles; i++)
		g_files[i] = CardFile();
	g_loaded = false;
	load();
}

extern "C" void CARDInit(void) {}
'''))
# Which player this is gets asked for every object and every player, thousands of times a frame: kept in a number of its
# own, without the connection's locks
edit(M + 'net/mp_net.cpp', ('Session* g_session;\n', 'Session* g_session;\nstd::atomic<int> g_slotNow{-1}; // PS3: g_session->localSlot\n'),
     ('\t\ts.localSlot = slot;\n', '\t\ts.localSlot = slot;\n\t\tg_slotNow   = slot;\n'),
     ('\ts->running = true;\n\t{\n\t\tstd::lock_guard<std::mutex> g(g_sessionLock);\n\t\tg_session = s;\n', '\ts->running = true;\n\t{\n\t\tstd::lock_guard<std::mutex> g(g_sessionLock);\n\t\tg_session = s;\n\t\tg_slotNow = s->localSlot;\n'),
     ('\tif (s->thread.joinable())\n\t\ts->thread.join();\n', '\tif (s->thread.joinable())\n\t\ts->thread.join();\n\tg_slotNow = -1;\n'),
     ('\treturn withSession([](Session& s) { return s.localSlot; }, -1);\n', '\treturn g_slotNow;\n'))
# The PC's debug switch, looked up by name in the middle of those loops: never on here
import glob
for p in glob.glob(P + '/' + M + 'game/*.cpp'):
    t = open(p, encoding='utf-8').read()
    open(p, 'w', encoding='utf-8').write(t.replace('getenv("SMS_MULTIPLAYER_DEBUG")', '((const char*)0)'))
# Back to the title from a page of the settings (joining or leaving a game): the page went on over the next stage
game('src/System/Application.cpp', ('\n\t\tSMSRumbleMgr->reset();\n\t\tif (mGamePads[0]->isSomethingPushed() != 0) {\n',
     '\n\t\textern void SettingsMenuClose();\n\t\tSettingsMenuClose();\n\t\tSMSRumbleMgr->reset();\n\t\tif (mGamePads[0]->isSomethingPushed() != 0) {\n', 1))
