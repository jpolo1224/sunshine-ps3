#!/usr/bin/env python3
"""eclipse-fixup.py <sms-pc-port> <eclipse> <bse> <shi> <moveset>: the PC port's fixup_sources.py for a
big-endian console. What it turns round for a PC is already as the GameCube has it here."""
import sys
script = sys.argv[1] + '/platform/mods/eclipse/fixup_sources.py'
s = open(script, encoding='utf-8').read()
def r(a, b):
    global s
    if s.count(a) != 1: sys.exit('eclipse-fixup.py: %d of: %s' % (s.count(a), a))
    s = s.replace(a, b)
r('"    u8 *b = (u8 *)buf;",', '"    return;", "    u8 *b = (u8 *)buf;",')                       # reads
r('((const u8 *)buf)[size - 1 - i];', '((const u8 *)buf)[i];')                                    # writes
r(r'__builtin_bswap32(info.\1->mTextureOffset)', r'(info.\1->mTextureOffset)')                    # the save's icon
r('    n += apply(roots[2], SHI_NATIVE_FLAG_FIXES, True)\n', '')                                  # flags: from the top bit down
sys.argv = [script] + sys.argv[2:]
exec(compile(s, script, 'exec'), {'__name__': '__main__', '__file__': script})
