// Whether a file is a disc image the game can run from, by what is in it: its name does not matter.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>

enum DiscKind {
    DISC_NONE,    // something else, or not readable
    DISC_GOOD,    // Super Mario Sunshine, US version
    DISC_ECLIPSE, // Super Mario Eclipse, a disc its player made from Super Mario Sunshine's
    DISC_OTHER,   // Super Mario Sunshine from another region, or a revision the port was not made from
    DISC_PACKED,  // an image in a format of Dolphin's (RVZ, WIA, GCZ) or a shrunk one (NKit): to be converted first
};
static inline DiscKind disc_kind(const char* path) {
    unsigned char b[0x210];
    FILE* f = fopen(path, "rb");
    if (!f) return DISC_NONE;
    bool ok = fread(b, sizeof b, 1, f) == 1;
    if (ok && (!memcmp(b, "RVZ\1", 4) || !memcmp(b, "WIA\1", 4) || !memcmp(b, "\x01\xC0\x0B\xB1", 4))) { fclose(f); return DISC_PACKED; }
    if (ok && !memcmp(b, "CISO", 4)) ok = !fseek(f, 0x8000, SEEK_SET) && fread(b, sizeof b, 1, f) == 1;  // the disc begins behind the list of its blocks
    fclose(f);
    if (!ok || memcmp(b + 0x1C, "\xC2\x33\x9F\x3D", 4)) return DISC_NONE;  // the mark of a GameCube disc
    if (!memcmp(b + 0x200, "NKIT", 4)) return memcmp(b, "GMS", 3) ? DISC_NONE : DISC_PACKED;
    if (!memcmp(b, "GMSE01", 6)) return b[7] ? DISC_OTHER : DISC_GOOD;
    if (!memcmp(b, "GMSE04", 6)) return DISC_ECLIPSE;
    return memcmp(b, "GMS", 3) ? DISC_NONE : DISC_OTHER;
}
