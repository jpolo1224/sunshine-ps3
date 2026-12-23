#pragma once
#include <stddef.h>
// Finds the disc image, on the console or on a USB drive, and says so when there is none. false: the player gave up.
bool import_files(char* disc, size_t size);
