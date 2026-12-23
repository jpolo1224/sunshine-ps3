// Invite codes, the same as the PC port's launcher makes (sms-launcher, src/multiplayer.js, MIT): a host's IPv4
// address and port as twelve letters and digits, ABCD-EFGH-JKMN, the last 12 bits of them a check.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>

static const char kInvite[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

static inline unsigned invite_check(const uint8_t* b) {
    uint32_t h = 0x811c9dc5;
    for (int i = 0; i < 6; i++) h = (h ^ b[i]) * 0x01000193u;
    return (h ^ (h >> 12) ^ (h >> 24)) & 0xFFF;
}
// address: the four numbers, first one highest
static inline void invite_make(char out[16], uint32_t address, unsigned port) {
    const uint8_t b[6] = {(uint8_t)(address >> 24), (uint8_t)(address >> 16), (uint8_t)(address >> 8), (uint8_t)address, (uint8_t)(port >> 8), (uint8_t)port};
    uint64_t v = 0;
    for (int i = 0; i < 6; i++) v = v << 8 | b[i];
    v = v << 12 | invite_check(b);
    int n = 0;
    for (int i = 0; i < 12; i++) {
        if (i == 4 || i == 8) out[n++] = '-';
        out[n++] = kInvite[v >> (55 - 5 * i) & 31];
    }
    out[n] = 0;
}
// What was typed: a code, or an address with or without a port. 1 understood, 0 neither, -1 a code with a mistake in it
static inline int invite_read(const char* text, uint32_t* address, unsigned* port) {
    char s[32];
    int n = 0;
    bool plain = true;
    for (const char* c = text; *c; c++) {
        if (*c == ' ' || *c == '-' || *c == '\t') continue;
        if (n >= 31) return 0;
        s[n++] = *c;
        if (*c != '.' && *c != ':' && (*c < '0' || *c > '9')) plain = false;
    }
    s[n] = 0;
    if (plain && strchr(s, '.')) {
        unsigned a, b, c, d, p = 24002;
        char more;
        const int got = sscanf(s, "%u.%u.%u.%u:%u%c", &a, &b, &c, &d, &p, &more);
        if ((got != 4 && got != 5) || (got == 4 && strchr(s, ':')) || a > 255 || b > 255 || c > 255 || d > 255 || !p || p > 65535) return 0;
        *address = a << 24 | b << 16 | c << 8 | d;
        *port = p;
        return 1;
    }
    if (n != 12) return 0;
    uint64_t v = 0;
    for (int i = 0; i < 12; i++) {
        char c = s[i];
        if (c >= 'a' && c <= 'z') c -= 32;
        if (c == 'I' || c == 'L') c = '1';
        if (c == 'O') c = '0';
        const char* at = strchr(kInvite, c);
        if (!at) return -1;
        v = v << 5 | (uint64_t)(at - kInvite);
    }
    uint8_t b[6];
    for (int i = 0; i < 6; i++) b[i] = (uint8_t)(v >> (52 - 8 * i));
    if (invite_check(b) != (v & 0xFFF)) return -1;
    *address = (uint32_t)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3];
    *port = b[4] << 8 | b[5];
    return *port != 0;
}
// An address no one outside can reach: a home network's, or one the provider shares between customers
static inline bool address_private(uint32_t a) {
    return a >> 24 == 10 || a >> 20 == (172 << 4 | 1) || a >> 16 == (192 << 8 | 168) || a >> 22 == (100 << 2 | 1) || a >> 24 == 127 || a >> 16 == (169 << 8 | 254) || !a;
}
