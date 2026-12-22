/* POSIX pieces PSL1GHT lacks, for libjuice and CoopNet on PS3. See ps3compat.h. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/systime.h>
#include <lv2/thread.h>
#include <sys/cond.h>
#include "pthread.h"
#include "sys/ioctl.h"
#include "ifaddrs.h"
#include <net/netctl.h>
#include <ppu-lv2.h>

#undef fcntl
#undef ioctl

#define PS3_SOCKET_FD_MASK 0x40000000
#ifndef SO_NBIO
#define SO_NBIO 0x1100
#endif

/* Sockets: O_NONBLOCK and FIONBIO become SO_NBIO. Nothing else is asked of fcntl here. */
static int nonblocking[1024];

int ps3_fcntl(int fd, int cmd, ...) {
	va_list ap;
	va_start(ap, cmd);
	int arg = (cmd == F_SETFL) ? va_arg(ap, int) : 0;
	va_end(ap);
	if (!(fd & PS3_SOCKET_FD_MASK)) { errno = ENOSYS; return -1; }
	int idx = PS3_FD(fd) & 1023;
	if (cmd == F_GETFL) return nonblocking[idx] ? O_NONBLOCK : 0;
	if (cmd == F_SETFL) {
		int on = (arg & O_NONBLOCK) ? 1 : 0;
		if (setsockopt(fd, SOL_SOCKET, SO_NBIO, &on, sizeof(on)) < 0) return -1;
		nonblocking[idx] = on;
		return 0;
	}
	errno = EINVAL;
	return -1;
}

int ps3_ioctl(int fd, unsigned long request, ...) {
	va_list ap;
	va_start(ap, request);
	int *arg = va_arg(ap, int *);
	va_end(ap);
	if (request == FIONBIO && arg) {
		int on = *arg ? 1 : 0;
		if (setsockopt(fd, SOL_SOCKET, SO_NBIO, &on, sizeof(on)) < 0) return -1;
		nonblocking[PS3_FD(fd) & 1023] = on;
		return 0;
	}
	if (request == FIONREAD && arg) {
		/* lv2 has no byte count for a socket: report plenty, and the non-blocking recv that
		 * follows takes what is actually there. */
		*arg = 65536;
		return 0;
	}
	errno = EINVAL;
	return -1;
}

/* lv2 has no pipes. libjuice uses one to wake its poll() thread, and poll() here takes sockets
 * only, so: two UDP sockets on loopback, the write end connected to the read end. PSL1GHT's
 * read(), write() and close() all accept sockets. */
int pipe(int fds[2]) {
	struct sockaddr_in addr;
	socklen_t len = sizeof(addr);
	int saved;
	int in = socket(AF_INET, SOCK_DGRAM, 0);
	int out = socket(AF_INET, SOCK_DGRAM, 0);
	if (in < 0 || out < 0) goto fail;
	memset(&addr, 0, sizeof(addr));
	addr.sin_len = sizeof(addr);
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (bind(in, (struct sockaddr *)&addr, sizeof(addr)) < 0) goto fail;
	if (getsockname(in, (struct sockaddr *)&addr, &len) < 0) goto fail;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (connect(out, (struct sockaddr *)&addr, sizeof(addr)) < 0) goto fail;
	fds[0] = in;
	fds[1] = out;
	return 0;
fail:
	saved = errno;
	if (in >= 0) close(in);
	if (out >= 0) close(out);
	errno = saved;
	return -1;
}

/* IPv4 only: lv2 has no IPv6 sockets. */
int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints, struct addrinfo **res) {
	*res = NULL;
	if (hints && hints->ai_family != AF_UNSPEC && hints->ai_family != AF_INET) return EAI_FAMILY;
	struct in_addr addr;
	addr.s_addr = htonl(INADDR_ANY);
	if (node) {
		if (!inet_aton(node, &addr)) {
			if (hints && (hints->ai_flags & AI_NUMERICHOST)) return EAI_NONAME;
			struct hostent *he = gethostbyname(node);
			if (!he || !he->h_addr_list || !he->h_addr_list[0]) return EAI_NONAME;
			memcpy(&addr, he->h_addr_list[0], sizeof(addr));
		}
	} else if (!(hints && (hints->ai_flags & AI_PASSIVE))) {
		addr.s_addr = htonl(INADDR_LOOPBACK);
	}
	int port = 0;
	if (service) {
		char *end = NULL;
		long p = strtol(service, &end, 10);
		if (!end || *end || p < 0 || p > 65535) return EAI_SERVICE;
		port = (int)p;
	}
	struct addrinfo *ai = calloc(1, sizeof(struct addrinfo) + sizeof(struct sockaddr_in));
	if (!ai) return EAI_MEMORY;
	struct sockaddr_in *sin = (struct sockaddr_in *)(ai + 1);
	sin->sin_family = AF_INET;
	sin->sin_port = htons(port);
	sin->sin_addr = addr;
	ai->ai_family = AF_INET;
	ai->ai_socktype = hints ? hints->ai_socktype : 0;
	ai->ai_protocol = hints ? hints->ai_protocol : 0;
	ai->ai_addrlen = sizeof(struct sockaddr_in);
	ai->ai_addr = (struct sockaddr *)sin;
	*res = ai;
	return 0;
}

void freeaddrinfo(struct addrinfo *res) {
	while (res) {
		struct addrinfo *next = res->ai_next;
		free(res);
		res = next;
	}
}

int getnameinfo(const struct sockaddr *sa, socklen_t salen, char *host, socklen_t hostlen,
                char *serv, socklen_t servlen, int flags) {
	(void)flags;
	if (!sa || sa->sa_family != AF_INET || salen < (socklen_t)sizeof(struct sockaddr_in)) return EAI_FAMILY;
	const struct sockaddr_in *sin = (const struct sockaddr_in *)sa;
	if (host && hostlen) {
		if (!inet_ntop(AF_INET, &sin->sin_addr, host, hostlen)) return EAI_FAIL;
	}
	if (serv && servlen) snprintf(serv, servlen, "%u", (unsigned)ntohs(sin->sin_port));
	return 0;
}

const char *gai_strerror(int err) {
	switch (err) {
	case EAI_NONAME: return "name not found";
	case EAI_FAMILY: return "address family not supported";
	case EAI_SERVICE: return "bad service";
	case EAI_MEMORY: return "out of memory";
	default: return "address lookup failed";
	}
}

/* lv2's clock is the only one: good enough for both realtime and monotonic uses here. */
int __attribute__((weak)) clock_gettime(clockid_t clk, struct timespec *ts) {
	(void)clk;
	u64 sec = 0, nsec = 0;
	sysGetCurrentTime(&sec, &nsec);
	ts->tv_sec = (time_t)sec;
	ts->tv_nsec = (long)nsec;
	return 0;
}

int getifaddrs(struct ifaddrs **ifap) {
	union net_ctl_info info;
	struct { struct ifaddrs ifa; struct sockaddr_in addr; } *e;
	*ifap = NULL;
	memset(&info, 0, sizeof(info));
	if (netCtlGetInfo(NET_CTL_INFO_IP_ADDRESS, &info) != 0) { errno = ENETDOWN; return -1; }
	e = calloc(1, sizeof(*e));
	if (!e) { errno = ENOMEM; return -1; }
	if (!inet_aton(info.ip_address, &e->addr.sin_addr)) { free(e); errno = ENETDOWN; return -1; }
	e->addr.sin_len = sizeof(e->addr);
	e->addr.sin_family = AF_INET;
	e->ifa.ifa_name = (char *)"net0";
	e->ifa.ifa_flags = IFF_UP;
	e->ifa.ifa_addr = (struct sockaddr *)&e->addr;
	*ifap = &e->ifa;
	return 0;
}

void freeifaddrs(struct ifaddrs *ifa) { free(ifa); }

int ps3_ether_addr(unsigned char out[6]) {
	union net_ctl_info info;
	memset(&info, 0, sizeof(info));
	if (netCtlGetInfo(NET_CTL_INFO_ETHER_ADDR, &info) != 0) return -1;
	memcpy(out, &info, 6);
	return 0;
}

/* sys_ss_random_number_generator */
int ps3_random(void *buf, size_t size) {
	lv2syscall3(865, 2, (u64)buf, (u64)size);
	return (int)p1;
}

/* pthreads on lv2 */
#ifndef PS3_THREAD_STACK
#define PS3_THREAD_STACK (256 * 1024)
#endif
int pthread_mutexattr_init(pthread_mutexattr_t *a) { a->type = PTHREAD_MUTEX_NORMAL; return 0; }
int pthread_mutexattr_settype(pthread_mutexattr_t *a, int type) { a->type = type; return 0; }
int pthread_mutexattr_destroy(pthread_mutexattr_t *a) { (void)a; return 0; }

static int mutex_create(pthread_mutex_t *m) {
	sys_mutex_attr_t attr;
	sysMutexAttrInitialize(attr);
	/* Recursive always: lv2 returns EDEADLK where a plain pthread mutex would hang, and
	 * libjuice's callers never rely on that hang. */
	attr.attr_recursive = SYS_MUTEX_ATTR_RECURSIVE;
	return sysMutexCreate(&m->id, &attr);
}

int pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *a) {
	m->type = a ? a->type : PTHREAD_MUTEX_NORMAL;
	if (mutex_create(m) != 0) return EAGAIN;
	m->state = 2;
	return 0;
}

static void mutex_ready(pthread_mutex_t *m) {
	if (m->state == 2) return;
	if (__sync_bool_compare_and_swap(&m->state, 0, 1)) {
		mutex_create(m);
		__sync_synchronize();
		m->state = 2;
		return;
	}
	while (m->state != 2) sysThreadYield();
}

int pthread_mutex_lock(pthread_mutex_t *m) { mutex_ready(m); return sysMutexLock(m->id, 0) ? EINVAL : 0; }
int pthread_mutex_unlock(pthread_mutex_t *m) { return sysMutexUnlock(m->id) ? EPERM : 0; }
int pthread_mutex_destroy(pthread_mutex_t *m) {
	if (m->state == 2) sysMutexDestroy(m->id);
	m->state = 0;
	return 0;
}

int pthread_mutex_trylock(pthread_mutex_t *m) { mutex_ready(m); return sysMutexTryLock(m->id) ? EBUSY : 0; }

int pthread_attr_init(pthread_attr_t *a) { memset(a, 0, sizeof(*a)); return 0; }
int pthread_attr_destroy(pthread_attr_t *a) { (void)a; return 0; }
int pthread_attr_setdetachstate(pthread_attr_t *a, int state) { a->detached = state == PTHREAD_CREATE_DETACHED; return 0; }
int pthread_attr_setstacksize(pthread_attr_t *a, size_t size) { a->stack = size; return 0; }
/* lv2 always supplies the stack itself; only the size carries over. */
int pthread_attr_setstack(pthread_attr_t *a, void *stack, size_t size) { (void)stack; a->stack = size; return 0; }

struct ps3_pthread {
	sys_ppu_thread_t id;
	void *(*fn)(void *);
	void *arg;
	void *ret;
	volatile int left; /* one of: the thread ended, somebody detached it. The second one frees. */
	int detached;
};

static __thread struct ps3_pthread *current_thread;

static void thread_finish(struct ps3_pthread *t) {
	if (t->detached) free(t);
	else if (__sync_fetch_and_add(&t->left, 1) == 1) free(t);
	sysThreadExit(0);
}

static void thread_entry(void *p) {
	struct ps3_pthread *t = (struct ps3_pthread *)p;
	current_thread = t;
	t->ret = t->fn(t->arg);
	thread_finish(t);
}

int pthread_create(pthread_t *out, const pthread_attr_t *attr, void *(*fn)(void *), void *arg) {
	struct ps3_pthread *t = calloc(1, sizeof(*t));
	size_t stack = attr && attr->stack ? attr->stack : PS3_THREAD_STACK;
	if (!t) return EAGAIN;
	t->fn = fn;
	t->arg = arg;
	t->detached = attr && attr->detached;
	*out = t; /* before it starts: the thread may read its own handle */
	if (sysThreadCreate(&t->id, thread_entry, t, 1000, stack, t->detached ? 0 : THREAD_JOINABLE, (char *)"pthread") != 0) {
		free(t);
		return EAGAIN;
	}
	return 0;
}

int pthread_join(pthread_t t, void **ret) {
	u64 rv = 0;
	sysThreadJoin(t->id, &rv);
	if (ret) *ret = t->ret;
	free(t);
	return 0;
}

int pthread_detach(pthread_t t) {
	sysThreadDetach(t->id);
	if (__sync_fetch_and_add(&t->left, 1) == 1) free(t);
	return 0;
}

void pthread_exit(void *ret) {
	current_thread->ret = ret;
	thread_finish(current_thread);
	for (;;) ;
}

int pthread_cancel(pthread_t t) { (void)t; return ENOSYS; }

int pthread_cond_init(pthread_cond_t *c, const pthread_condattr_t *a) { (void)a; c->id = 0; c->ready = 0; return 0; }
int pthread_cond_destroy(pthread_cond_t *c) { if (c->ready) sysCondDestroy(c->id); c->ready = 0; return 0; }
static int cond_wait(pthread_cond_t *c, pthread_mutex_t *m, u64 usec) {
	if (!c->ready) {
		sys_cond_attr_t attr;
		memset(&attr, 0, sizeof(attr));
		sysCondAttrInitialize(attr);
		if (sysCondCreate(&c->id, m->id, &attr) != 0) return EAGAIN;
		c->ready = 1;
	}
	s32 r = sysCondWait(c->id, usec);
	return r == 0 ? 0 : usec ? ETIMEDOUT : EINVAL;
}
/* Not ready means nobody has ever waited, so there is nobody to wake. */
int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m) { return cond_wait(c, m, 0); }
int pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *until) {
	struct timespec now;
	clock_gettime(CLOCK_REALTIME, &now);
	int64_t usec = (int64_t)(until->tv_sec - now.tv_sec) * 1000000 + (until->tv_nsec - now.tv_nsec) / 1000;
	return cond_wait(c, m, usec > 0 ? (u64)usec : 1); /* 0 would wait for ever */
}
pthread_t pthread_self(void) { return current_thread; }
int pthread_equal(pthread_t a, pthread_t b) { return a == b; }
int clock_nanosleep(clockid_t clk, int flags, const struct timespec *t, struct timespec *left) {
	int64_t usec = (int64_t)t->tv_sec * 1000000 + t->tv_nsec / 1000;
	(void)left;
	if (flags & TIMER_ABSTIME) {
		struct timespec now;
		clock_gettime(clk, &now);
		usec -= (int64_t)now.tv_sec * 1000000 + now.tv_nsec / 1000;
	}
	if (usec > 0) sysUsleep((u64)usec);
	return 0;
}
int pthread_cond_signal(pthread_cond_t *c) { return c->ready && sysCondSignal(c->id) ? EINVAL : 0; }
int pthread_cond_broadcast(pthread_cond_t *c) { return c->ready && sysCondBroadcast(c->id) ? EINVAL : 0; }

int pthread_attr_setschedpolicy(pthread_attr_t *a, int policy) { (void)a; (void)policy; return ENOTSUP; }
int pthread_attr_getschedparam(const pthread_attr_t *a, struct sched_param *p) { (void)a; (void)p; return ENOTSUP; }
int pthread_attr_setschedparam(pthread_attr_t *a, const struct sched_param *p) { (void)a; (void)p; return ENOTSUP; }
int pthread_attr_setinheritsched(pthread_attr_t *a, int inherit) { (void)a; (void)inherit; return ENOTSUP; }
int sched_getscheduler(pid_t pid) { (void)pid; return -1; }
int sched_get_priority_min(int policy) { (void)policy; return -1; }
int sched_get_priority_max(int policy) { (void)policy; return -1; }

/* The C library reads and writes files 1 KB at a time, and each piece is a trip to the system: a texture
 * took about 170 of them. The linker sends every fopen() here (--wrap=fopen). */
FILE *__real_fopen(const char *path, const char *mode);
FILE *__wrap_fopen(const char *path, const char *mode) {
	FILE *f = __real_fopen(path, mode);
	if (f) setvbuf(f, NULL, _IOFBF, 32 * 1024);
	return f;
}
