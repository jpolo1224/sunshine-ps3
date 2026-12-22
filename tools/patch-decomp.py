#!/usr/bin/env python3
"""patch-decomp.py <sms-pc-port> <out>: the PC port's decomp patches, applied to copies of the files
they touch (<out>/patched), and the list of game sources to compile (<out>/game.txt: language, whether
the game's common header goes first, path). The same steps as its cmake/patches.cmake."""
import glob, os, re, shutil, subprocess, sys
port, out = map(os.path.abspath, sys.argv[1:3])
decomp, patched = port + '/decomp', out + '/patched'
shutil.rmtree(patched, ignore_errors=True); os.makedirs(patched)
patches = sorted(glob.glob(port + '/decomp-patches/*.patch')) + sorted(glob.glob(os.path.dirname(os.path.abspath(__file__)) + '/../ps3/patches/*.patch'))
for p in patches:
    for f in re.findall(r'^\+\+\+ b/([^\t \n]+)', open(p, encoding='utf-8', errors='surrogateescape').read(), re.M):
        if not os.path.exists(patched + '/' + f):
            os.makedirs(os.path.dirname(patched + '/' + f), exist_ok=True)
            shutil.copy(decomp + '/' + f, patched + '/' + f)
    r = subprocess.run(['patch', '-p1', '--quiet', '--force', '-d', patched, '-i', p], capture_output=True, text=True)
    if r.returncode: sys.exit('patch failed: ' + p + '\n' + r.stdout + r.stderr)
subprocess.check_call([sys.executable, port + '/tools/gen_sources.py', decomp, out + '/sources.cmake'])
s = open(out + '/sources.cmake').read()
def names(var):
    m = re.search(r'set\(' + var + r'\b(.*?)\)', s, re.S)
    if not m: sys.exit('no ' + var + ' in sources.cmake')
    return [os.path.relpath(x.strip('"').replace('${SMS_DECOMP}', decomp), decomp) for x in m.group(1).split()]
cxx, c, pch = names('SMS_DECOMP_CXX_SOURCES'), names('SMS_DECOMP_C_SOURCES'), set(names('SMS_DECOMP_PCH_SOURCES'))
where = lambda f: patched + '/' + f if os.path.exists(patched + '/' + f) else decomp + '/' + f
with open(out + '/game.txt', 'w') as o:
    for lang, l in (('c++', cxx), ('c', c)):
        for f in l: o.write('%s %d %s %s\n' % (lang, f in pch, where(f), f))
print(len(patches), 'patches,', len(cxx), 'C++ and', len(c), 'C files,', len(pch), 'with the common header')
