#pragma once
struct utsname { char sysname[16], nodename[16], release[16], version[16], machine[16]; };
static inline int uname(struct utsname *u) { __builtin_memset(u, 0, sizeof(*u)); __builtin_strcpy(u->sysname, "PS3"); return 0; }
