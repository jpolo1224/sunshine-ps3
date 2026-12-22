#!/usr/bin/env python3
"""patch-port.py <sms-pc-port> <out>: a copy of the PC port's platform layer, changed for PS3 (<out>/port).
Every change must match exactly once, or this stops."""
import os, re, shutil, sys
src, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
P = out + '/port'
shutil.rmtree(P, ignore_errors=True)
for d in ('platform', 'src', 'ext', 'sdk'):
    shutil.copytree(src + '/' + d, P + '/' + d, symlinks=True, ignore=shutil.ignore_patterns('.git', 'tests', 'vk'))
def edit(f, *subs):
    p = f if f.startswith('/') else P + '/' + f
    s = open(p, encoding='utf-8').read()
    for a, b, *n in subs:
        n = n[0] if n else 1
        if s.count(a) != n: sys.exit('%s: %d matches, not %d, for: %s' % (f, s.count(a), n, a[:90]))
        s = s.replace(a, b)
    open(p, 'w', encoding='utf-8').write(s)
def cut(f, start, end, new):
    p = P + '/' + f; s = open(p, encoding='utf-8').read()
    if s.count(start) != 1: sys.exit('%s: start of the cut: %s' % (f, start))
    i = s.index(start); j = s.find(end, i)
    if j < 0: sys.exit('%s: end of the cut: %s' % (f, end))
    open(p, 'w', encoding='utf-8').write(s[:i] + new + s[j:])

# Byte order: the disc's data is already the PS3's. port_be16/32 build the value from bytes, right on both.
edit('src/port_compat.h',
     ('return (u16)((v >> 8) | (v << 8)); }', 'return v; }'),
     ('return __builtin_bswap32(v); }', 'return v; }'),
     ('#include <wchar.h>\n', '#include <wchar.h>\n#include <time.h>\n#ifndef CLOCK_MONOTONIC\n#define CLOCK_REALTIME 1\n#define CLOCK_MONOTONIC 4\n#endif\n'
      '#ifdef __cplusplus\nextern "C"\n#endif\nint clock_gettime(clockid_t clk, struct timespec* ts);\n'))
edit('platform/misc/endian.cpp', ('__builtin_bswap64(m)', 'm'))
edit('platform/endian/endian_util.h',
     ('return (u16)((v >> 8) | (v << 8)); }', 'return v; }'),
     ('return __builtin_bswap32(v); }', 'return v; }'))
# Every vertex array is big-endian, the CPU's own included
p = P + '/platform/gx/src/gx_fifo.cpp'; s = open(p).read()
s, n = re.subn(r'bool isBigEndianData\(const void\* p\) \{\n', 'bool isBigEndianData(const void* p) {\n    if (p) return true;  // PS3\n', s)
if n != 1: sys.exit('gx_fifo.cpp: isBigEndianData')
open(p, 'w').write(s)
# The clock: PS3 local time comes from the system, without tm_gmtoff
edit('platform/os/os_core.cpp', ('localtime_r(&now, &lt);\n', ''), ('struct tm lt;\n', ''),
     ('(s64)now + lt.tm_gmtoff - 946684800LL', '(s64)now - 946684800LL'))
# Threads: lv2 gives every thread its own stack, already below 4 GiB
edit('platform/os/os_thread.cpp', ('#if UINTPTR_MAX > 0xFFFFFFFFu', '#if 0 /* PS3 */', 3),
     ('__builtin_ia32_pause();\n', '__builtin_ia32_pause();\n#elif defined(__PPU__)\n\t__asm__ __volatile__("or 27,27,27");\n'))
# Start-up: memory from the system wherever it is, no crash handler, no window system
cut('platform/port_runtime.cpp', "// Symbolise the backtrace's frames in the executable", '// Emulated MEM1: the game', '''void port_crash_thread_init() {}
void port_install_crash_handlers() {}

''')
cut('platform/port_runtime.cpp', '#ifndef _WIN32\n// mmap exactly at `want`', '// A PTR32 field (4-byte pointer slot', '''extern "C" void GXPC_SetMemoryWindow(void* base, uint32_t size);
static void map_mem1()
{
	u32 mb = PS3_MEM1_MB;
	if (const char* e = getenv("SMS_MEM_MB"))
		mb = (u32)atoi(e);
	port_mem1_size = mb << 20;
	port_mem1_base = (u8*)ps3_game_memory(port_mem1_size);
	if (!port_mem1_base) {
		port_log("[port] out of memory for MEM1 (%u MiB)\\n", mb);
		exit(1);
	}
	GXPC_SetMemoryWindow(port_mem1_base, port_mem1_size);
	port_log("[port] MEM1: %u MiB at %p\\n", mb, port_mem1_base);
}

''')
cut('platform/port_runtime.cpp', 'void* port_low_alloc(unsigned long size)', '// Hardware register window.', '''void* port_low_alloc(unsigned long size) { return memalign(32, size); }

''')
cut('platform/port_runtime.cpp', '// Hardware register window.', '// Window/headless switches belong', 'static void map_hw_sink() {}\n\n')
cut('platform/port_runtime.cpp', '// The 32-bit NVIDIA GLX library', '// settings.txt: one option', 'static void pick_glx_vendor() {}\n\n')
edit('platform/port_runtime.cpp',
     ('#include <sys/mman.h>\n', '#include <malloc.h>\n#include "ps3_port.h"\n'), ('#include <signal.h>\n', ''),
     ('#include <sys/wait.h>\n', ''), ('#ifdef __linux__\n#include <link.h>', '#if 0\n#include <link.h>'),
     ('#ifndef __APPLE__\n#include <ucontext.h>', '#if 0\n#include <ucontext.h>'))
# Texture decoding without the OpenGL cache around it
tx = open(P + '/platform/gx/src/gx_texture.cpp', encoding='utf-8').read()
def between(a, b):
    if tx.count(a) != 1 or tx.count(b) != 1: sys.exit('gx_texture.cpp: %r or %r' % (a, b))
    return tx[tx.index(a):tx.index(b)]
open(P + '/platform/gx/src/gx_texcodec.cpp', 'w', encoding='utf-8').write(
    '// Made from gx_texture.cpp by tools/patch-port.py\n#include <string.h>\n#include <algorithm>\n#include "gx_internal.h"\nnamespace gx {\n'
    + between('static inline uint16_t be16(', '// ------------------------------------------------------------------ cache\n')
    + between('// Memory layout (texture format) an EFB copy of', '// GX sampler state (wrap, filters') + '}\n')
# Decoded display lists are kept in main memory: 96 MB of them is more than the console has
edit('platform/gx/src/gx_fifo.cpp', ('size_t(96) << 20', 'size_t(16) << 20'))
for f in ('platform/os/crash_info.cpp', 'platform/trace/trace.cpp', 'src/port_main.cpp'): os.remove(P + '/' + f)
# The patched game sources: save data is written in the console's own order already
fm = out + '/patched/src/System/FlagManager.cpp'
s = open(fm, encoding='utf-8', errors='surrogateescape').read()
s, a = re.subn(r'tmp\[i\] = \(\(const u8\*\)p\)\[o \+ width - 1 - i\];', 'tmp[i] = ((const u8*)p)[o + i];', s)
s, b = re.subn(r'(static void port_swap_in_place\(void\* p, int size, int width\)\n\{\n)', r'\1\treturn; /* PS3 */\n', s)
if (a, b) != (1, 1): sys.exit('FlagManager.cpp: save data')
open(fm, 'w', encoding='utf-8', errors='surrogateescape').write(s)
# Numbers in the game's files are in the console's order, which is the PS3's too: the port turns them around by hand here
def game(path, *pairs):
    q = out + '/patched/' + path
    t = open(q, encoding='utf-8', errors='surrogateescape').read()
    for old, new, n in pairs:
        if t.count(old) != n: sys.exit('%s: %d matches, not %d, for %r' % (path, t.count(old), n, old))
        t = t.replace(old, new)
    open(q, 'w', encoding='utf-8', errors='surrogateescape').write(t)
game('libs/JSystem/include/JSystem/JSupport/JSUInputStream.hpp',
     ('static void swapBE(void* buf, s32 size)\n\t{\n', 'static void swapBE(void* buf, s32 size)\n\t{\n\t\treturn; /* PS3 */\n', 1))
game('src/System/ParamInst.cpp', ('i < w / 2; i++', 'i < 0; i++', 1))
game('include/Strategic/spcinterp.hpp', *[('src[sizeof(%s) - 1 - i]' % t, 'src[i]', 1) for t in ('f32', 's32', 'u32')])
left = []
# Nothing may turn bytes around that this script does not know of
for top in (out + '/patched', P + '/platform', P + '/src'):
    for d, _, names in os.walk(top):
        for n in names:
            if not n.endswith(('.c', '.cpp', '.h', '.hpp', '.inc')): continue
            q = os.path.join(d, n)
            for i, l in enumerate(open(q, encoding='utf-8', errors='surrogateescape'), 1):
                if re.search(r'__builtin_bswap|(size|width|\bw|\)) - 1 - i\]', l): left.append('%s:%d: %s' % (q[len(out) + 1:], i, l.strip()))
print('port patched for PS3; byte swaps left:', len(left)); print('\n'.join(left))

