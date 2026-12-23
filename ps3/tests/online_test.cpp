// Invite codes against the PC launcher's own, and the router's part against a router made of a script (router.py)
#include "../src/ps3_invite.h"
#include "../src/ps3_router.h"
#include <cstdarg>
extern "C" void port_log(const char* f, ...) { va_list a; va_start(a, f); vprintf(f, a); va_end(a); }
int main(int argc, char** argv) {
    if (argc > 1 && !strcmp(argv[1], "router")) {
        Router r;
        const bool ok = router_open(&r, 0x0A000005, 0x7F000001, 24002);
        printf("open %d, outside %08x, port %u, service %s, control %s\n", ok, r.outside, r.opened, r.service, r.control);
        router_close(&r);
        return !ok;
    }
    char line[128];
    int bad = 0, n = 0, missed = 0;
    while (fgets(line, sizeof line, stdin)) {
        unsigned a, b, c, d, p; char code[32], made[16];
        if (sscanf(line, "%u.%u.%u.%u %u %31s", &a, &b, &c, &d, &p, code) != 6) continue;
        const uint32_t want = a << 24 | b << 16 | c << 8 | d;
        uint32_t got; unsigned gp;
        invite_make(made, want, p);
        if (strcmp(made, code) || invite_read(code, &got, &gp) != 1 || got != want || gp != p) bad++;
        code[2] = code[2] == '7' ? '8' : '7';
        if (invite_read(code, &got, &gp) == 1 && (got != want || gp != p)) missed++;  // a mistake is noticed, all but one in 4096
        n++;
    }
    uint32_t x; unsigned y;
    bad += invite_read("192.168.1.5", &x, &y) != 1 || x != 0xC0A80105 || y != 24002;
    bad += invite_read("192.168.1.5:99", &x, &y) != 1 || y != 99;
    bad += invite_read("192.168.1.555", &x, &y) != 0 || invite_read("hello", &x, &y) != 0 || invite_read("192.168.1.5:", &x, &y) != 0 || invite_read("", &x, &y) != 0;
    bad += !address_private(0xC0A80101) || !address_private(0xAC100001) || address_private(0xAC200001) || !address_private(0x64400001) || address_private(0x08080808);
    printf("%d codes, %d wrong, %d mistakes missed\n", n, bad, missed);
    return bad || missed > n / 1000;
}
