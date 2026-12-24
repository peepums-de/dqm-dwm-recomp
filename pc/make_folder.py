"""The PC version as a folder that runs on any Windows PC: the program, how to start it, the licences. No game data.
  python pc/make_folder.py [--exe build-win/dwm-thor.exe] [--out "local/pc/DQM-DWM Recomp"]
The program links everything else in: it must ask Windows for its own DLLs only (checked here)."""
import argparse, os, re, shutil, sys
a = argparse.ArgumentParser(); a.add_argument('--exe', default='build-win/dwm-thor.exe'); a.add_argument('--out', default='local/pc/DQM-DWM Recomp'); a = a.parse_args()
os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
exe = open(a.exe, 'rb').read()
SYSTEM = {'advapi32', 'gdi32', 'imm32', 'kernel32', 'oleaut32', 'setupapi', 'shell32', 'user32', 'version', 'winhttp', 'winmm', 'ole32', 'opengl32', 'bcrypt', 'ws2_32'}
def imports(b):
    """the DLLs in the program's import table"""
    u = lambda o, n=4: int.from_bytes(b[o:o + n], 'little')
    pe = u(0x3c); secs = [(u(o + 12), u(o + 8), u(o + 20)) for o in (pe + 24 + u(pe + 20, 2) + 40 * i for i in range(u(pe + 6, 2)))]
    at = lambda rva: next(rva - v + raw for v, size, raw in secs if v <= rva < v + size)
    o = at(u(pe + 24 + 112 + 8)); out = []
    while u(o + 12):
        n = at(u(o + 12)); out.append(b[n:b.index(b'\0', n)].decode()); o += 20
    return out
extra = [d for d in imports(exe) if d.lower().rsplit('.', 1)[0] not in SYSTEM and not d.lower().startswith('api-ms-win-crt')]
if extra: sys.exit('it needs files that are not part of Windows: ' + ', '.join(extra))
sdl = re.search(r'SDL3_SOURCE_DIR:STATIC=(.*)', open('build-win/CMakeCache.txt').read()).group(1).strip()
os.makedirs(a.out + '/licences', exist_ok=True)
for src, dst in ((a.exe, 'DQM-DWM Recomp.exe'), ('pc/README.txt', 'README.txt'), ('LICENSE', 'LICENSE.txt'), (sdl + '/LICENSE.txt', 'licences/SDL.txt'), ('third_party/rcheevos/LICENSE', 'licences/rcheevos.txt')):
    shutil.copyfile(src, os.path.join(a.out, dst))
for r, _, fs in os.walk(a.out):
    for f in fs: print(f'{os.path.getsize(os.path.join(r, f)):>10}', os.path.relpath(os.path.join(r, f), a.out))
