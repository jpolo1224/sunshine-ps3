// HD textures (ps3_packs.cpp): a texture pack in Dolphin's format, read as the game asks for its pictures.
#pragma once
#include <stdint.h>
#include <stddef.h>

struct HdPicture {
    int id;
    uint32_t w, h, levels, bytes;
    bool dxt5;     // else DXT1
    bool linear;   // sizes that are no powers of 2: one level, in rows
    uint8_t* data;
};
// Looks through <dir> for packs, zipped or in folders; what is made from them is kept in <dir>/ready. How many pictures there are.
int packs_open(const char* dir);
// The picture for a GameCube texture, or -1. `data` is its first level, `tlut` its palette or NULL.
int packs_find(const uint8_t* data, uint32_t bytes, uint32_t fmt, uint32_t w, uint32_t h, bool mipmapped, const uint8_t* tlut, uint32_t tlutBytes);
// Asks for one. shown[n]: how much of each level of the original passes a test for alpha of at least 128.
void packs_ask(int id, const float* shown, int n);
bool packs_next(HdPicture* p);  // one that is there, if any; data NULL: it cannot be used
void packs_done(HdPicture* p);  // its data is no longer needed
