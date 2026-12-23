#pragma once
#include <stddef.h>
struct Discs {
    bool eclipse;        // the player chose Super Mario Eclipse, or has only its disc
    char disc[256];      // the one to play
    char sunshine[256];  // Super Mario Sunshine's, whichever is played; "0" when there is none
};
// Finds the disc images, on the console or on a USB drive, asks which game when there are both, and says so when there
// is none. false: the player gave up.
bool import_files(Discs* discs);
