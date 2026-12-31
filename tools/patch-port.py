#!/usr/bin/env python3
"""patch-port.py <sms-pc-port> <out>: a copy of the PC port's platform layer, changed for PS3 (<out>/port).
Every change must match exactly once, or this stops."""
import os, re, shutil, subprocess, sys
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
# L1 sprays as a light press of R2 does, so Mario can run meanwhile. With R1 it made a save state on a PC
edit('platform/pad/pad.cpp', ('{ C_SAVESTATE, combo(9, 10) }, // L1 + R1 (LB + RB)', '{ C_RSOFT, 9 },                // L1'))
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
edit('platform/gx/src/gx_fifo.cpp', ('size_t(96) << 20', 'size_t(16) << 20'),
     ('#include "gx_internal.h"\n', '#include "gx_internal.h"\n#include "ps3_time.h"\nnamespace gx { bool listCheckDue(uint32_t last, uint32_t bytes); }\n'),
     ('g_displayFrames - e.checkedFrame < kDlRecheckFrames)', '!listCheckDue(e.checkedFrame, uint32_t(e.verts * 24 + size)))'),
     ('    uint32_t clock = writeClock();\n    bool same = hashBytes(data, size) == e.hash;\n',
      '    Timed timed(T_CHECKS);\n    gTimeChecked += size;\n    for (const DlArray& a : e.arrays) gTimeChecked += a.hi - a.lo;\n'
      '    uint32_t clock = writeClock();\n    bool same = hashBytes(data, size) == e.hash;\n'),
     ('void callDisplayList(const uint8_t* data, uint32_t size) {\n', 'void callDisplayList(const uint8_t* data, uint32_t size) {\n    Timed timed(T_LISTS);\n'))
# The commands: their bytes lie as the PS3 has its numbers, so matrices are compared and copied where they are, and the
# length of a command, asked for at its first byte, does not take a run of the whole parser
edit('platform/gx/src/gx_fifo.cpp',
     ('void writeXF(uint16_t addr, uint32_t count, const uint32_t* words) {\n', '''typedef uint32_t __attribute__((aligned(1), may_alias)) AnyU32;
static inline void writeXFat(uint16_t addr, uint32_t count, const uint8_t* bytes) {
    const AnyU32* in = reinterpret_cast<const AnyU32*>(bytes);
    if (uint32_t(addr) + count <= XF_MEM_WORDS) {
        uint32_t* const to = &g.xfMem[addr];
        uint32_t i = 0;
        while (i < count && to[i] == in[i]) i++;
        if (i == count) return;
        onStateChange();
        for (; i < count; i++) to[i] = in[i];
        markXfMem(addr, count);
        return;
    }
    while (count) {
        uint32_t w[16], n = count > 16 ? 16 : count;
        for (uint32_t i = 0; i < n; i++) w[i] = in[i];
        writeXF(addr, n, w);
        addr += n; in += n; count -= n;
    }
}
void writeXF(uint16_t addr, uint32_t count, const uint32_t* words) {
    if (uint32_t(addr) + count <= XF_MEM_WORDS) { writeXFat(addr, count, reinterpret_cast<const uint8_t*>(words)); return; }
'''),
     ('    uint32_t words[16];\n    bool be = g.arrayBigEndian[slot];\n', '    uint32_t words[16];\n    bool be = g.arrayBigEndian[slot];\n    if (be) { writeXFat(uint16_t(addr), cnt, src); return; }\n'),
     ('        } else if (op == 0x40) {\n            len = 9;\n            if (avail < len) break;\n            const uint8_t* dl', '''        } else if (op == OP_CALL) {
            len = 17;
            if (avail < len) break;
            const uint32_t fn = be32(p + 1), a = be32(p + 5), b = be32(p + 9), c = be32(p + 13);
            reinterpret_cast<DrawingFn>(uintptr_t(fn))(a, b, c);
        } else if (op == 0x40) {
            len = 9;
            if (avail < len) break;
            const uint8_t* dl'''),
     ('        else if (op == 0x40) len = 9;\n', '        else if (op == 0x40) len = 9;\n        else if (op == OP_CALL) len = 17;\n'),
     ('''            uint32_t words[64];
            uint16_t addr = uint16_t(hdr & 0xFFFF);
            for (uint32_t i = 0; i < cnt;) {
                uint32_t m = cnt - i > 64 ? 64 : cnt - i;
                for (uint32_t k = 0; k < m; k++) words[k] = be32(p + 5 + (i + k) * 4);
                writeXF(uint16_t(addr + i), m, words);
                i += m;
            }
''', '            writeXFat(uint16_t(hdr & 0xFFFF), cnt, p + 5);\n'))
# The drawing has a thread of its own: see ps3/src/gx_pipe.inc
cut('platform/gx/src/gx_fifo.cpp', '// ------------------------------------------------------------------ write-gather pipe', '// ------------------------------------------------------------------ C entry points',
    open(os.path.dirname(os.path.abspath(__file__)) + '/../ps3/src/gx_pipe.inc', encoding='utf-8').read())
edit('platform/gx/src/gx_fifo.cpp', ('#include "ps3_time.h"\nnamespace gx {', '#include "ps3_time.h"\n#include "gx_thread.h"\nnamespace gx {'),
     ('extern "C" {\n\nvoid GXPC_SetMemoryWindow', 'extern "C" {\n\nvoid GXPC_SetMemoryWindow'))
p = P + '/platform/gx/src/gx_api.cpp'; s = open(p, encoding='utf-8').read()
def swap(a, b, n=1):
    global s
    if s.count(a) != n: sys.exit('gx_api.cpp: %d matches, not %d, for: %s' % (s.count(a), n, a[:90]))
    s = s.replace(a, b)
swap('#include "sms_gx/gx_pc.h"\n', '#include "sms_gx/gx_pc.h"\n#include "gx_game.h"\nextern "C" void ps3_settings_load(void);\nextern uint32_t gPartsDue;\nvoid time_parts(uint32_t pictures);\n')
swap('    writeBP(v);\n', '    gameBP(v);\n'); swap('    writeCP(reg, v);\n', '    gameCP(reg, v);\n'); swap('    writeXF(addr, n, w);\n', '    gameXF(addr, n, w);\n')
swap('    resetState();\n', '    gameReset();\n')
swap('void GXFlush(void) { flushBatch(); }', 'void GXFlush(void) { gameFlush(); }')
swap('    apiBP(BP_PE_TOKEN_INT, 0x480000 | token);  // writes 0x48 with token\n    apiBP(BP_PE_TOKEN, token);\n',
     '    apiBP(BP_PE_TOKEN, token);\n    gGame.drawSyncToken = token;\n    if (!s_recording && drawSyncCallback) drawSyncCallback(token);\n')
swap('void GXWaitDrawDone(void) { flushBatch(); }', 'void GXWaitDrawDone(void) { gameSync(true); }')
swap('void GXDrawDone(void) {\n    flushBatch();\n', 'void GXDrawDone(void) {\n    gameSync(true);\n')
swap('void GXBeginDisplayList(void* list, u32 size) {\n    flushBatch();\n', 'void GXBeginDisplayList(void* list, u32 size) {\n')
swap('void GXCallDisplayList(void* list, u32 nbytes) {\n', 'static void drawList(uint32_t list, uint32_t n, uint32_t) { callDisplayList(reinterpret_cast<const uint8_t*>(uintptr_t(list)), n); }\nvoid GXCallDisplayList(void* list, u32 nbytes) {\n')
swap('    callDisplayList(static_cast<const uint8_t*>(list), uint32_t(nbytes));\n', '    if (g_formats) gameFormats();\n    drawingCall(drawList, uint32_t(uintptr_t(list)), uint32_t(nbytes));\n')
# a list may have changed them since: always sent, as the SDK does
swap('    if (lo != g.cpVcdLo) apiCP(CP_VCD_LO, lo);\n    if (hi != g.cpVcdHi) apiCP(CP_VCD_HI, hi);\n',
     '    if (s_recording) { apiCP(CP_VCD_LO, lo); apiCP(CP_VCD_HI, hi); return; }\n    g.cpVcdLo = lo; g.cpVcdHi = hi;\n    g_formats |= 0x100;\n')
swap(''.join('    if (%s != g.cpVat%s[fmt]) apiCP(uint8_t(CP_VAT_%s + fmt), %s);\n' % (c, c, c, c) for c in 'ABC'),
     '    if (s_recording) { ' + ' '.join('apiCP(uint8_t(CP_VAT_%s + fmt), %s);' % (c, c) for c in 'ABC') + ' return; }\n' +
     '    g.cpVatA[fmt] = A; g.cpVatB[fmt] = B; g.cpVatC[fmt] = C;\n    g_formats |= 1u << fmt;\n')
swap('void GXBegin(GXPrimitive type, GXVtxFmt fmt, u16 nverts) {\n', 'void GXBegin(GXPrimitive type, GXVtxFmt fmt, u16 nverts) {\n    if (g_formats && !s_recording) gameFormats();\n')
swap('void GXBeginDisplayList(void* list, u32 size) {\n', 'void GXBeginDisplayList(void* list, u32 size) {\n    if (g_formats) gameFormats();\n')
swap('    memcpy(w, f, n * 4);\n    apiXF(addr, n, w);\n', '    apiXF(addr, n, reinterpret_cast<const uint32_t*>(f));\n')
swap('static void apiXFf(uint16_t addr, uint32_t n, const float* f) {\n    uint32_t w[16];\n', 'static void apiXFf(uint16_t addr, uint32_t n, const float* f) {\n')
swap('void GXSetArray(GXAttr attr, const void* base, u8 stride) {\n', '''static void setArray(uint32_t slot, uint32_t base, uint32_t stride) {
    const uint8_t* const b = reinterpret_cast<const uint8_t*>(uintptr_t(base));
    if (g.arrayBase[slot] == b && g.arrayStride[slot] == stride && g.arrayBigEndian[slot]) return;
    g.arrayBase[slot] = b;
    g.arrayStride[slot] = stride;
    g.arrayBigEndian[slot] = true;
    g_arrayGen++;
}
void GXSetArray(GXAttr attr, const void* base, u8 stride) {
''')
swap('''    g.arrayBase[slot] = static_cast<const uint8_t*>(base);
    g.arrayStride[slot] = stride;
    g.arrayBigEndian[slot] = g_defaultArrayBE || isBigEndianData(base);
    g_arrayGen++;
''', '    drawingCall(setArray, uint32_t(slot), uint32_t(uintptr_t(base)), stride);\n')
swap('static void doCopy(', 'static void setCopyDest(uint32_t to, uint32_t, uint32_t) { g.copyDest = reinterpret_cast<void*>(uintptr_t(to)); }\nstatic void doCopy(')
swap('    if (!s_recording) g.copyDest = dest;', '    if (!s_recording) drawingCall(setCopyDest, uint32_t(uintptr_t(dest)));')
swap('void GXCopyDisp(void* dest, GXBool clear) { doCopy(dest, clear, true); }', '''void GXCopyDisp(void* dest, GXBool clear) {
    doCopy(dest, clear, true);
    if (gamePicture() == 3) { gameSync(); ps3_settings_load(); }
    if (gPartsDue) { time_parts(gPartsDue); gPartsDue = 0; }
}''')
swap('void GXLoadTexObjPreLoaded(', 'static void setImage(uint32_t map, uint32_t image, uint32_t) { g.texImage[map] = reinterpret_cast<const uint8_t*>(uintptr_t(image)); }\nvoid GXLoadTexObjPreLoaded(')
swap('g.texImage[map] = static_cast<const uint8_t*>(static_cast<const void*>(t->image));', 'drawingCall(setImage, uint32_t(map), uint32_t(uintptr_t(static_cast<const void*>(t->image))));')
swap('void GXLoadTlut(', '''static void loadTlut(uint32_t off, uint32_t from, uint32_t bytes) {
    onStateChange();
    memcpy(g.tlutMem + off, reinterpret_cast<const void*>(uintptr_t(from)), bytes);
}
void GXLoadTlut(''')
swap('    onStateChange();\n    if (t->data) memcpy(g.tlutMem + off, t->data, bytes);\n', '    if (t->data) drawingCall(loadTlut, off, uint32_t(uintptr_t(static_cast<const void*>(t->data))), bytes);\n')
swap('void GXInvalidateTexRegion(GXTexRegion*) { textureInvalidateAll(); }\nvoid GXInvalidateTexAll(void) {\n    flushBatch();\n    textureInvalidateAll();\n}',
     'static void invalidateTextures(uint32_t, uint32_t, uint32_t) { flushBatch(); textureInvalidateAll(); }\nvoid GXInvalidateTexRegion(GXTexRegion*) { drawingCall(invalidateTextures); }\nvoid GXInvalidateTexAll(void) { drawingCall(invalidateTextures); }')
swap('void GXSetTexCoordScaleManually(', 'static void setManual(uint32_t coord, uint32_t on, uint32_t) { if (g.tcManual[coord] == (on != 0)) return; onStateChange(); g.tcManual[coord] = on != 0; }\nvoid GXSetTexCoordScaleManually(')
swap('    g.tcManual[coord] = enable != 0;\n    if (enable) {', '    drawingCall(setManual, coord, enable != 0);\n    if (enable) {')
# A count is an older picture's anyway (gx_rsx.cpp): the game takes the last answer there is instead of waiting for the
# drawing, unless none is recent, as when a level loads
swap('void GXReadPixMetric(', """extern "C" int port_count_believe;
static struct Counted { volatile uint32_t count, picture; } s_counted[64];
static uint32_t s_countPicture, s_countOrder;
static void countNow(uint32_t order, uint32_t picture, uint32_t) {
    s_counted[order].count = pixMetricRead();
    std::atomic_thread_fence(std::memory_order_release);
    s_counted[order].picture = picture;
}
static uint32_t gameCount() {
    const uint32_t picture = g_pictures + 1;
    if (s_countPicture != picture) { s_countPicture = picture; s_countOrder = 0; }
    const uint32_t order = s_countOrder < 63 ? s_countOrder++ : 63, last = s_counted[order].picture;
    const bool recent = last && picture - last <= 3 && !port_count_believe && order < 63;
    std::atomic_thread_fence(std::memory_order_acquire);
    const uint32_t count = s_counted[order].count;
    drawingCall(countNow, order, picture);
    if (recent) return count;
    gameSync();
    return s_counted[order].count;
}
void GXReadPixMetric(""")
swap('    u32 n = pixMetricRead();', '    u32 n = gameCount();')
swap('#include "gx_game.h"\n', '#include "gx_game.h"\n#include <atomic>\n#include <cstddef>\n')
edit('ext/achievements/host/ach_store.cpp', ('extern "C" int sms_ach_store_on(void)\n{\n', 'extern "C" int sms_ach_store_on(void)\n{\n\tif (s_on >= 0)\n\t\treturn s_on; // asked hundreds of times a picture\n'))
swap('void GXClearPixMetric(void) { pixMetricClear(); }', 'static void clearMetric(uint32_t, uint32_t, uint32_t) { pixMetricClear(); }\nvoid GXClearPixMetric(void) { drawingCall(clearMetric); }')
p2 = P + '/platform/gx/include/sms_gx/gx_pc.h'; h = open(p2, encoding='utf-8').read()
a = 'extern uint8_t* GXPC_PipeBuf;\nextern uint32_t GXPC_PipeLen, GXPC_PipeFast;\n'
if h.count(a) != 1: sys.exit('gx_pc.h: the pipe is not as expected')
h = h.replace(a, """extern struct GXPC_PipeState { uint8_t* buf; uint32_t len, fast, most; } GXPC_Pipe;  /* most: a command may start below it */
#define GXPC_PipeBuf GXPC_Pipe.buf
#define GXPC_PipeLen GXPC_Pipe.len
#define GXPC_PipeFast GXPC_Pipe.fast
""")
# A float goes from its register straight to the stream: by way of a whole number the Cell waits some fifty cycles.
# Only where its place is a multiple of four: anywhere else a PS3 stops the program (an emulator does not), so after
# positions of two bytes or colours of three it goes as a whole number
a = """static inline void GXPC_PutF32(float v) {
    union { float f; uint32_t u; } b;
    b.f = v;
    GXPC_Put32(b.u);
}
"""
if h.count(a) != 1: sys.exit('gx_pc.h: the float writer is not as expected')
h = h.replace(a, """typedef float __attribute__((may_alias)) GXPC_Float;
static inline void GXPC_PutF32(float v) {
    const uint32_t n = GXPC_PipeLen;
    if (n + 4 <= GXPC_PipeFast && !(n & 3)) { *(GXPC_Float*)(GXPC_PipeBuf + n) = v; GXPC_PipeLen = n + 4; }
    else GXPC_WriteF32(v);
}
static inline void GXPC_Put2F32(float x, float y) {
    const uint32_t n = GXPC_PipeLen;
    if (n + 8 <= GXPC_PipeFast && !(n & 3)) {
        GXPC_Float* const p = (GXPC_Float*)(GXPC_PipeBuf + n);
        p[0] = x; p[1] = y;
        GXPC_PipeLen = n + 8;
    } else { GXPC_PutF32(x); GXPC_PutF32(y); }
}
static inline void GXPC_Put3F32(float x, float y, float z) {
    const uint32_t n = GXPC_PipeLen;
    if (n + 12 <= GXPC_PipeFast && !(n & 3)) {
        GXPC_Float* const p = (GXPC_Float*)(GXPC_PipeBuf + n);
        p[0] = x; p[1] = y; p[2] = z;
        GXPC_PipeLen = n + 12;
    } else { GXPC_PutF32(x); GXPC_PutF32(y); GXPC_PutF32(z); }
}
""")
open(p2, 'w', encoding='utf-8').write(h)
edit('platform/gx/src/gx_fifo.cpp', ("""        uint8_t op = p[0];
        uint32_t avail = uint32_t(end - p);
        uint32_t len;
""", """        uint32_t avail = uint32_t(end - p);
        if (!(uintptr_t(p) & 7) && avail >= 8 && !s_dlRec) {  // as gx_game.h writes them
            const uint32_t head = reinterpret_cast<const uint32_t*>(p)[0], v = reinterpret_cast<const uint32_t*>(p)[1];
            if (head == 0x61) { writeBP(v); p += 8; continue; }
            if (head >> 8 == 0x08) { writeCP(uint8_t(head), v); p += 8; continue; }
            if (head == 0x10 && avail >= 12 + (v >> 16) * 4) { writeXFat(uint16_t(v), (v >> 16) + 1, p + 8); p += 12 + (v >> 16) * 4; continue; }
            if (head == OP_CALL && avail >= 24) {
                const uint32_t* const w = reinterpret_cast<const uint32_t*>(p);
                const uint32_t a = w[2], b = w[3], c = w[4];
                reinterpret_cast<DrawingFn>(uintptr_t(v))(a, b, c);
                p += 24;
                continue;
            }
        }
        if (!(uintptr_t(p) & 3) && avail >= 4 && !*reinterpret_cast<const uint32_t*>(p)) { p += 4; continue; }
        uint8_t op = p[0];
        uint32_t len;
"""))
# every other look at the settings is at the game's own
DRAWING = ('static void setArray(', 'static void setCopyDest(', 'static void setImage(', 'static void loadTlut(', 'static void setManual(')
done, inside = [], False
for line in s.split('\n'):
    if line.startswith(DRAWING): inside = not line.endswith('}'); done.append(line); continue
    if inside: inside = line != '}'; done.append(line); continue
    done.append(re.sub(r'(?<![\w.>])g\.(?=[a-z])', 'gGame.', line))
s = '\n'.join(done)
if re.search(r'\bflushBatch\(\);', re.sub(r'static void invalidateTextures.*', '', s)): sys.exit('gx_api.cpp: a flushBatch is left')
s += open(os.path.dirname(os.path.abspath(__file__)) + '/../ps3/src/gx_again.inc', encoding='utf-8').read()
open(p, 'w', encoding='utf-8').write(s)
# A waiting thread shares its processor with the one it waits for: it asks for the least of it
edit('platform/os/os_thread.cpp', ('"or 27,27,27"', '"or 31,31,31"'),
     ('	const u64 until = spin_clock_ns() + kSpinNs;\n', '''	struct Low {
		Low() { __asm__ __volatile__("or 1,1,1"); }
		~Low() { __asm__ __volatile__("or 2,2,2"); }
	} low;
	const u64 until = spin_clock_ns() + kSpinNs;
'''))
edit('platform/os/os_thread.cpp', ('void idle_wait()\n{\n', 'void idle_wait()\n{\n\tTimed timed(T_IDLE);\n'),
     ('void deliver_irqs()\n{\n', 'void deliver_irqs()\n{\n\tTimed timed(T_EVENTS);\n'))
edit('platform/dvd/dvd.cpp', ('s32 do_read(DVDFileInfo* fi, void* addr, s32 length, s32 offset)\n{\n', 's32 do_read(DVDFileInfo* fi, void* addr, s32 length, s32 offset)\n{\n\tTimed timed(T_DISC);\n'))
# A language's levels are the disc's with its text put in, made in memory. In one block, without copies, and only the one
# before is kept: four of them, and what making the next took, left a PS3 with little. Without room it is the disc's.
edit('platform/dvd/dvd.cpp',
     ('bool read_host(const std::string& path, std::vector<u8>& out)\n', '''// yaz0_store in place, from the end: a byte goes in front of every eight
void yaz0_store_here(std::vector<u8>& a)
{
	const size_t n = a.size(), groups = (n + 7) / 8;
	a.resize(16 + n + groups);
	for (size_t i = groups; i-- > 0;) {
		memmove(&a[17 + i * 9], &a[i * 8], std::min<size_t>(8, n - i * 8));
		a[16 + i * 9] = 0xFF;
	}
	memset(a.data(), 0, 16);
	memcpy(a.data(), "Yaz0", 4);
	put32(&a[4], (u32)n);
}
void drop_oldest_patched()
{
	const u32 old = g_patched_recent.front();
	g_patched_recent.pop_front();
	ArchivePatch& q   = g_patches[old];
	g_fst[old].mem    = q.orig_mem;
	g_fst[old].length = q.orig_len;
	std::vector<u8>().swap(q.built);
}

bool read_host(const std::string& path, std::vector<u8>& out)
'''),
     ('	std::vector<u8> src(p.orig_len), raw;\n', '''	while (g_patched_recent.size() > 1) // the oldest goes back to being made on its next open
		drop_oldest_patched();
	size_t added = 64;
	for (const auto& f : p.files) {
		struct stat st;
		if (!stat(f.second.c_str(), &st))
			added += (size_t)st.st_size + 32;
	}
	const auto room = [&](size_t bytes) {
		void* t       = ps3_pages(bytes);
		const bool ok = t != nullptr;
		if (ok)
			ps3_pages_free(t);
		if (!ok)
			port_log("[dvd] %s: no room for its %u KB, the disc's is used; %u KB free\\n", d.name.c_str(), (unsigned)(bytes >> 10), ps3_free_kb());
		return ok;
	};
	if (!room(p.orig_len))
		return;
	std::vector<u8> src(p.orig_len), raw;
'''),
     ('	if (packed ? !yaz0_decode(src, raw) : (raw.swap(src), false))\n		return;\n', '''	const size_t whole = (packed ? be32(&src[4]) : src.size()) + added;
	if (!room(whole + whole / 8 + 32))
		return;
	raw.reserve(whole + whole / 8 + 32);
	if (packed ? !yaz0_decode(src, raw) : (raw.assign(src.begin(), src.end()), false))
		return;
	std::vector<u8>().swap(src);
'''),
     ('	p.built  = packed ? yaz0_store(raw) : std::move(raw);\n', '	if (packed)\n		yaz0_store_here(raw);\n	p.built  = std::move(raw);\n'),
     ('''	while (g_patched_recent.size() > 4) { // the oldest goes back to being made on its next open
		u32 old = g_patched_recent.front();
		g_patched_recent.pop_front();
		ArchivePatch& q  = g_patches[old];
		g_fst[old].mem    = q.orig_mem;
		g_fst[old].length = q.orig_len;
		std::vector<u8>().swap(q.built);
	}
''', '''	size_t kept = 0;
	for (u32 e : g_patched_recent)
		kept += g_patches[e].built.capacity();
	port_log("[dvd] %s in another language, %u KB; %u kept, %u KB in all, %u KB free\\n", d.name.c_str(), (unsigned)(p.built.size() >> 10), (unsigned)g_patched_recent.size(), (unsigned)(kept >> 10), ps3_free_kb());
'''),
     ('#include <mutex>\n', '''#include <mutex>
#include <new>
#include "ps3_port.h"
// Files of many MB are not taken from the heap (ps3_pages)
template <class T> struct Pages {
	typedef T value_type;
	enum { BIG = 256 << 10 };
	Pages() {}
	template <class U> Pages(const Pages<U>&) {}
	T* allocate(size_t n)
	{
		void* p = n * sizeof(T) >= BIG ? ps3_pages(n * sizeof(T)) : malloc(n * sizeof(T));
		if (!p)
			throw std::bad_alloc();
		return static_cast<T*>(p);
	}
	void deallocate(T* p, size_t n)
	{
		if (n * sizeof(T) >= BIG)
			ps3_pages_free(p);
		else
			free(p);
	}
	bool operator==(const Pages&) const { return true; }
	bool operator!=(const Pages&) const { return false; }
};
typedef std::vector<unsigned char, Pages<unsigned char>> Bytes;
'''))
p = P + '/platform/dvd/dvd.cpp'; s = open(p, encoding='utf-8').read()
s = s.replace('std::vector<u8>', 'Bytes')
for a in ('u32 offset, Bytes& data);', '\tBytes data;\n\t'):  # these go to the sound
    if s.count(a) < 1: sys.exit('dvd.cpp: ' + a)
i = s.index('void port_dtk_prepare('); s = s[:i] + s[i:].replace('Bytes', 'std::vector<u8>')
open(p, 'w', encoding='utf-8').write(s)
# The game's clock keeps step with the screen
edit('platform/vi/vi.cpp', ('\t\tt.tv_nsec += period_ns / (speed > 0 ? speed : 1);\n',
     '\t\tt.tv_nsec += period_ns / (speed > 0 ? speed : 1);\n\t\tif (speed <= 1)\n\t\t\tt.tv_nsec += ps3_refresh_nudge((int64_t)t.tv_sec * 1000000000 + t.tv_nsec, period_ns);\n'))
for f in ('platform/os/os_thread.cpp', 'platform/dvd/dvd.cpp', 'platform/vi/vi.cpp'):
    p = P + '/' + f; s = open(p, encoding='utf-8').read()
    open(p, 'w', encoding='utf-8').write('#include "ps3_time.h"\n' + s)
for f in ('platform/os/crash_info.cpp', 'platform/trace/trace.cpp', 'src/port_main.cpp'): os.remove(P + '/' + f)
# The settings menu: what a PS3 has no use for is left out, what is about keyboards and windows is said its way, and what
# is chosen is kept in menu.txt
edit('platform/gx/src/gx_settings.cpp',
     ('const float kScales[] = {1, 2, 3, 4};', 'const float kScales[] = {1, 1.5f};'),
     ('if (v == 1.0f) snprintf(out, n, "Native");', 'if (v == 1.0f) snprintf(out, n, "Native");\n    else if (v == 1.5f) snprintf(out, n, "HD");'),
     ('{"Keep", "Stretch", "Whole Multiples"}', '{"Keep", "Stretch"}'),
     ('{"Bilinear", "Sharp", "Nearest", "FSR 1", "NIS"}', '{"Smooth", "Sharp"}'),
     ('kFilterCodes[] = {0, 2, 1, 3, 4}', 'kFilterCodes[] = {0, 2}'),
     ('    BRIGHTNESS,\n', '    BRIGHTNESS,\n    CONTRAST,\n    SATURATION,\n'),
     ('    listNames(COLOR_SPACE, {', """    static const float kContrast[] = {0.5f, 0.6f, 0.7f, 0.8f, 0.9f, 1.0f, 1.1f, 1.2f, 1.3f, 1.4f, 1.5f};
    static const float kSaturation[] = {0, 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f, 0.9f, 1.0f, 1.1f, 1.2f, 1.3f, 1.4f, 1.5f, 1.6f, 1.7f, 1.8f, 1.9f, 2.0f};
    const auto percent = [](float v, char* out, size_t n) { snprintf(out, n, "%d", int(v * 100.0f + 0.5f)); };
    list(CONTRAST, kContrast, post.contrast, 0.0f, percent);
    list(SATURATION, kSaturation, post.saturation, 0.0f, percent);
    listNames(COLOR_SPACE, {"""),
     ('    case BRIGHTNESS: return nearest(c, post.gamma);\n', '    case BRIGHTNESS: return nearest(c, post.gamma);\n    case CONTRAST: return nearest(c, post.contrast);\n    case SATURATION: return nearest(c, post.saturation);\n'),
     ('        case BRIGHTNESS: post.gamma = v; break;\n', '        case BRIGHTNESS: post.gamma = v; break;\n        case CONTRAST: post.contrast = v; break;\n        case SATURATION: post.saturation = v; break;\n'),
     ('        row<COLOR_SPACE>("colorSpace"', """        row<CONTRAST>("contrast", PORT_SETTINGS_PAGE_DISPLAY, 71, "Contrast",
                      "How far apart light and dark are. 100 is as the game draws it."),
        row<SATURATION>("saturation", PORT_SETTINGS_PAGE_DISPLAY, 72, "Saturation",
                        "How strong the colours are. 100 is as the game draws it, 0 is black and white."),
        row<COLOR_SPACE>("colorSpace\""""))
edit('platform/gx/src/gx_internal.h', ('    float gamma = 1.0f;\n', '    float gamma = 1.0f;\n    float contrast = 1.0f, saturation = 1.0f;\n'))
edit('platform/gx/src/gx_settings_extra.cpp', ('numbers({1.0f, 1.2f, 4.0f / 3.0f, 1.75f}', 'numbers({1.0f, 4.0f / 3.0f}'))
edit('src/port_include/port_settings.h', ('\tPORT_SETTINGS_PAGE_HUD,\n', '\tPORT_SETTINGS_PAGE_HUD,\n\tPORT_SETTINGS_PAGE_ONLINE,\n'),
     ('// The menu\'s view (', 'const PortSetting* ps3_online_settings(int* count);\nconst PortSetting* ps3_language_settings(int* count);\nconst PortSetting* ps3_button_settings(int* count);\n// The menu\'s view ('))
edit('platform/port_runtime.cpp', ('extern "C" void port_log(const char* fmt, ...)\n{\n\tva_list ap;\n\tva_start(ap, fmt);\n\tstd::vfprintf(stderr, fmt, ap);\n\tva_end(ap);\n\tstd::fflush(stderr);\n',
     'extern "C" FILE* ps3_log;\nextern "C" void port_log(const char* fmt, ...)\n{\n\tFILE* const to = ps3_log ? ps3_log : stderr;\n\tva_list ap;\n\tva_start(ap, fmt);\n\tstd::vfprintf(to, fmt, ap);\n\tva_end(ap);\n\tstd::fflush(to);\n'))
edit('platform/misc/language.cpp', ('{ "mods/languages/", "../../mods/languages/" }', '{ "/dev_hdd0/game/SMSPS3001/USRDIR/languages/" }'))
edit('platform/misc/port_settings.cpp',
     ('"Controls", "HUD"}', '"Controls", "HUD", "Online"}'),
     ('    t = port_character_settings(&n);\n', '    t = ps3_online_settings(&n);\n    add(t, n);\n    t = ps3_language_settings(&n);\n    add(t, n);\n    t = ps3_button_settings(&n);\n    add(t, n);\n    t = port_character_settings(&n);\n'),
     ('void build() {\n', '''const PortSetting* onPs3(const PortSetting* s) {
    static const char* const kHidden[] = {
        "graphicsPreset", "sharpen", "fsrMode", "fullscreen", "fullscreenMode",
        "exclusiveResolution", "display", "colorSpace", "gameGamma", "displayGamma", "vsync", "overlay", "mouseCamera", "rawMouse",
        "closeCameraMouse", "mouseSensitivity", "fluddTrigger", "softTrigger", "preciseTimer", "specialShines", "promptPad",
        "textureLoading", "shaderWarmup"};
    static const struct { const char *id, *name, *hint; } kSaid[] = {
        {"resolution", nullptr, "HD draws a sharper picture. Native is the GameCube's own."},
        {"msaa", nullptr, "Smooths the edges of shapes. 4x is smoother, 2x is lighter."},
        {"fxaa", nullptr, "Smooths every jagged edge, fences too, and softens the picture a little."},
        {"anisotropic", "Texture Filtering", "Keeps textures sharp at a slant, such as the ground ahead of Mario."},
        {"textures", nullptr, "Sharper pictures, from the pack in the textures folder. They need graphics memory."},
        {"presentFilter", "Upscaler", "How the picture is enlarged to the screen. Sharp keeps its pixels crisp."},
        {"aspect", nullptr, "Keep the picture's shape, or stretch it over the whole screen."},
        {"frameRate", nullptr, "60 is smoother. Takes effect when you enter the next area."},
        {"widescreen", nullptr, "16 by 9 shows more to the sides. Takes effect when you enter the next area."},
        {"invertCameraX", nullptr, "Flips the right stick left and right."},
        {"invertCameraY", nullptr, "Flips the right stick up and down."},
        {"cstickOrbit", "Right Stick Tilts Camera", "Up and down tilts the camera. Hold the stick in to zoom."},
        {"cameraSpeed", nullptr, "How fast the right stick turns the camera. 100 is the original speed."},
        {"mpCollision", "Players Collide", "Players bump into each other and bounce off heads."},
        {"rumbleStrength", nullptr, "50 is the console's rumble, more runs it more often."}};
    if (!s->id) return s;
    for (const char* id : kHidden) if (!strcmp(id, s->id)) return nullptr;
    for (const auto& said : kSaid) {
        if (strcmp(said.id, s->id)) continue;
        PortSetting* own = new PortSetting(*s);
        if (said.name) own->name = said.name;
        if (!strcmp(s->id, "mpCollision")) own->page = PORT_SETTINGS_PAGE_ONLINE;
        own->hint = said.hint;
        return own;
    }
    return s;
}

void build() {
'''),
     ('for (int i = 0; i < count; i++) s_all.push_back(&table[i]);', 'for (int i = 0; i < count; i++)\n            if (const PortSetting* s = onPs3(&table[i])) s_all.push_back(s);'),
     ('    s_all.push_back(&kPreset);\n', ''),
     ('    record(s, value, text.c_str());\n    save();', '    keep(s->id, text);'),
     ('}  // namespace\n\nextern "C" {\n', '''void keep(const char* id, const std::string& text) {
    if (!id) return;
    auto it = std::find_if(s_saved.begin(), s_saved.end(), [&](const std::pair<std::string, std::string>& p) { return p.first == id; });
    if (it == s_saved.end()) s_saved.emplace_back(id, text);
    else it->second = text;
    const char* path = getenv("SMS_SETTINGS_SAVE");
    if (!path) return;
    std::string all;
    for (const auto& p : s_saved) all += p.first + "=" + p.second + "\\n";
    const std::string temporary = std::string(path) + ".tmp";
    FILE* f = openFile(temporary);
    bool ok = f && fwrite(all.data(), 1, all.size(), f) == all.size();
    if (f) ok = fclose(f) == 0 && ok;
    if (!(ok && replaceFile(temporary, path))) port_log("[settings] could not be saved\\n");
}

}  // namespace

extern "C" {

// What was chosen the last time, once the game is running
void ps3_settings_load(void) {
    build();
    const char* path = getenv("SMS_SETTINGS_SAVE");
    FILE* f = path ? fopen(path, "rb") : nullptr;
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\\r\\n")] = 0;
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        s_saved.emplace_back(line, eq + 1);
    }
    fclose(f);
    for (const PortSetting* s : s_all) {  // in the menu's order: some are only there because of another
        if (!s->id) continue;
        for (const auto& p : s_saved) {
            if (p.first != s->id || (s->available && !s->available())) continue;
            const int v = valueNamed(s, p.second.c_str());
            if (v >= 0 && v != s->get()) port_log("[settings] %s: %s%s\\n", s->id, p.second.c_str(), s->set(v) ? "" : " (refused)");
        }
    }
}
'''))
# The opening circle softens a patch in the middle of the screen by copying it and drawing it back. It is copied without
# being cleared, so a frame whose drawing is left out (an emulator still compiling the program) keeps its picture, and
# the coordinates are set here instead of being what was drawn before left.
edit(out + '/patched/src/GC2D/hx_wiper.c',
     ('\tHx_GetFrBuffer(fbuf, x, y, 0x30, 0x30);\n', '''\tGXSetTexCopySrc(x, y, 0x30, 0x30);
\tGXSetTexCopyDst(0x30, 0x30, GX_TF_RGB565, GX_FALSE);
\tGXCopyTex(fbuf, GX_FALSE);
\tGXPixModeSync();
\tGXSetTexCoordGen2(GX_TEXCOORD0, GX_TG_MTX2x4, GX_TG_TEX0, GX_IDENTITY, GX_FALSE, GX_PTIDENTITY);
'''))
# Save states need a keyboard: the pause menu does not speak of them
# A setting that waits for the next area says so when it is changed
edit('src/settings_menu.cpp',
     ('\t\tsound(MSD_SE_SY_DECIDE);\n\t} else {\n\t\tsnprintf(sNote, sizeof sNote, "This computer cannot do that");',
      '\t\tif (option->deferred)\n\t\t\tsnprintf(sNote, sizeof sNote, "Saved. You will see this when you enter the next area.");\n'
      '\t\tsound(MSD_SE_SY_DECIDE);\n\t} else {\n\t\tsnprintf(sNote, sizeof sNote, "There is not enough memory for that right now");'))
# An area is shown once its HD textures are there: the game's loop goes on meanwhile, as it does while the area loads
edit(out + '/patched/src/System/MarDirectorDirect.cpp',
     ('extern "C" void GXPC_PrepareStage(int stage) __attribute__((weak));', 'extern "C" int GXPC_StageReady(void);\nstatic bool sStageWaits;'),
     ('\t\tif (GXPC_PrepareStage)\n\t\t\tGXPC_PrepareStage(gpApplication.mCurrArea.getStage());\n', '\t\tsStageWaits = true;\n'),
     ('\t\tunk260 = true;\n\t}\n', '\t\tunk260 = true;\n\t}\n\tif (sStageWaits) {\n\t\tif (!GXPC_StageReady())\n\t\t\treturn 0;\n\t\tsStageWaits = false;\n\t}\n'))
edit(out + '/patched/src/GC2D/PauseMenu2.cpp', ('if (!hint.count || !alpha)', 'if (true) /* PS3 */'))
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
exec(open(os.path.dirname(os.path.abspath(__file__)) + '/patch-online.py', encoding='utf-8').read())
left = []
# Nothing may turn bytes around that this script does not know of
for top in (out + '/patched', P + '/platform', P + '/src', P + '/ext'):
    for d, _, names in os.walk(top):
        for n in names:
            if not n.endswith(('.c', '.cpp', '.h', '.hpp', '.inc')): continue
            q = os.path.join(d, n)
            for i, l in enumerate(open(q, encoding='utf-8', errors='surrogateescape'), 1):
                if re.search(r'__builtin_bswap|(size|width|\bw|\)) - 1 - i\]', l): left.append('%s:%d: %s' % (q[len(out) + 1:], i, l.strip()))
print('port patched for PS3; byte swaps left:', len(left)); print('\n'.join(left))

# The value stays in its register: the PS3 waits long for one written to memory and read back
edit('src/port_fma.h', ('#else\n#define PORT_OPAQUE(x) __asm__("" : "+m"(x))', '#elif defined(__powerpc__)\n#define PORT_OPAQUE(x) __asm__("" : "+f"(x))\n#else\n#define PORT_OPAQUE(x) __asm__("" : "+m"(x))'))

p = P + '/platform/gx/src/gx_vert.cpp'; s = open(p, encoding='utf-8').read()
for name, args in (('GXPosition3f32', 'x, y, z'), ('GXNormal3f32', 'x, y, z'), ('GXParam3f32', 'x, y, z')):
    a = 'void %s(f32 x, f32 y, f32 z) { GXPC_PutF32(x); GXPC_PutF32(y); GXPC_PutF32(z); }' % name
    if s.count(a) != 1: sys.exit('gx_vert.cpp: ' + name)
    s = s.replace(a, 'void %s(f32 x, f32 y, f32 z) { GXPC_Put3F32(x, y, z); }' % name)
for a, b in (('void GXTexCoord2f32(f32 s, f32 t) { GXPC_PutF32(s); GXPC_PutF32(t); }', 'void GXTexCoord2f32(f32 s, f32 t) { GXPC_Put2F32(s, t); }'),
             ('void GXPosition2f32(f32 x, f32 y) { GXPC_PutF32(x); GXPC_PutF32(y); }', 'void GXPosition2f32(f32 x, f32 y) { GXPC_Put2F32(x, y); }'),
             ('{ GXPC_Put8(r); GXPC_Put8(gg); GXPC_Put8(b); GXPC_Put8(a); }', '{ GXPC_Put32(uint32_t(r) << 24 | uint32_t(gg) << 16 | uint32_t(b) << 8 | a); }')):
    if s.count(a) != 1: sys.exit('gx_vert.cpp: ' + a)
    s = s.replace(a, b)
open(p, 'w', encoding='utf-8').write(s)
# A drawing starts so that its vertices are at a multiple of eight
edit('platform/gx/src/gx_api.cpp', ('    GXPC_Write8(uint8_t(type | fmt));\n    GXPC_Write16(nverts);\n',
     """    if (!s_recording && !getPipeRedirect()) {
        *reinterpret_cast<uint64_t*>(gameNext(8)) = uint64_t(uint8_t(type | fmt)) << 16 | nverts;
        return;
    }
    GXPC_Write8(uint8_t(type | fmt));
    GXPC_Write16(nverts);
"""))
edit('platform/gx/src/gx_fifo.cpp', ("""                p += 24;
                continue;
            }
""", """                p += 24;
                continue;
            }
            if (!head && (v >> 16) - 0x80u < 0x40u) { p += 5; avail -= 5; }
"""))

# Vertices that come as they are kept, numbers and colours in the same order, are taken over whole
edit('platform/gx/src/gx_fifo.cpp', ('    int nops;\n    DecOp ops[16];\n', '    int nops;\n    bool same;\n    DecOp ops[16];\n'),
     ('    S.nops = nops;\n', """    S.nops = nops;
    S.same = L.pos.mode && at == lay.stride;
    for (int i = 0; i < nops; i++)
        S.same = S.same && ops[i].src == ops[i].dst &&
                 (ops[i].fn == DecFn(&readVec<1, float, 3, 3, true>) || ops[i].fn == DecFn(&readVec<1, float, 2, 2, true>) ||
                  ops[i].fn == DecFn(&readClr<1, 5, true>));
"""),
     ('    for (int k = 0; k < nops; k++) ops[k].fn(ops[k], p, L.size, out, stride, count);\n',
      '    if (S.same) memcpy(out, p, size_t(count) * stride);\n    else for (int k = 0; k < nops; k++) ops[k].fn(ops[k], p, L.size, out, stride, count);\n'))

# What changes is noted, so that what was worked out from the rest is kept (ps3/src/gx_changed.h)
edit('platform/gx/src/gx_fifo.cpp', ('#include "gx_thread.h"\nnamespace gx {', '#include "gx_thread.h"\n#include "gx_changed.h"\nnamespace gx {\nstatic const ChangedBy kChangedBy;'),
     ('            g.kreg[reg & 7] = data;\n', '            g.kreg[reg & 7] = data;\n            g_changed |= CH_TEV;\n'),
     ("""        onStateChange();
        g.bp[reg] = data;
    }
""", """        onStateChange();
        g.bp[reg] = data;
        g_changed |= kChangedBy.bp[reg];
    }
"""), ('                markXfMemDirty();\n', '                markXfMem(addr, 1);\n'),
     ('                g.xfReg[r] = v;\n', '                g.xfReg[r] = v;\n                g_changed |= kChangedBy.xf[r];\n'),
     ('    memset(&g, 0, sizeof(g));\n', '    memset(&g, 0, sizeof(g));\n    g_changed = ~0u;\n    markXfMem(0, XF_MEM_WORDS);\n'))

# A material's list sets mostly what is set already: that is seen without a call
edit('platform/gx/src/gx_fifo.cpp', ('        case 0x61: writeBP(s.v); break;\n        case 0x10:\n', """        case 0x61:
            if (s.reg && g.bp[s.v >> 24] == (s.v & 0xFFFFFF) && g.bpMask == 0xFFFFFF) break;
            writeBP(s.v);
            break;
        case 0x10:
            if (s.n == 1 && uint32_t(s.a) - XF_REG_BASE < XF_REG_COUNT && g.xfReg[s.a - XF_REG_BASE] == e.words[s.v]) break;
"""))
cut('platform/gx/src/gx_fifo.cpp', '        } else if (op == 0x61) {\n            len = 5;\n            if (avail < len) return false;\n', '            s.v = be32(p + 1);\n', """        } else if (op == 0x61) {
            len = 5;
            if (avail < len) return false;
            {   // one that is nothing but a number kept
                const uint32_t r = p[1];
                s.reg = !(r == BP_MASK || r == BP_COPY_EXEC || r == BP_PE_TOKEN || r == BP_PE_TOKEN_INT || r == BP_DRAWDONE || r == BP_LOADTLUT1 ||
                          r == BP_TEXINVALIDATE || r == BP_COPY_DST || (r >= BP_TEV_REG && r < BP_TEV_REG + 8) ||
                          (r & 0xDC) == BP_TX_IMAGE3);
            }
""")
# The sound mixer without a division for every sample of every send (ps3/src/dsp_fast.inc)
edit('platform/audio/dsp_mixer.cpp', ('int resample(Decoder& d, const Voice& v, int32_t* out, int n)\n', 'int resample_one(Decoder& d, const Voice& v, int32_t* out, int n)\n'),
     ('void mix_slot(int32_t* bus, const int32_t* src, int n, int32_t cur, int32_t tgt, int shift)\n', 'void mix_one(int32_t* bus, const int32_t* src, int n, int32_t cur, int32_t tgt, int shift)\n'),
     ('void render_voice(int vi, int n)\n', open(os.path.dirname(os.path.abspath(__file__)) + '/../ps3/src/dsp_fast.inc', encoding='utf-8').read() + '\nvoid render_voice(int vi, int n)\n'),
     ('	int32_t src[kMaxN];\n	int got;\n', '	alignas(16) int32_t src[kMaxN];\n	int got;\n'),
     ('	apply_class_gain(v, src, n);\n	g.active++;\n', '	apply_class_gain(v, src, n);\n	begin_mix(src, n);\n	g.active++;\n'),
     ('	int32_t bus[kBuses][kMaxN];\n', '	alignas(16) int32_t bus[kBuses][kMaxN];\n'),
     ('	for (int k = 0; k < n; k++) {\n		const int32_t gain = from + (to - from) * (k + 1) / n;\n', '	if (from == to) {\n		for (int k = 0; k < n; k++)\n			src[k] = (int32_t)(((int64_t)src[k] * to) >> 15);\n		return;\n	}\n	for (int k = 0; k < n; k++) {\n		const int32_t gain = from + (to - from) * (k + 1) / n;\n'),
     ('		double pan = (v.amPan >> 8) / 127.0, fx = v.amFx / 65536.0;\n		double gl = cos(pan * M_PI / 2), gr = sin(pan * M_PI / 2);\n', '''		static double left[256], right[256]; // worked out once for each place
		static bool known[256];
		const uint32_t place = v.amPan >> 8;
		if (!known[place]) {
			const double pan = place / 127.0;
			left[place]  = cos(pan * M_PI / 2);
			right[place] = sin(pan * M_PI / 2);
			known[place] = true;
		}
		const double fx = v.amFx / 65536.0, gl = left[place], gr = right[place];
'''),
     ('			window[k + 8] = delay[(g.fxPos[i] + k) % len];\n', '			window[k + 8] = delay[at], at = at + 1 < len ? at + 1 : 0;\n'),
     ('		memcpy(window, g.fxHist[i], sizeof g.fxHist[i]);\n', '		memcpy(window, g.fxHist[i], sizeof g.fxHist[i]);\n		uint32_t at = g.fxPos[i] % len;\n'),
     ('		for (int k = 0; k < n; k++)\n			delay[(g.fxPos[i] + k) % len] = (int16_t)sat16(g.bus[3 + i][k]);\n', '		uint32_t at = g.fxPos[i] % len;\n		for (int k = 0; k < n; k++)\n			delay[at] = (int16_t)sat16(g.bus[3 + i][k]), at = at + 1 < len ? at + 1 : 0;\n'),
     ('	load_adpcm_table(adpcm_filter ? adpcm_filter : kAdpcmDefault);\n	memset(g.dec', '#ifdef __ALTIVEC__\n	check_eight();\n#endif\n	load_adpcm_table(adpcm_filter ? adpcm_filter : kAdpcmDefault);\n	memset(g.dec'))
# The square root's estimate goes back to the float side once, not three times one after the other
cut('platform/mtx/mtx.cpp', '	u32 pb   = (u32)(127 - 27 - q) << 23;', '}\n', '''	// 2^(-1 - q) * (1 + mant / 2^26), and that rounded at mant's bit 1 (which may carry into the exponent)
	const unsigned long long top = (unsigned long long)(1022 - q) << 52;
	unsigned long long w[2] = { top + ((unsigned long long)mant << 26), top + ((unsigned long long)((mant & ~1u) + (mant & 2u)) << 26) };
	__asm__("" : "+m"(w)); // both are stored before either is read
	memcpy(est, &w[0], 8);
	memcpy(frc, &w[1], 8);
''')

# Each hook knows which extensions have it: some are called twice for every object
edit('ext/core/port_ext.cpp', ("""#define EACH(hook) \\
	for (int i = 0; i < s_count; i++) \\
		if (s_ext[i]->hook)
""", """struct Having {
	int seen, count;
	unsigned char of[kMaxExtensions];
};
#define EACH(hook) \\
	static Having having_##hook; \\
	for (; having_##hook.seen < s_count; having_##hook.seen++) \\
		if (s_ext[having_##hook.seen]->hook) \\
			having_##hook.of[having_##hook.count++] = (unsigned char)having_##hook.seen; \\
	for (int n = 0, i; n < having_##hook.count && (i = having_##hook.of[n], true); n++)
"""))

# A save copied over from the PC version has its details in the PC's byte order: its length was read as 14 MB, and the
# game's 56 KB were taken for a file cut short and filled up to that. Such a one is turned over, and what an earlier
# build filled up is cut again where only zeros follow.
edit('platform/card/card.cpp', ('void load()\n{\n', """// a length is whole sectors, and no more than the card has: one that is only that the other way round is a PC's
bool from_other_order(const CARDStat& st)
{
	const u32 a = st.length, b = __builtin_bswap32(a), most = u32(kBlocks) * u32(kSectorSize);
	return a > most && b && b <= most && b % u32(kSectorSize) == 0;
}
void turn_over(CARDStat& st)
{
	for (u32* w : { &st.length, &st.time, &st.iconAddr, &st.commentAddr, &st.offsetBanner, &st.offsetBannerTlut, &st.offsetIconTlut, &st.offsetData })
		*w = __builtin_bswap32(*w);
	for (u32& w : st.offsetIcon)
		w = __builtin_bswap32(w);
	st.iconFormat = __builtin_bswap16(st.iconFormat);
	st.iconSpeed  = __builtin_bswap16(st.iconSpeed);
}

void load()
{
"""), ('		memcpy(&f.stat, st.data(), sizeof f.stat);\n', """		memcpy(&f.stat, st.data(), sizeof f.stat);
		if (from_other_order(f.stat)) {
			turn_over(f.stat);
			bool rest = false;
			for (size_t i = f.stat.length; i < f.data.size() && !rest; i++)
				rest = f.data[i] != 0;
			port_log("[card] %s comes from a PC: %u bytes\\n", name.c_str(), (unsigned)f.stat.length);
			if (!rest && f.data.size() > f.stat.length) {
				f.data.resize(f.stat.length);
				write_file(base + ".dat", f.data.data(), f.data.size());
			}
			write_file(base + ".stat", &f.stat, sizeof f.stat);
		}
"""))
