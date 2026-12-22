#pragma once
/* No call stacks by this route on PS3. */
static inline int backtrace(void **f, int n) { (void)f; (void)n; return 0; }
static inline void backtrace_symbols_fd(void *const *f, int n, int fd) { (void)f; (void)n; (void)fd; }
static inline char **backtrace_symbols(void *const *f, int n) { (void)f; (void)n; return 0; }
