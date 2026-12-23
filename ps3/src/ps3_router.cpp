#include "ps3_router.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>

namespace {
sockaddr_in at(uint32_t address, unsigned port) {
    sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(address);
    a.sin_port = htons((uint16_t)port);
    return a;
}
bool wait_for(int s, bool writing, int ms) {
    fd_set set;
    FD_ZERO(&set);
    FD_SET(s, &set);
    timeval tv;
    tv.tv_sec = ms / 1000;
    tv.tv_usec = ms % 1000 * 1000;
    return select(s + 1, writing ? NULL : &set, writing ? &set : NULL, NULL, &tv) > 0;
}

// One HTTP request; the whole answer in out. Its status, 0 when there was none
int http(uint32_t address, unsigned port, const char* request, int length, char* out, int size) {
    out[0] = 0;
    const int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return 0;
    fcntl(s, F_SETFL, O_NONBLOCK);
    sockaddr_in a = at(address, port);
    int n = 0;
    // not every system says "in progress" the same way: what counts is whether it can be written to
    if (connect(s, (sockaddr*)&a, sizeof a) == 0 || wait_for(s, true, 3000)) {
        int sent = 0;
        while (sent < length && wait_for(s, true, 2000)) {
            const int k = send(s, request + sent, length - sent, 0);
            if (k <= 0) break;
            sent += k;
        }
        while (sent == length && n < size - 1 && wait_for(s, false, 3000)) {
            const int k = recv(s, out + n, size - 1 - n, 0);
            if (k <= 0) break;
            n += k;
            out[n] = 0;
            const char* body = strstr(out, "\r\n\r\n");
            const char* says = strcasestr(out, "\r\ncontent-length:");
            if (body && says && says < body && n - (int)(body + 4 - out) >= atoi(says + 17)) break;
        }
    }
    close(s);
    int status = 0;
    return sscanf(out, "HTTP/%*s %d", &status) == 1 ? status : 0;
}
bool between(const char* from, const char* open, const char* shut, char* out, int size) {
    const char* a = strstr(from, open);
    if (!a) return false;
    a += strlen(open);
    while (*a == ' ' || *a == '\r' || *a == '\n' || *a == '\t') a++;
    const char* b = strstr(a, shut);
    if (!b || b - a >= size) return false;
    while (b > a && (b[-1] == ' ' || b[-1] == '\r' || b[-1] == '\n' || b[-1] == '\t')) b--;
    memcpy(out, a, b - a);
    out[b - a] = 0;
    return true;
}
bool url(const char* text, uint32_t* address, unsigned* port, char* path, int size) {
    unsigned a, b, c, d;
    int n = 0;
    if (strncasecmp(text, "http://", 7) || sscanf(text + 7, "%u.%u.%u.%u%n", &a, &b, &c, &d, &n) != 4 || (a | b | c | d) > 255) return false;
    *address = a << 24 | b << 16 | c << 8 | d;
    text += 7 + n;
    *port = 80;
    if (*text == ':') *port = strtoul(text + 1, (char**)&text, 10);
    snprintf(path, size, "%s", *text ? text : "/");
    return *port > 0 && *port < 65536;
}

const int ANSWER = 64 << 10;

// The router's description, and in it the service that opens ports
bool describe(Router* r, const char* location, char* answer) {
    char path[256], ask[512];
    if (!url(location, &r->address, &r->port, path, sizeof path)) return false;
    int n = snprintf(ask, sizeof ask, "GET %s HTTP/1.1\r\nHost: %u.%u.%u.%u:%u\r\nConnection: close\r\n\r\n", path, r->address >> 24, r->address >> 16 & 255,
                     r->address >> 8 & 255, r->address & 255, r->port);
    if (http(r->address, r->port, ask, n, answer, ANSWER) != 200) return false;
    static const char* const kinds[] = {"urn:schemas-upnp-org:service:WANIPConnection:2", "urn:schemas-upnp-org:service:WANIPConnection:1",
                                        "urn:schemas-upnp-org:service:WANPPPConnection:1"};
    for (const char* kind : kinds) {
        const char* s = strstr(answer, kind);
        const char* end = s ? strstr(s, "</service>") : NULL;
        char to[256];
        if (!end || !between(s, "<controlURL>", "</controlURL>", to, sizeof to) || strstr(s, "<controlURL>") > end) continue;
        snprintf(r->service, sizeof r->service, "%s", kind);
        uint32_t a; unsigned p;
        if (url(to, &a, &p, r->control, sizeof r->control)) { r->address = a; r->port = p; }
        else snprintf(r->control, sizeof r->control, "%s%s", to[0] == '/' ? "" : "/", to);
        return true;
    }
    return false;
}

int command(const Router* r, const char* name, const char* arguments, char* answer) {
    char body[1400], ask[2200];
    const int k = snprintf(body, sizeof body, "<?xml version=\"1.0\"?>\r\n<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                           "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:%s xmlns:u=\"%s\">%s</u:%s></s:Body></s:Envelope>\r\n",
                           name, r->service, arguments, name);
    const int n = snprintf(ask, sizeof ask, "POST %s HTTP/1.1\r\nHost: %u.%u.%u.%u:%u\r\nContent-Type: text/xml; charset=\"utf-8\"\r\n"
                           "SOAPAction: \"%s#%s\"\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s", r->control, r->address >> 24, r->address >> 16 & 255,
                           r->address >> 8 & 255, r->address & 255, r->port, r->service, name, k, body);
    return http(r->address, r->port, ask, n, answer, ANSWER);
}
}

bool router_open(Router* r, uint32_t self, uint32_t gateway, unsigned port) {
    memset(r, 0, sizeof *r);
    const int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return false;
    char* answer = (char*)malloc(ANSWER);
    bool found = false;
    static const char* const wanted[] = {"urn:schemas-upnp-org:device:InternetGatewayDevice:1", "urn:schemas-upnp-org:service:WANIPConnection:1", "upnp:rootdevice"};
    unsigned to = 1900;
    if (const char* e = getenv("SMS_ROUTER_TEST")) to = atoi(e);  // tests: a router made of a script
    for (int go = 0; go < 3 && !found && answer; go++) {
        for (const char* w : wanted) {
            char ask[256];
            const int n = snprintf(ask, sizeof ask, "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\nST: %s\r\n\r\n", w);
            sockaddr_in all = at(0xEFFFFFFA, to), one = at(gateway, to);
            sendto(s, ask, n, 0, (sockaddr*)&all, sizeof all);
            if (gateway) sendto(s, ask, n, 0, (sockaddr*)&one, sizeof one);
        }
        for (int k = 0; k < 24 && !found && wait_for(s, false, 1200); k++) {
            char got[1500], where[300];
            const int n = recv(s, got, sizeof got - 1, 0);
            if (n <= 0) break;
            got[n] = 0;
            const char* l = strcasestr(got, "\nlocation:");
            if (l && between(l + 10, "", "\r", where, sizeof where)) found = describe(r, where, answer);
        }
    }
    close(s);
    if (!found) { r->address = 0; free(answer); return false; }
    char text[64];
    if (command(r, "GetExternalIPAddress", "", answer) == 200 && between(answer, "<NewExternalIPAddress>", "</NewExternalIPAddress>", text, sizeof text)) {
        unsigned a, b, c, d;
        if (sscanf(text, "%u.%u.%u.%u", &a, &b, &c, &d) == 4) r->outside = a << 24 | b << 16 | c << 8 | d;
    }
    for (unsigned p = port; p < port + 4 && !r->opened; p++)
        for (int forever = 0; forever < 2 && !r->opened; forever++) {  // some take only ones without an end
            char arguments[700];
            snprintf(arguments, sizeof arguments, "<NewRemoteHost></NewRemoteHost><NewExternalPort>%u</NewExternalPort><NewProtocol>UDP</NewProtocol>"
                     "<NewInternalPort>%u</NewInternalPort><NewInternalClient>%u.%u.%u.%u</NewInternalClient><NewEnabled>1</NewEnabled>"
                     "<NewPortMappingDescription>Super Mario Sunshine</NewPortMappingDescription><NewLeaseDuration>%d</NewLeaseDuration>",
                     p, port, self >> 24, self >> 16 & 255, self >> 8 & 255, self & 255, forever ? 0 : 43200);
            const int status = command(r, "AddPortMapping", arguments, answer);
            char code[16] = "";
            between(answer, "<errorCode>", "</errorCode>", code, sizeof code);
            port_log("[online] the router was asked for port %u: %d %s\n", p, status, code);
            if (status == 200) r->opened = p;
            else if (!strcmp(code, "718")) break;  // someone else's: the next one
        }
    free(answer);
    return r->opened != 0;
}

void router_close(Router* r) {
    if (!r->opened) return;
    char* answer = (char*)malloc(ANSWER);
    char arguments[200];
    snprintf(arguments, sizeof arguments, "<NewRemoteHost></NewRemoteHost><NewExternalPort>%u</NewExternalPort><NewProtocol>UDP</NewProtocol>", r->opened);
    if (answer) port_log("[online] the router's port is given back: %d\n", command(r, "DeletePortMapping", arguments, answer));
    free(answer);
    r->opened = 0;
}

uint32_t public_address(void) {
    static const struct { const char* name; unsigned port; } servers[] = {{"stun.l.google.com", 19302}, {"stun.cloudflare.com", 3478}, {"stun.stunprotocol.org", 3478}};
    const int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return 0;
    uint32_t found = 0;
    for (const auto& server : servers) {
        hostent* h = gethostbyname(server.name);
        if (!h || !h->h_addr_list || !h->h_addr_list[0]) continue;
        uint32_t address;
        memcpy(&address, h->h_addr_list[0], 4);
        sockaddr_in to = at(ntohl(address), server.port);
        uint8_t ask[20] = {0, 1, 0, 0, 0x21, 0x12, 0xA4, 0x42, 'S', 'u', 'n', 's', 'h', 'i', 'n', 'e', 'P', 'S', '3', (uint8_t)server.port};
        for (int go = 0; go < 2 && !found; go++) {
            sendto(s, ask, sizeof ask, 0, (sockaddr*)&to, sizeof to);
            uint8_t got[512];
            if (!wait_for(s, false, 1200)) continue;
            const int n = recv(s, got, sizeof got, 0);
            if (n < 20 || got[0] != 1 || got[1] != 1 || memcmp(got + 4, ask + 4, 15)) continue;
            for (int i = 20; i + 12 <= n;) {
                const int kind = got[i] << 8 | got[i + 1], size = got[i + 2] << 8 | got[i + 3];
                const uint32_t a = (uint32_t)got[i + 8] << 24 | got[i + 9] << 16 | got[i + 10] << 8 | got[i + 11];
                if (kind == 0x20 && got[i + 5] == 1) { found = a ^ 0x2112A442; break; }
                if (kind == 1 && got[i + 5] == 1) found = a;
                i += 4 + ((size + 3) & ~3);
            }
        }
        if (found) break;
    }
    close(s);
    return found;
}
