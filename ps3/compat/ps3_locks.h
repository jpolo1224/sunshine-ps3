#pragma once
/* Mutexes and condition variables. A mutex nobody else holds is taken and given back without the system;
 * only a thread that has to wait goes to sleep, on a semaphore. `word`: 0 free, 1 held, 2 held and maybe
 * waited for. The tests give SEM_*, LOCK_SELF and LOCK_YIELD of their own. */
#ifndef LOCK_SELF
#include <sys/sem.h>
#include <sys/thread.h>
/* r13 is every thread's own storage: a different address in each */
static inline uint32_t lock_self(void) { uintptr_t p; __asm__("mr %0,13" : "=r"(p)); return (uint32_t)p; }
#define LOCK_SELF lock_self()
#define LOCK_YIELD() sysThreadYield()
static int sem_make(sys_sem_t *s) {
	sys_sem_attr_t a;
	memset(&a, 0, sizeof(a));
	a.attr_protocol = SYS_SEM_ATTR_PROTOCOL;
	a.attr_pshared = SYS_SEM_ATTR_PSHARED;
	return sysSemCreate(s, &a, 0, 0x7fffffff);
}
#define SEM_WAIT(s, usec) sysSemWait(s, usec)
#define SEM_POST(s, n) sysSemPost(s, n)
#define SEM_FREE(s) sysSemDestroy(s)
#endif

/* The semaphore is made at the first wait: 0 = not made, 1 = being made, 2 = ready */
static void sem_ready(volatile uint32_t *state, sys_sem_t *id) {
	uint32_t none = 0;
	if (__atomic_load_n(state, __ATOMIC_ACQUIRE) == 2) return;
	if (__atomic_compare_exchange_n(state, &none, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE)) {
		sem_make(id);
		__atomic_store_n(state, 2, __ATOMIC_RELEASE);
		return;
	}
	while (__atomic_load_n(state, __ATOMIC_ACQUIRE) != 2) LOCK_YIELD();
}

int pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *a) {
	memset((void *)m, 0, sizeof(*m));
	m->type = a ? a->type : PTHREAD_MUTEX_NORMAL;
	return 0;
}
int pthread_mutex_destroy(pthread_mutex_t *m) {
	if (m->made == 2) SEM_FREE(m->id);
	m->made = m->word = m->owner = m->depth = 0;
	return 0;
}

/* Who takes locks on the thread being watched, for the log */
uint32_t ps3_lock_watch, ps3_lock_count;
struct ps3_lock_caller ps3_lock_callers[64];
static void lock_note(uint32_t self, void *from) {
	if (self != ps3_lock_watch) return;
	uint32_t at = (uint32_t)(uintptr_t)from, i = (at >> 2) * 2654435761u >> 26, n = 0;
	ps3_lock_count++;
	while (ps3_lock_callers[i].from != at && ps3_lock_callers[i].from && ++n < 64) i = (i + 1) & 63;
	if (n < 64) { ps3_lock_callers[i].from = at; ps3_lock_callers[i].count++; }
}
uint32_t ps3_lock_self(void) { return LOCK_SELF; }

static int take(pthread_mutex_t *m, uint32_t self) {
	uint32_t none = 0;
	if (__atomic_load_n(&m->owner, __ATOMIC_RELAXED) == self) { m->depth++; return 1; }
	if (!__atomic_compare_exchange_n(&m->word, &none, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return 0;
	__atomic_store_n(&m->owner, self, __ATOMIC_RELAXED);
	m->depth = 1;
	return 1;
}
static void lock_slow(pthread_mutex_t *m, uint32_t self) {
	for (int i = 0; i < 100; i++) if (!__atomic_load_n(&m->word, __ATOMIC_RELAXED) && take(m, self)) return;
	sem_ready(&m->made, &m->id);
	while (__atomic_exchange_n(&m->word, 2, __ATOMIC_ACQ_REL)) /* also shows the semaphore to whoever lets go */ SEM_WAIT(m->id, 0);
	__atomic_store_n(&m->owner, self, __ATOMIC_RELAXED);
	m->depth = 1;
}
static void let_go(pthread_mutex_t *m) {
	m->depth = 0;
	__atomic_store_n(&m->owner, 0, __ATOMIC_RELAXED);
	if (__atomic_exchange_n(&m->word, 0, __ATOMIC_ACQ_REL) == 2) SEM_POST(m->id, 1);
}
int pthread_mutex_lock(pthread_mutex_t *m) {
	const uint32_t self = LOCK_SELF;
	lock_note(self, __builtin_return_address(0));
	if (!take(m, self)) lock_slow(m, self);
	return 0;
}
int pthread_mutex_trylock(pthread_mutex_t *m) { return take(m, LOCK_SELF) ? 0 : EBUSY; }
int pthread_mutex_unlock(pthread_mutex_t *m) {
	if (__atomic_load_n(&m->owner, __ATOMIC_RELAXED) != LOCK_SELF) return EPERM;
	if (m->depth > 1) { m->depth--; return 0; }
	let_go(m);
	return 0;
}

/* Condition variables: whoever signals takes a waiter off the count and posts once for it. A waiter whose
 * time runs out takes itself off, or, when it was already taken off, collects the post meant for it. */
int pthread_cond_init(pthread_cond_t *c, const pthread_condattr_t *a) { (void)a; memset((void *)c, 0, sizeof(*c)); return 0; }
int pthread_cond_destroy(pthread_cond_t *c) { if (c->ready == 2) SEM_FREE(c->id); c->ready = c->waiting = 0; return 0; }
static int waiter_off(pthread_cond_t *c) {
	uint32_t n = __atomic_load_n(&c->waiting, __ATOMIC_SEQ_CST);
	while (n) if (__atomic_compare_exchange_n(&c->waiting, &n, n - 1, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) return 1;
	return 0;
}
static int cond_wait(pthread_cond_t *c, pthread_mutex_t *m, uint64_t usec) {
	const uint32_t self = LOCK_SELF, depth = m->depth;
	int late = 0;
	sem_ready(&c->ready, &c->id);
	__atomic_fetch_add(&c->waiting, 1, __ATOMIC_SEQ_CST);
	let_go(m);
	if (SEM_WAIT(c->id, usec) != 0) {
		late = 1;
		if (!waiter_off(c)) SEM_WAIT(c->id, 0);
	}
	if (!take(m, self)) lock_slow(m, self);
	m->depth = depth;
	return late ? ETIMEDOUT : 0;
}
int pthread_cond_signal(pthread_cond_t *c) { if (waiter_off(c)) SEM_POST(c->id, 1); return 0; }
int pthread_cond_broadcast(pthread_cond_t *c) {
	const uint32_t n = __atomic_exchange_n(&c->waiting, 0, __ATOMIC_SEQ_CST);
	if (n) SEM_POST(c->id, n);
	return 0;
}
