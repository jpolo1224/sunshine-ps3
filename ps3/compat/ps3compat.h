/* Forced into every file of the PS3 build (-include). PSL1GHT has sockets, poll, select and
 * gethostbyname, but not the rest of what libjuice and CoopNet expect from a POSIX system:
 * fcntl/ioctl on sockets, getaddrinfo, getnameinfo, pthreads. Those live in ps3compat.c. */
#ifndef PS3COMPAT_H
#define PS3COMPAT_H

/* The system reads and writes a set of 1024 sockets: 32 words of 32 bits. The toolkit counts 64 to
 * a word but stores 32, so asking it for 2048 gives a set of the right size. */
#undef FD_SETSIZE
#define FD_SETSIZE 2048

/* The toolkit's 64-bit names are long, the game's are long long: C++ keeps them apart. The toolkit's
 * own declarations use these names instead, and the plain ones stay free for the game's headers. */
#define s64 ps3sdk_s64
#define u64 ps3sdk_u64
#include <ppu-types.h>
#include <sys/types.h>
#include <stdint.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netdb.h>
#include <netinet/in.h>
#include <time.h>
#include <sys/thread.h>
#include <sys/mutex.h>
#include <sys/cond.h>
#include <sys/systime.h>
#ifdef SMS_PORT_SOURCE
#undef s64
#undef u64
#endif

/* lv2 has no IPv6. The types exist so IPv6-aware code compiles; socket(AF_INET6) then fails and
 * that code falls back to IPv4, as it does on any IPv4-only host. */
#ifndef AF_INET6
#define AF_INET6 24
#endif
#ifndef PF_INET6
#define PF_INET6 AF_INET6
#endif
#ifndef INET6_ADDRSTRLEN
#define INET6_ADDRSTRLEN 46
#endif
#ifndef IPV6_V6ONLY
#define IPV6_V6ONLY 27
#endif
struct in6_addr { uint8_t s6_addr[16]; };
static const struct in6_addr in6addr_loopback __attribute__((unused)) = { { 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1 } };
#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
static const struct in6_addr in6addr_any __attribute__((unused)) = { { 0 } };
struct sockaddr_in6 {
	uint8_t sin6_len;
	sa_family_t sin6_family;
	uint16_t sin6_port;
	uint32_t sin6_flowinfo;
	struct in6_addr sin6_addr;
	uint32_t sin6_scope_id;
};
struct sockaddr_storage {
	uint8_t ss_len;
	sa_family_t ss_family;
	char __ss_pad[126];
} __attribute__((aligned(8)));

#ifndef TIMER_ABSTIME
#define TIMER_ABSTIME 4
#endif
#ifndef IN6_IS_ADDR_LOOPBACK
#define IN6_IS_ADDR_LOOPBACK(a) (!__builtin_memcmp((a), "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\1", 16))
#endif
#ifndef CLOCK_REALTIME
#define CLOCK_REALTIME 1
#endif
#ifndef CLOCK_MONOTONIC
#define CLOCK_MONOTONIC 4
#endif

/* Socket descriptors carry SOCKET_FD_MASK (0x40000000) on PS3, which would index far past an
 * fd_set. select() strips it from nfds; strip it here from the bits too. */
#define PS3_FD(fd) ((fd) & ~0x40000000)
#undef FD_SET
#undef FD_CLR
#undef FD_ISSET
#undef FD_ZERO
#define FD_SET(n, p)   ((p)->fds_bits[PS3_FD(n) >> 5] |= (1u << (PS3_FD(n) & 31)))
#define FD_CLR(n, p)   ((p)->fds_bits[PS3_FD(n) >> 5] &= ~(1u << (PS3_FD(n) & 31)))
#define FD_ISSET(n, p) ((p)->fds_bits[PS3_FD(n) >> 5] & (1u << (PS3_FD(n) & 31)))
#define FD_ZERO(p)     __builtin_memset((p), 0, sizeof(*(p)))
typedef char ps3_fd_set_is_128_bytes[sizeof(fd_set) == 128 ? 1 : -1];

#ifndef EAI_FAIL
#define EAI_AGAIN    -3
#define EAI_FAIL     -4
#define EAI_FAMILY   -6
#define EAI_MEMORY   -10
#define EAI_NONAME   -2
#define EAI_SERVICE  -8
#define EAI_SOCKTYPE -7
#endif
#ifndef AI_NUMERICSERV
#define AI_NUMERICSERV 0x0400
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#ifndef IPPROTO_IPV6
#define IPPROTO_IPV6 41
#endif

#ifdef __cplusplus
extern "C" {
#endif

int ps3_fcntl(int fd, int cmd, ...);
int pipe(int fds[2]);
int ps3_ether_addr(unsigned char out[6]); /* the console's own MAC address; 0 = ok */
int ps3_random(void *buf, size_t size); /* lv2 random bytes; 0 = ok */
int ps3_ioctl(int fd, unsigned long request, ...);
int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints, struct addrinfo **res);
void freeaddrinfo(struct addrinfo *res);
int getnameinfo(const struct sockaddr *sa, socklen_t salen, char *host, socklen_t hostlen,
                char *serv, socklen_t servlen, int flags);
const char *gai_strerror(int err);
int clock_gettime(clockid_t clk, struct timespec *ts);
int clock_nanosleep(clockid_t clk, int flags, const struct timespec *t, struct timespec *left);

#ifdef __cplusplus
}
#endif

/* libjuice's own htonll swaps the two halves even when htonl does nothing. */
#define htonll(x) ((uint64_t)(x))
#define ntohll(x) ((uint64_t)(x))

#define fcntl ps3_fcntl
#define ioctl ps3_ioctl

#endif
