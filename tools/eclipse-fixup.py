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

# Characters have no sign here, as on the GameCube, so the debug code's "wrong button" of -1 was 255: every button after it
# was held against whatever lies past the end of the code, and an ordinary press at the logo could turn debug mode on.
for f, a, b in (('include/BetterSMS/libs/cheathandler.hxx', '    s8 mInputIndex;', '    signed char mInputIndex;'),
                ('src/debug/cheat.cpp', 'TMarioGamePad::START};', 'TMarioGamePad::START, 0};')):
    p = sys.argv[2] + '/' + f; t = open(p, encoding='utf-8', newline='').read()
    if b in t: continue
    if t.count(a) != 1: sys.exit('eclipse-fixup.py: %d of: %s' % (t.count(a), a))
    open(p, 'w', encoding='utf-8', newline='').write(t.replace(a, b))
