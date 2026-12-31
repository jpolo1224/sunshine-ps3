// GameCube drawing on the RSX: batches, state, textures and copies of the screen. The rules (what each register
// means, when a cached texture is stale, how batches are put together) follow sms-pc-port's OpenGL renderer
// (MIT, platform/gx/src/gx_render.cpp and gx_texture.cpp); the programs come from gx_tev.cpp.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <algorithm>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <rsx/nv40.h>
#include <unistd.h>
#include "gx_internal.h"
#include "gx_tev.h"
#include "gx_text.h"
#include "ps3_packs.h"
#include "ps3_time.h"
#include "gx_thread.h"
#include "ps3_rsx.h"
#include "sms_gx/gx_pc.h"
#include "gx_changed.h"
#ifdef __ALTIVEC__
#include <altivec.h>
#undef vector
#undef pixel
#undef bool
#endif
extern "C" void port_log(const char* fmt, ...);
extern "C" void ps3_settings_load(void);
extern "C" void port_irq_check(void);  // lets events and more important threads in
extern "C" void ps3_progress(const char* text, int percent);
unsigned ps3_free_kb(void);
extern "C" int port_warp_ready(void);
extern "C" void port_warp_request(int area, int episode);
class TFlagManager {  // the game's, as much of it as a test needs
public:
    void setShineFlag(unsigned char shine);
    void incFlag(uint32_t flag, int32_t amount);
    static TFlagManager* smInstance;
};
class TMario { public: void getCoinRed(); };
extern TMario* gpMarioOriginal;
extern float* gpMarioPos;  // where he is
using namespace gxps3;

namespace gx {
uint32_t g_displayFrames;
bool g_gxStats;
double g_flushSeconds;

enum { EFB_W = 640, EFB_H = 528, EFB_PITCH = 1280 * 4, EFB_LINES = 792, ARENA_BYTES = 24 << 20, VP_SLOTS = 512 };
static bool s_ready;
static uint32_t s_efb, s_zeta, s_noZeta, s_noZetaPitch;
// With MSAA the game draws into buffers of 2 pixels side by side, or 2 x 2, for each of its own; s_efb is then where the
// finished picture is put together
static uint32_t s_samples, s_multi, s_multiZeta;
static void *s_multiData, *s_multiZetaData;
static uint32_t acrossOf(uint32_t samples) { return samples ? 2 : 1; }
static uint32_t downOf(uint32_t samples) { return samples == 4 ? 2 : 1; }
static uint32_t s_frameDraws, s_frameVertices, s_frameCopies, s_uploads, s_dropped;

bool rendererReady() { return s_ready; }

// The picture is s_wide times as wide as 4:3 and drawn with s_scale pixels to one of the GameCube's, while the game goes on
// in 640 x 528: XMap takes its x into the wide picture, x' = a * x + b (gx_render.cpp's rules).
static float s_wide = 1.0f, s_scale = 1.0f, s_stretch = 1.0f, s_ox = 0.0f;
static int s_pixW = EFB_W, s_pixH = EFB_H;
struct XMap { float a = 1, b = 0, clip = 1; };
static XMap s_xmap;
static bool s_stretch2D, s_wide2D, s_hudWanted = true, s_hudEdges, s_hud;
struct HudPane { float x1, x2; };
static std::vector<HudPane> s_hudPanes;  // those being drawn, outermost first
static float s_hudAnchor = -1.0f;        // the centre of the piece of the HUD, -1 for none
static PostSettings s_post;
float efbScale() { return s_scale; }
static bool wide() { return s_pixW != int(lroundf(EFB_W * s_scale)); }

// ------------------------------------------------------------------ registers, sent when they change
static uint32_t s_value[2048];
static uint8_t s_known[2048];
static inline void state(uint32_t reg, uint32_t v) {
    if (s_known[reg >> 2] && s_value[reg >> 2] == v) return;
    s_known[reg >> 2] = 1;
    s_value[reg >> 2] = v;
    rsx_reg(reg, v);
}
static inline uint32_t bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static inline float xff(uint32_t r) { float f; memcpy(&f, &g.xfReg[r], 4); return f; }
static inline int sext11(uint32_t v) { return int32_t(v << 21) >> 21; }

static float s_const[VC_COUNT][4];
static bool s_constKnown[VC_COUNT];
uint32_t g_changed = ~0u;
typedef uint64_t __attribute__((may_alias)) Two;
static inline bool same16(const float* a, const float* b) {
    const Two *x = reinterpret_cast<const Two*>(a), *y = reinterpret_cast<const Two*>(b);
    return !((x[0] ^ y[0]) | (x[1] ^ y[1]));
}
static void constants(uint32_t first, const float (*v)[4], uint32_t n) {
    for (uint32_t i = 0; i < n;) {
        if (s_constKnown[first + i] && same16(s_const[first + i], v[i])) { i++; continue; }
        uint32_t m = 0;
        while (m < 8 && i + m < n && !(s_constKnown[first + i + m] && same16(s_const[first + i + m], v[i + m]))) {
            memcpy(s_const[first + i + m], v[i + m], 16);
            s_constKnown[first + i + m] = true;
            m++;
        }
        rsx_cmd(NV40TCL_VP_UPLOAD_CONST_ID, 1 + m * 4);
        rsx_word(first + i);
        memcpy(gRsxAt, v[i], m * 16);
        gRsxAt += m * 4;
        i += m;
    }
}

// ------------------------------------------------------------------ programs
template <class K> struct KeyHash { size_t operator()(const K& k) const { return size_t(hashBytes(&k, sizeof k)); } };
template <class K> struct KeyEq { bool operator()(const K& a, const K& b) const { return !memcmp(&a, &b, sizeof a); } };

struct VpEntry { VpCode code; uint32_t generation = 0, start = 0; bool ok = false; };
struct FpEntry {
    FpCode code;
    bool ok = false;
    // copies in graphics memory, each with the numbers it has; the one used last is tried first
    enum { COPIES = 64 };
    struct Made { ProgramPlace place; float num[FC_COUNT][4]; };
    std::vector<Made> made;
    uint32_t marks[COPIES];  // of the numbers in each
    uint32_t last = 0, next = 0;
};
static std::unordered_map<VpKey, VpEntry, KeyHash<VpKey>, KeyEq<VpKey>> s_vps;
static std::unordered_map<FpKey, FpEntry, KeyHash<FpKey>, KeyEq<FpKey>> s_fps;
static VpEntry s_blitVp;
static FpEntry s_flatFp;
static std::unordered_map<uint32_t, FpEntry> s_copyFps;
static uint32_t s_vpUsed, s_vpGeneration = 1;

static void useVp(VpEntry& e) {
    const uint32_t n = uint32_t(e.code.words.size() / 4);
    if (e.generation != s_vpGeneration) {
        if (s_vpUsed + n > VP_SLOTS) { s_vpUsed = 0; s_vpGeneration++; }
        rsx_reg(NV40TCL_VP_UPLOAD_FROM_ID, s_vpUsed);
        for (uint32_t i = 0; i < n; i += 8) {
            const uint32_t m = std::min(8u, n - i) * 4;
            rsx_cmd(NV40TCL_VP_UPLOAD_INST(0), m);
            memcpy(gRsxAt, &e.code.words[i * 4], m * 4);
            gRsxAt += m;
        }
        e.start = s_vpUsed;
        e.generation = s_vpGeneration;
        s_vpUsed += n;
    }
    state(NV40TCL_VP_START_FROM_ID, e.start);
    state(NV40TCL_VP_ATTRIB_EN, e.code.inputs);
    state(NV40TCL_VP_RESULT_EN, e.code.outputs);
}

// A copy of its code with this draw's numbers in it: one that is there already, or a new one
static uint32_t s_programsMade;
static bool sameNumbers(const FpEntry& e, const FpEntry::Made& m, const float (*num)[4]) {
    if (!rsx_program_kept(m.place)) return false;
    for (uint32_t left = e.code.used; left; left &= left - 1) {
        const int i = __builtin_ctz(left);
        if (memcmp(m.num[i], num[i], 16)) return false;
    }
    return true;
}
static void useFp(FpEntry& e, const float (*num)[4]) {
    uint32_t at = e.last;
    if (at >= e.made.size() || !sameNumbers(e, e.made[at], num)) {
        uint32_t mark = 2166136261u;
        for (uint32_t left = e.code.used; left; left &= left - 1) {
            uint32_t w[4];
            memcpy(w, num[__builtin_ctz(left)], 16);
            for (uint32_t v : w) mark = (mark ^ v) * 16777619u;
            mark ^= mark >> 15;
        }
        const uint32_t n = uint32_t(e.made.size());
        for (at = 0; at < n && !(e.marks[at] == mark && sameNumbers(e, e.made[at], num)); at++) {}
        if (at == n) {
            // the place of one that was given up, or a new one, or the oldest's
            for (at = 0; at < n && rsx_program_kept(e.made[at].place); at++) {}
            if (at == n) {
                if (n < FpEntry::COPIES) e.made.emplace_back();
                else { at = e.next; e.next = (at + 1) % FpEntry::COPIES; }
            }
            e.marks[at] = mark;
            FpEntry::Made& m = e.made[at];
            static std::vector<uint32_t> w;
            w = e.code.words;
            for (const FpPatch& p : e.code.patches)
                for (int c = 0; c < 4; c++) w[p.word + c] = halves(bits(num[p.id][c]));
            memcpy(rsx_program(uint32_t(w.size() * 4), &m.place), w.data(), w.size() * 4);
            for (int i = 0; i < FC_COUNT; i++) if (e.code.used >> i & 1) memcpy(m.num[i], num[i], 16);
            s_programsMade++;
        }
        e.last = at;
    }
    // always sent: the RSX reads a program again only when it is told where it is
    rsx_reg(NV40TCL_FP_ADDRESS, e.made[e.last].place.offset | NV40TCL_FP_ADDRESS_DMA0);
    state(NV40TCL_FP_CONTROL, e.code.regs << 24 | 1 << 10 | 0x40 | (e.code.kill ? NV40TCL_FP_CONTROL_KIL : 0));
}

static bool identityRows(const uint32_t* m) {
    for (int i = 0; i < 12; i++) if (m[i] != (i % 5 == 0 ? 0x3F800000u : 0u)) return false;
    return true;
}

// Rows of three, the fourth 0, as whole numbers from where they are
static void normalRows(uint32_t first, const uint32_t* m, uint32_t n) {
    for (uint32_t i = 0; i < n; i++, m += 3) {
        uint32_t* const have = reinterpret_cast<uint32_t*>(s_const[first + i]);
        if (s_constKnown[first + i] && !((have[0] ^ m[0]) | (have[1] ^ m[1]) | (have[2] ^ m[2]) | have[3])) continue;
        s_constKnown[first + i] = true;
        have[0] = m[0]; have[1] = m[1]; have[2] = m[2]; have[3] = 0;
        rsx_cmd(NV40TCL_VP_UPLOAD_CONST_ID, 5);
        rsx_word(first + i);
        rsx_word(m[0]); rsx_word(m[1]); rsx_word(m[2]); rsx_word(0);
    }
}
static VpEntry& vertexProgram(uint32_t fmt, uint32_t scaled, uint32_t* proj) {
    static uint32_t keptFmt, keptScaled, keptProj;
    static VpEntry* kept;
    if (kept && !(g_changed & CH_VP) && fmt == keptFmt && scaled == keptScaled) { *proj = keptProj; return *kept; }
    struct Keep { uint32_t fmt, scaled; uint32_t* proj; VpEntry* e = nullptr; ~Keep() { keptFmt = fmt; keptScaled = scaled; keptProj = *proj; kept = e; g_changed &= ~CH_VP; } } keep{fmt, scaled, proj};
    VpKey k;
    memset(&k, 0, sizeof k);
    k.fmt = fmt;
    k.numTexGens = std::min(g.xfReg[XFR_NUMTEXGENS] & 15, 8u);
    k.numChans = std::min(g.xfReg[XFR_NUMCHANS] & 3, 2u);
    k.scaled = scaled & ((1u << k.numTexGens) - 1);
    *proj = 0;
    for (uint32_t i = 0; i < k.numTexGens; i++) {
        const uint32_t tg = k.texgen[i] = g.xfReg[XFR_TEXGEN + i], type = (tg >> 4) & 7;
        k.post[i] = kNoPost;
        if (type == 0) {
            if (g.xfReg[XFR_DUALTEX] & 1) {
                const uint32_t p = g.xfReg[XFR_POSTTEX + i] & 0x13F;
                if ((p & 0x100) || !identityRows(&g.xfMem[0x500 + std::min(p & 63, 61u) * 4])) k.post[i] = p;
            }
            if ((tg & 2) || k.post[i] != kNoPost) *proj |= 1u << i;
        } else if (type == 1 && ((tg >> 12) & 7) < i && (*proj >> ((tg >> 12) & 7) & 1)) *proj |= 1u << i;
    }
    for (uint32_t i = 0; i < k.numChans; i++) {
        k.chan[i] = g.xfReg[XFR_COLOR0CTRL + i] & 0x7FFF;
        k.chan[2 + i] = g.xfReg[XFR_ALPHA0CTRL + i] & 0x7FFF;
    }
    static VpKey lastKey;
    static VpEntry* last;
    if (last && !memcmp(&k, &lastKey, sizeof k)) { keep.e = last; return *last; }
    VpEntry& e = s_vps[k];
    lastKey = k;
    last = &e;
    if (e.code.words.empty()) {
        e.ok = buildVp(k, e.code);
        if (!e.ok) port_log("[gx] a vertex program of %u instructions does not fit\n", unsigned(e.code.words.size() / 4));
    }
    keep.e = &e;
    return e;
}

static FpEntry& fragmentProgram(uint32_t proj) {
    static uint32_t wide, keptProj;
    static FpEntry* kept;
    if (g_changed & CH_TEV) {  // colourNumbers is what takes this one back
        uint32_t w = 0;
        for (int i = 0; i < 4; i++) {
            const uint32_t ra = g.bp[BP_TEV_REG + 2 * i], bg = g.bp[BP_TEV_REG + 2 * i + 1];
            if ((ra | bg >> 12 | bg) & 0x700) w |= 1u << i;
            if (ra >> 12 & 0x700) w |= 16u << i;
        }
        if (w != wide) { wide = w; g_changed |= CH_FP; }
    }
    if (kept && !(g_changed & CH_FP) && proj == keptProj) return *kept;
    keptProj = proj;
    g_changed &= ~CH_FP;
    FpKey k;
    memset(&k, 0, sizeof k);
    const uint32_t gen = g.bp[BP_GENMODE];
    k.numStages = ((gen >> 10) & 15) + 1;
    k.numInd = std::min((gen >> 16) & 7, 4u);
    for (uint32_t s = 0; s < k.numStages; s++) {
        k.colorEnv[s] = g.bp[BP_TEV_COLOR_ENV + 2 * s] & 0xFFFFFF;
        k.alphaEnv[s] = g.bp[BP_TEV_COLOR_ENV + 2 * s + 1] & 0xFFFFFF;
        k.order[s] = (g.bp[BP_TREF + (s >> 1)] >> ((s & 1) * 12)) & 0x3FF;
        k.ksel[s] = (g.bp[BP_TEV_KSEL + (s >> 1)] >> (s & 1 ? 14 : 4)) & 0x3FF;
        if (!(k.order[s] & 64)) k.order[s] &= 0x380;
        else k.ind[s] = k.numInd ? g.bp[BP_IND_CMD + s] & 0x1FFFFF : 0;
    }
    for (int t = 0; t < 4; t++) k.swap[t] = (g.bp[BP_TEV_KSEL + 2 * t] & 15) | (g.bp[BP_TEV_KSEL + 2 * t + 1] & 15) << 4;
    k.iref = k.numInd ? g.bp[BP_RAS1_IREF] & 0xFFFFFF : 0;
    k.alphaFunc = (g.bp[BP_ALPHACOMPARE] >> 16) & 0xFF;
    k.fog = (g.bp[BP_FOG3] >> 21) & 7;
    if (k.fog) k.fog |= ((g.bp[BP_FOG3] >> 20) & 1) << 3;
    k.proj = proj;
    k.wide = wide;
    static FpKey lastKey;
    static FpEntry* last;
    if (last && !memcmp(&k, &lastKey, sizeof k)) return *(kept = last);
    FpEntry& e = s_fps[k];
    lastKey = k;
    last = &e;
    if (e.code.words.empty()) {
        e.ok = buildFp(k, e.code);
        if (!e.ok) port_log("[gx] a colour program of %u words does not fit\n", unsigned(e.code.words.size() / 4));
    }
    return *(kept = &e);
}

// ------------------------------------------------------------------ textures
// What nothing is known to have written to is still looked through now and then, for writes nobody told of. An area's lists and
// textures all come at once, so they would all have their turn in the same picture: only so much is done in one, and when
// there is more than that, each has to wait for its turn a little longer
struct Checks {
    int32_t budget; uint32_t least, age; int32_t left; uint32_t frame;
    bool due(uint32_t last, uint32_t bytes) {
        if (frame != g_displayFrames) {
            if (left <= 0) age = std::min(age + 1, 120u);
            else if (left > budget / 2 && age > least) age--;
            left = budget;
            frame = g_displayFrames;
        }
        if (g_displayFrames - last < age || left <= 0) return false;
        left -= int32_t(bytes);
        return true;
    }
};
static Checks s_texChecks = {96 << 10, kRecheckFrames, kRecheckFrames, 96 << 10, 0}, s_listChecks = {48 << 10, 30, 30, 48 << 10, 0};
bool listCheckDue(uint32_t last, uint32_t bytes) { return s_listChecks.due(last, bytes); }

struct TexView { uint32_t offset, format, size0, size1; };  // as the RSX's registers want them
struct TexKey { const void* ptr; uint32_t fmt, w, h, levels, tlutOff, tlutFmt, pad[2]; };
struct TexEntry {
    void* data = nullptr;
    TexView view;
    uint64_t dataHash = 0, tlutHash = 0;
    uint32_t gen = 0, clock = 0, frame = 0, drawn = 0, bytes = 0;
    bool hashAlways = false;
    bool effect = false;  // its smaller levels are pictures of their own
    int hd = -1;          // the texture pack's picture for it
};
struct Copy { void* data; TexView view; int w, h; uint32_t offset, pitch, clock, bytes; bool outside; uint64_t mark; };
// Writes are only known of in the game's 64 MB. What is copied to the program's own memory, as the screen wipes do, is
// looked at instead, here and there, to see whether something else has been put there since.
static uint64_t markOf(const void* p, uint32_t bytes) {
    uint64_t some[64];
    const uint32_t n = std::min(bytes / 8, 64u);
    for (uint32_t i = 0; i < n; i++) memcpy(&some[i], static_cast<const uint8_t*>(p) + size_t(bytes / 8 - 1) * i / std::max(n - 1, 1u) * 8, 8);
    return hashBytes(some, n * 8);
}
static std::unordered_map<TexKey, TexEntry, KeyHash<TexKey>, KeyEq<TexKey>> s_textures;
static std::unordered_map<const void*, Copy> s_copies;
static std::vector<std::pair<void*, uint32_t>> s_old;  // freed two frames later, when nothing draws with them
static uint32_t s_gen = 1;
static uint32_t s_serial = 1;  // goes up when a texture is dropped or a copy comes or goes
static bool s_texChanged = true;
static TexView s_white;

// The maps of where goop is. The game makes each from the one before, so a single draw that is left out, as emulators do
// while they compile a shader, would empty it for good: until one has come back whole, the game's own is drawn with.
// One that lost goop where the game cleaned nothing is not kept either: the last good one is drawn with again. Goop that
// comes where the game painted none is left out: nobody sees it where the floor has none, but it pulls people under.
struct Cleaned {
    struct Spot { int x0, y0, x1, y1; };
    std::vector<Spot> spots;        // where water and the like cleaned
    const uint8_t* high = nullptr;  // the map's heights, when what is above 200 was cleaned: no goop can be there
    bool all = false;
    std::vector<Spot> painted;      // where goop was added
    bool paintedAll = false;
    static bool in(const std::vector<Spot>& spots, int x, int y) {
        for (const Spot& q : spots) if (x >= q.x0 && x < q.x1 && y >= q.y0 && y < q.y1) return true;
        return false;
    }
};
struct Map { int w, h; uint32_t frame; std::vector<uint8_t> last; bool whole; uint32_t refusals; Cleaned cleaned; bool mending = false; };
static std::unordered_map<const void*, Map> s_maps;
static bool notYetWhole(const void* p) { auto it = s_maps.find(p); return it != s_maps.end() && !it->second.whole; }

void textureInvalidateAll() { s_gen++; }

static void freeOld(bool all) {
    size_t n = 0;
    for (auto& o : s_old) {
        if (all || g_displayFrames - o.second > 2) rsx_free(o.first);
        else s_old[n++] = o;
    }
    s_old.resize(n);
}
static void retire(void* p) { if (p) s_old.emplace_back(p, g_displayFrames); }

// ---- the texture pack's pictures, by their number in it. The original is drawn until one is there, and again when its
// memory is needed for something else.
struct Hd { void* data = nullptr; TexView view; uint32_t drawn = 0, bytes = 0, again = 0, stage = 0; uint8_t scale = 0; bool asked = false, useless = false; };
static std::vector<Hd> s_hd;
static bool s_hdOn = true, s_hdFull;
static uint32_t s_hdCount, s_hdBytes, s_hdAsked;
static uint32_t s_stage = 1;     // goes up when an area begins to load
static bool s_loading;           // one does
static bool s_waiting;           // it has loaded, and waits for its pictures (GXPC_StageReady)
static uint32_t s_stageAsked, s_stageFrame, s_wantedAt;
// What an area's files hold, found by the threads that load them
struct Wanted { int id, n; uint32_t w, h; float shown[11]; };
static std::vector<Wanted> s_wanted;
static std::mutex s_wantedLock;
enum { HD_LEAVES = 24 << 20 };  // of graphics memory, for what the game itself loads
static void dropHd(Hd& h) {
    retire(h.data);
    h.data = nullptr;
    h.again = g_displayFrames + 600;
    s_hdCount--;
    s_hdBytes -= h.bytes;
}
static bool dropHdUnused(uint32_t age) {
    bool any = false;
    for (Hd& h : s_hd) if (h.data && g_displayFrames - h.drawn >= age) { dropHd(h); any = true; }
    return any;
}
static bool dropHdOfOthers() {  // areas that have been left
    bool any = false;
    for (Hd& h : s_hd) if (h.data && h.stage != s_stage && g_displayFrames - h.drawn >= 4) { dropHd(h); any = true; }
    return any;
}

static void* textureRoom(uint32_t bytes, uint32_t* offset) {
    void* p = rsx_alloc(bytes, offset);
    if (p) return p;
    for (uint32_t age : {600u, 60u, 4u, 1u}) {  // never what this frame has drawn with
        if (!dropHdUnused(age)) continue;
        s_texChanged = true;
        rsx_finish();
        freeOld(true);
        if ((p = rsx_alloc(bytes, offset))) return p;
    }
    // what was drawn longest ago goes, down to what this frame uses
    for (uint32_t age : {600u, 60u, 4u}) {
        for (auto it = s_textures.begin(); it != s_textures.end();) {
            if (it->second.data && g_displayFrames - it->second.drawn >= age) { retire(it->second.data); it = s_textures.erase(it); s_dropped++; s_serial++; }
            else ++it;
        }
        rsx_finish();
        freeOld(true);
        if ((p = rsx_alloc(bytes, offset))) return p;
    }
    return nullptr;
}

enum { F_SWIZZLED = 0x85, F_LINEAR = 0xA5, F_DXT1 = 0x86 };
static TexView makeView(uint32_t offset, uint32_t format, uint32_t levels, uint32_t w, uint32_t h, uint32_t pitch) {
    return TexView{offset, levels << 16 | format << 8 | 2 << 4 | 1 << 3 | 1, w << 16 | h, 1 << 20 | pitch};
}

// CMPR as the RSX's own block format; false when a block has see-through texels, which keep their colour on the GameCube
static bool toDxt1(const uint8_t* src, uint32_t w, uint32_t h, uint32_t levels, std::vector<uint8_t>& out) {
    out.clear();
    for (uint32_t l = 0; l < levels; l++) {
        const uint32_t bw = std::max(1u, (w + 3) / 4), bh = std::max(1u, (h + 3) / 4), tiles = (w + 7) / 8;
        const size_t at = out.size();
        out.resize(at + size_t(bw) * bh * 8);
        for (uint32_t y = 0; y < bh; y++)
            for (uint32_t x = 0; x < bw; x++) {
                const uint8_t* b = src + ((y / 2) * tiles + x / 2) * 32 + ((y & 1) * 2 + (x & 1)) * 8;
                uint8_t* o = &out[at + (size_t(y) * bw + x) * 8];
                const bool three = (b[0] << 8 | b[1]) <= (b[2] << 8 | b[3]);
                o[0] = b[1]; o[1] = b[0]; o[2] = b[3]; o[3] = b[2];
                for (int r = 0; r < 4; r++) {
                    const uint8_t v = b[4 + r];
                    if (three && (v & (v >> 1) & 0x55)) return false;
                    o[4 + r] = uint8_t(v << 6 | (v & 0x0C) << 2 | (v & 0x30) >> 2 | v >> 6);
                }
            }
        src += texLevelBytes(14, w, h);
        w = std::max(1u, w / 2);
        h = std::max(1u, h / 2);
    }
    return true;
}

static inline uint32_t spread(uint32_t v) {
    v = (v | v << 8) & 0x00FF00FF;
    v = (v | v << 4) & 0x0F0F0F0F;
    v = (v | v << 2) & 0x33333333;
    return (v | v << 1) & 0x55555555;
}

// Whether the smaller levels are far from reductions of the ones above them (gx_texture.cpp's mipLevelDiff, from 128 down)
static bool ownLevels(const uint8_t* src, uint32_t fmt, uint32_t w, uint32_t h, uint32_t levels, const uint8_t* tlut, uint32_t tlutFmt) {
    std::vector<uint8_t> above, now;  // also for the threads that load files
    float sum = 0;
    uint32_t n = 0;
    for (uint32_t l = 0; l < levels; l++) {
        const uint32_t lw = std::max(1u, w >> l), lh = std::max(1u, h >> l);
        if (std::max(lw, lh) <= 128) {
            now.resize(size_t(lw) * lh * 4);
            decodeTexture(src, fmt, lw, lh, tlut, tlutFmt, now.data());
            if (!above.empty()) {
                const uint32_t pw = std::max(1u, w >> (l - 1)), ph = std::max(1u, h >> (l - 1));
                uint32_t off = 0;
                for (uint32_t y = 0; y < lh; y++)
                    for (uint32_t x = 0; x < lw; x++) {
                        const uint32_t x0 = std::min(2 * x, pw - 1), x1 = std::min(2 * x + 1, pw - 1), y0 = std::min(2 * y, ph - 1), y1 = std::min(2 * y + 1, ph - 1);
                        const uint8_t *a = &above[(y0 * pw + x0) * 4], *b = &above[(y0 * pw + x1) * 4], *c = &above[(y1 * pw + x0) * 4], *d = &above[(y1 * pw + x1) * 4];
                        for (int i = 0; i < 4; i++) off += uint32_t(abs((a[i] + b[i] + c[i] + d[i] + 2) / 4 - int(now[(y * lw + x) * 4 + i])));
                    }
                sum += float(off) / (float(lw) * lh * 4);
                n++;
            }
            above.swap(now);
        }
        src += texLevelBytes(fmt, lw, lh);
    }
    return n && sum / n > 14.0f;
}

// A film's picture, or any other in shades of grey: eight texels at a time, straight to where the RSX reads them.
// Each row of a block is 8 of the 32 bytes; every byte is all four parts of its texel.
static void greyRows(const uint8_t* src, uint32_t w, uint32_t h, uint32_t* out) {
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t* b = src + (y >> 2) * 4 * w + (y & 3) * 8;
        uint32_t* const end = out + w;
#ifdef __ALTIVEC__
        const uint8_t* const pair = b - (y & 1) * 8;
        for (uint32_t at = 0; out < end; out += 8, at += 32) {
            __builtin_prefetch(pair + at + 256);
            const __vector unsigned char two = vec_ld(at, pair), one = y & 1 ? vec_mergel(two, two) : vec_mergeh(two, two);
            vec_st(vec_mergeh(one, one), 0, reinterpret_cast<unsigned char*>(out));
            vec_st(vec_mergel(one, one), 16, reinterpret_cast<unsigned char*>(out));
        }
#else
        for (; out < end; b += 32) for (int x = 0; x < 8; x++) *out++ = b[x] * 0x01010101u;
#endif
    }
}

static bool upload(TexEntry& e, const uint8_t* src, uint32_t fmt, uint32_t w, uint32_t h, uint32_t levels, const uint8_t* tlut, uint32_t tlutFmt) {
    static std::vector<uint8_t> buf;
    const bool pow2 = !(w & (w - 1)) && !(h & (h - 1));
    s_uploads++;
    s_texChanged = true;
    retire(e.data);
    e.data = nullptr;
    e.effect = pow2 && levels > 1 && ownLevels(src, fmt, w, h, levels, tlut, tlutFmt);
    uint32_t offset;
    if (fmt == 14 && pow2 && toDxt1(src, w, h, levels, buf)) {
        if (!(e.data = textureRoom(uint32_t(buf.size()), &offset))) return false;
        memcpy(e.data, buf.data(), buf.size());
        e.view = makeView(offset, F_DXT1, levels, w, h, 0);
        return true;
    }
    if (!pow2) levels = 1;
    uint32_t bytes = 0;
    for (uint32_t l = 0; l < levels; l++) bytes += std::max(1u, w >> l) * std::max(1u, h >> l) * 4;
    if (!(e.data = textureRoom(bytes, &offset))) return false;
    if (fmt == 1 && !pow2 && !(w & 7) && !(h & 3) && !(reinterpret_cast<uintptr_t>(src) & 31) && !(offset & 15)) {
        greyRows(src, w, h, static_cast<uint32_t*>(e.data));
        e.view = makeView(offset, F_LINEAR, 1, w, h, w * 4);
        return true;
    }
    uint32_t* out = static_cast<uint32_t*>(e.data);
    for (uint32_t l = 0; l < levels; l++) {
        const uint32_t lw = std::max(1u, w >> l), lh = std::max(1u, h >> l);
        buf.resize(size_t(lw) * lh * 4);
        decodeTexture(src, fmt, lw, lh, tlut, tlutFmt, buf.data());
        const uint32_t* in = reinterpret_cast<const uint32_t*>(buf.data());
        if (!pow2) {
            for (uint32_t i = 0; i < lw * lh; i++) out[i] = in[i] >> 8 | in[i] << 24;  // RGBA to ARGB
        } else {
            const uint32_t m = std::min(lw, lh), shift = 31 - __builtin_clz(m);
            for (uint32_t y = 0; y < lh; y++)
                for (uint32_t x = 0; x < lw; x++, in++) {
                    const uint32_t block = (x >> shift) + (y >> shift);  // one of the two is 0
                    out[(block << (2 * shift)) | spread(x & (m - 1)) | spread(y & (m - 1)) << 1] = *in >> 8 | *in << 24;
                }
        }
        out += lw * lh;
        src += texLevelBytes(fmt, lw, lh);
    }
    e.view = pow2 ? makeView(offset, F_SWIZZLED, levels, w, h, 0) : makeView(offset, F_LINEAR, 1, w, h, w * 4);
    return true;
}

static void setTexture(int unit, const TexView& v, uint32_t wrap, uint32_t control, uint32_t filter) {
    state(NV40TCL_TEX_OFFSET(unit), v.offset);
    state(NV40TCL_TEX_FORMAT(unit), v.format);
    state(NV40TCL_TEX_WRAP(unit), wrap);
    state(NV40TCL_TEX_ENABLE(unit), control);
    state(NV40TCL_TEX_SWIZZLE(unit), 0xAAE4);
    state(NV40TCL_TEX_FILTER(unit), filter);
    state(NV40TCL_TEX_SIZE0(unit), v.size0);
    state(NV40TCL_TEX_SIZE1(unit), v.size1);
}
static const uint32_t PLAIN_WRAP = 3 | 3 << 8 | 3 << 16, TEX_ON = 1u << 31, CONV = 1 << 13;

static uint32_t aniso();
// A texture whose smaller levels are pictures of their own, as the sea's sparkles are, shows each at the distance it has on
// the GameCube: its level follows how much larger the picture is, and it is not filtered further. A copy (`exact`) neither.
static float s_aniso = 0.0f;
static void bindSampled(int unit, const TexView& v, uint32_t mode0, uint32_t mode1, uint32_t levels, bool effect = false, bool exact = false) {
    static const uint8_t wrap[4] = {3, 1, 2, 1};
    const uint32_t mag = (mode0 >> 4) & 1 ? 2 : 1, mf = (mode0 >> 5) & 7, lin = mf >> 2, mip = mf & 3;
    uint32_t min = lin ? 2 : 1, minLod = 0, maxLod = 0, bias = 0;
    if (levels > 1 && mip) {
        min = mip == 1 ? (lin ? 4 : 3) : (lin ? 6 : 5);
        minLod = (mode1 & 0xFF) << 4;  // sixteenths, to 4.8
        maxLod = std::min(((mode1 >> 8) & 0xFF) << 4, (levels - 1) << 8);
        bias = uint32_t(int8_t((mode0 >> 9) & 0xFF) * 8 + (effect ? int(log2f(s_scale) * 256.0f) : 0)) & 0x1FFF;
    }
    setTexture(unit, v, wrap[mode0 & 3] | wrap[(mode0 >> 2) & 3] << 8 | 3 << 16, TEX_ON | minLod << 19 | maxLod << 7 | (lin && !effect && !exact ? aniso() : 0),
               mag << 24 | min << 16 | CONV | bias);
}

// A picture of the pack: the smaller levels start as much later as it is larger, and one without any gets those down to the
// original's size, which keeps it from shimmering
static void bindHd(int unit, Hd& h, uint32_t mode0, uint32_t mode1, uint32_t levels) {
    static const uint8_t wrap[4] = {3, 1, 2, 1};
    const uint32_t mag = (mode0 >> 4) & 1 ? 2 : 1, mf = (mode0 >> 5) & 7, lin = mf >> 2, mip = mf & 3, have = (h.view.format >> 16) & 15;
    uint32_t min = lin ? 2 : 1, minLod = 0, maxLod = 0, bias = 0;
    h.drawn = g_displayFrames;
    h.stage = s_stage;
    if (have > 1) {
        maxLod = h.scale << 8;
        if (levels > 1 && mip) {
            min = mip == 1 ? (lin ? 4 : 3) : (lin ? 6 : 5);
            minLod = (mode1 & 0xFF) << 4;
            maxLod += std::min(((mode1 >> 8) & 0xFF) << 4, (levels - 1) << 8);
            bias = uint32_t(int8_t((mode0 >> 9) & 0xFF) * 8) & 0x1FFF;
        } else if (h.scale) min = lin ? 6 : 3;
        maxLod = std::min(maxLod, (have - 1) << 8);
    }
    setTexture(unit, h.view, wrap[mode0 & 3] | wrap[(mode0 >> 2) & 3] << 8 | 3 << 16, TEX_ON | minLod << 19 | maxLod << 7 | (lin ? aniso() : 0),
               mag << 24 | min << 16 | CONV | bias);
}
// How much of each of the original's levels is not see-through
static int measure(float shown[11], const uint8_t* src, uint32_t fmt, uint32_t w, uint32_t hh, uint32_t levels, const uint8_t* tlut, uint32_t tlutFmt) {
    int n = 0;
    std::vector<uint8_t> px;
    for (uint32_t l = 0; levels > 1 && l < std::min(levels, 11u); l++) {
        const uint32_t lw = std::max(1u, w >> l), lh = std::max(1u, hh >> l);
        px.resize(size_t(lw) * lh * 4);
        decodeTexture(src, fmt, lw, lh, tlut, tlutFmt, px.data());
        uint32_t some = 0;
        for (size_t i = 3; i < px.size(); i += 4) some += px[i] >= 128;
        shown[n++] = float(some) / (lw * lh);
        src += texLevelBytes(fmt, lw, lh);
    }
    return n;
}
static void askHd(Hd& h, int id, uint32_t w, uint32_t hh, const float* shown, int n) {
    h.asked = true;
    s_hdAsked++;
    h.stage = s_stage;
    h.scale = 0;
    h.view.size0 = w << 16 | hh;  // the original's size, until it is there
    packs_ask(id, shown, n);
}
// A TIMG header in a file, as gx_hires.cpp's prefetchTimg reads it
static void wantTimg(const uint8_t* data, size_t size, size_t off) {
    if (off > size || size - off < 0x20) return;
    const uint8_t* t = data + off;
    auto u16 = [](const uint8_t* p) { return uint32_t(p[0]) << 8 | p[1]; };
    auto u32 = [](const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; };
    const uint32_t fmt = t[0], w = u16(t + 2), h = u16(t + 4), image = u32(t + 0x1C);
    if (fmt > 14 || !w || !h || w > 1024 || h > 1024) return;
    const size_t bytes = texLevelBytes(fmt, w, h);
    if (image < 0x20 || image > size - off || !bytes || bytes > size - off - image) return;
    const uint8_t* palette = nullptr;
    uint32_t paletteBytes = 0;
    if (fmt >= 8 && fmt <= 10) {
        const uint32_t pal = u32(t + 0x0C);
        paletteBytes = u16(t + 0x0A) * 2;
        if (!paletteBytes || pal < 0x20 || pal > size - off || paletteBytes > size - off - pal) return;
        palette = t + pal;
    }
    const bool mipmapped = t[0x14] >= 2 && t[0x17];
    Wanted wanted;
    wanted.id = packs_find(t + image, uint32_t(bytes), fmt, w, h, mipmapped, palette, paletteBytes);
    if (wanted.id < 0) return;
    wanted.w = w;
    wanted.h = h;
    uint32_t levels = 0;
    size_t left = size - off - image;
    for (uint32_t most = mipmapped ? std::min(std::max(1u, uint32_t(t[0x18])), 11u) : 1; levels < most; levels++) {
        const size_t n = texLevelBytes(fmt, std::max(1u, w >> levels), std::max(1u, h >> levels));
        if (n > left) break;
        left -= n;
    }
    if (levels > 1 && !(w & (w - 1)) && !(h & (h - 1)) && ownLevels(t + image, fmt, w, h, levels, palette, t[9])) return;
    // the palette may be shorter than the format allows: such a picture is measured when it is drawn
    wanted.n = palette ? 0 : measure(wanted.shown, t + image, fmt, w, h, levels, nullptr, 0);
    std::lock_guard<std::mutex> l(s_wantedLock);
    s_wanted.push_back(wanted);
}
static void askWanted() {
    std::vector<Wanted> now;
    { std::lock_guard<std::mutex> l(s_wantedLock); now.swap(s_wanted); }
    if (now.empty()) {  // files are also loaded in menus, and while playing
        if (s_loading && !s_waiting && !s_hdAsked && g_displayFrames - s_wantedAt > 120) s_loading = false;
        return;
    }
    s_wantedAt = g_displayFrames;
    if (!s_loading) { s_loading = true; s_stage++; s_stageAsked = 0; s_stageFrame = g_displayFrames; }
    for (const Wanted& w : now) {
        Hd& h = s_hd[size_t(w.id)];
        h.stage = s_stage;
        if (h.data || h.asked || h.useless || !s_hdOn) continue;
        askHd(h, w.id, w.w, w.h, w.shown, w.n);
        s_stageAsked++;
    }
}

// Those that have been read: 2 MB a frame, or 16 while nobody is playing
static HdPicture s_held;  // waits for room
static uint32_t s_heldFor;
static void takeHd() {
    askWanted();
    HdPicture p;
    for (uint32_t bytes = 0; bytes < (s_loading ? 16u : 2u) << 20; packs_done(&p)) {
        if (s_held.data) { p = s_held; s_held.data = nullptr; }
        else if (packs_next(&p)) s_heldFor = 0;
        else break;
        Hd& h = s_hd[size_t(p.id)];
        const uint32_t w = h.view.size0 >> 16, hh = h.view.size0 & 0xFFFF;
        if (p.data && s_hdOn && rsx_left() < p.bytes + HD_LEAVES) {  // what goes is free two frames later
            if (!s_heldFor && !dropHdOfOthers()) dropHdUnused(300);
            if (!s_old.empty() && s_heldFor++ < 6) { s_held = p; return; }
        }
        h.asked = false;
        s_hdAsked--;
        if (!p.data) { h.useless = true; continue; }
        if (!s_hdOn) continue;
        uint32_t offset;
        void* to = rsx_left() < p.bytes + HD_LEAVES ? nullptr : rsx_alloc(p.bytes, &offset);
        if (!to) {
            h.again = g_displayFrames + 600;
            if (!s_hdFull) port_log("[hd] no more room: %u pictures, %u KB, %u KB left\n", s_hdCount, s_hdBytes >> 10, rsx_left() >> 10);
            s_hdFull = true;
            continue;
        }
        memcpy(to, p.data, p.bytes);
        while (uint32_t(w << (h.scale + 1)) <= p.w && uint32_t(hh << (h.scale + 1)) <= p.h) h.scale++;
        h.data = to;
        h.bytes = p.bytes;
        h.drawn = g_displayFrames;
        const uint32_t format = (p.dxt5 ? 0x88 : 0x86) | (p.linear ? 0x20 : 0);
        h.view = makeView(offset, format, p.levels, p.w, p.h, p.linear ? (p.w + 3) / 4 * (p.dxt5 ? 16 : 8) : 0);
        s_hdCount++;
        s_hdBytes += p.bytes;
        s_texChanged = true;
        bytes += p.bytes;
    }
}
bool hiresHasPack() { return !s_hd.empty(); }
bool hiresActive() { return s_hdOn && !s_hd.empty(); }
void hiresSetActive(bool on) {
    if (on == s_hdOn) return;
    gameSync();
    flushBatch();
    s_hdOn = on;
    s_hdFull = false;
    if (!on) dropHdUnused(0);
    for (Hd& h : s_hd) h.again = 0;
    s_texChanged = true;
}

static uint32_t aniso() { return s_aniso >= 16 ? 7 << 4 : s_aniso >= 8 ? 4 << 4 : s_aniso >= 4 ? 2 << 4 : s_aniso >= 2 ? 1 << 4 : 0; }

// What a map was found to be, while nothing about it has changed
static struct Found { uint32_t mode0, mode1, img0, tlut, gen, serial; const uint8_t* ptr; TexEntry* e; } s_found[128];
static void bindMap(int map, uint32_t* outW, uint32_t* outH) {
    const uint32_t mode0 = g.bp[bpTexReg(BP_TX_MODE0, map)], mode1 = g.bp[bpTexReg(BP_TX_MODE1, map)],
                   img0 = g.bp[bpTexReg(BP_TX_IMAGE0, map)], tr = g.bp[bpTexReg(BP_TX_TLUT, map)];
    const uint32_t w = (img0 & 0x3FF) + 1, h = ((img0 >> 10) & 0x3FF) + 1, fmt = (img0 >> 20) & 15;
    const uint8_t* ptr = g.texImage[map];
    *outW = w;
    *outH = h;
    const uint32_t mixed = uint32_t(uintptr_t(ptr) >> 5) * 0x9E3779B1u ^ (mode0 + img0 + tr) * 0x85EBCA6Bu;
    Found& found = s_found[mixed >> 25];
    TexEntry* const known = found.e && found.ptr == ptr && found.serial == s_serial &&
        !((found.mode0 ^ mode0) | (found.mode1 ^ mode1) | (found.img0 ^ img0) | (found.tlut ^ tr)) ? found.e : nullptr;
    if (known && found.gen == s_gen && s_hd.empty()) {
        TexEntry& e = *known;
        e.drawn = g_displayFrames;
        bindSampled(map, e.view, mode0, mode1, (e.view.format >> 16) & 15, e.effect);
        return;
    }
    found.e = nullptr;
    auto ci = known ? s_copies.end() : s_copies.find(ptr);  // it was no copy, and none has come since
    if (ci != s_copies.end() && !notYetWhole(ptr)) {
        const Copy& c = ci->second;
        if (c.outside ? markOf(ptr, c.bytes) == c.mark : unwrittenSince(ptr, c.bytes, c.clock)) { bindSampled(map, ci->second.view, mode0, 0, 1, false, true); return; }
        retire(ci->second.data);  // the game put something else there
        s_copies.erase(ci);
        s_serial++;
        ci = s_copies.end();
    }
    if (!ptr) { bindSampled(map, s_white, mode0, 0, 1); return; }
    uint32_t levels = 1;
    if ((mode0 >> 5) & 3) {
        const uint32_t maxLod = ((mode1 >> 8) & 0xFF) / 16, m = std::max(w, h);
        while (levels <= maxLod && (m >> levels) >= 1) levels++;
        levels = std::min(levels, 11u);
    }
    const bool pal = fmt >= 8 && fmt <= 10;
    TexKey key;
    memset(&key, 0, sizeof key);
    key.ptr = ptr; key.fmt = fmt; key.w = w; key.h = h; key.levels = levels;
    if (pal) { key.tlutOff = tr & 0x3FF; key.tlutFmt = (tr >> 10) & 3; }
    const uint8_t* tlut = pal ? g.tlutMem + (key.tlutOff << 9) : nullptr;
    const uint32_t tlutBytes = std::min(fmt == 8 ? 32u : fmt == 9 ? 512u : 0x8000u, TMEM_TLUT_SIZE - (key.tlutOff << 9));
    TexEntry& e = known ? *known : s_textures[key];
    bool fresh = !e.data, unwritten = false;
    if (fresh) {
        e.bytes = 0;
        for (uint32_t l = 0; l < levels; l++) e.bytes += texLevelBytes(fmt, std::max(1u, w >> l), std::max(1u, h >> l));
    }
    if (!fresh && e.gen != s_gen && trustWriteStamps() && !e.hashAlways && unwrittenSince(ptr, e.bytes, e.clock)) {
        unwritten = true;
        if (!s_texChecks.due(e.frame, e.bytes) && (tlut ? hashBytes(tlut, tlutBytes) : 0) == e.tlutHash) e.gen = s_gen;
    }
    if (fresh || e.gen != s_gen) {
        e.clock = writeClock();
        e.frame = g_displayFrames;
        Timed t(T_CHECKS);
        gTimeChecked += e.bytes;
        const uint64_t dh = hashBytes(ptr, e.bytes), th = tlut ? hashBytes(tlut, tlutBytes) : 0;
        if (unwritten && dh != e.dataHash) e.hashAlways = true;
        if (dh != e.dataHash || th != e.tlutHash) fresh = true;
        e.dataHash = dh;
        e.tlutHash = th;
        e.gen = s_gen;
    }
    e.drawn = g_displayFrames;
    const bool changed = fresh;
    if (fresh && !upload(e, ptr, fmt, w, h, levels, tlut, key.tlutFmt)) {
        static uint32_t said;
        if (said++ < 20) port_log("[gx] no room for a %ux%u texture\n", w, h);
        bindSampled(map, s_white, mode0, 0, 1);
        return;
    }
    if (!s_hd.empty()) {
        // one whose levels are pictures of their own stays the game's: the pack has only its first
        // nor the maps of where goop is: the game draws each from the one before, and reads them
        if (changed) e.hd = e.effect || s_maps.count(ptr) ? -1 : packs_find(ptr, texLevelBytes(fmt, w, h), fmt, w, h, levels > 1, tlut, tlutBytes);
        if (s_hdOn && e.hd >= 0) {
            Hd& hd = s_hd[size_t(e.hd)];
            if (hd.data) { bindHd(map, hd, mode0, mode1, levels); return; }
            if (!hd.asked && !hd.useless && g_displayFrames >= hd.again) {
                float shown[11];
                const int n = measure(shown, ptr, fmt, w, h, levels, tlut, key.tlutFmt);
                askHd(hd, e.hd, w, h, shown, n);
            }
        }
    }
    bindSampled(map, e.view, mode0, mode1, (e.view.format >> 16) & 15, e.effect);
    if (ci == s_copies.end()) found = Found{mode0, mode1, img0, tr, s_gen, s_serial, ptr, &e};
}

unsigned efbCopyLookup(const void* addr, int* w, int* h) {
    auto it = s_copies.find(addr);
    if (it == s_copies.end()) return 0;
    if (w) *w = it->second.w;
    if (h) *h = it->second.h;
    return it->second.offset;
}

// ------------------------------------------------------------------ batches
template <class T> struct Grow {
    T* data = nullptr;
    size_t size = 0, cap = 0;
    T* reserve(size_t extra) {
        if (size + extra > cap) {
            cap = std::max(size + extra, cap * 2 + 1024);
            data = static_cast<T*>(realloc(data, cap * sizeof(T)));
            if (!data) fatal("out of memory for a batch of %u KB", unsigned(cap * sizeof(T) >> 10));
        }
        return data + size;
    }
};
struct Segment { bool arena; uint32_t first, count, vertices, indices; };
static Grow<uint8_t> s_data;
static Grow<uint32_t> s_index;
static std::vector<Segment> s_segments;
static PrimClass s_class;
static uint32_t s_fmt, s_stride, s_count, s_arenaVertices, s_arenaIndices;
static bool s_widened;
static uint8_t* s_arena;
static uint32_t s_arenaOffset, s_arenaUsed, s_arenaGen = 1;
static uint8_t s_xfDirty = 15;  // matrices, normal matrices, second texture matrices, lights

static void resetBatch() {
    s_data.size = s_index.size = 0;
    s_segments.clear();
    s_count = s_arenaVertices = s_arenaIndices = 0;
    s_widened = false;
}
static uint32_t s_rowLo, s_rowHi = 64;  // of the matrices: from, up to
void markXfMem(uint32_t addr, uint32_t count) {
    if (addr < 0x100) {
        s_xfDirty |= 1;
        s_rowLo = std::min(s_rowLo, addr >> 2);
        s_rowHi = std::max(s_rowHi, std::min((addr + count + 3) >> 2, 64u));
        if (addr + count <= 0x100) return;
    }
    if (addr < 0x460 && addr + count > 0x400) s_xfDirty |= 2;
    if (addr < 0x600 && addr + count > 0x500) { s_xfDirty |= 4; g_changed |= CH_VP; }
    if (addr + count > 0x600) s_xfDirty |= 8;
}
void onStateChange() { if (s_index.size || s_arenaIndices) flushBatch(); }
PrimClass primClass(uint8_t op) { return op >= 0xB8 ? PRIM_POINTS : op >= 0xA8 ? PRIM_LINES : PRIM_TRIS; }

static void joinBatch(PrimClass cls, uint32_t fmt, uint32_t stride) {
    if ((s_count || s_arenaVertices) && (cls != s_class || fmt != s_fmt)) flushBatch();
    s_class = cls;
    s_fmt = fmt;
    s_stride = stride;
    s_data.size = size_t(s_count) * stride;
}
static void streamed(uint32_t n) {
    if (!s_segments.empty()) {
        Segment& l = s_segments.back();
        if (!l.arena) l.count += n;
        else s_segments.push_back(Segment{false, uint32_t(s_index.size), n, 0, 0});
    }
    s_index.size += n;
}
uint8_t* primitiveBegin(uint8_t op, uint32_t n, uint32_t fmt, uint32_t stride) {
    joinBatch(primClass(op), fmt, stride);
    return s_data.reserve(size_t(n) * stride);
}
uint32_t primitiveIndices(uint8_t op, uint32_t n, uint32_t base, uint32_t* w) {
    uint32_t* const w0 = w;
    auto tri = [&](uint32_t a, uint32_t b, uint32_t c) { w[0] = base + a; w[1] = base + b; w[2] = base + c; w += 3; };
    switch (op & 0xF8) {
    case 0x80: case 0x88: for (uint32_t i = 0; i + 3 < n; i += 4) { tri(i, i + 1, i + 2); tri(i, i + 2, i + 3); } break;
    case 0x90: for (uint32_t i = 0; i + 2 < n; i += 3) tri(i, i + 1, i + 2); break;
    case 0x98: for (uint32_t i = 2; i < n; i++) { if (i & 1) tri(i - 1, i - 2, i); else tri(i - 2, i - 1, i); } break;
    case 0xA0: for (uint32_t i = 2; i < n; i++) tri(0, i - 1, i); break;
    case 0xA8: for (uint32_t i = 0; i + 1 < n; i += 2) { *w++ = base + i; *w++ = base + i + 1; } break;
    case 0xB0: for (uint32_t i = 1; i < n; i++) { *w++ = base + i - 1; *w++ = base + i; } break;
    default: for (uint32_t i = 0; i < n; i++) *w++ = base + i; break;
    }
    return uint32_t(w - w0);
}
void primitiveEnd(uint8_t op, uint32_t n) {
    if (!s_ready || !n) return;
    const uint32_t base = s_count;
    s_count += n;
    s_data.size = size_t(s_count) * s_stride;
    streamed(primitiveIndices(op, n, base, s_index.reserve(size_t(n) * 3)));
}
void appendDecoded(PrimClass cls, uint32_t fmt, uint32_t stride, const uint8_t* verts, uint32_t n, const uint32_t* idx, uint32_t nidx) {
    joinBatch(cls, fmt, stride);
    if (!s_ready || !n) return;
    memcpy(s_data.reserve(size_t(n) * stride), verts, size_t(n) * stride);
    const uint32_t base = s_count;
    s_count += n;
    s_data.size = size_t(s_count) * stride;
    uint32_t* w = s_index.reserve(nidx);
    for (uint32_t i = 0; i < nidx; i++) w[i] = idx[i] + base;
    streamed(nidx);
}

// 16-bit indices where they do; bit 0 of an index offset says they do not
static uint32_t putIndices(void* to, uint32_t offset, const uint32_t* idx, uint32_t n, bool wide) {
    if (wide) { memcpy(to, idx, n * 4); return offset | 1; }
    uint32_t* o = static_cast<uint32_t*>(to);
    for (uint32_t i = 0; i + 1 < n; i += 2) *o++ = idx[i] << 16 | idx[i + 1];
    if (n & 1) *o = idx[n - 1] << 16;
    return offset;
}
bool arenaEnabled() { return s_arena != nullptr; }
uint32_t arenaGeneration() { return s_arenaGen; }
bool batchUsesArena() { return s_arenaIndices != 0; }
bool arenaUpload(const uint8_t* verts, uint32_t n, uint32_t stride, const uint32_t* idx, uint32_t nidx, ArenaRef& out) {
    const uint32_t vb = (n * stride + 127) & ~127u, need = vb + ((nidx * 4 + 127) & ~127u);
    if (!s_ready || need > ARENA_BYTES / 8) return false;
    if (s_arenaUsed + need > ARENA_BYTES) {
        flushBatch();
        rsx_finish();
        s_arenaUsed = 0;
        s_arenaGen++;
    }
    memcpy(s_arena + s_arenaUsed, verts, size_t(n) * stride);
    out.gen = s_arenaGen;
    out.baseVertex = int32_t(s_arenaOffset + s_arenaUsed);
    out.iOff = putIndices(s_arena + s_arenaUsed + vb, s_arenaOffset + s_arenaUsed + vb, idx, nidx, n > 65536);
    s_arenaUsed += need;
    return true;
}
// What is kept in graphics memory is written once and drawn for as long as it lasts, so a shape that comes to harm there
// would stay gone. One a picture is looked at, here and there, and if it is not what was put there, all are put there anew.
static bool s_arenaBad;
static uint32_t s_arenaTurn, s_arenaAt, s_arenaCount, s_arenaHarmed;
static void lookAtArena(const ArenaRef& ref, const uint8_t* was, uint32_t bytes) {
    if (s_arenaAt++ != s_arenaTurn || !was || bytes < 64) return;
    const uint32_t words = bytes / 4, step = std::max(words / 48, 1u) | 1;
    const volatile uint32_t* const is = reinterpret_cast<const volatile uint32_t*>(s_arena + (uint32_t(ref.baseVertex) - s_arenaOffset));
    for (uint32_t i = g_displayFrames % step; i < words; i += step) {
        uint32_t v;
        memcpy(&v, was + i * 4, 4);
        if (is[i] == v) continue;
        if (s_arenaHarmed++ < 20)
            port_log("[gx] a shape kept in graphics memory has changed there: %u bytes at %u, word %u is %08x and was %08x\n", bytes,
                     uint32_t(ref.baseVertex) - s_arenaOffset, i, unsigned(is[i]), unsigned(v));
        s_arenaBad = true;
        return;
    }
}
static uint32_t s_harm;  // debug/harm.txt: every so many pictures, all shapes kept there come to harm
static void arenaPicture() {
    if (s_harm && s_arena && g_displayFrames % s_harm == 0 && !s_arenaBad) {
        rsx_finish();
        memset(s_arena, 0, s_arenaUsed);
        port_log("[gx] for a test: %u KB of shapes wiped\n", s_arenaUsed >> 10);
    }
    s_arenaCount = s_arenaAt;
    s_arenaAt = 0;
    if (++s_arenaTurn >= s_arenaCount) s_arenaTurn = 0;
    if (!s_arenaBad) return;
    s_arenaBad = false;
    port_log("[gx] all shapes are put there anew\n");
    rsx_finish();
    s_arenaUsed = 0;
    s_arenaGen++;
}
void appendArena(PrimClass cls, uint32_t fmt, uint32_t stride, const ArenaRef& ref, uint32_t n, uint32_t nidx, const uint8_t* was) {
    joinBatch(cls, fmt, stride);
    if (s_ready && n && nidx) lookAtArena(ref, was, n * stride);
    if (!s_ready || !n || !nidx) return;
    if (s_segments.empty() && s_index.size) s_segments.push_back(Segment{false, 0, uint32_t(s_index.size), 0, 0});
    s_segments.push_back(Segment{true, 0, nidx, uint32_t(ref.baseVertex), uint32_t(ref.iOff)});
    s_arenaVertices += n;
    s_arenaIndices += nidx;
}

// Lines as wide as GXSetLineWidth asks, as two triangles each: widened along the shorter way on screen, by moving the
// corners in the space before the position matrix
static void widenLines() {
    static Grow<uint8_t> verts;
    static Grow<uint32_t> idx;
    const VtxFmtLayout& l = vtxFmtLayout(s_fmt);
    const uint32_t st = s_stride, defIdx = g.xfReg[XFR_MATIDX_A] & 63, lines = uint32_t(s_index.size / 2);
    const float P[4] = {xff(XFR_PROJ), xff(XFR_PROJ + 1), xff(XFR_PROJ + 2), xff(XFR_PROJ + 3)};
    const float vx = xff(XFR_VIEWPORT), vy = xff(XFR_VIEWPORT + 1), lw = float(g.bp[BP_LPSIZE] & 0xFF) / 6.0f;
    const bool ortho = g.xfReg[XFR_PROJ + 6] & 1;
    verts.size = idx.size = 0;
    uint8_t* vo = verts.reserve(size_t(lines) * 4 * st);
    uint32_t* io = idx.reserve(size_t(lines) * 6);
    for (uint32_t n = 0; n < lines; n++) {
        const uint8_t* end[2] = {s_data.data + size_t(s_index.data[2 * n]) * st, s_data.data + size_t(s_index.data[2 * n + 1]) * st};
        float w[2], sx[2], sy[2], m[2][12];
        for (int e = 0; e < 2; e++) {
            float pos[3], view[3];
            memcpy(pos, end[e], 12);
            memcpy(m[e], &g.xfMem[((s_fmt & VF_MTX) ? (end[e][l.mtx] & 63) : defIdx) * 4], 48);
            for (int r = 0; r < 3; r++) view[r] = m[e][4 * r] * pos[0] + m[e][4 * r + 1] * pos[1] + m[e][4 * r + 2] * pos[2] + m[e][4 * r + 3];
            w[e] = ortho ? 1.0f : -view[2];
            const float aw = std::max(fabsf(w[e]), 1e-6f);
            sx[e] = vx * (P[0] * view[0] + (ortho ? P[1] : P[1] * view[2])) / aw;
            sy[e] = vy * (P[2] * view[1] + (ortho ? P[3] : P[3] * view[2])) / aw;
        }
        const bool inX = fabsf(sy[1] - sy[0]) > fabsf(sx[1] - sx[0]);
        for (int e = 0; e < 2; e++) {
            const float* a = m[e];
            const float k = inX ? vx * P[0] : vy * P[2], d = k != 0.0f ? 0.5f * lw * w[e] / k : 0.0f;
            // one column of the inverse of the matrix's 3x3
            float dp[3] = {0, 0, 0};
            const float c0 = a[5] * a[10] - a[6] * a[9], c1 = a[6] * a[8] - a[4] * a[10], c2 = a[4] * a[9] - a[5] * a[8];
            const float det = a[0] * c0 + a[1] * c1 + a[2] * c2;
            if (fabsf(det) > 1e-20f) {
                dp[0] = d * (inX ? c0 : a[2] * a[9] - a[1] * a[10]) / det;
                dp[1] = d * (inX ? c1 : a[0] * a[10] - a[2] * a[8]) / det;
                dp[2] = d * (inX ? c2 : a[1] * a[8] - a[0] * a[9]) / det;
            }
            for (int side = 0; side < 2; side++) {
                uint8_t* v = vo + size_t(4 * n + 2 * e + side) * st;
                memcpy(v, end[e], st);
                float pos[3];
                memcpy(pos, v, 12);
                for (int c = 0; c < 3; c++) pos[c] += side ? dp[c] : -dp[c];
                memcpy(v, pos, 12);
            }
        }
        const uint32_t b = 4 * n, q[6] = {b, b + 1, b + 3, b, b + 3, b + 2};
        memcpy(io + 6 * n, q, sizeof q);
    }
    verts.size = size_t(lines) * 4 * st;
    idx.size = size_t(lines) * 6;
    std::swap(verts, s_data);
    std::swap(idx, s_index);
    s_count = lines * 4;
    s_class = PRIM_TRIS;
    s_widened = true;
}

// ------------------------------------------------------------------ state
static void setTarget(uint32_t colour, uint32_t pitch, uint32_t depth, uint32_t depthPitch, uint32_t w, uint32_t h, uint32_t samples = 0) {
    rsx_target(colour, pitch, depth, depthPitch, w, h, samples);
    rsx_cmd(NV40TCL_VIEWPORT_HORIZ, 2);
    rsx_word(w << 16);
    rsx_word(h << 16);
}
static void efbTarget() {
    if (s_samples) setTarget(s_multi, EFB_PITCH * 2, s_multiZeta, EFB_PITCH * 2, s_pixW, s_pixH, s_samples);
    else setTarget(s_efb, EFB_PITCH, s_zeta, EFB_PITCH, s_pixW, s_pixH);
}

static void viewport(const uint32_t v[8]) {
    bool same = true;
    for (int i = 0; i < 8; i++) {
        const uint32_t r = (NV40TCL_VIEWPORT_OFFSET >> 2) + i;
        same = same && s_known[r] && s_value[r] == v[i];
        s_known[r] = 1;
        s_value[r] = v[i];
    }
    if (same) return;
    rsx_cmd(NV40TCL_VIEWPORT_OFFSET, 8);
    memcpy(gRsxAt, v, 32);
    gRsxAt += 8;
}
static void viewport(float sx, float sy, float sz, float ox, float oy, float oz) {
    const float f[8] = {ox, oy, oz, 0, sx, sy, sz, 0};
    uint32_t v[8];
    memcpy(v, f, sizeof v);
    viewport(v);
}
static void scissor(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    state(NV40TCL_SCISSOR_HORIZ, w << 16 | x);
    state(NV40TCL_SCISSOR_HORIZ + 4, h << 16 | y);
}

static float hudOffset(float at) { return at < EFB_W / 3.0f ? 0.0f : at > EFB_W * 2 / 3.0f ? 2 * s_ox : s_ox; }
static float centredOffset(float at) { return s_hud ? hudOffset(s_hudAnchor >= 0.0f ? s_hudAnchor : at) : s_ox; }

// How far across the screen the batch reaches. Of what is kept in graphics memory only the middle is known.
static void screenExtent(float sx, float cx, float* lo, float* hi) {
    const VtxFmtLayout& l = vtxFmtLayout(s_fmt);
    const float p0 = xff(XFR_PROJ), p1 = xff(XFR_PROJ + 1);
    const bool ortho = g.xfReg[XFR_PROJ + 6] & 1;
    *lo = 1e30f;
    *hi = -1e30f;
    auto point = [&](const float* pos, uint32_t idx) {
        float m[12];
        memcpy(m, &g.xfMem[std::min(idx, 61u) * 4], 48);
        const float x = m[0] * pos[0] + m[1] * pos[1] + m[2] * pos[2] + m[3], z = m[8] * pos[0] + m[9] * pos[1] + m[10] * pos[2] + m[11];
        if (!ortho && z > -1e-6f) return;  // behind the eye
        const float X = ortho ? cx + sx * (p0 * x + p1) : cx + sx * (p0 * x + p1 * z) / -z;
        *lo = std::min(*lo, X);
        *hi = std::max(*hi, X);
    };
    for (uint32_t v = 0; v < s_count; v++) {
        const uint8_t* at = s_data.data + size_t(v) * s_stride;
        float pos[3];
        memcpy(pos, at, 12);
        point(pos, (s_fmt & VF_MTX) ? at[l.mtx] & 63 : g.xfReg[XFR_MATIDX_A] & 63);
    }
    if (!s_count) { const float middle[3] = {0, 0, 0}; point(middle, g.xfReg[XFR_MATIDX_A] & 63); }
}

static XMap mapNow() {
    XMap m;
    if (!wide()) return m;
    const bool ortho = g.xfReg[XFR_PROJ + 6] & 1;
    if (s_stretch2D && ortho) { m.a = s_stretch; return m; }  // a fade or wipe: all of it across the picture
    if (s_wide2D && ortho) { m.b = s_ox; return m; }          // laid out wide by the game
    const float sx = xff(XFR_VIEWPORT), cx = xff(XFR_VIEWPORT + 3) - 342.0f;
    if (fabsf(fabsf(sx) * 2.0f - EFB_W) >= 2.0f || fabsf(cx - EFB_W / 2) >= 2.0f) { m.b = centredOffset(cx); return m; }
    float lo, hi;
    if (!ortho) {
        if (s_hud) {  // a solid part of the HUD, the water tank
            screenExtent(sx, cx, &lo, &hi);
            m.b = lo <= hi ? centredOffset((lo + hi) / 2) : s_ox;
            return m;
        }
        m.a = s_stretch;
        const float p00 = xff(XFR_PROJ), p11 = xff(XFR_PROJ + 2), aspect = p00 != 0.0f ? fabsf(p11 / p00) : 0.0f;
        static const float kCamAspect = 660.0f * 0.91346145f / 448.0f;
        if (aspect < kCamAspect * sqrtf(s_wide)) m.clip = 1.0f / s_stretch;  // not widened by the game
        return m;
    }
    // flat and across the whole width: pictures stay in the middle, fades and the screen drawn back are stretched
    bool artwork = false;
    const uint32_t stages = ((g.bp[BP_GENMODE] >> 10) & 15) + 1;
    for (uint32_t st = 0; (g.bp[BP_CMODE0] >> 3 & 1) && st < stages && !artwork; st++) {
        const uint32_t ord = (g.bp[BP_TREF + (st >> 1)] >> ((st & 1) * 12)) & 0x3FF;
        if (!(ord >> 6 & 1)) continue;
        const int map = int(ord & 7);
        const uint32_t img0 = g.bp[bpTexReg(BP_TX_IMAGE0, map)];
        artwork = g.texImage[map] && (img0 & 0x3FF) >= 31 && ((img0 >> 10) & 0x3FF) >= 31 && !s_copies.count(g.texImage[map]);
    }
    if (s_count) screenExtent(sx, cx, &lo, &hi);
    else { lo = 0; hi = EFB_W; }
    const bool spans = lo <= 2.0f && hi >= EFB_W - 2.0f;
    if (spans && !artwork) m.a = s_stretch;
    else m.b = spans ? s_ox : centredOffset((lo + hi) / 2);
    return m;
}
// Columns of the game's as whole pixels, rounded outwards; its whole width is the whole picture
static void columns(int x, int w, const XMap& m, int* x0, int* x1) {
    if (x <= 0 && x + w >= EFB_W) { *x0 = 0; *x1 = s_pixW; return; }
    *x0 = std::max(0, int(floorf((x * m.a + m.b) * s_scale + 0.01f)));
    *x1 = std::min(s_pixW, int(ceilf(((x + w) * m.a + m.b) * s_scale - 0.01f)));
}
static void rows(int y, int h, int* y0, int* y1) {
    *y0 = std::max(0, int(floorf(y * s_scale)));
    *y1 = std::min(s_pixH, int(ceilf((y + h) * s_scale)));
}

static bool s_counting;  // the game is counting pixels
// Where on the picture it goes: kept, as it changes far less often than what is drawn
static struct Window {
    float a, b, scale;
    int w, h;
    bool known, empty;
    uint32_t across, down, view[8];
} win;
static void findWindow() {
    win.empty = true;
    const uint32_t tl = g.bp[BP_SCISSOR_TL], br = g.bp[BP_SCISSOR_BR];
    const int x0 = std::max(0, int((tl >> 12) & 0x7FF) - 342), y0 = std::max(0, int(tl & 0x7FF) - 342);
    const int x1 = std::min(int(EFB_W), int((br >> 12) & 0x7FF) - 341), y1 = std::min(int(EFB_H), int(br & 0x7FF) - 341);
    if (x1 <= x0 || y1 <= y0) return;
    int left, right, top, bottom;
    columns(x0, x1 - x0, s_xmap, &left, &right);
    rows(y0, y1 - y0, &top, &bottom);
    if (right <= left || bottom <= top) return;
    win.across = uint32_t(right - left) << 16 | uint32_t(left);
    win.down = uint32_t(bottom - top) << 16 | uint32_t(top);
    const float zs = xff(XFR_VIEWPORT + 2) / 16777215.0f, zo = xff(XFR_VIEWPORT + 5) / 16777215.0f;
    const float f[8] = {((xff(XFR_VIEWPORT + 3) - 342.0f) * s_xmap.a + s_xmap.b) * s_scale, (xff(XFR_VIEWPORT + 4) - 342.0f) * s_scale, zo - zs * 0.5f, 0, xff(XFR_VIEWPORT) * s_xmap.a * s_scale, xff(XFR_VIEWPORT + 1) * s_scale, zs * 0.5f, 0};
    memcpy(win.view, f, sizeof f);
    win.empty = false;
}
static bool applyState() {  // false: nothing of it can be seen
    const XMap m = mapNow();
    if (!win.known || (g_changed & CH_VIEW) || m.a != win.a || m.b != win.b || s_scale != win.scale || s_pixW != win.w || s_pixH != win.h) {
        s_xmap = m;
        g_changed &= ~CH_VIEW;
        win.known = true; win.a = m.a; win.b = m.b; win.scale = s_scale; win.w = s_pixW; win.h = s_pixH;
        findWindow();
    }
    if (s_xmap.clip != m.clip) s_xmap.clip = m.clip;
    if (win.empty) return false;
    state(NV40TCL_SCISSOR_HORIZ, win.across);
    state(NV40TCL_SCISSOR_HORIZ + 4, win.down);
    viewport(win.view);
    state(NV40TCL_DEPTH_CONTROL, g.xfReg[0x05] == 0 ? 1 : 1 << 4);  // clip at near and far, or clamp

    const uint32_t cull = (g.bp[BP_GENMODE] >> 14) & 3;
    const bool culls = cull && s_class == PRIM_TRIS && !s_widened;
    state(NV40TCL_CULL_FACE_ENABLE, culls);
    if (culls) state(NV40TCL_CULL_FACE, cull == 1 ? 0x405 : cull == 2 ? 0x404 : 0x408);

    const uint32_t z = g.bp[BP_ZMODE];
    state(NV40TCL_DEPTH_TEST_ENABLE, z & 1);
    if (z & 1) state(NV40TCL_DEPTH_FUNC, 0x200 + ((z >> 1) & 7));
    else if (s_counting) {  // only what goes through the depth test is counted
        state(NV40TCL_DEPTH_TEST_ENABLE, 1);
        state(NV40TCL_DEPTH_FUNC, 0x207);
    }
    state(NV40TCL_DEPTH_WRITE_ENABLE, (z & 1) && (z >> 4 & 1));

    const bool hasAlpha = (g.bp[BP_PE_CONTROL] & 7) == 1;
    const uint32_t cm = g.bp[BP_CMODE0], cm1 = g.bp[BP_CMODE1];
    const bool constAlpha = cm1 >> 8 & 1;
    state(NV40TCL_COLOR_MASK, (cm >> 3 & 1 ? 0x00010101 : 0) | (hasAlpha && ((cm >> 4 & 1) || constAlpha) ? 0x01000000 : 0));
    static const uint16_t srcF[8] = {0, 1, 0x306, 0x307, 0x302, 0x303, 0x304, 0x305}, dstF[8] = {0, 1, 0x300, 0x301, 0x302, 0x303, 0x304, 0x305};
    auto factor = [&](uint32_t f) { return hasAlpha ? f : f == 0x304 ? 1u : f == 0x305 ? 0u : f; };
    const uint32_t ADD = 0x8006, REVSUB = 0x800B, CONST_ALPHA = 0x8003;
    uint32_t s = 1, d = 0, eq = ADD, eqA = ADD;
    const bool blends = cm & 1, logic = !blends && (cm >> 1 & 1);
    if (blends && (cm >> 11 & 1)) { s = d = 1; eq = eqA = REVSUB; }
    else if (blends) { s = factor(srcF[(cm >> 8) & 7]); d = factor(dstF[(cm >> 5) & 7]); }
    uint32_t sA = s, dA = d;
    if (constAlpha) { sA = CONST_ALPHA; dA = 0; eqA = ADD; state(NV40TCL_BLEND_COLOR, (cm1 & 0xFF) << 24); }
    const bool on = !logic && (blends || constAlpha);
    state(NV40TCL_BLEND_ENABLE, on);
    if (on) {
        state(NV40TCL_BLEND_FUNC_SRC, sA << 16 | s);
        state(NV40TCL_BLEND_FUNC_SRC + 4, dA << 16 | d);
        state(NV40TCL_BLEND_EQUATION, eqA << 16 | eq);
    }
    state(NV40TCL_COLOR_LOGIC_OP_ENABLE, logic);
    if (logic) {
        static const uint16_t op[16] = {0x1500, 0x1501, 0x1502, 0x1503, 0x1504, 0x1505, 0x1506, 0x1507,
                                        0x1508, 0x1509, 0x150A, 0x150B, 0x150C, 0x150D, 0x150E, 0x150F};
        state(NV40TCL_COLOR_LOGIC_OP, op[(cm >> 12) & 15]);
    }
    if (s_class == PRIM_POINTS) state(NV40TCL_POINT_SIZE, bits(std::max(1.0f, float((g.bp[BP_LPSIZE] >> 8) & 0xFF) / 6.0f * s_scale)));
    return true;
}

static void rgba(uint32_t v, float o[4]) { for (int i = 0; i < 4; i++) o[i] = float((v >> (24 - 8 * i)) & 255) / 255.0f; }

static void vertexConstants(const VpEntry&, const float scale[8][4], uint32_t scaled) {
    const bool perVertex = s_fmt & VF_MTX;
    if (perVertex && (s_xfDirty & 1)) {
        if (s_rowHi > s_rowLo) constants(VC_MTX + s_rowLo, reinterpret_cast<const float(*)[4]>(&g.xfMem[s_rowLo * 4]), s_rowHi - s_rowLo);
        s_rowLo = 64; s_rowHi = 0;
    }
    bool lit = false, post = g.xfReg[XFR_DUALTEX] & 1;
    for (int i = 0; i < 4; i++) lit |= (g.xfReg[XFR_COLOR0CTRL + i] & 2) != 0;
    if (perVertex && lit && (s_xfDirty & 2)) {
        normalRows(VC_NRM, &g.xfMem[0x400], 32);
    }
    if (lit && (s_xfDirty & 8)) {
        float l[40][4];
        memset(l, 0, sizeof l);
        for (int i = 0; i < 8; i++) {
            const uint32_t* m = &g.xfMem[0x600 + i * 16];
            rgba(m[3], l[i * 5]);
            for (int r = 0; r < 4; r++) memcpy(l[i * 5 + 1 + r], m + 4 + r * 3, 12);
        }
        constants(VC_LIGHT, l, 40);
    }
    if (post && (s_xfDirty & 4)) constants(VC_POST, reinterpret_cast<const float(*)[4]>(&g.xfMem[0x500]), 64);
    s_xfDirty &= ~((perVertex ? 1 : 0) | (perVertex && lit ? 2 : 0) | (lit ? 8 : 0) | (post ? 4 : 0));

    static float p[4][4], clip;
    if ((g_changed & CH_PROJ) || clip != s_xmap.clip) {
    g_changed &= ~CH_PROJ;
    clip = s_xmap.clip;
    const float P[6] = {xff(XFR_PROJ), xff(XFR_PROJ + 1), xff(XFR_PROJ + 2), xff(XFR_PROJ + 3), xff(XFR_PROJ + 4), xff(XFR_PROJ + 5)};
    // GX's depth runs from -w to 0, the RSX's from -w to w, drawn in a little: what lies exactly on the near plane, as
    // all 2D does, or on the far one stays whatever the rounding
    const float in = 0.999999f;
    const float q[4][4] = {{P[0], 0, P[1], 0}, {0, P[2], P[3], 0}, {0, 0, (2 * P[4] - 1) * in, 2 * P[5] * in}, {0, 0, -1, 0}};
    memcpy(p, q, sizeof p);
    if (g.xfReg[XFR_PROJ + 6] & 1) {
        const float o[4][4] = {{P[0], 0, 0, P[1]}, {0, P[2], 0, P[3]}, {0, 0, 2 * P[4] * in, (2 * P[5] + 1) * in}, {0, 0, 0, 1}};
        memcpy(p, o, sizeof p);
    }
    for (float& v : p[0]) v *= s_xmap.clip;
    }
    constants(VC_PROJ, p, 4);
    static float ch[4][4];
    static uint32_t chOf[4];  // 0 is black, which `ch` starts as
    for (int i = 0; i < 4; i++) {
        const uint32_t c = g.xfReg[(i < 2 ? XFR_AMB0 : XFR_MAT0 - 2) + i];
        if (c != chOf[i]) { rgba(c, ch[i]); chOf[i] = c; }
    }
    constants(VC_AMB, ch, 4);
    const uint32_t a = g.xfReg[XFR_MATIDX_A], b = g.xfReg[XFR_MATIDX_B];
    if (perVertex) {  // the vertices bring all but the eighth coordinate's
        static float last[1][4];
        static uint32_t lastOf;  // 0 is 0
        if (lastOf != (b >> 18 & 63)) { lastOf = b >> 18 & 63; last[0][0] = float(lastOf); }
        constants(VC_IDX + 2, last, 1);
    } else {
        auto rows = [](uint32_t index) { return reinterpret_cast<const float(*)[4]>(&g.xfMem[std::min(index & 63, 61u) * 4]); };
        constants(VC_DRAWPOS, rows(a), 3);
        if (lit) {
            for (uint32_t r = 0; r < 3; r++) normalRows(VC_DRAWNRM + r, &g.xfMem[0x400 + ((a + r) & 31) * 3], 1);
        }
        const uint32_t coords = std::min(g.xfReg[XFR_NUMTEXGENS] & 15, 8u);
        for (uint32_t i = 0; i < coords; i++) {
            if ((g.xfReg[XFR_TEXGEN + i] >> 4 & 7) == 0) constants(VC_DRAWTEX + i * 3, rows(i < 4 ? a >> (6 * i + 6) : b >> (6 * i - 24)), 3);
        }
    }
    if (scaled) constants(VC_SCALE, scale, 8);
    constants(VC_K, &kVpK, 1);
}

// `n` still has what the last draw put there: only what has changed is worked out again
static void colourNumbers(float n[FC_COUNT][4], const uint32_t texW[8], const uint32_t texH[8]) {
    static uint32_t sizeW[8], sizeH[8];
    const uint32_t changed = g_changed;
    g_changed &= ~(CH_TEV | CH_FOG | CH_ALPHA | CH_INDIRECT);
    if (changed & CH_TEV) for (int i = 0; i < 4; i++) {
        const uint32_t ra = g.bp[BP_TEV_REG + 2 * i], bg = g.bp[BP_TEV_REG + 2 * i + 1], ka = g.kreg[2 * i], kb = g.kreg[2 * i + 1];
        static uint32_t known[4][4];
        static bool any[4];
        uint32_t* const o = known[i];
        if (any[i] && !((o[0] ^ ra) | (o[1] ^ bg) | (o[2] ^ ka) | (o[3] ^ kb))) continue;
        any[i] = true; o[0] = ra; o[1] = bg; o[2] = ka; o[3] = kb;
        const float k = 1.0f / 255.0f;
        n[FC_TEV + i][0] = sext11(ra & 0x7FF) * k; n[FC_TEV + i][1] = sext11(bg >> 12 & 0x7FF) * k;
        n[FC_TEV + i][2] = sext11(bg & 0x7FF) * k; n[FC_TEV + i][3] = sext11(ra >> 12 & 0x7FF) * k;
        n[FC_KONST + i][0] = (ka & 0xFF) * k; n[FC_KONST + i][1] = (kb >> 12 & 0xFF) * k;
        n[FC_KONST + i][2] = (kb & 0xFF) * k; n[FC_KONST + i][3] = (ka >> 12 & 0xFF) * k;
    }
    for (int m = 0; m < 8; m++) {  // of the maps this drawing has
        if (!texW[m] || (texW[m] == sizeW[m] && texH[m] == sizeH[m])) continue;
        sizeW[m] = texW[m]; sizeH[m] = texH[m];
        const float w = float(texW[m]), h = float(texH[m]);
        n[FC_SIZE + m][0] = w; n[FC_SIZE + m][1] = h; n[FC_SIZE + m][2] = 1.0f / w; n[FC_SIZE + m][3] = 1.0f / h;
    }
    if (changed & CH_FOG) {
        auto fogFloat = [](uint32_t r) { uint32_t b = (r >> 19 & 1) << 31 | (r >> 11 & 0xFF) << 23 | (r & 0x7FF) << 12; float f; memcpy(&f, &b, 4); return f; };
        const int bs = int(g.bp[BP_FOG2] & 31);
        n[FC_FOG][0] = ldexpf(fogFloat(g.bp[BP_FOG0]), bs);
        n[FC_FOG][1] = ldexpf(float(g.bp[BP_FOG1] & 0xFFFFFF) / 8388638.0f, bs - 1);
        n[FC_FOG][2] = fogFloat(g.bp[BP_FOG3]);
        rgba(g.bp[BP_FOG_COLOR] << 8 | 255, n[FC_FOGCOLOR]);
    }
    if (changed & CH_ALPHA) {
        const uint32_t ac = g.bp[BP_ALPHACOMPARE];
        n[FC_ALPHA][0] = alphaThreshold(ac >> 16 & 7, ac & 0xFF);
        n[FC_ALPHA][1] = alphaThreshold(ac >> 19 & 7, ac >> 8 & 0xFF);
    }
    if (!(changed & CH_INDIRECT)) return;
    for (int m = 0; m < 3; m++) {
        const uint32_t* r = &g.bp[BP_IND_MTX + 3 * m];
        const int sc = int((r[0] >> 22 & 3) | (r[1] >> 22 & 3) << 2 | (r[2] >> 22 & 3) << 4) - 17;
        const float k = sc >= 24 ? 0.0f : ldexpf(1.0f / 1024.0f, sc);  // shifted that far, nothing is left of it
        for (int c = 0; c < 3; c++) {
            n[FC_INDROW + 2 * m][c] = sext11(r[c] & 0x7FF) * k;
            n[FC_INDROW + 2 * m + 1][c] = sext11(r[c] >> 11 & 0x7FF) * k;
        }
    }
    for (int i = 0; i < 4; i++) {
        const uint32_t ss = (g.bp[i < 2 ? BP_RAS1_SS0 : BP_RAS1_SS1] >> ((i & 1) * 8)) & 0xFF;
        n[FC_INDSCALE + i][0] = 1.0f / float(1 << (ss & 15));
        n[FC_INDSCALE + i][1] = 1.0f / float(1 << (ss >> 4 & 15));
    }
}

static uint32_t s_layout = ~0u;  // the vertex format the arrays are set up for
static void vertexLayout() {
    if (s_layout == s_fmt) return;
    s_layout = s_fmt;
    const VtxFmtLayout& l = vtxFmtLayout(s_fmt);
    enum { FLOAT = 2, NORMAL_BYTE = 4, BYTE = 7 };
    auto attr = [&](int slot, bool on, uint32_t at, uint32_t n, uint32_t type) {
        state(NV40TCL_VTXFMT(slot), on ? s_stride << 8 | n << 4 | type : 2);
        if (on) state(NV40TCL_VTXBUF_ADDRESS(slot), at);
    };
    attr(VA_POS, true, 0, 3, FLOAT);
    attr(VA_NRM, s_fmt & VF_NRM, l.nrm, 3, FLOAT);
    attr(VA_BIN, s_fmt & VF_NBT, l.nrm + 12, 3, FLOAT);
    attr(VA_TAN, s_fmt & VF_NBT, l.nrm + 24, 3, FLOAT);
    for (int c = 0; c < 2; c++) attr(VA_CLR0 + c, s_fmt & (VF_CLR0 << c), l.clr[c], 4, NORMAL_BYTE);
    attr(VA_MTXA, s_fmt & VF_MTX, l.mtx, 4, BYTE);
    attr(VA_MTXB, s_fmt & VF_MTX, l.mtx + 4, 4, BYTE);
    for (int t = 0; t < 8; t++) attr(VA_TEX0 + t, s_fmt & (VF_TEX0 << t), l.tex[t], 2, FLOAT);
}

static const uint32_t BASE_OFFSET = 0x1738;  // added to every attribute's address
// The RSX remembers vertices by where they were, and does not notice that other ones have been put there since, as the
// ring's are in every other picture and the arena's when it starts over. An emulator reads them anew each time; a PS3
// draws with the old ones: a part that flashes, or is missing for as long as nothing else drives them out.
static void vertexCaches() {
    static uint32_t ring, arena;
    if (ring != gRingGeneration || arena != s_arenaGen) {
        ring = gRingGeneration; arena = s_arenaGen;
        rsx_reg(NV40TCL_VTX_CACHE_INVALIDATE2, 0);  // the memory's
    }
    rsx_reg(NV40TCL_VTX_CACHE_INVALIDATE, 0);  // the finished ones; three times, as Sony's own library does it
    rsx_reg(NV40TCL_VTX_CACHE_INVALIDATE, 0);
    rsx_reg(NV40TCL_VTX_CACHE_INVALIDATE, 0);
}
static void drawIndexed(uint32_t mode, uint32_t vertices, uint32_t indices, uint32_t count) {
    rsx_room();
    state(BASE_OFFSET, vertices);
    vertexCaches();
    rsx_cmd(NV40TCL_VB_INDEX_BATCH_OFFSET, 2);
    rsx_word(indices & ~1u);
    rsx_word(indices & 1 ? 0 : 1 << 4);
    rsx_reg(NV40TCL_BEGIN_END, mode);
    for (uint32_t at = 0; at < count;) {
        const uint32_t n = std::min((count - at + 255) / 256, 2000u);
        rsx_room();
        rsx_word(0x40000000 | n << 18 | NV40TCL_VB_INDEX_BATCH_DRAW);
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t m = std::min(count - at, 256u);
            rsx_word((m - 1) << 24 | at);
            at += m;
        }
    }
    rsx_reg(NV40TCL_BEGIN_END, 0);
}

// Pixels the alpha test drops still write their depth when the test comes after the depth test
static bool depthWithoutAlpha() {
    const uint32_t f = (g.bp[BP_ALPHACOMPARE] >> 16) & 0xFF;
    return (g.bp[BP_PE_CONTROL] & (1 << 6)) && (g.bp[BP_ZMODE] & 0x11) == 0x11 && f != 0x3F && f != 0x7F;
}

static uint32_t s_countedTriangles;
void flushBatch() {
    Timed timed(T_DRAW);
    if ((!s_index.size && !s_arenaIndices) || !s_ready) { resetBatch(); return; }
    if (s_class == PRIM_LINES && s_segments.empty()) widenLines();
    const uint32_t vbytes = uint32_t(s_data.size), ibytes = uint32_t(s_index.size * 4);
    if (!rsx_ring_reserve(((vbytes + 127) & ~127u) + ((ibytes + 127) & ~127u) + 32768)) {
        port_log("[gx] a batch of %u KB does not fit\n", vbytes >> 10);
        resetBatch();
        return;
    }
    rsx_room();
    if (!applyState()) { resetBatch(); return; }

    uint32_t texW[8] = {0}, texH[8] = {0};
    float scale[8][4];
    const uint32_t gen = g.bp[BP_GENMODE], stages = ((gen >> 10) & 15) + 1, inds = std::min((gen >> 16) & 7, 4u);
    uint32_t used = 0, scaled = 0, proj;
    for (uint32_t s = 0; s < stages; s++) {
        const uint32_t ord = (g.bp[BP_TREF + (s >> 1)] >> ((s & 1) * 12)) & 0x3FF;
        if (ord >> 6 & 1) used |= 1u << (ord & 7);
    }
    for (uint32_t i = 0; i < inds; i++) used |= 1u << ((g.bp[BP_RAS1_IREF] >> (6 * i)) & 7);
    { Timed t(T_TEXTURES); for (int m = 0; m < 8; m++) if (used >> m & 1) bindMap(m, &texW[m], &texH[m]); }
    if (s_texChanged) { rsx_reg(NV40TCL_TEX_CACHE_CTL, 1); s_texChanged = false; }
    // coordinates given in units of a size of their own
    for (uint32_t s = 0; s < stages; s++) {
        const uint32_t ord = (g.bp[BP_TREF + (s >> 1)] >> ((s & 1) * 12)) & 0x3FF, map = ord & 7, coord = (ord >> 3) & 7;
        if (!g.tcManual[coord] || !texW[map]) continue;
        if (!scaled) for (auto& c : scale) c[0] = c[1] = c[2] = c[3] = 1.0f;
        scale[coord][0] = float((g.bp[BP_SU_SSIZE + 2 * coord] & 0xFFFF) + 1) / float(texW[map]);
        scale[coord][1] = float((g.bp[BP_SU_SSIZE + 2 * coord + 1] & 0xFFFF) + 1) / float(texH[map]);
        scaled |= 1u << coord;
    }

    VpEntry& vp = vertexProgram(s_fmt, scaled, &proj);
    FpEntry& fp = fragmentProgram(proj);
    if (!vp.ok || !fp.ok) { resetBatch(); return; }
    rsx_room();
    useVp(vp);
    vertexConstants(vp, scale, scaled);
    static float num[FC_COUNT][4];
    colourNumbers(num, texW, texH);
    vertexLayout();
    uint32_t vat = 0, iat = 0;
    if (ibytes) {
        memcpy(rsx_ring(vbytes, &vat), s_data.data, vbytes);
        void* to = rsx_ring(ibytes, &iat);
        iat = putIndices(to, iat, s_index.data, uint32_t(s_index.size), s_count > 65536);
    }
    const uint32_t mode = s_class == PRIM_TRIS ? 5 : s_class == PRIM_LINES ? 2 : 1, step = iat & 1 ? 4 : 2;
    auto draw = [&] {
        if (s_segments.empty()) { drawIndexed(mode, vat, iat, uint32_t(s_index.size)); return; }
        for (const Segment& s : s_segments) {
            if (s.arena) drawIndexed(mode, s.vertices, s.indices, s.count);
            else drawIndexed(mode, vat, iat + s.first * step, s.count);
        }
    };
    useFp(fp, num);
    draw();
    if (depthWithoutAlpha()) {  // the colours wrote their depth too, or a wall would show its own far side through itself
        useFp(s_flatFp, num);
        state(NV40TCL_COLOR_MASK, 0);
        draw();
    }
    if (s_counting && s_class == PRIM_TRIS && !s_widened) s_countedTriangles += uint32_t((s_index.size + s_arenaIndices) / 3);
    s_frameDraws++;
    s_frameVertices += s_count + s_arenaVertices;
    if (!(s_frameDraws & 15)) rsx_submit();
    resetBatch();
}

// ------------------------------------------------------------------ copies of the screen
static void clearRect(int x, int y, int w, int h, uint32_t colour, uint32_t depth, uint32_t mask) {
    scissor(x, y, w, h);
    state(NV40TCL_COLOR_MASK, 0x01010101);
    state(NV40TCL_DEPTH_WRITE_ENABLE, 1);
    rsx_reg(NV40TCL_CLEAR_VALUE_COLOR, colour);
    rsx_reg(NV40TCL_CLEAR_VALUE_DEPTH, depth << 8);
    rsx_reg(NV40TCL_CLEAR_BUFFERS, mask);
}

// The texture's rectangle (u, v, uw, vh) over one of the current target
static void quad(FpEntry& fp, const float (*num)[4], int tx, int ty, int tw, int th, int targetW, int targetH, float u, float v0, float uw, float vh) {
    useVp(s_blitVp);
    useFp(fp, num);
    float v[4][4];
    for (int i = 0; i < 4; i++) {
        const float a = i == 1 || i == 2, b = i >= 2;
        const float corner[4] = {float(tx + a * tw) * 2.0f / targetW - 1.0f, float(ty + b * th) * 2.0f / targetH - 1.0f, u + a * uw, v0 + b * vh};
        memcpy(v[i], corner, 16);
    }
    uint32_t at;
    memcpy(rsx_ring(sizeof v, &at), v, sizeof v);
    for (int i = 0; i < 16; i++) state(NV40TCL_VTXFMT(i), i == VA_POS || i == VA_TEX0 ? 16 << 8 | 2 << 4 | 2 : 2);
    state(NV40TCL_VTXBUF_ADDRESS(VA_POS), 0);
    state(NV40TCL_VTXBUF_ADDRESS(VA_TEX0), 8);
    s_layout = ~0u;
    state(BASE_OFFSET, at);
    vertexCaches();
    rsx_reg(NV40TCL_BEGIN_END, 8);
    rsx_reg(NV40TCL_VB_VERTEX_BATCH, 3u << 24);
    rsx_reg(NV40TCL_BEGIN_END, 0);
}

// Draws the EFB's rectangle (x, y, w, h), in its pixels, over one of the current target
static void blit(FpEntry& fp, bool depth, bool smooth, float x, float y, float w, float h, int tx, int ty, int tw, int th, int targetW, int targetH, const float (*num)[4] = nullptr, bool whole = false) {
    static const float none[FC_COUNT][4] = {};
    rsx_room();
    rsx_ring_reserve(32768);
    state(NV40TCL_DEPTH_TEST_ENABLE, 0);
    state(NV40TCL_DEPTH_WRITE_ENABLE, 0);
    state(NV40TCL_BLEND_ENABLE, 0);
    state(NV40TCL_COLOR_LOGIC_OP_ENABLE, 0);
    state(NV40TCL_CULL_FACE_ENABLE, 0);
    state(NV40TCL_COLOR_MASK, 0x01010101);
    state(NV40TCL_DEPTH_CONTROL, 1 << 4);
    scissor(tx, ty, tw, th);
    viewport(targetW * 0.5f, targetH * 0.5f, 0.5f, targetW * 0.5f, targetH * 0.5f, 0.5f);
    rsx_reg(NV40TCL_WAIT_FOR_IDLE, 0);  // what is still being drawn there
    rsx_reg(NV40TCL_TEX_CACHE_CTL, 1);
    // between its samples, a filtered read of the picture is their average
    const uint32_t n = whole ? 0 : s_samples;
    setTexture(0, n ? makeView(depth ? s_multiZeta : s_multi, F_LINEAR, 1, s_pixW * 2, s_pixH * downOf(n), EFB_PITCH * 2)
                    : makeView(depth ? s_zeta : s_efb, F_LINEAR, 1, s_pixW, s_pixH, EFB_PITCH), PLAIN_WRAP, TEX_ON,
               (smooth ? 2 << 24 | 2 << 16 : 1 << 24 | 1 << 16) | CONV);
    quad(fp, num ? num : none, tx, ty, tw, th, targetW, targetH, x / s_pixW, y / s_pixH, w / s_pixW, h / s_pixH);
}

static FpEntry& copyFp(uint32_t mode) {
    FpEntry& e = s_copyFps[mode];
    if (e.code.words.empty()) buildCopyFp(mode, e.code);
    return e;
}

// ---- pixel counts: how much of each patch of goop is left. The game takes 4 off for each polygon it drew, so they are
// added here. A count that was the same work a frame ago is answered with that frame's, which is there already.
struct Count { uint32_t frame, triangles, when, since, nothing, kept; };  // nothing: pictures in a row; kept: the last that was something
static Count s_counts[2][64];
static int s_countSlot = -1;
static uint32_t s_countFrame = ~0u, s_lastCount;
// For the log: what came back from the RSX about goop
static struct { uint32_t counts, none, least = ~0u, most, back, refused, had, has, lost, stray; } s_goop;
static void tellGoop() {
    if (!s_goop.counts && !s_goop.back && !s_goop.refused && !s_goop.lost) return;
    uint32_t whole = 0;
    for (const auto& m : s_maps) whole += m.second.whole;
    port_log("[goop] %u maps, %u whole; %u came back, %u refused (%u of %u pixels), %u no longer the same, %u with stray goop; %u counts, %u of nothing, %u to %u pixels\n",
        unsigned(s_maps.size()), whole, s_goop.back, s_goop.refused, s_goop.has, s_goop.had, s_goop.lost, s_goop.stray, s_goop.counts, s_goop.none, s_goop.counts ? s_goop.least : 0, s_goop.most);
    s_goop = {};
}
// debug/tour.txt: levels to go through by itself, a line with area,episode for each, to see what memory they take
static std::vector<std::pair<int, int>> s_tour;
static unsigned s_redCoins;  // debug/red_coins.txt: he gets one in each
static unsigned s_shines;  // debug/shines.txt: how many of the shines count as collected on the way
static float s_place[3];  // debug/place.txt: x y z, where he is put once
static bool s_placed = true;
static void placeStep() {
    static uint32_t ready;
    if (s_placed || !gpMarioPos) return;
    ready = port_warp_ready() ? ready + 1 : 0;
    if (ready < 240) return;
    s_placed = true;
    std::copy(s_place, s_place + 3, gpMarioPos);
    port_log("[place] put at %.0f %.0f %.0f\n", s_place[0], s_place[1], s_place[2]);
}
static void tourStep() {
    static size_t at;
    static uint32_t ready;
    if (at > s_tour.size() || s_tour.empty()) return;
    ready = port_warp_ready() ? ready + 1 : 0;
    if (s_redCoins && ready == 200 && TFlagManager::smInstance && gpMarioOriginal) {  // as one that he has just touched
        TFlagManager::smInstance->incFlag(0x60000, 1);
        gpMarioOriginal->getCoinRed();
        port_log("[tour] a red coin\n");
    }
    if (ready < 300) return;
    ready = 0;
    port_log("[tour] %u of %u: %u KB free\n", unsigned(at), unsigned(s_tour.size()), ps3_free_kb());
    if (TFlagManager::smInstance) for (unsigned i = 0; i < std::min(s_shines, 120u); i++) TFlagManager::smInstance->setShineFlag((unsigned char)i);
    if (at < s_tour.size()) port_warp_request(s_tour[at].first, s_tour[at].second);
    at++;
}
// Nothing seen may be a drawing an emulator left out while it built the shader, so in the first second of a count
// it is much, not nothing: the game raises what stands on goop that is gone.
extern "C" {
int port_count_believe;
void port_count_wait(int ms) { while (ms-- > 0) { if (!gx::onDrawing()) port_irq_check(); usleep(1000); } }
}

void pixMetricClear() {
    flushBatch();
    if (!s_ready) return;
    if (s_countFrame != g_displayFrames) { s_countFrame = g_displayFrames; s_countSlot = -1; }
    s_countSlot = std::min(s_countSlot + 1, 63);
    s_countedTriangles = 0;
    s_counting = true;
    rsx_room();
    rsx_count_begin();
}
uint32_t pixMetricRead() {
    flushBatch();
    if (!s_ready || !s_counting) return s_lastCount;
    s_counting = false;
    const uint32_t half = g_displayFrames & 1, slot = uint32_t(s_countSlot);
    rsx_room();
    Count& c = s_counts[half][slot];
    c.frame = g_displayFrames;
    c.triangles = s_countedTriangles;
    c.when = rsx_count_end(half * 64 + slot);
    const Count& before = s_counts[half ^ 1][slot];
    const bool same = before.when && before.frame + 1 == c.frame && before.triangles == c.triangles;
    c.since = same ? before.since : c.frame;
    const uint32_t seen = same ? rsx_count_get((half ^ 1) * 64 + slot, before.when) : rsx_count_get(half * 64 + slot, c.when);
    uint32_t n = uint32_t(seen / (s_scale * s_scale * std::max(s_samples, 1u)) + 0.5f);
    s_goop.counts++; s_goop.none += !n; s_goop.least = std::min(s_goop.least, n); s_goop.most = std::max(s_goop.most, n);
    c.nothing = 100;
    c.kept = 0;
    if (!n && s_countedTriangles && !port_count_believe && c.frame - c.since < 60) return s_lastCount = 1 << 20;
    // all of it gone from one picture to the next may be a drawing that went wrong, which putBack puts right
    c.nothing = n ? 0 : same ? before.nothing + 1 : 100;
    c.kept = n ? n : same ? before.kept : 0;
    if (!n && c.nothing < 8 && !port_count_believe) n = c.kept;
    return s_lastCount = n + s_countedTriangles * 4;
}

// ---- copies the game reads: the maps of where goop is, which it looks at to see what is under a foot. Each is packed
// four to a pixel, brought to main memory, and put where the game has it when it has arrived, two frames later.
static uint32_t s_wipeEvery;  // debug/goop_wipe.txt: this many pictures apart the map is emptied, as a drawing that went wrong does
struct Arriving { uint8_t* dest; const uint8_t* from; const uint32_t* fourth; uint32_t fourthPitch, pitch, clock, frame; int w, h; Cleaned cleaned; };
static uint32_t s_strayEvery;  // debug/goop_stray.txt: this many pictures apart goop comes where there is none
static std::vector<Arriving> s_arriving;
static uint32_t s_packed;
static FpEntry s_packFp, s_fourthFp;
static uint32_t s_fourthTest;  // debug/goop_fourth.txt: 1, alpha comes back full; 2, and is used; 3, and nothing is left out; 4, only counts
typedef uint64_t __attribute__((may_alias)) Eight;

static void bringBack(uint8_t* dest, float left, float top, int w, int h) {
    auto it = s_maps.find(dest);
    if (it == s_maps.end() || it->second.w != w || it->second.h != h || w < 64 || (w & 7) || (h & 3)) return;
    it->second.frame = g_displayFrames;
    const uint32_t pitch = (w + 63) & ~63u;
    static float across;
    if (across != s_pixW / s_scale) { across = s_pixW / s_scale; s_packFp = FpEntry(); buildPackFp(across, s_packFp.code); s_fourthFp = FpEntry(); buildPackFourthFp(across, s_fourthFp.code); }
    rsx_room();
    setTarget(s_packed, pitch, s_noZeta, s_noZetaPitch, w / 4, h);
    blit(s_packFp, false, false, left, top, w * s_scale, h * s_scale, 0, 0, w / 4, h, w / 4, h);
    rsx_reg(NV40TCL_WAIT_FOR_IDLE, 0);
    rsx_room();
    const uint8_t* from = rsx_bring_back(s_packed, pitch, w / 4, h);
    if (!from) return;
    // A PS3 brings alpha back full, whatever was drawn: every fourth spot was goop. Those come again in red and green.
    const uint32_t fourthPitch = (w / 2 + 63) & ~63u, fourthAt = s_packed + pitch * h;
    rsx_room();
    setTarget(fourthAt, fourthPitch, s_noZeta, s_noZetaPitch, w / 8, h);
    blit(s_fourthFp, false, false, left, top, w * s_scale, h * s_scale, 0, 0, w / 8, h, w / 8, h);
    rsx_reg(NV40TCL_WAIT_FOR_IDLE, 0);
    rsx_room();
    const uint8_t* fourth = rsx_bring_back(fourthAt, fourthPitch, w / 8, h);
    if (!fourth) return;
    s_arriving.push_back(Arriving{dest, from, reinterpret_cast<const uint32_t*>(fourth), fourthPitch, pitch, writeClock(), g_displayFrames, w, h, std::move(it->second.cleaned)});
    it->second.cleaned = Cleaned();
}
// Spots that are clean now, were not in the last good map, and are not where the game cleaned. What fades does so by a
// few steps a picture.
static uint32_t lostSpots(const Arriving& a, const std::vector<uint8_t>& last, bool mend) {
    const Cleaned& c = a.cleaned;
    if (c.all) return 0;
    uint32_t lost = 0;
    for (int y = 0; y < a.h; y++) {
        uint8_t* n = const_cast<uint8_t*>(a.from) + y * a.pitch;
        const uint8_t* l = &last[y * a.w];
        for (int x = 0; x < a.w; x += 8) {
            const uint64_t was = *reinterpret_cast<const Eight*>(l + x), is = *reinterpret_cast<const Eight*>(n + x);
            if (was == is) continue;
            for (int i = x; i < x + 8; i++) {
                if (l[i] < 100 || n[i] + 60 >= l[i]) continue;
                const bool meant = (c.high && c.high[(y >> 2) * 4 * a.w + (y & 3) * 8 + (i >> 3) * 32 + (i & 7)] > 200) || Cleaned::in(c.spots, i, y);
                lost += !meant;
                if (mend && !meant) n[i] = l[i];
            }
        }
    }
    return lost;
}
// Goop where there was none and the game painted none: what was there stays. By itself goop only grows where there is
// much of it already, so it never comes up from this little.
enum { LITTLE = 30 };
struct Stray { uint32_t n; int x0, y0, x1, y1; uint8_t most; };
static Stray leaveOutStray(const Arriving& a, const std::vector<uint8_t>& last) {
    Stray r = {0, a.w, a.h, 0, 0, 0};
    const Cleaned& c = a.cleaned;
    if (c.paintedAll || s_fourthTest == 3) return r;
    for (int y = 0; y < a.h; y++) {
        uint8_t* n = const_cast<uint8_t*>(a.from) + y * a.pitch;
        const uint8_t* l = &last[y * a.w];
        for (int x = 0; x < a.w; x += 8) {
            if (*reinterpret_cast<const Eight*>(l + x) == *reinterpret_cast<const Eight*>(n + x)) continue;
            for (int i = x; i < x + 8; i++) {
                if (l[i] > LITTLE || n[i] <= LITTLE || Cleaned::in(c.painted, i, y)) continue;
                r.n++;
                r.x0 = std::min(r.x0, i); r.x1 = std::max(r.x1, i);
                r.y0 = std::min(r.y0, y); r.y1 = std::max(r.y1, y);
                r.most = std::max(r.most, n[i]);
                n[i] = l[i];
            }
        }
    }
    return r;
}
static void dropTexturesOf(const void* p) {
    for (auto it = s_textures.begin(); it != s_textures.end();) {
        if (it->first.ptr == p) { retire(it->second.data); it = s_textures.erase(it); }
        else ++it;
    }
    s_serial++;
}
// Every fourth spot, from where it came back right
static void putFourth(const Arriving& a) {
    static bool said;
    uint32_t full = 0, other = 0;
    for (int y = 0; y < a.h; y++) {
        Eight* n = reinterpret_cast<Eight*>(const_cast<uint8_t*>(a.from) + y * a.pitch);
        const uint32_t* f = a.fourth + y * (a.fourthPitch / 4);
        for (int i = 0; i < a.w / 8; i++) {
            const uint64_t all = 0xFF000000FF000000ull;
            if (s_fourthTest && s_fourthTest < 4) n[i] |= all;
            if (s_fourthTest == 2 || s_fourthTest == 3) continue;
            const uint32_t v = f[i];  // alpha, red, green, blue
            const uint64_t right = uint64_t(v >> 16 & 0xFF) << 56 | uint64_t(v >> 8 & 0xFF) << 24, had = n[i];
            if ((had & all) == right) continue;
            other++;
            full += (had & all) == all;
            n[i] = (had & ~all) | right;
        }
    }
    static uint32_t looked;
    if (s_fourthTest && looked++ % 300 == 0) {
        uint32_t of[8] = {};
        for (int y = 0; y < a.h; y++) for (int x = 0; x < a.w; x++) of[x & 7] += a.from[y * a.pitch + x] > 30;
        port_log("[goop] test %u, picture %u: goop in the columns %u %u %u %u %u %u %u %u; %u places put right, %u of them full\n", s_fourthTest, a.frame,
                 of[0], of[1], of[2], of[3], of[4], of[5], of[6], of[7], other, full);
    }
    if (other && !said) {
        said = true;
        port_log("[goop] every fourth spot came back different at %u places, full at %u: put right\n", other, full);
    }
}
static void putBack(const Arriving& a) {
    auto it = s_maps.find(a.dest);
    if (it == s_maps.end()) return;
    putFourth(a);
    std::vector<uint8_t>& last = it->second.last;
    const uint32_t bytes = uint32_t(a.w * a.h);
    if (!unwrittenSince(a.dest, bytes, a.clock)) { last.clear(); s_goop.lost++; return; }  // the game has put something there itself
    const bool fresh = last.size() != bytes;
    if (fresh) {  // the first: next to what the game has
        last.resize(bytes);
        for (int y = 0; y < a.h; y++)
            for (int x = 0; x < a.w; x += 8)
                *reinterpret_cast<Eight*>(&last[y * a.w + x]) = *reinterpret_cast<const Eight*>(a.dest + (y >> 2) * 4 * a.w + (y & 3) * 8 + x * 4);
    }
    const Stray stray = leaveOutStray(a, last);
    if (stray.n) {
        static uint32_t said;
        if (said++ < 60) port_log("[goop] picture %u: %u spots came where the game painted none, up to %u, %d..%d x %d..%d of %d x %d: left out\n",
                                  a.frame, stray.n, stray.most, stray.x0, stray.x1, stray.y0, stray.y1, a.w, a.h);
        s_goop.stray++;
    }
    // Then the next is drawn from the mended one in memory until one comes back right. Two pictures are on their way
    // meanwhile, each without what the game did to the other: spot by spot, what was cleaned or painted last holds.
    const bool mending = it->second.mending;
    uint32_t mended = 0;
    if (mending && !fresh) mended = lostSpots(a, last, true);
    it->second.mending = stray.n || mended;
    if (!fresh) {
        Map& m = it->second;
        const uint32_t lost = mending ? 0 : lostSpots(a, last, false);
        if (s_wipeEvery && a.frame % s_wipeEvery == 0 && lost <= 32) port_log("[goop] picture %u was wiped, %u spots gone: kept\n", a.frame, lost);
        if (lost > 32 && m.refusals < 90) {
            if (m.whole) {
                static uint32_t said;
                if (said++ < 60) port_log("[goop] picture %u: %u spots gone that nothing cleaned (%u cleaned%s), %d x %d, %u samples: the last good map is used\n",
                                          a.frame, lost, unsigned(a.cleaned.spots.size()), a.cleaned.high ? ", a boss's paint" : "", s_pixW, s_pixH, std::max(s_samples, 1u));
                dropTexturesOf(a.dest);  // made from the memory as it was once
            }
            m.whole = false;
            m.refusals++;
            s_goop.refused++; s_goop.had = lost; s_goop.has = 0;
            return;
        }
        m.whole = true;
        m.refusals = 0;
    }
    // the game takes all of it away: what is there now is right, however little
    if (!it->second.whole && a.cleaned.all) { it->second.whole = true; dropTexturesOf(a.dest); }
    if (!it->second.whole) {
        uint32_t had = 0, has = 0;
        for (int y = 0; y < a.h; y++) {
            const uint8_t* n = a.from + y * a.pitch;
            const uint8_t* d = a.dest + (y >> 2) * 4 * a.w + (y & 3) * 8;
            for (int x = 0; x < a.w; x++) {
                const int was = d[(x >> 3) * 32 + (x & 7)];
                if (was < 100) continue;
                had++;
                has += n[x] + 40 >= was;
            }
        }
        it->second.whole = has * 10 >= had * 9;
        if (!it->second.whole) { last.clear(); s_goop.refused++; s_goop.had = had; s_goop.has = has; return; }
    }
    s_goop.back++;
    for (int y = 0; y < a.h; y++) {
        const Eight* n = reinterpret_cast<const Eight*>(a.from + y * a.pitch);
        Eight* l = reinterpret_cast<Eight*>(&last[y * a.w]);
        Eight* d = reinterpret_cast<Eight*>(a.dest + (y >> 2) * 4 * a.w + (y & 3) * 8);  // blocks of 8 x 4
        for (int i = 0; i < a.w / 8; i++) {
            const uint64_t v = n[i];
            if (v == l[i]) continue;
            if (d[i * 4] != l[i]) { last.clear(); return; }  // the memory is something else now
            d[i * 4] = v;
            l[i] = v;
        }
    }
    if (it->second.mending) { it->second.whole = false; dropTexturesOf(a.dest); }
}
static void putArrived() {
    size_t n = 0;
    for (const Arriving& a : s_arriving) {
        if (a.frame < g_displayFrames) putBack(a);
        else s_arriving[n++] = a;
    }
    s_arriving.resize(n);
}

// The screen's rectangle in its pixels, and the whole ones it is made of
struct Part { float x, y, w, h; int x0, y0, x1, y1; };
static Part partOf(int x, int y, int w, int h) {
    Part p;
    XMap m;
    if (wide()) {
        if (s_stretch2D) m.a = s_stretch;  // a piece of a wipe: stretched like its drawing
        else m.b = s_ox;
    }
    if (x <= 0 && x + w >= EFB_W) { p.x0 = 0; p.x1 = s_pixW; }
    else {
        p.x0 = std::max(0, int(lroundf((x * m.a + m.b) * s_scale)));
        p.x1 = std::min(s_pixW, int(lroundf(((x + w) * m.a + m.b) * s_scale)));
    }
    p.y0 = int(lroundf(y * s_scale));
    p.y1 = std::min(s_pixH, int(lroundf((y + h) * s_scale)));
    p.x = (x * m.a + m.b) * s_scale;
    p.y = y * s_scale;
    p.w = w * m.a * s_scale;
    p.h = h * s_scale;
    return p;
}

// ---- depth the game reads: Bowser's bath. The drops that make up its water are drawn from above, and how deep the picture
// is at each spot is how high the water stands there. Copied four bytes to a spot, and handed over when the game asks.
enum { MOST_DEEP = 128 };
struct Depths { const void* dest; int n; uint32_t z[MOST_DEEP * MOST_DEEP]; };
struct DepthsArriving { const void* dest; const uint8_t* from; uint32_t pitch, frame; int n; };
static Depths s_depths[2];
static uint32_t s_nextDepths;
static std::vector<DepthsArriving> s_depthsArriving;
static void bringDepthBack(const void* dest, int x, int y, int n) {
    const Part p = partOf(x, y, n, n);
    const uint32_t pitch = (n * 4 + 63) & ~63u;
    rsx_room();
    setTarget(s_packed, pitch, s_noZeta, s_noZetaPitch, n, n);
    blit(copyFp(6 | 32), true, false, p.x, p.y, p.w, p.h, 0, 0, n, n, n, n);
    rsx_reg(NV40TCL_WAIT_FOR_IDLE, 0);
    rsx_room();
    if (const uint8_t* from = rsx_bring_back(s_packed, pitch, n, n)) s_depthsArriving.push_back(DepthsArriving{dest, from, pitch, g_displayFrames, n});
}
static void putDepths() {
    size_t left = 0;
    for (const DepthsArriving& a : s_depthsArriving) {
        if (a.frame >= g_displayFrames) { s_depthsArriving[left++] = a; continue; }
        Depths* to = nullptr;
        for (Depths& d : s_depths) if (d.dest == a.dest) to = &d;
        if (!to) { to = &s_depths[s_nextDepths++ & 1]; to->dest = nullptr; }
        for (int y = 0; y < a.n; y++) memcpy(to->z + y * a.n, a.from + y * a.pitch, a.n * 4);
        to->n = a.n;
        to->dest = a.dest;
    }
    s_depthsArriving.resize(left);
}
// Line by line, the depth in the lower 24 bits; none before the first has come
extern "C" const uint32_t* port_depth_back(const void* dest, int n) {
    for (const Depths& d : s_depths) if (d.dest == dest && d.n == n) return d.z;
    return nullptr;
}

static void copyToTexture(uint32_t ctrl, int x, int y, int w, int h) {
    const uint32_t fmt = ((ctrl >> 3) & 1) << 3 | ((ctrl >> 4) & 7), pix = g.bp[BP_PE_CONTROL] & 7;
    const bool half = ctrl >> 9 & 1, depth = pix == 3;
    const int gw = std::max(1, half ? w / 2 : w), gh = std::max(1, half ? h / 2 : h);
    Part p = partOf(x, y, w, h);
    int ow = std::max(1, half ? (p.x1 - p.x0) / 2 : p.x1 - p.x0), oh = std::max(1, half ? (p.y1 - p.y0) / 2 : p.y1 - p.y0);
    const auto map = s_maps.find(g.copyDest);
    const bool ofGoop = map != s_maps.end() && map->second.w == gw && map->second.h == gh;
    if (ofGoop) {  // each goes into the next: always its own size
        ow = gw;
        oh = gh;
    } else {
        p.x = float(p.x0); p.w = float(p.x1 - p.x0);
        p.y = float(p.y0); p.h = float(p.y1 - p.y0);
    }
    if (ofGoop && s_wipeEvery && g_displayFrames % s_wipeEvery == 0) clearRect(p.x0, p.y0, p.x1 - p.x0, p.y1 - p.y0, 0xFF000000, 0, 0x70);
    if (ofGoop && s_strayEvery && g_displayFrames % s_strayEvery == 0) clearRect(p.x0, p.y0, p.x1 - p.x0, (p.y1 - p.y0) / 3, 0xFFB4B4B4, 0, 0x70);
    const uint32_t pitch = (ow * 4 + 63) & ~63u;
    s_serial++;
    Copy& c = s_copies[g.copyDest];
    if (!c.data || c.w != ow || c.h != oh) {
        retire(c.data);
        c.data = textureRoom(pitch * oh, &c.offset);
        if (!c.data) { s_copies.erase(g.copyDest); port_log("[gx] no room for a copy of %dx%d\n", ow, oh); return; }
        c.w = ow;
        c.h = oh;
        c.pitch = pitch;
        c.view = makeView(c.offset, F_LINEAR, 1, ow, oh, pitch);
    }
    c.clock = writeClock();
    c.bytes = std::max(1u, texLevelBytes(copyLayout(fmt, depth), gw, gh));
    c.outside = !unwrittenSince(g.copyDest, c.bytes, c.clock);
    c.mark = c.outside ? markOf(g.copyDest, c.bytes) : 0;
    const uint32_t mode = fmt | (((ctrl >> 15) & 3) == 3 ? 16 : 0) | (depth ? 32 : 0) | (pix != 1 ? 64 : 0);
    rsx_room();
    setTarget(c.offset, pitch, s_noZeta, s_noZetaPitch, ow, oh);
    blit(copyFp(mode), depth, (half || (s_samples && !ofGoop)) && !depth, p.x, p.y, p.w, p.h, 0, 0, ow, oh, ow, oh);
    rsx_reg(NV40TCL_WAIT_FOR_IDLE, 0);
    s_texChanged = true;
    if (fmt == 6 && depth && !half && w == h && w <= MOST_DEEP) bringDepthBack(g.copyDest, x, y, w);
    if (fmt == 8 && !half && !depth) bringBack(static_cast<uint8_t*>(const_cast<void*>(static_cast<const void*>(g.copyDest))), p.x, p.y, w, h);
    rsx_room();
    efbTarget();
}

// What never changes. Showing a frame puts the RSX's registers back to the system's defaults, so nothing sent before
// it counts any more. Its vertex programs and their numbers should stay, but one that did not would leave out all that is
// drawn with it for as long as a screen goes on with the same few: they are sent again too.
static void fixedState() {
    memset(s_known, 0, sizeof s_known);
    memset(s_constKnown, 0, sizeof s_constKnown);
    s_xfDirty = 15;
    s_rowLo = 0; s_rowHi = 64;
    g_changed |= CH_PROJ;
    s_vpUsed = 0;
    s_vpGeneration++;
    s_layout = ~0u;
    state(NV40TCL_TRANSFORM_TIMEOUT, 0x0020FFFF);
    for (int i = 0; i < 10; i++) state(NV40TCL_TEX_COORD_CONTROL(i), 0);  // all four numbers of each
    for (int i = 0; i < 8; i++) { rsx_cmd(NV40TCL_VIEWPORT_CLIP_HORIZ(i), 2); rsx_word(4095u << 16); rsx_word(4095u << 16); }
    rsx_cmd(NV40TCL_DEPTH_RANGE, 2);
    rsx_word(bits(0.0f));
    rsx_word(bits(1.0f));
    state(NV40TCL_SHADE_MODEL, 0x1D01);
    state(NV40TCL_MRT_COLOR_MASK, 0);
    state(NV40TCL_ALPHA_TEST_ENABLE, 0);
    state(NV40TCL_STENCIL_FRONT_ENABLE, 0);
    state(NV40TCL_STENCIL_BACK_ENABLE, 0);
    state(NV40TCL_DITHER_ENABLE, 0);
    state(NV40TCL_TWO_SIDE_LIGHT_EN, 0);
    state(NV40TCL_POLYGON_OFFSET_FILL_ENABLE, 0);
    state(NV40TCL_CLIP_PLANE_ENABLE, 0);
    for (int i = 0; i < 16; i++) { state(NV40TCL_VTXFMT(i), 2); state(NV40TCL_VTXBUF_ADDRESS(i), 0); }
    state(NV40TCL_FRONT_FACE, 0x900);  // clockwise
}

// Online play's names and news, over the finished picture. Nothing is kept for them in a game played alone.
static void showTexts(int pw) {
    static struct { void* data; uint32_t offset; int w, h; } kept[TEXTS];
    static const float none[FC_COUNT][4] = {};
    TextPicture* const t = textPictures(gScreenW, gScreenH, pw);
    for (int i = 0; i < TEXTS; i++) {
        auto& k = kept[i];
        const TextPicture& p = t[i];
        if (!p.w) { if (k.data) { retire(k.data); k = {}; } continue; }
        if (p.changed || !k.data) {
            const uint32_t pitch = uint32_t(p.w * 4 + 63) & ~63u;
            retire(k.data);  // the last frame may still be drawing it
            k = {};
            if (!(k.data = rsx_alloc(pitch * p.h, &k.offset))) continue;
            k.w = p.w; k.h = p.h;
            for (int y = 0; y < p.h; y++) memcpy(static_cast<uint8_t*>(k.data) + y * pitch, &p.argb[size_t(y) * p.w], size_t(p.w) * 4);
        }
        const int x0 = std::max(0, p.x), y0 = std::max(0, p.y), x1 = std::min(int(gScreenW), p.x + k.w), y1 = std::min(int(gScreenH), p.y + k.h);
        if (x1 <= x0 || y1 <= y0) continue;
        rsx_room();
        rsx_ring_reserve(32768);
        rsx_reg(NV40TCL_TEX_CACHE_CTL, 1);
        state(NV40TCL_BLEND_ENABLE, 1);
        state(NV40TCL_BLEND_FUNC_SRC, 1 << 16 | 0x302);
        state(NV40TCL_BLEND_FUNC_SRC + 4, 0x303 << 16 | 0x303);
        state(NV40TCL_BLEND_EQUATION, 0x8006 << 16 | 0x8006);
        scissor(x0, y0, x1 - x0, y1 - y0);
        setTexture(0, makeView(k.offset, F_LINEAR, 1, k.w, k.h, uint32_t(k.w * 4 + 63) & ~63u), PLAIN_WRAP, TEX_ON, 1 << 24 | 1 << 16 | CONV);
        quad(copyFp(6), none, x0, y0, x1 - x0, y1 - y0, gScreenW, gScreenH, float(x0 - p.x) / k.w, float(y0 - p.y) / k.h, float(x1 - x0) / k.w, float(y1 - y0) / k.h);
    }
}

static void show(int x, int y, int w, int h) {
    int pw = std::min(int(gScreenH * 4 / 3 * s_wide + 0.5f), int(gScreenW));  // its shape, in the middle
    if (gScreenH < 700 || s_post.aspect == 1 || int(gScreenW) - pw < 4) pw = gScreenW;
    const Part p = partOf(x, y, w, h);
    static FpEntry showFps[SHOW_ALL];
    if (showFps[0].code.words.empty()) for (uint32_t i = 0; i < SHOW_ALL; i++) buildShowFp(i, showFps[i].code);
    rsx_room();
    if (s_samples) {  // the samples become pixels first
        setTarget(s_efb, EFB_PITCH, s_noZeta, s_noZetaPitch, s_pixW, s_pixH);
        blit(showFps[0], false, true, 0, 0, float(s_pixW), float(s_pixH), 0, 0, s_pixW, s_pixH, s_pixW, s_pixH);
        rsx_reg(NV40TCL_WAIT_FOR_IDLE, 0);
        rsx_room();
    }
    float num[FC_COUNT][4] = {};
    const float size[4] = {float(s_pixW), float(s_pixH), 1.0f / s_pixW, 1.0f / s_pixH};
    memcpy(num[FC_SIZE], size, 16);
    num[FC_ALPHA][0] = 1.0f / s_post.gamma;
    num[FC_ALPHA][1] = std::max(1.0f, float(pw) / std::max(1, p.x1 - p.x0));
    num[FC_ALPHA][2] = std::max(1.0f, float(gScreenH) / std::max(1, p.y1 - p.y0));
    for (int i = 0; i < 2; i++) num[FC_FOG][i] = 0.5f - 0.5f / num[FC_ALPHA][1 + i];
    num[FC_FOG][2] = s_post.saturation;
    num[FC_FOG][3] = s_post.contrast;
    const uint32_t how = (s_post.filter == 2 ? SHOW_SHARP : 0) | (s_post.fxaa ? SHOW_FXAA : 0) | (s_post.gamma != 1.0f ? SHOW_GAMMA : 0) |
                         (s_post.saturation != 1.0f || s_post.contrast != 1.0f ? SHOW_COLOR : 0);
    setTarget(rsx_back_buffer(), gScreenPitch, s_noZeta, s_noZetaPitch, gScreenW, gScreenH);
    clearRect(0, 0, gScreenW, gScreenH, 0xFF000000, 0xFFFFFF, 0xF0);
    const auto present = [&](uint32_t mode) {
        blit(showFps[mode], false, true, float(p.x0), float(p.y0), float(p.x1 - p.x0), float(p.y1 - p.y0), (gScreenW - pw) / 2, 0, pw, gScreenH,
             gScreenW, gScreenH, num, true);
    };
    // the first frames use every program, so that an emulator has compiled them by the time a setting is changed
    if (g_displayFrames < 3) for (uint32_t i = 0; i < SHOW_ALL; i++) if (i != how) present(i);
    present(how);
    showTexts(pw);
    s_counting = false;
    tourStep();
    placeStep();
    rsx_show(onDrawing() ? nullptr : port_irq_check);  // the sound asks the game seven times per 17.5 ms block and must not wait for the screen
    putArrived(); putDepths();
    arenaPicture();
    rsx_room();
    fixedState();
    efbTarget();
}

static void countFrame() {
    static uint32_t draws, vertices, copies;
    draws += s_frameDraws;
    vertices += s_frameVertices;
    copies += s_frameCopies;
    s_frameDraws = s_frameVertices = s_frameCopies = 0;
    if (g_displayFrames % 600 == 0) tellGoop();
    if (g_displayFrames > 5 && g_displayFrames % 3600) return;
    const uint32_t n = g_displayFrames > 5 ? (g_displayFrames == 3600 ? 3595 : 3600) : 1;
    port_log("[gx] frame %u: %u draws, %u vertices, %u copies a frame; %u+%u programs (%u written, %u blocks), %u textures (%u loaded, %u dropped), %u HD (%u KB), %u KB free, %u KB of graphics memory\n",
             g_displayFrames, draws / n, vertices / n, copies / n, unsigned(s_vps.size()), unsigned(s_fps.size()), s_programsMade, rsx_blocks_filled(),
             unsigned(s_textures.size()), s_uploads, s_dropped, s_hdCount, s_hdBytes >> 10, ps3_free_kb(), rsx_left() >> 10);
    draws = vertices = copies = 0;
}

void executeCopy(uint32_t ctrl) {
    if (!s_ready) return;
    flushBatch();
    Timed timed(T_COPIES);
    const uint32_t src = g.bp[BP_COPY_SRC_TL], size = g.bp[BP_COPY_SRC_WH];
    const int x = std::min(int(src & 0x3FF), EFB_W - 1), y = std::min(int((src >> 10) & 0x3FF), EFB_H - 1);
    const int w = std::min(int(size & 0x3FF) + 1, EFB_W - x), h = std::min(int((size >> 10) & 0x3FF) + 1, EFB_H - y);
    const bool disp = ctrl >> 14 & 1;
    s_frameCopies++;
    if (disp) show(x, y, w, h);
    else copyToTexture(ctrl, x, y, w, h);
    if (ctrl >> 11 & 1) {  // cleared behind the copy, as far as the write enables let it
        const uint32_t ar = g.bp[BP_CLEAR_AR], gb = g.bp[BP_CLEAR_GB], cm = g.bp[BP_CMODE0];
        const bool hasAlpha = (g.bp[BP_PE_CONTROL] & 7) == 1;
        uint32_t mask = 0;
        if (cm >> 3 & 1) mask |= 0x70;
        if (hasAlpha && (cm >> 4 & 1)) mask |= 0x80;
        if (g.bp[BP_ZMODE] >> 4 & 1) mask |= 3;
        XMap m;
        if (wide()) { if (s_stretch2D) m.a = s_stretch; else m.b = s_ox; }
        int x0, x1, y0, y1;
        columns(x, w, m, &x0, &x1);
        rows(y, h, &y0, &y1);
        if (s_stretch2D) { const Part p = partOf(x, y, w, h); x0 = p.x0; x1 = p.x1; }  // no further than what is drawn there
        if (mask && x1 > x0 && y1 > y0) clearRect(x0, y0, x1 - x0, y1 - y0, (hasAlpha ? ar >> 8 & 255 : 255) << 24 | (ar & 255) << 16 | (gb & 0xFFFF), g.bp[BP_CLEAR_Z] & 0xFFFFFF, mask);
    }
    if (!disp) return;
    g_displayFrames++;
    freeOld(false);
    if (!s_hd.empty()) takeHd();
    countFrame();
}

static bool start() {
    if (!rsx_open()) return false;
    void* arena;
    s_noZetaPitch = std::max(gScreenW, uint32_t(EFB_PITCH / 4)) * 4;
    const bool tiles = rsx_alloc_tiled(EFB_PITCH, EFB_LINES, false, &s_efb), depthTiles = rsx_alloc_tiled(EFB_PITCH, EFB_LINES, true, &s_zeta);
    port_log("[gx] tiles: colour %s, depth %s\n", tiles ? "yes" : "no", depthTiles ? "yes" : "no");
    if ((!tiles && !rsx_alloc(EFB_PITCH * EFB_LINES, &s_efb)) || (!depthTiles && !rsx_alloc(EFB_PITCH * EFB_LINES, &s_zeta)) ||
        !rsx_alloc(EFB_W * EFB_H * 2, &s_packed) ||
        !rsx_alloc(s_noZetaPitch * std::max(gScreenH, uint32_t(EFB_LINES)), &s_noZeta) || !(arena = rsx_alloc(ARENA_BYTES, &s_arenaOffset)))
        return false;
    s_arena = static_cast<uint8_t*>(arena);
    uint32_t at;
    uint32_t* white = static_cast<uint32_t*>(rsx_alloc(128, &at));
    if (!white) return false;
    *white = 0xFFFFFFFF;
    s_white = makeView(at, F_LINEAR, 1, 1, 1, 64);
    buildBlitVp(s_blitVp.code);
    buildFlatFp(s_flatFp.code);

    rsx_room();
    efbTarget();
    fixedState();
    clearRect(0, 0, EFB_W, EFB_H, 0xFF000000, 0xFFFFFF, 0xF3);
    return true;
}

// ------------------------------------------------------------------ what the settings menu changes
static void hudOver() { s_hud = false; s_hudPanes.clear(); s_hudAnchor = -1.0f; }
static void* tiledRoom(uint32_t pitch, uint32_t rows, bool depth, uint32_t* offset) {
    void* p = rsx_alloc_tiled(pitch, rows, depth, offset);
    if (p) return p;
    if (!(p = textureRoom(pitch * rows + (256 << 10), offset))) return textureRoom(pitch * rows, offset);  // other things make way for it
    rsx_free(p);
    p = rsx_alloc_tiled(pitch, rows, depth, offset);
    return p ? p : textureRoom(pitch * rows, offset);
}
// Buffers for so many samples; what there was stays when there is no room
static bool multisample(uint32_t samples) {
    if (samples == s_samples) return true;
    void *colour = nullptr, *zeta = nullptr;
    uint32_t colourAt = 0, zetaAt = 0;
    if (samples) {
        colour = tiledRoom(EFB_PITCH * acrossOf(samples), EFB_LINES * downOf(samples), false, &colourAt);
        zeta = colour ? tiledRoom(EFB_PITCH * acrossOf(samples), EFB_LINES * downOf(samples), true, &zetaAt) : nullptr;
        if (!zeta) {
            if (colour) rsx_free(colour);
            s_texChanged = true;
            port_log("[gx] no room for %ux MSAA\n", samples);
            return false;
        }
    }
    retire(s_multiData);
    retire(s_multiZetaData);
    s_multiData = colour;
    s_multiZetaData = zeta;
    s_multi = colourAt;
    s_multiZeta = zetaAt;
    s_samples = samples;
    return true;
}
static bool pictureSize(float wideNow, float scale, uint32_t samples) {
    const int w = int(lroundf(EFB_W * wideNow * scale)), h = int(lroundf(EFB_H * scale));
    if (w * 4 > EFB_PITCH || h > EFB_LINES || wideNow < 1.0f || scale < 1.0f) return false;
    gameSync();
    flushBatch();
    if (s_ready && !multisample(samples)) return false;
    s_texChanged = true;
    s_wide = wideNow;
    s_scale = scale;
    s_pixW = w;
    s_pixH = h;
    const float narrow = lroundf(EFB_W * scale);
    s_stretch = w / narrow;
    s_ox = float(int(w - narrow) / 2) / scale;
    s_hudEdges = s_hudWanted && wide();
    s_stretch2D = s_wide2D = false;
    hudOver();
    port_log("[gx] drawing %d x %d, %u samples\n", w, h, std::max(s_samples, 1u));
    if (!s_ready) return true;
    rsx_room();
    efbTarget();
    clearRect(0, 0, w, h, 0xFF000000, 0xFFFFFF, 0xF3);
    return true;
}
bool rendererResize(float scale, int msaa) { return pictureSize(s_wide, scale, msaa >= 4 ? 4 : msaa >= 2 ? 2 : 0); }
bool rendererSetWide(float w) { return pictureSize(w, s_scale, s_samples); }
int rendererMsaa() { return int(s_samples); }
int rendererMaxSamples() { return 4; }
float textureMaxAniso() { return 16.0f; }
float textureAniso() { return s_aniso; }
void textureResetSamplers(float v) {
    gameSync();
    flushBatch();
    s_aniso = v;
    s_texChanged = true;
}
void rendererEfbSize(int* w, int* h) { *w = s_pixW; *h = s_pixH; }
bool rendererHudEdges() { return s_hudWanted; }
void rendererSetHudEdges(bool on) {
    gameSync();
    flushBatch();
    s_hudWanted = on;
    s_hudEdges = on && wide();
    hudOver();
}
PostSettings postSettings() { return s_post; }
void postApply(const PostSettings& p) { gameSync(); s_post = p; }

// The piece of the HUD that is being drawn: its outermost part that is not as wide as the screen
static void hudReanchor() {
    float now = -1.0f;
    for (const HudPane& p : s_hudPanes)
        if (p.x2 - p.x1 < EFB_W * 3 / 4) { now = (p.x1 + p.x2) / 2; break; }
    if (now == s_hudAnchor) return;
    if (now < 0.0f || s_hudAnchor < 0.0f || hudOffset(now) != hudOffset(s_hudAnchor)) flushBatch();
    s_hudAnchor = now;
}
static std::vector<bool> s_pieceInHud;
}  // namespace gx

using namespace gx;
extern "C" {
float GXPC_GetWidescreen(void) { return s_wide; }
static void nowSetStretch2D(int on) {
    if (!wide() || s_stretch2D == (on != 0)) return;
    flushBatch();
    s_stretch2D = on != 0;
}
static void nowSetWide2D(int on) {
    if (!wide() || s_wide2D == (on != 0)) return;
    flushBatch();
    s_wide2D = on != 0;
}
static void nowSetHud(int on) {
    if (!s_hudEdges || s_hud == (on != 0)) return;
    flushBatch();
    hudOver();
    s_hud = on != 0;
}
static void nowHudPaneBegin(float x1, float x2) {
    if (!s_hud) return;
    s_hudPanes.push_back(HudPane{std::min(x1, x2), std::max(x1, x2)});
    hudReanchor();
}
static void nowHudPaneEnd(void) {
    if (!s_hud || s_hudPanes.empty()) return;
    s_hudPanes.pop_back();
    hudReanchor();
}
static void nowHudPieceBegin(float x1, float x2) {
    if (!s_hudEdges) return;
    s_pieceInHud.push_back(s_hud);
    nowSetHud(1);
    nowHudPaneBegin(x1, x2);
}
static void nowHudPieceEnd(void) {
    if (!s_hudEdges || s_pieceInHud.empty()) return;
    nowHudPaneEnd();
    if (!s_pieceInHud.back()) nowSetHud(0);
    s_pieceInHud.pop_back();
}
static float asFloat(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }
void GXPC_SetStretch2D(int on) { drawingCall([](uint32_t a, uint32_t, uint32_t) { nowSetStretch2D(int(a)); }, uint32_t(on)); }
void GXPC_SetWide2D(int on) { drawingCall([](uint32_t a, uint32_t, uint32_t) { nowSetWide2D(int(a)); }, uint32_t(on)); }
void GXPC_SetHud(int on) { drawingCall([](uint32_t a, uint32_t, uint32_t) { nowSetHud(int(a)); }, uint32_t(on)); }
void GXPC_HudPaneBegin(float x1, float x2) { drawingCall([](uint32_t a, uint32_t b, uint32_t) { nowHudPaneBegin(asFloat(a), asFloat(b)); }, bits(x1), bits(x2)); }
void GXPC_HudPaneEnd(void) { drawingCall([](uint32_t, uint32_t, uint32_t) { nowHudPaneEnd(); }); }
void GXPC_HudPieceBegin(float x1, float x2) { drawingCall([](uint32_t a, uint32_t b, uint32_t) { nowHudPieceBegin(asFloat(a), asFloat(b)); }, bits(x1), bits(x2)); }
void GXPC_HudPieceEnd(void) { drawingCall([](uint32_t, uint32_t, uint32_t) { nowHudPieceEnd(); }); }
}

extern "C" {
// What the game cleans in a map as it is drawn: a square around x, z, of size 0xFFFF for all of it
static void nowGoopCleaned(uint32_t map, uint32_t at, uint32_t size) {
    auto it = gx::s_maps.find(reinterpret_cast<const void*>(uintptr_t(map)));
    if (it == gx::s_maps.end()) return;
    gx::Cleaned& c = it->second.cleaned;
    if (size >= 0xFFFF || c.spots.size() >= 4096) { c.all = true; return; }
    const int x = int16_t(at >> 16), z = int16_t(at), half = int(size / 2) + 1;
    c.spots.push_back(gx::Cleaned::Spot{x - half, z - half, x + half, z + half});
}
static void nowGoopPainted(uint32_t map, uint32_t at, uint32_t size) {
    auto it = gx::s_maps.find(reinterpret_cast<const void*>(uintptr_t(map)));
    if (it == gx::s_maps.end()) return;
    gx::Cleaned& c = it->second.cleaned;
    if (size >= 0xFFFF || c.painted.size() >= 4096) { c.paintedAll = true; return; }
    const int x = int16_t(at >> 16), z = int16_t(at), half = int(size / 2) + 1;
    c.painted.push_back(gx::Cleaned::Spot{x - half, z - half, x + half, z + half});
}
// A map begins black. The game draws that as a rectangle; what it would leave of the picture before counts as goop, so
// the RSX clears it as well.
static void nowGoopBegin(uint32_t, uint32_t w, uint32_t h) {
    const gx::Part p = gx::partOf(0, 0, int(w), int(h));
    if (p.x1 > p.x0 && p.y1 > p.y0) { rsx_room(); gx::clearRect(p.x0, p.y0, p.x1 - p.x0, p.y1 - p.y0, 0xFF000000, 0, 0x70); }
}
static void nowGoopHeights(uint32_t map, uint32_t heights, uint32_t) {
    auto it = gx::s_maps.find(reinterpret_cast<const void*>(uintptr_t(map)));
    if (it != gx::s_maps.end()) it->second.cleaned.high = reinterpret_cast<const uint8_t*>(uintptr_t(heights));
}
void port_goop_cleaned(const void* map, unsigned at, unsigned size) { gx::drawingCall(nowGoopCleaned, uint32_t(uintptr_t(map)), at, size); }
void port_goop_painted(const void* map, unsigned at, unsigned size) { gx::drawingCall(nowGoopPainted, uint32_t(uintptr_t(map)), at, size); }
void port_goop_begin(int w, int h) { gx::drawingCall(nowGoopBegin, 0, uint32_t(w), uint32_t(h)); }
void port_goop_heights(const void* map, const void* heights) { gx::drawingCall(nowGoopHeights, uint32_t(uintptr_t(map)), uint32_t(uintptr_t(heights))); }
static void nowSetNativeCopy(const void* dest, int w, int h) {
    for (auto it = gx::s_maps.begin(); it != gx::s_maps.end();) {  // those of a stage that has been left
        if (it->first == dest || (it->second.frame && gx::g_displayFrames - it->second.frame > 300)) it = gx::s_maps.erase(it);
        else ++it;
    }
    if (w > 0 && h > 0) gx::s_maps[dest] = gx::Map{w, h, 0, std::vector<uint8_t>(), false, 0, gx::Cleaned(), false};
}
void GXPC_SetNativeCopy(const void* dest, int w, int h) {
    gx::drawingCall([](uint32_t a, uint32_t b, uint32_t c) { nowSetNativeCopy(reinterpret_cast<const void*>(uintptr_t(a)), int(b), int(c)); }, uint32_t(uintptr_t(dest)), uint32_t(w), uint32_t(h));
}
int GXPC_InitAuto(float) {
    if (gx::s_ready) return 1;
    gx::resetState();
    if (!gx::start()) { port_log("[gx] the RSX could not be set up\n"); return 0; }
    gx::s_ready = true;
    if (FILE* f = fopen("/dev_hdd0/game/SMSPS3001/USRDIR/debug/goop_wipe.txt", "r")) {
        unsigned n = 0;
        if (fscanf(f, "%u", &n) == 1) gx::s_wipeEvery = n;
        fclose(f);
    }
    if (FILE* f = fopen("/dev_hdd0/game/SMSPS3001/USRDIR/debug/tour.txt", "r")) {
        int area, episode;
        while (fscanf(f, "%d,%d", &area, &episode) == 2) gx::s_tour.emplace_back(area, episode);
        fclose(f);
    }
    if (FILE* f = fopen("/dev_hdd0/game/SMSPS3001/USRDIR/debug/place.txt", "r")) {
        gx::s_placed = fscanf(f, "%f %f %f", &gx::s_place[0], &gx::s_place[1], &gx::s_place[2]) != 3;
        fclose(f);
    }
    if (FILE* f = fopen("/dev_hdd0/game/SMSPS3001/USRDIR/debug/shines.txt", "r")) {
        if (fscanf(f, "%u", &gx::s_shines) != 1) gx::s_shines = 0;
        fclose(f);
    }
    if (FILE* f = fopen("/dev_hdd0/game/SMSPS3001/USRDIR/debug/harm.txt", "r")) {
        if (fscanf(f, "%u", &gx::s_harm) != 1) gx::s_harm = 0;
        fclose(f);
    }
    if (FILE* f = fopen("/dev_hdd0/game/SMSPS3001/USRDIR/debug/red_coins.txt", "r")) {
        if (fscanf(f, "%u", &gx::s_redCoins) != 1) gx::s_redCoins = 0;
        fclose(f);
    }
    if (FILE* f = fopen("/dev_hdd0/game/SMSPS3001/USRDIR/debug/goop_fourth.txt", "r")) {
        unsigned n = 0;
        if (fscanf(f, "%u", &n) == 1) gx::s_fourthTest = n;
        fclose(f);
    }
    if (FILE* f = fopen("/dev_hdd0/game/SMSPS3001/USRDIR/debug/goop_stray.txt", "r")) {
        unsigned n = 0;
        if (fscanf(f, "%u", &n) == 1) gx::s_strayEvery = n;
        fclose(f);
    }
    gx::drawingStart();
    gx::s_hd.resize(size_t(packs_open("/dev_hdd0/game/SMSPS3001/USRDIR/textures")));
    port_log("[gx] ready, %u KB free, %u KB of graphics memory\n", ps3_free_kb(), rsx_left() >> 10);
    return 1;
}
// A file that has been loaded, before the game changes anything in it; from any thread
void GXPC_PrefetchResource(const void* ptr, uint32_t size, const char* name) {
    if (gx::s_hd.empty() || !gx::s_hdOn || !ptr || size < 0x20) return;
    const uint8_t* d = static_cast<const uint8_t*>(ptr);
    auto u32 = [](const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; };
    const bool model = !memcmp(d, "J3D2", 4), particle = !memcmp(d, "JEFFjpa1", 8);
    if (!model && !particle) {
        const size_t n = name ? strlen(name) : 0;
        if (n > 4 && !strcasecmp(name + n - 4, ".bti")) gx::wantTimg(d, size, 0);
        return;
    }
    const uint32_t blocks = u32(d + 0x0C);
    size_t pos = 0x20;
    for (uint32_t i = 0; i < blocks && pos <= size && size - pos >= 8; i++) {
        const uint8_t* b = d + pos;
        const uint32_t len = u32(b + 4);
        if (len < 8 || len > size - pos) break;
        if (!memcmp(b, "TEX1", 4)) {
            if (particle) gx::wantTimg(b, len, 0x20);
            else if (len >= 0x14) {
                const uint32_t count = uint32_t(b[8]) << 8 | b[9], at = u32(b + 0x0C);
                if (at >= 0x14 && at <= len && count <= (len - at) / 0x20) for (uint32_t j = 0; j < count; j++) gx::wantTimg(b, len, at + size_t(j) * 0x20);
            }
        }
        pos += len;
    }
}
// Asked once a frame when an area has loaded, before it is shown: whether its pictures are there. Once they have been made
// that takes a moment; the first time, a bar shows how far it is, and after a minute the game goes on without the rest.
int GXPC_StageReady(void) {
    using namespace gx;
    if (s_hd.empty()) return 1;
    gameSync();
    askWanted();
    if (!s_loading && !s_waiting) return 1;
    const uint32_t frames = g_displayFrames - s_stageFrame;
    static uint32_t from;
    if (!s_waiting) { s_waiting = true; from = g_displayFrames; }
    const uint32_t waited = g_displayFrames - from;
    if (s_hdAsked && s_hdOn && waited < 3600) {
        const uint32_t all = std::max(s_stageAsked, s_hdAsked);
        if (waited > 60) ps3_progress("Preparing the HD textures for this area.\nThis only takes long the first time.", int((all - s_hdAsked) * 100 / all));
        return 0;
    }
    ps3_progress(nullptr, -1);
    port_log("[hd] area ready: %u pictures asked for, %u not there yet, waited %u of %u frames; %u in all, %u KB, %u KB of graphics memory\n",
             s_stageAsked, s_hdAsked, waited, frames, s_hdCount, s_hdBytes >> 10, rsx_left() >> 10);
    s_loading = s_waiting = false;
    return 1;
}
uint32_t GXPC_FrameCount(void) { return gx::g_displayFrames; }
void GXPC_InvalidateRange(const void* p, uint32_t size) { gx::memoryWritten(p, size); }
}
