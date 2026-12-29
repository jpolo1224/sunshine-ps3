// The player's own files: the disc image, and HD texture packs, found on a USB drive and copied to the console.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <string>
#include <vector>
#include <algorithm>
#include <dirent.h>
#include <malloc.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/process.h>
#include <ppu-lv2.h>
#include <sysutil/msg.h>
#include <sysutil/sysutil.h>
#include "ps3_disc.h"
#include "ps3_import.h"
#include "ps3_language.h"
#include "ps3_rsx.h"
extern "C" void port_log(const char* fmt, ...);
extern "C" void ps3_progress(const char* text, int percent);

namespace {
#define USRDIR "/dev_hdd0/game/SMSPS3001/USRDIR"
struct File { std::string path; uint64_t size; };

bool ends(const std::string& s, const char* with) {
    const size_t n = strlen(with);
    return s.size() > n && !strcasecmp(s.c_str() + s.size() - n, with);
}
std::vector<File> files(const std::string& dir) {
    std::vector<File> out;
    DIR* d = opendir(dir.c_str());
    if (!d) return out;
    std::vector<std::string> names;
    while (dirent* e = readdir(d)) if (e->d_name[0] != '.') names.push_back(e->d_name);
    closedir(d);
    std::sort(names.begin(), names.end());
    for (const std::string& n : names) {
        struct stat st;
        const std::string p = dir + "/" + n;
        if (!stat(p.c_str(), &st) && !S_ISDIR(st.st_mode)) out.push_back({p, uint64_t(st.st_size)});
    }
    return out;
}
// The folder named sunshine on each drive, and for a disc image the drive itself
std::vector<File> usb(bool top) {
    std::vector<File> out;
    for (int i = 0; i < 8; i++) {
        char drive[32];
        snprintf(drive, sizeof drive, "/dev_usb%03d", i);
        DIR* d = opendir(drive);
        if (!d) continue;
        std::vector<std::string> dirs;
        if (top) dirs.push_back(drive);
        while (dirent* e = readdir(d)) if (!strcasecmp(e->d_name, "sunshine")) dirs.push_back(std::string(drive) + "/" + e->d_name);
        closedir(d);
        for (const std::string& p : dirs) { const std::vector<File> f = files(p); out.insert(out.end(), f.begin(), f.end()); }
    }
    return out;
}
// The best there is among them: one of the game asked for if any, else what is wrong with the one that comes closest
DiscKind find(const std::vector<File>& from, File* disc, DiscKind game) {
    DiscKind best = DISC_NONE;
    for (const File& f : from) {
        if (f.size < 64 << 20 || ends(f.path, ".part")) continue;
        const DiscKind k = disc_kind(f.path.c_str());
        if (k == game) { *disc = f; return k; }
        if (k != DISC_NONE && k != DISC_GOOD && k != DISC_ECLIPSE) best = k;
    }
    return best;
}

bool screen() { static const bool on = rsx_open(); return on; }
volatile int s_answer;
void answered(msgButton b, void*) { s_answer = b == MSG_DIALOG_BTN_YES ? 1 : 2; }
bool ask(const char* text, bool question) {
    if (!screen()) return false;
    s_answer = 0;
    if (msgDialogOpen2(msgType(MSG_DIALOG_NORMAL | (question ? MSG_DIALOG_BTN_TYPE_YESNO : MSG_DIALOG_BTN_TYPE_OK)), text, answered, NULL, NULL)) return false;
    while (!s_answer) rsx_show();
    for (int i = 0; i < 20; i++) rsx_show();  // it fades
    return s_answer == 1;
}
uint64_t room() {
    u64 all = 0, ours = 0;
    lv2syscall3(840, (u64)(uintptr_t)"/dev_hdd0", (u64)(uintptr_t)&all, (u64)(uintptr_t)&ours);
    return p1 ? 0 : ours;
}
bool copy(const File& from, const std::string& to, const char* text) {
    if (!screen()) return false;
    char say[256];
    if (room() < from.size + (64ull << 20)) {
        snprintf(say, sizeof say, "There is not enough free space on the console. This needs %u MB.", unsigned((from.size >> 20) + 64));
        ask(say, false);
        return false;
    }
    enum { PIECE = 1 << 20 };
    const std::string part = to + ".part";
    char* piece = (char*)memalign(128, PIECE);
    FILE *in = fopen(from.path.c_str(), "rb"), *out = fopen(part.c_str(), "wb");
    uint64_t done = 0;
    bool ok = piece && in && out;
    if (in) setvbuf(in, NULL, _IONBF, 0);
    if (out) setvbuf(out, NULL, _IONBF, 0);
    while (ok && done < from.size) {
        const size_t n = size_t(std::min<uint64_t>(PIECE, from.size - done));
        ok = fread(piece, 1, n, in) == n && fwrite(piece, 1, n, out) == n;
        done += n;
        ps3_progress(text, int(done * 100 / from.size));
        rsx_show();
    }
    if (in) fclose(in);
    if (out && fclose(out)) ok = false;
    free(piece);
    ps3_progress(NULL, -1);
    for (int i = 0; i < 20; i++) rsx_show();
    struct stat st;
    ok = ok && !stat(part.c_str(), &st) && uint64_t(st.st_size) == from.size && !rename(part.c_str(), to.c_str());
    port_log("[import] %u MB %s\n", unsigned(from.size >> 20), ok ? "copied" : "could not be copied");
    if (!ok) { remove(part.c_str()); ask("The file could not be copied. Check the USB drive and try again.", false); }
    return ok;
}

// Packs are asked about once each
void packs() {
    const char* const list = USRDIR "/textures/asked.txt";
    std::vector<File> all = usb(false);
    const size_t outside = all.size();
    // Language packs also from the console itself, for a player who copies files over the network
    mkdir(USRDIR "/languages", 0777);
    for (const char* dir : {USRDIR "/languages", USRDIR "/textures", USRDIR}) for (const File& f : files(dir)) if (!language_of(f.path.substr(f.path.rfind('/') + 1)).empty()) all.push_back(f);
    std::string asked;
    if (FILE* f = fopen(list, "rb")) { char b[2048]; asked.assign(b, fread(b, 1, sizeof b, f)); fclose(f); }
    for (size_t i = 0; i < all.size(); i++) {
        const File& f = all[i]; const bool inside = i >= outside;
        if (!ends(f.path, ".zip")) continue;
        const std::string name = f.path.substr(f.path.rfind('/') + 1), to = USRDIR "/textures/" + name;
        char line[320], say[480];
        struct stat st;
        snprintf(line, sizeof line, "%s %llu\n", name.c_str(), (unsigned long long)f.size);
        if ((!inside && !stat(to.c_str(), &st)) || asked.find(line) != std::string::npos) continue;
        const std::string code = language_of(name);
        if (!code.empty()) {    // asked about once too, whatever the answer: it stays in the options menu
            mkdir(USRDIR "/textures", 0777);
            snprintf(say, sizeof say, "A language pack was found%s: %s\n\nInstall it and play in this language? You can change it in the options menu.", inside ? "" : " on the USB drive", language_name(code));
            if (ask(say, true)) {
                if (!language_install(f.path, code)) { ask("The language pack could not be read. Download it again and copy it once more.", false); continue; }
                language_choose(code);
            }
            if (FILE* o = fopen(list, "ab")) { fputs(line, o); fclose(o); }
            asked += line;  // the same pack may lie in two places
            continue;
        }
        snprintf(say, sizeof say, "HD textures found on the USB drive:\n%.100s (%u MB)\n\nCopy them to the console?", name.c_str(), unsigned(f.size >> 20));
        mkdir(USRDIR "/textures", 0777);
        const bool yes = ask(say, true);
        if (yes) copy(f, to, "Copying the HD textures. Leave the USB drive plugged in.");
        else if (FILE* o = fopen(list, "ab")) { fputs(line, o); fclose(o); }
    }
}
}  // namespace

bool import_files(Discs* d) {
    static const struct { DiscKind kind; const char *file, *text; } games[2] = {
        {DISC_GOOD, USRDIR "/sunshine", "Copying your disc image to the console. This is only done once.\nLeave the USB drive plugged in."},
        {DISC_ECLIPSE, USRDIR "/eclipse", "Copying your Super Mario Eclipse disc image to the console. This is only done once.\nLeave the USB drive plugged in."},
    };
    File have[2];
    bool on[2] = {false, false};
    remove(USRDIR "/sunshine.iso.part");  // of a copy that was cut short
    remove(USRDIR "/eclipse.iso.part");
    for (;;) {
        DiscKind wrong = DISC_NONE;
        for (int i = 0; i < 2; i++) {
            on[i] = find(files(USRDIR), &have[i], games[i].kind) == games[i].kind;
            if (on[i]) continue;
            File f;
            const DiscKind k = find(usb(true), &f, games[i].kind);
            if (k == games[i].kind) {
                port_log("[import] a disc image on USB\n");
                copy(f, std::string(games[i].file) + (ends(f.path, ".ciso") ? ".ciso" : ".iso"), games[i].text);
                on[i] = find(files(USRDIR), &have[i], games[i].kind) == games[i].kind;
            } else if (k != DISC_NONE) wrong = k;
        }
        if (on[0] || on[1]) break;
        port_log("[import] no disc image (%d)\n", int(wrong));
        const char* const why = wrong == DISC_PACKED ? "This disc image is compressed. Convert it to ISO with Dolphin on a computer first.\n\nLook again?"
                              : wrong == DISC_OTHER ? "This is another version of Super Mario Sunshine. The game needs the US version, GMSE01.\n\nLook again?"
                              : "No disc image was found.\n\nCopy your own Super Mario Sunshine disc image (US version, .iso) to a USB drive and plug it in.\n\nLook again?";
        if (!ask(why, true)) return false;
    }
    packs();
    d->eclipse = on[1] && (!on[0] || ask("Play Super Mario Eclipse?\n\nYes: Super Mario Eclipse\nNo: Super Mario Sunshine", true));
    snprintf(d->disc, sizeof d->disc, "%s", have[d->eclipse].path.c_str());
    snprintf(d->sunshine, sizeof d->sunshine, "%s", on[0] ? have[0].path.c_str() : "0");
    return true;
}
