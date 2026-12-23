#!/usr/bin/env python3
"""eclipse-names.py <objects' folder> <cmake/eclipse.cmake> <out>: the names to change in the mods' objects, one list
per module. Eclipse and the moveset each have a gSettingsGroup and the like, which on the GameCube never meet: a
module's own (hidden, not shared) definitions get its name in front. And the PC port's other names for the same thing."""
import glob, re, struct, sys
folder, cmake, out = sys.argv[1:4]
def own(path):
    d = open(path, 'rb').read()
    if d[:6] != b'\x7fELF\x02\x02': sys.exit(path + ': not a 64-bit big-endian object')
    at, = struct.unpack_from('>Q', d, 0x28); size, n = struct.unpack_from('>HH', d, 0x3A)
    if n == 0: n = struct.unpack_from('>Q', d, at + 0x20)[0]
    sec = [struct.unpack_from('>IIQQQQIIQQ', d, at + i * size) for i in range(n)]
    shared = set()
    for s in sec:
        if s[1] == 17: shared.update(struct.unpack_from('>%dI' % (s[5] // 4), d, s[4])[1:])
    names = set(); code = set()
    for s in sec:
        if s[1] != 2: continue
        text = sec[s[6]][4]
        opd = {i for i, x in enumerate(sec) if d[sec[struct.unpack_from('>H', d, 0x3E)[0]][4] + x[0]:].startswith(b'.opd\0')}
        # a function's name is on its descriptor in .opd, which is never in a group: whether the function is shared
        # shows in where the descriptor points
        points = {}
        for i, x in enumerate(sec):
            if x[1] == 4 and x[7] in opd:
                for k in range(x[5] // 24):
                    off, info, _ = struct.unpack_from('>QQq', d, x[4] + k * 24)
                    if info & 0xFFFFFFFF == 38: points[x[7], off] = info >> 32
        for i in range(s[7], s[5] // 24):
            name, info, other, shndx, value, _ = struct.unpack_from('>IBBHQQ', d, s[4] + i * 24)
            if other & 3 != 2 or shndx == 0 or shndx >= 0xFF00 or shndx in shared: continue
            if shndx in opd:
                sym = points.get((shndx, value))
                if sym is None: sys.exit(path + ': a function without its code')
                if struct.unpack_from('>H', d, s[4] + sym * 24 + 6)[0] in shared: continue
            names.add(d[text + name:d.index(b'\0', text + name)].decode())
    return names
t = open(cmake).read()
start = t.index('sms_eclipse_alias(gStageBGM'); rest = t[start:]
lp64 = rest.index('\nelse()'); win = rest.index('  if(WIN32)', lp64); other = rest.index('  else()', win); end = rest.index('  endif()', other)
same = rest[:rest.index('if(SMS_ARCH')] + rest[lp64:win] + rest[other:end]
alias = re.findall(r'sms_eclipse_alias\((\S+) (\S+?)\)', same)
if len(alias) != 10: sys.exit('eclipse-names.py: %d other names, not 10' % len(alias))
new = [('_Znwm', '__sms_game_new'), ('_Znam', '__sms_game_new_array'), ('_ZdlPv', '__sms_game_delete'), ('_ZdaPv', '__sms_game_delete_array')]
for m in 'bse', 'moveset', 'eclipse':
    mine = set()
    if m != 'bse':
        for p in glob.glob('%s/%s_*.o' % (folder, m)): mine |= own(p)
    with open('%s/%s.names' % (out, m), 'w') as f:
        for a, b in alias + new + [(x, '%s__%s' % (m, x)) for x in sorted(mine)]: f.write('%s %s\n' % (a, b))
    print(m + ':', len(mine), 'names of its own')
