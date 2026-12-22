/* coopdx's direct connections use one IPv6 socket for everything, with IPv4 players as ::ffff:a.b.c.d.
 * The PS3 has only IPv4: keep those addresses in the game and turn them into IPv4 at the socket. */
#ifndef SOCKET_V4_H
#define SOCKET_V4_H

#include <string.h>
#include <errno.h>

static inline int v4_from_v6(struct sockaddr_in *out, const struct sockaddr_in6 *in) {
	static const uint8_t zero[16] = { 0 };
	const uint8_t *a = in->sin6_addr.s6_addr;
	memset(out, 0, sizeof(*out));
	out->sin_family = AF_INET;
	out->sin_port = in->sin6_port;
	if (!memcmp(a, zero, 16)) return 0; /* any address */
	if (memcmp(a, zero, 10) || a[10] != 0xff || a[11] != 0xff) return -1;
	memcpy(&out->sin_addr, a + 12, 4);
	return 0;
}

static inline void v6_from_v4(struct sockaddr_in6 *out, const struct sockaddr_in *in) {
	memset(out, 0, sizeof(*out)); /* the game compares whole addresses */
	out->sin6_family = AF_INET6;
	out->sin6_port = in->sin_port;
	out->sin6_addr.s6_addr[10] = out->sin6_addr.s6_addr[11] = 0xff;
	memcpy(&out->sin6_addr.s6_addr[12], &in->sin_addr, 4);
}

static inline int v4_bind(int s, const struct sockaddr_in6 *addr) {
	struct sockaddr_in a;
	if (v4_from_v6(&a, addr)) { errno = EADDRNOTAVAIL; return -1; }
	return bind(s, (struct sockaddr *)&a, sizeof(a));
}

static inline ssize_t v4_sendto(int s, const void *data, size_t size, const struct sockaddr_in6 *addr) {
	struct sockaddr_in a;
	if (v4_from_v6(&a, addr) || !a.sin_addr.s_addr) { errno = EADDRNOTAVAIL; return -1; }
	return sendto(s, data, size, 0, (struct sockaddr *)&a, sizeof(a));
}

static inline ssize_t v4_recvfrom(int s, void *data, size_t size, struct sockaddr_in6 *addr) {
	struct sockaddr_in a;
	socklen_t len = sizeof(a);
	memset(&a, 0, sizeof(a));
	ssize_t rc = recvfrom(s, data, size, 0, (struct sockaddr *)&a, &len);
	if (rc >= 0) v6_from_v4(addr, &a);
	return rc;
}

/* plain a.b.c.d, which the join screen and the settings file can read back */
static inline const char *v4_ntop(const struct in6_addr *addr, char *out, size_t size) {
	const uint8_t *a = addr->s6_addr;
	snprintf(out, size, "%u.%u.%u.%u", a[12], a[13], a[14], a[15]);
	return out;
}
#endif
