// The crash report's pieces (platform/os/crash.h). The console writes its own report; these only log.
#include "port_platform.h"
#include "os/crash.h"
#include "os/crash_line.h"
#include <cstdio>
void port_crash_emit(PortCrashLine&) {}
bool port_crash_read(void*, uintptr_t, size_t) { return false; }
bool port_crash_module(uintptr_t, uintptr_t*, const char**) { return false; }
void port_crash_prepare_info() {}
const char* port_crash_executable() { return ""; }
void port_crash_describe_address(const char*, uintptr_t) {}
void port_crash_dump_memory(uintptr_t, uintptr_t) {}
void port_crash_describe_context() {}
void port_crash_note_file(const char* path) { port_log("[disc] %s\n", path); }
void port_crash_set_mem1(uintptr_t, size_t) {}
void port_crash_set_thread_describer(PortCrashDescriber) {}
