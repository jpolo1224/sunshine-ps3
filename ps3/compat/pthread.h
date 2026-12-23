#pragma once
/* The few pthread calls libjuice makes, on lv2 threads and mutexes. A statically initialised
 * mutex (PTHREAD_MUTEX_INITIALIZER) is created on first lock. */
#include <stdint.h>
#include <stddef.h>
#include <sys/thread.h>
#include <sys/mutex.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct { /* see ps3_locks.h */
	volatile uint32_t word;
	int type;
	volatile uint32_t made, owner, depth;
	uint32_t id; /* a semaphore */
} pthread_mutex_t;
typedef struct { int type; } pthread_mutexattr_t;
typedef struct ps3_pthread *pthread_t;
typedef struct { int detached; size_t stack; } pthread_attr_t;

typedef struct { volatile uint32_t ready, waiting; uint32_t id; /* a semaphore */ } pthread_cond_t;
#define PTHREAD_COND_INITIALIZER { 0, 0, 0 }
struct timespec;
#include <sched.h>
#ifndef PTHREAD_EXPLICIT_SCHED
#define PTHREAD_EXPLICIT_SCHED 2
#endif
typedef struct { int unused; } pthread_condattr_t;

#define PTHREAD_MUTEX_NORMAL 0
#define PTHREAD_MUTEX_RECURSIVE 1
#define PTHREAD_MUTEX_ERRORCHECK PTHREAD_MUTEX_NORMAL
#define PTHREAD_CREATE_JOINABLE 0
#define PTHREAD_CREATE_DETACHED 1
#define PTHREAD_MUTEX_DEFAULT PTHREAD_MUTEX_NORMAL
#define PTHREAD_MUTEX_INITIALIZER { 0, PTHREAD_MUTEX_RECURSIVE, 0, 0, 0, 0 }
#include "ps3_lock_count.h"

int pthread_mutexattr_init(pthread_mutexattr_t *a);
int pthread_mutexattr_settype(pthread_mutexattr_t *a, int type);
int pthread_mutexattr_destroy(pthread_mutexattr_t *a);
int pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *a);
int pthread_mutex_lock(pthread_mutex_t *m);
int pthread_mutex_unlock(pthread_mutex_t *m);
int pthread_mutex_destroy(pthread_mutex_t *m);
int pthread_create(pthread_t *t, const pthread_attr_t *attr, void *(*fn)(void *), void *arg);
int pthread_join(pthread_t t, void **ret);
int pthread_detach(pthread_t t);
int pthread_cond_init(pthread_cond_t *c, const pthread_condattr_t *a);
int pthread_cond_destroy(pthread_cond_t *c);
int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m); /* with the mutex held, as for signal */
int pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *until); /* until: CLOCK_REALTIME */
pthread_t pthread_self(void); /* NULL on a thread pthread_create did not start */
int pthread_equal(pthread_t a, pthread_t b);
int pthread_cond_signal(pthread_cond_t *c);
int pthread_cond_broadcast(pthread_cond_t *c);
/* Scheduling policies do not exist on lv2: these report failure and callers use the default. */
int pthread_attr_setschedpolicy(pthread_attr_t *a, int policy);
int pthread_attr_getschedparam(const pthread_attr_t *a, struct sched_param *p);
int pthread_attr_setschedparam(pthread_attr_t *a, const struct sched_param *p);
int pthread_attr_setinheritsched(pthread_attr_t *a, int inherit);
int sched_getscheduler(pid_t pid);
int sched_get_priority_min(int policy);
int sched_get_priority_max(int policy);
void pthread_exit(void *ret) __attribute__((noreturn));
int pthread_cancel(pthread_t t); /* not possible on lv2: always fails */
int pthread_mutex_trylock(pthread_mutex_t *m);
int pthread_attr_init(pthread_attr_t *a);
int pthread_attr_destroy(pthread_attr_t *a);
int pthread_attr_setdetachstate(pthread_attr_t *a, int state);
int pthread_attr_setstack(pthread_attr_t *a, void *stack, size_t size);
int pthread_attr_setstacksize(pthread_attr_t *a, size_t size);

#ifdef __cplusplus
}
#endif
