#pragma once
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
private:
    pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
};
}
#endif

// This toolchain's libstdc++ was built without its C99 parts, but newlib has the functions.
#include <cstdlib>
#include <cstdio>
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
inline string to_string(double v) { char s[352]; ::snprintf(s, sizeof(s), "%f", v); return s; }
inline string to_string(float v) { return to_string((double) v); }
}
