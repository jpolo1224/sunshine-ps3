#pragma once
/* PS3: ioctl on sockets goes through ps3_ioctl (ps3compat.h). */
#ifndef FIONREAD
#define FIONREAD 0x4004667f
#endif
#ifndef FIONBIO
#define FIONBIO 0x8004667e
#endif
