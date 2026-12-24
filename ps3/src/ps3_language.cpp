// Other languages: the packs made for sms-pc-port (a language's text and menus, for the North American game), as they come:
// sms-language-<code>-<version>.zip. One found on a USB drive is unpacked to languages/<code>, where platform/misc/language.cpp
// looks for it, and which one to play in is chosen in the options menu.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <string>
#include <vector>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>
#include "ps3_language.h"
#include "../../ext/sms-pc-port/src/port_include/port_settings.h"
extern "C" void port_log(const char* fmt, ...);

#ifndef LANGUAGES
#define LANGUAGES "/dev_hdd0/game/SMSPS3001/USRDIR/languages"
#endif
namespace {
struct Language { const char *code, *name; };
const Language kKnown[] = {{"en", "English"}, {"fr", "French"}, {"de", "German"}, {"es", "Spanish"}, {"it", "Italian"}, {"pl", "Polish"}, {"pt-br", "Portuguese (Brazil)"}};
std::vector<Language> s_have;   // English first
int s_now, s_next;

uint32_t le16(const uint8_t* p) { return p[0] | p[1] << 8; }
uint32_t le32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }
bool folder(const std::string& p) { struct stat st; return !stat(p.c_str(), &st) && S_ISDIR(st.st_mode); }
const char* name_of(const char* code) {
    for (const Language& l : kKnown) if (!strcmp(l.code, code)) return l.name;
    return strdup(code);        // a pack for one that is not known here goes by its code
}
void clear(const std::string& dir) {
    if (DIR* d = opendir(dir.c_str())) {
        std::vector<std::string> in;
        while (dirent* e = readdir(d)) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) in.push_back(e->d_name);
        closedir(d);
        for (const std::string& n : in) { const std::string p = dir + "/" + n; if (folder(p)) clear(p); else unlink(p.c_str()); }
        rmdir(dir.c_str());
    }
}
bool write(const std::string& root, const std::string& path, const uint8_t* data, size_t size) {
    for (size_t at = path.find('/'); at != std::string::npos; at = path.find('/', at + 1)) mkdir((root + "/" + path.substr(0, at)).c_str(), 0777);
    FILE* f = fopen((root + "/" + path).c_str(), "wb");
    if (!f) return false;
    const bool ok = fwrite(data, 1, size, f) == size;
    return !fclose(f) && ok;
}
// Everything below the pack's folder named files. How many files, or -1
int unpack(const std::vector<uint8_t>& z, const std::string& to) {
    if (z.size() < 22) return -1;
    size_t end = z.size() - 22;
    while (le32(&z[end]) != 0x06054b50) if (!end-- || z.size() - end > 66000) return -1;
    size_t at = le32(&z[end + 16]);
    int made = 0;
    for (unsigned n = le16(&z[end + 10]); n; n--) {
        if (at + 46 > z.size() || le32(&z[at]) != 0x02014b50) return -1;
        const uint32_t how = le16(&z[at + 10]), crc = le32(&z[at + 16]), packed = le32(&z[at + 20]), size = le32(&z[at + 24]), len = le16(&z[at + 28]), local = le32(&z[at + 42]);
        if (at + 46 + len > z.size()) return -1;
        std::string name((const char*)&z[at + 46], len);
        at += 46 + len + le16(&z[at + 30]) + le16(&z[at + 32]);
        const size_t files = name.compare(0, 6, "files/") ? name.find("/files/") : 0;
        if (files == std::string::npos || name.back() == '/') continue;
        name = name.substr(files ? files + 1 : 0);
        if (name.find("..") != std::string::npos || name.find('\\') != std::string::npos || size > 32u << 20) return -1;
        if (size_t(local) + 30 > z.size() || le32(&z[local]) != 0x04034b50) return -1;
        const size_t from = size_t(local) + 30 + le16(&z[local + 26]) + le16(&z[local + 28]);
        if (from > z.size() || packed > z.size() - from || (how != 0 && how != 8) || (!how && packed != size)) return -1;
        std::vector<uint8_t> out(size + 1);
        if (how) {
            z_stream s; memset(&s, 0, sizeof s);
            if (inflateInit2(&s, -15) != Z_OK) return -1;
            s.next_in = const_cast<Bytef*>(z.data() + from); s.avail_in = packed; s.next_out = out.data(); s.avail_out = size + 1;
            const int r = inflate(&s, Z_FINISH); const bool ok = r == Z_STREAM_END && s.total_out == size;
            inflateEnd(&s);
            if (!ok) return -1;
        } else memcpy(out.data(), &z[from], size);
        if (crc32(0, out.data(), size) != crc) return -1;
        if (!write(to, name, out.data(), size)) return -1;
        made++;
    }
    return made ? made : -1;
}
std::string saved() {           // what the menu kept
    std::string v;
    const char* path = getenv("SMS_SETTINGS_SAVE");
    FILE* f = path ? fopen(path, "rb") : nullptr;
    if (!f) return v;
    char line[128];
    while (fgets(line, sizeof line, f)) { line[strcspn(line, "\r\n")] = 0; if (!strncmp(line, "language=", 9)) v = line + 9; }
    fclose(f);
    return v;
}
int available() { return s_have.size() > 1; }
int count() { return int(s_have.size()); }
const char* value(int i) { return i >= 0 && i < count() ? s_have[i].name : ""; }
int get() { return s_next; }
int set(int i) { if (i < 0 || i >= count()) return 0; s_next = i; return 1; }
const PortSetting kSetting = {"language", PORT_SETTINGS_PAGE_GAMEPLAY, 90, "Language", "The game's text and menus. Takes effect the next time the game starts.", 0, available, count, value, get, set};
}  // namespace

std::string language_of(const std::string& name) {      // sms-language-fr-1.3.0.zip: fr
    const char* const with = "sms-language-";
    if (strncasecmp(name.c_str(), with, strlen(with)) || name.size() < 5 || strcasecmp(name.c_str() + name.size() - 4, ".zip")) return "";
    std::string code = name.substr(strlen(with), name.size() - 4 - strlen(with));
    for (size_t i = 0; i + 1 < code.size(); i++) if (code[i] == '-' && code[i + 1] >= '0' && code[i + 1] <= '9') { code.resize(i); break; }
    for (char& c : code) { if (c >= 'A' && c <= 'Z') c += 32; if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return ""; }
    return code.empty() || code.size() > 15 || code == "en" ? "" : code;
}
const char* language_name(const std::string& code) { return name_of(code.c_str()); }
bool language_install(const std::string& zip, const std::string& code) {
    std::vector<uint8_t> z;
    if (FILE* f = fopen(zip.c_str(), "rb")) {
        fseek(f, 0, SEEK_END); const long n = ftell(f); fseek(f, 0, SEEK_SET);
        if (n > 0 && n < 32 << 20) { z.resize(size_t(n)); if (fread(z.data(), 1, z.size(), f) != z.size()) z.clear(); }
        fclose(f);
    }
    const std::string to = LANGUAGES "/" + code, part = to + ".part";
    mkdir(LANGUAGES, 0777); clear(part); mkdir(part.c_str(), 0777);
    const int n = unpack(z, part);
    port_log("[language] %s: %d files\n", code.c_str(), n);
    if (n < 0) { clear(part); return false; }
    clear(to);
    return !rename(part.c_str(), to.c_str());
}
void language_choose(const std::string& code) {         // as the menu would keep it
    const char* path = getenv("SMS_SETTINGS_SAVE");
    if (!path) return;
    std::string all;
    if (FILE* f = fopen(path, "rb")) { char line[128]; while (fgets(line, sizeof line, f)) if (strncmp(line, "language=", 9)) all += line; fclose(f); }
    if (!all.empty() && all.back() != '\n') all += '\n';
    all += std::string("language=") + name_of(code.c_str()) + "\n";
    if (FILE* f = fopen(path, "wb")) { fwrite(all.data(), 1, all.size(), f); fclose(f); }
}
void language_start() {
    s_have.assign(1, kKnown[0]);
    if (DIR* d = opendir(LANGUAGES)) {
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n[0] != '.' && n.find('.') == std::string::npos && folder(LANGUAGES "/" + n + "/files")) { const char* c = strdup(n.c_str()); s_have.push_back({c, name_of(c)}); }
        }
        closedir(d);
    }
    const std::string v = saved();
    for (size_t i = 0; i < s_have.size(); i++) if (v == s_have[i].name) s_now = s_next = int(i);
    setenv("SMS_LANGUAGE", s_have[s_now].code, 1);
}
extern "C" const PortSetting* ps3_language_settings(int* n) { *n = 1; return &kSetting; }
