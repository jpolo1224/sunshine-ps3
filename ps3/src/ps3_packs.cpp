// HD textures. A pack names each picture after the GameCube texture it replaces, by its size, format and a hash of its
// data, as Dolphin does; the naming, and how the smaller levels are made, follow sms-pc-port's gx_hires.cpp (MIT).
// Pictures are read one at a time by a thread of low priority, straight from the pack's zip if it is one. What a PS3 has
// no use for is taken off: at most 4 times the original's size, 2 times for the parts of menus. The result, levels and
// all, is kept in textures/ready, so each is only made once.
#include <dirent.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <deque>
#include <string>
#include <vector>
#include <zlib.h>
#ifdef __PPU__
#include <ppu-lv2.h>
#include <sys/thread.h>
#endif
#include "ps3_packs.h"
extern "C" void port_log(const char* fmt, ...);
namespace gx { void encodeBlock(int format, const uint8_t* rgba, uint8_t* out); }  // gx_bcenc.cpp: 1 DXT1, 3 DXT5

namespace {
enum { MOST = 1024, WAITING_BYTES = 4 << 20 };
typedef std::vector<uint8_t> Bytes;

uint32_t le16(const uint8_t* p) { return p[0] | p[1] << 8; }
uint32_t le32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }
uint64_t le64(const uint8_t* p) {
    uint64_t v;
    memcpy(&v, p, 8);
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    v = __builtin_bswap64(v);
#endif
    return v;
}

// ---- XXH64, seed 0
const uint64_t P1 = 0x9E3779B185EBCA87ull, P2 = 0xC2B2AE3D27D4EB4Full, P3 = 0x165667B19E3779F9ull, P4 = 0x85EBCA77C2B2AE63ull, P5 = 0x27D4EB2F165667C5ull;
uint64_t rotl(uint64_t x, int r) { return x << r | x >> (64 - r); }
uint64_t round1(uint64_t a, uint64_t in) { return rotl(a + in * P2, 31) * P1; }
uint64_t xxh(const void* data, size_t len) {
    const uint8_t *p = (const uint8_t*)data, *end = p + len;
    uint64_t h = P5;
    if (len >= 32) {
        uint64_t v[4] = {P1 + P2, P2, 0, 0 - P1};
        do {
            for (int i = 0; i < 4; i++) v[i] = round1(v[i], le64(p + i * 8));
            p += 32;
        } while (end - p >= 32);
        h = rotl(v[0], 1) + rotl(v[1], 7) + rotl(v[2], 12) + rotl(v[3], 18);
        for (int i = 0; i < 4; i++) h = (h ^ round1(0, v[i])) * P1 + P4;
    }
    h += len;
    for (; end - p >= 8; p += 8) h = rotl(h ^ round1(0, le64(p)), 27) * P1 + P4;
    if (end - p >= 4) { h = rotl(h ^ uint64_t(le32(p)) * P1, 23) * P2 + P3; p += 4; }
    while (p < end) h = rotl(h ^ uint64_t(*p++) * P5, 11) * P1;
    h = (h ^ h >> 33) * P2;
    h = (h ^ h >> 29) * P3;
    return h ^ h >> 32;
}

// ---- what is there
struct Entry { uint64_t key; uint32_t at, packed, size, stamp; uint16_t file; bool deflated; uint8_t fmt; uint16_t w, h; bool mipmapped; };
std::vector<Entry> s_entries;
std::vector<std::string> s_files;  // zips, and pictures in folders
std::string s_ready;
bool s_keep;

// A picture's name as the game would ask for it, or false
bool named(const char* path, Entry& e) {
    const char* n = strrchr(path, '/');
    n = n ? n + 1 : path;
    const size_t len = strlen(n);
    if (len < 10 || strcasecmp(n + len - 4, ".dds")) return false;
    unsigned w, h, fmt;
    int at = 0;
    if (sscanf(n, "tex1_%ux%u%n", &w, &h, &at) != 2 || !w || !h || w > 1024 || h > 1024) return false;
    std::string stem(n, len - 4);
    const size_t last = stem.rfind('_');
    char over;
    if (last == std::string::npos || sscanf(stem.c_str() + last, "_%u%c", &fmt, &over) != 1 || fmt > 14) return false;
    e.key = xxh(stem.data(), stem.size());
    e.fmt = uint8_t(fmt);
    e.w = uint16_t(w);
    e.h = uint16_t(h);
    e.mipmapped = !strncmp(n + at, "_m_", 3);
    return true;
}
void lookInZip(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    Bytes b(size_t(std::min(size, 66000L)));
    fseek(f, size - long(b.size()), SEEK_SET);
    size_t found = 0;
    if (b.size() >= 22 && fread(b.data(), b.size(), 1, f) == 1) {
        long i = long(b.size()) - 22;
        while (i >= 0 && le32(&b[i]) != 0x06054b50) i--;
        if (i >= 0) {
            const uint32_t bytes = le32(&b[i + 12]), at = le32(&b[i + 16]);
            if (bytes < 8u << 20 && uint64_t(at) + bytes <= uint64_t(size)) {
                b.resize(bytes);
                fseek(f, long(at), SEEK_SET);
                if (!bytes || fread(b.data(), bytes, 1, f) != 1) b.clear();
                for (size_t p = 0; p + 46 <= b.size() && le32(&b[p]) == 0x02014b50;) {
                    const uint32_t n = le16(&b[p + 28]), how = le16(&b[p + 10]);
                    if (p + 46 + n > b.size()) break;
                    Entry e;
                    if ((how == 0 || how == 8) && !(le16(&b[p + 8]) & 1) && named(std::string((const char*)&b[p + 46], n).c_str(), e)) {
                        e.stamp = le32(&b[p + 16]);
                        e.packed = le32(&b[p + 20]);
                        e.size = le32(&b[p + 24]);
                        e.at = le32(&b[p + 42]);
                        e.deflated = how == 8;
                        e.file = uint16_t(s_files.size());
                        s_entries.push_back(e);
                        found++;
                    }
                    p += 46 + n + le16(&b[p + 30]) + le16(&b[p + 32]);
                }
            }
        }
    }
    fclose(f);
    port_log("[hd] %s: %u pictures\n", path.c_str(), unsigned(found));
    if (found) s_files.push_back(path);
}
void look(const std::string& dir, int depth) {
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    std::vector<std::string> names;
    while (dirent* e = readdir(d)) if (e->d_name[0] != '.') names.push_back(e->d_name);
    closedir(d);
    std::sort(names.begin(), names.end());
    for (const std::string& n : names) {
        const std::string path = dir + "/" + n;
        struct stat st;
        Entry e;
        if (s_files.size() >= 60000 || path == s_ready || stat(path.c_str(), &st)) continue;
        if (S_ISDIR(st.st_mode)) { if (depth < 6) look(path, depth + 1); }
        else if (n.size() > 4 && !strcasecmp(n.c_str() + n.size() - 4, ".zip")) lookInZip(path);
        else if (named(n.c_str(), e)) {
            e.at = 0;
            e.packed = e.size = uint32_t(st.st_size);
            e.stamp = uint32_t(st.st_mtime);
            e.deflated = false;
            e.file = uint16_t(s_files.size());
            s_entries.push_back(e);
            s_files.push_back(path);
        }
    }
}

// ---- reading one
struct Source {
    FILE* f = nullptr;
    z_stream z;
    bool zipped = false;
    uint32_t left = 0;
    Bytes in;
    bool open(const Entry& e) {
        const std::string& path = s_files[e.file];
        if (!(f = fopen(path.c_str(), "rb"))) return false;
        left = e.packed;
        const bool zip = !strcasecmp(path.c_str() + path.size() - 4, ".zip");
        if (!zip) return true;
        uint8_t h[30];
        if (fseek(f, long(e.at), SEEK_SET) || fread(h, 30, 1, f) != 1 || le32(h) != 0x04034b50 ||
            fseek(f, long(e.at + 30 + le16(h + 26) + le16(h + 28)), SEEK_SET)) return false;
        if (!e.deflated) return true;
        memset(&z, 0, sizeof z);
        in.resize(32 << 10);
        return zipped = inflateInit2(&z, -15) == Z_OK;
    }
    bool read(uint8_t* to, size_t n) {
        if (!zipped) {
            if (n > left) return false;
            left -= uint32_t(n);
            return !n || fread(to, n, 1, f) == 1;
        }
        z.next_out = to;
        z.avail_out = uInt(n);
        while (z.avail_out) {
            if (!z.avail_in) {
                const uint32_t some = std::min(left, uint32_t(in.size()));
                if (!some || fread(in.data(), some, 1, f) != 1) return false;
                left -= some;
                z.next_in = in.data();
                z.avail_in = some;
            }
            const int r = inflate(&z, Z_NO_FLUSH);
            if (r != Z_OK && !(r == Z_STREAM_END && !z.avail_out)) return false;
        }
        return true;
    }
    ~Source() { if (zipped) inflateEnd(&z); if (f) fclose(f); }
};

// A block of 4x4 as RGBA, `pitch` bytes from row to row
void decode(const uint8_t* b, bool dxt5, uint8_t* o, size_t pitch) {
    uint8_t alpha[8];
    uint64_t which = 0;
    if (dxt5) {
        alpha[0] = b[0];
        alpha[1] = b[1];
        for (int i = 1; i < 7; i++) alpha[i + 1] = b[0] > b[1] ? uint8_t(((7 - i) * b[0] + i * b[1]) / 7) : i < 5 ? uint8_t(((5 - i) * b[0] + i * b[1]) / 5) : i == 5 ? 0 : 255;
        for (int i = 0; i < 6; i++) which |= uint64_t(b[2 + i]) << (8 * i);
        b += 8;
    }
    const uint32_t c[2] = {le16(b), le16(b + 2)};
    int p[4][4];
    for (int k = 0; k < 2; k++) {
        const int r = c[k] >> 11, g = c[k] >> 5 & 63, l = c[k] & 31;
        p[k][0] = r << 3 | r >> 2; p[k][1] = g << 2 | g >> 4; p[k][2] = l << 3 | l >> 2; p[k][3] = 255;
    }
    const bool four = dxt5 || c[0] > c[1];
    for (int i = 0; i < 3; i++) {
        p[2][i] = four ? (2 * p[0][i] + p[1][i]) / 3 : (p[0][i] + p[1][i]) / 2;
        p[3][i] = four ? (p[0][i] + 2 * p[1][i]) / 3 : 0;
    }
    p[2][3] = 255;
    p[3][3] = four ? 255 : 0;
    const uint32_t bits = le32(b + 4);
    for (int i = 0; i < 16; i++) {
        uint8_t* q = o + (i >> 2) * pitch + (i & 3) * 4;
        const int* s = p[bits >> (2 * i) & 3];
        q[0] = uint8_t(s[0]); q[1] = uint8_t(s[1]); q[2] = uint8_t(s[2]);
        q[3] = dxt5 ? alpha[which >> (3 * i) & 7] : uint8_t(s[3]);
    }
}
void encode(const Bytes& px, uint32_t w, uint32_t h, bool dxt5, uint8_t* out) {
    for (uint32_t y = 0; y < h; y += 4)
        for (uint32_t x = 0; x < w; x += 4, out += dxt5 ? 16 : 8) {
            uint8_t b[64];
            for (uint32_t i = 0; i < 16; i++) memcpy(b + i * 4, &px[(size_t(std::min(y + i / 4, h - 1)) * w + std::min(x + i % 4, w - 1)) * 4], 4);
            gx::encodeBlock(dxt5 ? 3 : 1, b, out);
        }
}
uint32_t blockBytes(uint32_t w, uint32_t h, bool dxt5) { return (w + 3) / 4 * ((h + 3) / 4) * (dxt5 ? 16 : 8); }
bool power2(uint32_t v) { return !(v & (v - 1)); }

struct Header { char magic[8]; uint32_t stamp, size, w, h, levels, bytes, dxt5, linear; };
const char kMagic[9] = "SMSHD001";

// The picture's first level, no larger than is of use, as RGBA; `blocks` too when it is the pack's own
bool firstLevel(const Entry& e, HdPicture& p, Bytes& px, Bytes& blocks) {
    Source s;
    uint8_t h[128];
    if (e.size < 128 || !s.open(e) || !s.read(h, 128) || memcmp(h, "DDS ", 4)) return false;
    const uint32_t W = le32(h + 16), H = le32(h + 12);
    if (!memcmp(h + 84, "DXT1", 4)) p.dxt5 = false;
    else if (!memcmp(h + 84, "DXT5", 4)) p.dxt5 = true;
    else return false;
    if (!W || !H || W > 8192 || H > 8192 || W < e.w || H < e.h || e.size < 128 + uint64_t(blockBytes(W, H, p.dxt5))) return false;
    p.linear = !(power2(W) && power2(H));
    if (p.linear && power2(e.w) && power2(e.h)) return false;  // the original may repeat, and has smaller levels
    const uint32_t times = p.linear ? 2 : 4;
    uint32_t f = 1;
    while ((std::max(W, H) / f > MOST || (W / f > times * e.w && H / f > times * e.h)) && !(W / f & 1) && !(H / f & 1)) f *= 2;
    const uint32_t w = p.w = W / f, hh = p.h = H / f, bw = (W + 3) / 4, unit = p.dxt5 ? 16 : 8;
    if (std::max(w, hh) > MOST) return false;
    px.assign(size_t(w) * hh * 4, 0);
    Bytes row(size_t(bw) * unit), lines(size_t(bw) * 4 * 4 * 4);
    if (f == 1) blocks.reserve(blockBytes(W, H, p.dxt5));
    struct Sum { uint32_t plain[3], weighted[3], a; uint8_t least, most; };
    std::vector<Sum> sums(f > 1 ? w : 0);
    const size_t pitch = size_t(bw) * 16;
    for (uint32_t y = 0; y < H; y += 4) {
        if (!s.read(row.data(), row.size())) return false;
        if (f == 1) blocks.insert(blocks.end(), row.begin(), row.end());
        for (uint32_t b = 0; b < bw; b++) decode(&row[size_t(b) * unit], p.dxt5, &lines[size_t(b) * 16], pitch);
        for (uint32_t r = y; r < std::min(y + 4, H); r++) {
            const uint8_t* in = &lines[(r - y) * pitch];
            if (f == 1) { memcpy(&px[size_t(r) * w * 4], in, size_t(w) * 4); continue; }
            if (r % f == 0) for (Sum& q : sums) { memset(&q, 0, sizeof q); q.least = 255; }
            for (uint32_t x = 0; x < W; x++, in += 4) {
                Sum& q = sums[x / f];
                for (int i = 0; i < 3; i++) { q.plain[i] += in[i]; q.weighted[i] += uint32_t(in[i]) * in[3]; }
                q.a += in[3];
                q.least = std::min(q.least, in[3]);
                q.most = std::max(q.most, in[3]);
            }
            if (r % f != f - 1) continue;
            uint8_t* o = &px[size_t(r / f) * w * 4];
            for (const Sum& q : sums) {  // at the edge of something cut out, the colour of what is there
                const bool edge = q.least < 16 && q.most > 239;
                for (int i = 0; i < 3; i++) o[i] = uint8_t(edge ? q.weighted[i] / q.a : q.plain[i] / (f * f));
                o[3] = uint8_t(q.a / (f * f));
                o += 4;
            }
        }
    }
    return true;
}

// Shadows and clouds whose clear parts are not quite clear in the pack, which darkens a square around them
bool clearFloor(const Entry& e, Bytes& px) {
    if (e.fmt > 3) return false;
    uint32_t low[16] = {}, n = uint32_t(px.size() / 4);
    for (size_t i = 3; i < px.size(); i += 4) if (px[i] < 16) low[px[i]]++;
    const int floor = int(std::max_element(low + 1, low + 16) - low);
    if (low[0] * 100ull >= n || low[floor] * 10ull < n) return false;
    for (size_t i = 3; i < px.size(); i += 4) px[i] = uint8_t(std::max(0, px[i] - floor) * 255 / (255 - floor));
    return true;
}

bool make(const Entry& e, const std::vector<float>& shown, HdPicture& p, Bytes& out) {
    Bytes px, next;
    out.clear();
    if (!firstLevel(e, p, px, out)) return false;
    if (clearFloor(e, px)) out.clear();
    if (out.empty()) { out.resize(blockBytes(p.w, p.h, p.dxt5)); encode(px, p.w, p.h, p.dxt5, out.data()); }
    p.levels = 1;
    if (!p.linear) {
        // Something cut out, such as a fence, keeps as much of itself in every level: else it is gone a few steps away
        double keep = -1;
        uint32_t bigger = 0;
        while ((uint32_t(e.w) << (bigger + 1)) <= p.w && (uint32_t(e.h) << (bigger + 1)) <= p.h) bigger++;
        if (e.mipmapped) {
            uint32_t clear = 0, soft = 0, n = uint32_t(px.size() / 4);
            for (size_t i = 3; i < px.size(); i += 4) { clear += px[i] < 128; soft += px[i] >= 16 && px[i] < 240; }
            if (clear >= n / 50 && n - clear >= n / 100 && soft <= n / 4) keep = double(n - clear) / n;
        }
        for (uint32_t w = p.w, h = p.h; w > 1 || h > 1;) {
            const uint32_t nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
            uint32_t have[256] = {};
            next.resize(size_t(nw) * nh * 4);
            uint8_t* o = next.data();
            for (uint32_t y = 0; y < nh; y++)
                for (uint32_t x = 0; x < nw; x++, o += 4) {
                    const uint32_t x0 = std::min(2 * x, w - 1), x1 = std::min(2 * x + 1, w - 1), y0 = std::min(2 * y, h - 1), y1 = std::min(2 * y + 1, h - 1);
                    const uint8_t* q[4] = {&px[(size_t(y0) * w + x0) * 4], &px[(size_t(y0) * w + x1) * 4], &px[(size_t(y1) * w + x0) * 4], &px[(size_t(y1) * w + x1) * 4]};
                    const int a = q[0][3] + q[1][3] + q[2][3] + q[3][3];
                    for (int i = 0; i < 3; i++)
                        o[i] = keep >= 0 && a ? uint8_t((q[0][i] * q[0][3] + q[1][i] * q[1][3] + q[2][i] * q[2][3] + q[3][i] * q[3][3] + a / 2) / a)
                                              : uint8_t((q[0][i] + q[1][i] + q[2][i] + q[3][i] + 2) / 4);
                    o[3] = uint8_t((a + 2) / 4);
                    have[o[3]]++;
                }
            if (keep >= 0) {
                double want = keep;
                if (!shown.empty() && shown[0] < 1.0f && p.levels >= bigger) want = std::max(want, double(shown[std::min(size_t(p.levels - bigger), shown.size() - 1)]));
                want *= double(nw) * nh;
                uint32_t pass = 0;
                int cut = 16;
                for (int t = 255; t > 128; t--) pass += have[t];
                for (int t = 128; t > 16; t--) if ((pass += have[t]) >= want) { cut = t; break; }
                if (cut < 128) for (size_t i = 3; i < next.size(); i += 4) next[i] = uint8_t(std::min(255, next[i] * 128 / cut));
            }
            const size_t at = out.size();
            out.resize(at + blockBytes(nw, nh, p.dxt5));
            encode(next, nw, nh, p.dxt5, &out[at]);
            px.swap(next);
            w = nw;
            h = nh;
            p.levels++;
        }
    }
    p.bytes = uint32_t(out.size());
    return true;
}

std::string readyPath(const Entry& e) {
    char n[24];
    snprintf(n, sizeof n, "/%016llx.hd", (unsigned long long)e.key);
    return s_ready + n;
}
bool take(const Entry& e, HdPicture& p) {
    FILE* f = fopen(readyPath(e).c_str(), "rb");
    if (!f) return false;
    Header h;
    bool ok = fread(&h, sizeof h, 1, f) == 1 && !memcmp(h.magic, kMagic, 8) && h.stamp == e.stamp && h.size == e.size && h.bytes && h.bytes < 4u << 20;
    if (ok && (p.data = (uint8_t*)malloc(h.bytes))) {
        ok = fread(p.data, h.bytes, 1, f) == 1;
        if (!ok) { free(p.data); p.data = nullptr; }
        p.w = h.w; p.h = h.h; p.levels = h.levels; p.bytes = h.bytes; p.dxt5 = h.dxt5; p.linear = h.linear;
    } else ok = false;
    fclose(f);
    return ok;
}
// Asked before the first new picture, by the thread that makes them: the answer can take long, and the start should not wait for it.
bool roomToKeep() {
#ifdef __PPU__
    static bool asked = false;
    if (asked) return true;
    asked = true;
    u64 all = 0, ours = 0;
    lv2syscall3(840, (u64)(uintptr_t)"/dev_hdd0", (u64)(uintptr_t)&all, (u64)(uintptr_t)&ours);
    if (!p1 && ours < 400ull << 20) {
        s_keep = false;
        port_log("[hd] under 400 MB free: pictures are not kept, and made again each time\n");
        return false;
    }
#endif
    return true;
}
void keep(const Entry& e, const HdPicture& p) {
    if (!s_keep || !roomToKeep()) return;
    Header h;
    memcpy(h.magic, kMagic, 8);
    h.stamp = e.stamp; h.size = e.size; h.w = p.w; h.h = p.h; h.levels = p.levels; h.bytes = p.bytes; h.dxt5 = p.dxt5; h.linear = p.linear;
    const std::string path = readyPath(e), part = path + ".part";
    FILE* f = fopen(part.c_str(), "wb");
    bool ok = f && fwrite(&h, sizeof h, 1, f) == 1 && fwrite(p.data, p.bytes, 1, f) == 1;
    if (f && fclose(f)) ok = false;
    if (ok) { remove(path.c_str()); ok = !rename(part.c_str(), path.c_str()); }
    if (!ok) { remove(part.c_str()); s_keep = false; port_log("[hd] cannot keep pictures in %s; they are made again each time\n", s_ready.c_str()); }
}

struct Ask { int id; std::vector<float> shown; };
pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
std::deque<Ask> s_asked;
std::deque<HdPicture> s_there;
uint32_t s_thereBytes;
struct Locked { Locked() { pthread_mutex_lock(&s_lock); } ~Locked() { pthread_mutex_unlock(&s_lock); } };

void* work(void*) {
#ifdef __PPU__
    sys_ppu_thread_t me;
    sysThreadGetId(&me);
    sysThreadSetPriority(me, 3000);  // only when nothing else wants to run
#endif
    uint32_t made = 0;
    for (;;) {
        Ask a;
        a.id = -1;
        {
            Locked l;
            if (!s_asked.empty() && s_thereBytes < WAITING_BYTES) { a = s_asked.front(); s_asked.pop_front(); }
        }
        if (a.id < 0) { usleep(4000); continue; }
        const Entry& e = s_entries[size_t(a.id)];
        HdPicture p;
        memset(&p, 0, sizeof p);
        p.id = a.id;
        if (!take(e, p)) {
            Bytes out;
            if (make(e, a.shown, p, out) && (p.data = (uint8_t*)malloc(out.size()))) {
                memcpy(p.data, out.data(), out.size());
                keep(e, p);
                if (++made % 100 == 0) port_log("[hd] %u pictures made\n", made);
            }
        }
        Locked l;
        s_thereBytes += p.data ? p.bytes : 0;
        s_there.push_back(p);
    }
    return NULL;
}
}  // namespace

int packs_open(const char* dir) {
    s_ready = std::string(dir) + "/ready";
    look(dir, 0);
    std::stable_sort(s_entries.begin(), s_entries.end(), [](const Entry& a, const Entry& b) { return a.key < b.key; });
    s_entries.erase(std::unique(s_entries.begin(), s_entries.end(), [](const Entry& a, const Entry& b) { return a.key == b.key; }), s_entries.end());
    if (s_entries.empty()) return 0;
    mkdir(s_ready.c_str(), 0777);
    s_keep = true;
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 128 << 10);
    if (pthread_create(&t, &a, work, NULL)) { port_log("[hd] no thread for reading\n"); s_entries.clear(); return 0; }
    pthread_detach(t);
    port_log("[hd] %u pictures in all\n", unsigned(s_entries.size()));
    return int(s_entries.size());
}

int packs_find(const uint8_t* data, uint32_t bytes, uint32_t fmt, uint32_t w, uint32_t h, bool mipmapped, const uint8_t* tlut, uint32_t tlutBytes) {
    if (s_entries.empty()) return -1;
    const unsigned long long hash = xxh(data, bytes);
    char palette[2][24] = {"", ""};
    int ways = 1;
    if (tlut && fmt >= 8 && fmt <= 10) {  // the part of the palette it uses, or any
        uint32_t lo = 0xFFFF, hi = 0;
        for (uint32_t i = 0; i < bytes; i++) {
            uint32_t a = data[i], b = a;
            if (fmt == 8) { a = data[i] & 15; b = data[i] >> 4; }
            else if (fmt == 10) { if (++i >= bytes) break; a = b = (data[i - 1] << 8 | data[i]) & 0x3FFF; }
            lo = std::min(lo, std::min(a, b));
            hi = std::max(hi, std::max(a, b));
        }
        if (lo > hi) lo = hi = 0;
        const uint32_t at = 2 * lo, len = at < tlutBytes ? std::min(2 * (hi + 1 - lo), tlutBytes - at) : 0;
        snprintf(palette[0], sizeof palette[0], "_%016llx", (unsigned long long)xxh(tlut + at, len));
        strcpy(palette[1], "_$");
        ways = 3;
    }
    for (int m = 0; m < 2; m++)  // also as it is named where it is used with, or without, its smaller levels
        for (int i = 0; i < ways; i++) {
            char n[96];
            const int len = snprintf(n, sizeof n, "tex1_%ux%u%s_%016llx%s_%u", w, h, mipmapped != (m == 1) ? "_m" : "", hash, i < 2 ? palette[i] : "", fmt);
            const uint64_t key = xxh(n, size_t(len));
            auto it = std::lower_bound(s_entries.begin(), s_entries.end(), key, [](const Entry& e, uint64_t k) { return e.key < k; });
            if (it != s_entries.end() && it->key == key) return int(it - s_entries.begin());
        }
    return -1;
}

void packs_ask(int id, const float* shown, int n) {
    Ask a;
    a.id = id;
    a.shown.assign(shown, shown + n);
    Locked l;
    s_asked.push_back(a);
}
bool packs_next(HdPicture* p) {
    Locked l;
    if (s_there.empty()) return false;
    *p = s_there.front();
    s_there.pop_front();
    return true;
}
void packs_done(HdPicture* p) {
    if (!p->data) return;
    free(p->data);
    p->data = NULL;
    Locked l;
    s_thereBytes -= p->bytes;
}
