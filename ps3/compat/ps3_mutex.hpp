#pragma once
#include "ps3compat.h" /* first: it decides what the toolkit's 64-bit names are called */
#include <stdio.h>
/* The PS3 toolchain's libstdc++ is built without gthreads, so <mutex> has no std::mutex.
 * CoopNet only needs lock() and unlock() under std::lock_guard: give it one on lv2 mutexes
 * (through the pthread stand-in). Declared before <mutex>, which then leaves the name alone. */
#include <bits/c++config.h>
#if !defined(_GLIBCXX_HAS_GTHREADS)
#include <pthread.h>
namespace std {
class mutex {
public:
    mutex() noexcept = default;
    mutex(const mutex&) = delete;
    mutex& operator=(const mutex&) = delete;
    ~mutex() { pthread_mutex_destroy(&m); }
    void lock() { pthread_mutex_lock(&m); }
    void unlock() { pthread_mutex_unlock(&m); }
    bool try_lock() { return pthread_mutex_trylock(&m) == 0; }
    pthread_mutex_t* native_handle() { return &m; }
private:
    pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
};
}

// The rest of the threading library, under names of its own: <thread> here has an empty std::thread
#include <mutex>
#include <thread>
#include <chrono>
#include <functional>
#include <tuple>
#include <sys/thread.h>
#include <sys/systime.h>
namespace std {
class ps3_thread {
public:
    using id = pthread_t;
    ps3_thread() noexcept = default;
    template <class F, class... A, class = enable_if_t<!is_same_v<decay_t<F>, ps3_thread>>>
    explicit ps3_thread(F&& f, A&&... a) {
        using Call = tuple<decay_t<F>, decay_t<A>...>;
        Call* call = new Call(std::forward<F>(f), std::forward<A>(a)...);
        if (pthread_create(&t, nullptr, [](void* p) -> void* {
                Call* c = static_cast<Call*>(p);
                std::apply([](auto& fn, auto&... args) { std::invoke(std::move(fn), std::move(args)...); }, *c);
                delete c;
                return nullptr;
            }, call) != 0) { delete call; t = nullptr; ::printf("[ps3] a thread could not be started\n"); }
    }
    ps3_thread(ps3_thread&& o) noexcept : t(o.t) { o.t = nullptr; }
    ps3_thread& operator=(ps3_thread&& o) noexcept { if (t) std::terminate(); t = o.t; o.t = nullptr; return *this; }
    ~ps3_thread() { if (t) std::terminate(); }
    bool joinable() const noexcept { return t != nullptr; }
    void join() { if (t) pthread_join(t, nullptr); t = nullptr; }
    void detach() { if (t) pthread_detach(t); t = nullptr; }
    id get_id() const noexcept { return t; }
    static unsigned hardware_concurrency() noexcept { return 2; }
private:
    pthread_t t = nullptr;
};
enum class ps3_cv_status { no_timeout, timeout };
class ps3_condition_variable {
public:
    ps3_condition_variable() noexcept = default;
    ps3_condition_variable(const ps3_condition_variable&) = delete;
    ~ps3_condition_variable() { pthread_cond_destroy(&c); }
    // lv2 signals only with the mutex held, and only once somebody has waited: a short wait covers both
    void notify_one() noexcept { pthread_cond_broadcast(&c); }
    void notify_all() noexcept { pthread_cond_broadcast(&c); }
    void wait(unique_lock<mutex>& l) { wait_usec(l, 2000); }
    template <class P> void wait(unique_lock<mutex>& l, P p) { while (!p()) wait(l); }
    template <class R, class D> ps3_cv_status wait_for(unique_lock<mutex>& l, const chrono::duration<R, D>& d) { return wait_until(l, chrono::steady_clock::now() + d); }
    template <class R, class D, class P> bool wait_for(unique_lock<mutex>& l, const chrono::duration<R, D>& d, P p) { return wait_until(l, chrono::steady_clock::now() + d, p); }
    template <class C, class D> ps3_cv_status wait_until(unique_lock<mutex>& l, const chrono::time_point<C, D>& t) {
        auto left = chrono::duration_cast<chrono::microseconds>(t - C::now()).count();
        if (left <= 0) return ps3_cv_status::timeout;
        wait_usec(l, left < 2000 ? left : 2000);
        return C::now() >= t ? ps3_cv_status::timeout : ps3_cv_status::no_timeout;
    }
    template <class C, class D, class P> bool wait_until(unique_lock<mutex>& l, const chrono::time_point<C, D>& t, P p) {
        while (!p()) if (wait_until(l, t) == ps3_cv_status::timeout) return p();
        return true;
    }
private:
    void wait_usec(unique_lock<mutex>& l, long usec) {
        struct timespec t;
        clock_gettime(CLOCK_REALTIME, &t);
        t.tv_nsec += usec * 1000;
        if (t.tv_nsec >= 1000000000) { t.tv_nsec -= 1000000000; ++t.tv_sec; }
        pthread_cond_timedwait(&c, l.mutex()->native_handle(), &t);
    }
    pthread_cond_t c = PTHREAD_COND_INITIALIZER;
};
struct ps3_once_flag { mutex m; bool done = false; };
template <class F, class... A> void ps3_call_once(ps3_once_flag& o, F&& f, A&&... a) {
    lock_guard<mutex> l(o.m);
    if (!o.done) { std::invoke(std::forward<F>(f), std::forward<A>(a)...); o.done = true; }
}
namespace this_thread {
inline void ps3_yield() noexcept { sysThreadYield(); }
template <class R, class D> void ps3_sleep_for(const chrono::duration<R, D>& d) { auto u = chrono::duration_cast<chrono::microseconds>(d).count(); if (u > 0) sysUsleep(u); }
template <class C, class D> void ps3_sleep_until(const chrono::time_point<C, D>& t) { ps3_sleep_for(t - C::now()); }
}
}
#include <condition_variable>
#define thread ps3_thread
#define condition_variable ps3_condition_variable
#define cv_status ps3_cv_status
#define once_flag ps3_once_flag
#define call_once ps3_call_once
#define yield ps3_yield
#define sleep_for ps3_sleep_for
#define sleep_until ps3_sleep_until
#endif

// This toolchain's libstdc++ was built without its C99 parts, but newlib has the functions.
#include <cstdlib>
#include <cstdio>
#include <cmath>
#include <string>
#include <stdlib.h>
#include <stdio.h>
namespace std {
using ::strtof;
using ::strtold;
using ::strtoll;
using ::strtoull;
using ::snprintf;
using ::vsnprintf;
using ::lround; using ::lroundf; using ::round; using ::roundf; using ::fmodf;
inline string to_string(double v) { char s[352]; ::snprintf(s, sizeof(s), "%f", v); return s; }
inline string to_string(float v) { return to_string((double) v); }
}
