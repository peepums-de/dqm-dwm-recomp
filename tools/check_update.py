"""The Windows version's updater, tried in throwaway folders against a made-up GitHub on this machine: hidden, silent, about a
minute. Two builds made for it (never a release):
  cmake ... -DDWM_UPDATE_TEST=ON                              the version that runs
  cmake ... -DDWM_UPDATE_TEST=ON -DDWM_TEST_VERSION=0.2.2     the one it updates to
python tools/check_update.py OLD.exe NEW.exe [--release EXE] [--only PART] [--keep]
--release also looks that the release build has none of the test switches. Exit 1 when anything is wrong."""
import argparse, hashlib, http.server, io, itertools, json, os, re, shutil, ssl, struct, subprocess, sys, threading, time, traceback, zipfile
from concurrent.futures import ThreadPoolExecutor
P = argparse.ArgumentParser(); P.add_argument('old'); P.add_argument('new'); P.add_argument('--release'); P.add_argument('--only', default=''); P.add_argument('--keep', action='store_true')
P.add_argument('--jobs', type=int, default=14); P.add_argument('--rom', default='local/dwm.gbc'); A = P.parse_args()
os.chdir(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
rd = lambda p: open(p, 'rb').read()
OLD, NEW, ROM = rd(A.old), rd(A.new), os.path.abspath(A.rom)
B = os.path.abspath('local/check_update'); MARK = B + '/made by check_update.txt'
if os.path.exists(B):
    if not os.path.exists(MARK): sys.exit(B + ' is not mine: move it away')
    shutil.rmtree(B)
os.makedirs(B); open(MARK, 'w').write('tests; deleted at each run')
EXE = 'DQM-DWM Recomp.exe'
def texts(v, more=()): return {'README.txt': f'DQM-DWM Recomp for Windows\r\nversion {v}\r\n'.encode(), 'LICENSE.txt': b'GPL ' + v.encode(), 'licences/SDL.txt': b'SDL ' + v.encode(), **{m: b'new ' + v.encode() for m in more}}
T_OLD, T_NEW = texts('0.2.1'), texts('0.2.2', ['licences/more-1.txt'])
FOREIGN = {'my notes.txt': b'mine', 'mods/a.bin': b'\1\2', 'licences/my own.txt': b'also mine', 'Dragon.gbc.txt': b'x'}
SAVE = {'dwm.sav': bytes(range(256)) * 32, 'settings.ini': b'hd2d=2\nvolume=0\n'}
def make_zip(files, top='DQM-DWM Recomp/', method=zipfile.ZIP_DEFLATED, extra=()):
    o = io.BytesIO()
    with zipfile.ZipFile(o, 'w', method, compresslevel=1) as z:
        for n, b in list(files.items()):
            i = zipfile.ZipInfo(top + n, (2026, 12, 24, 12, 0, 0)); i.compress_type = method; i.external_attr = 0o644 << 16; z.writestr(i, b)
        for i, b in extra: z.writestr(i, b)
    return o.getvalue()
FILES = {EXE: NEW, **T_NEW}; GOOD = make_zip(FILES)
URL = 'https://github.com/peepums-de/dqm-dwm-recomp/releases/download/'
def asset(tag, z=GOOD, name=None, **k):
    name = name or f'dwm-thor-{tag}-windows.zip'
    return dict({'name': name, 'state': 'uploaded', 'size': len(z), 'digest': 'sha256:' + hashlib.sha256(z).hexdigest(), 'browser_download_url': URL + tag + '/' + name, 'uploader': {'login': 'x', 'name': 'dwm "q" \\ é'}}, **k)
def release(tag='v0.2.2', z=GOOD, assets=None, **k):
    apk = asset(tag, b'apk', f'dwm-thor-{tag}.apk')
    return dict({'tag_name': tag, 'name': 'x', 'draft': False, 'prerelease': False, 'body': '## What is new\r\n\r\n- **Red** treasure chests – “as in” the other games\r\n* An `updater`\r\n' + '- and more\r\n' * 9, 'assets': [apk, asset(tag, z)] if assets is None else assets}, **k)

class Server:
    """GitHub, as one case wants it. api: the answer (dict, bytes, or a status); z: the zip's bytes; cut: closes after so many;
    slow: seconds a 64 KB piece; code: the zip's status"""
    def __init__(s, api, z=GOOD, cut=None, slow=0, code=200, tls=None, lie=False):
        s.api, s.z, s.cut, s.slow, s.code, s.hits, s.lie = api, z, cut, slow, code, [], lie
        class H(http.server.BaseHTTPRequestHandler):
            protocol_version = 'HTTP/1.1'
            def log_message(h, *a): pass
            def do_GET(h):
                s.hits.append((h.path, dict(h.headers))); h.close_connection = True
                try:
                    if h.path.startswith('/api.github.com/repos/peepums-de/dqm-dwm-recomp/releases/latest'):
                        c = s.api if isinstance(s.api, int) else 200; b = b'{"message": "API rate limit exceeded"}' if c != 200 else s.api if isinstance(s.api, bytes) else json.dumps(s.api).encode()
                    elif h.path.startswith('/github.com/'): c, b = s.code, s.z
                    else: c, b = 404, b''
                    h.send_response(c); h.send_header('Content-Length', len(b)); h.end_headers()
                    if h.path.startswith('/github.com/'):
                        if s.cut is not None: b = b[:s.cut]
                        for i in range(0, len(b), 65536):
                            h.wfile.write(b[i:i + 65536])
                            if s.slow: time.sleep(s.slow)
                    else: h.wfile.write(b)
                    h.wfile.flush()
                except OSError: pass
        s.s = http.server.ThreadingHTTPServer(('127.0.0.1', 0), H); s.s.daemon_threads = True
        if tls: s.s.socket = tls.wrap_socket(s.s.socket, server_side=True)
        s.url = ('https' if tls else 'http') + f'://127.0.0.1:{s.s.server_address[1]}'; threading.Thread(target=s.s.serve_forever, daemon=True).start()
    def zips(s): return sum(p.startswith('/github.com/') for p, _ in s.hits)
    def close(s): s.s.shutdown(); s.s.server_close()

COUNT = itertools.count()
class Case:
    def __init__(s, name, folder=None, exe=EXE, foreign=True, own=True):
        s.name, s.res = name, []; s.top = B + '/' + re.sub(r'\W+', '_', name) + f'_{next(COUNT)}'; s.dir = s.top + '/' + (folder or 'game'); s.data = s.top + '/data'; s.log = s.top + '/log.txt'; s.exe = exe
        s.files = {**({EXE: OLD, **T_OLD} if own else {EXE: OLD}), **(FOREIGN if foreign else {})}
        if exe != EXE: s.files[exe] = s.files.pop(EXE)
        for n, b in s.files.items(): os.makedirs(os.path.dirname(s.dir + '/' + n), exist_ok=True); open(s.dir + '/' + n, 'wb').write(b)
        os.makedirs(s.data)
        for n in PREP: open(s.data + '/' + n, 'wb').write(PREP[n])
        for n, b in SAVE.items(): open(s.data + '/' + n, 'wb').write(b)
    def ok(s, what, v): s.res.append((s.name, what, bool(v)))
    def env(s, server, auto, fault, end):
        e = {k: v for k, v in os.environ.items() if not k.startswith('DWM_')}; e.update(DWM_UPDATE_SERVER=server.url if server else 'http://127.0.0.1:9', DWM_UPDATE_LOG=s.log, DWM_UPDATE_END=str(end), SDL_AUDIO_DRIVER='dummy')
        if auto: e['DWM_UPDATE_AUTO'] = auto
        if fault: e['DWM_UPDATE_FAULT'] = fault
        return e
    def start(s, server=None, auto=None, fault=None, end=700, args=(), data=None):
        return subprocess.Popen([s.dir + '/' + s.exe, ROM, '--hidden', '--no-resume', '--start-screen', '--size', '640x480', '--data', data or s.data, *args], env=s.env(server, auto, fault, end), cwd=s.dir, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    def busy(s):
        for d, _, fs in os.walk(s.dir):
            for f in fs:
                if f.endswith('.exe'):
                    try: open(d + '/' + f, 'r+b').close()
                    except PermissionError: return True
                    except FileNotFoundError: pass
        return False
    def quiet(s, limit=60):
        """until nothing of this folder runs"""
        t = time.time(); calm = 0
        while calm < 3:
            calm = 0 if s.busy() else calm + 1; time.sleep(0.12)
            if time.time() - t > limit:
                s.ok('ends', False)
                subprocess.run(['powershell', '-NoProfile', '-Command', "Get-Process | Where-Object { $_.Path -and $_.Path.StartsWith('" + os.path.abspath(s.dir).replace("'", "''") + "\\') } | Stop-Process -Force"]); time.sleep(0.5); return False
        return True
    def go(s, *a, **k): p = s.start(*a, **k); s.quiet(k.pop('limit', 60)); return p.wait(10)
    def lines(s): return open(s.log, encoding='utf8').read().split('\n') if os.path.exists(s.log) else []
    def said(s, t): return any(t in l for l in s.lines())
    def now(s):
        o = {}
        for d, _, fs in os.walk(s.dir):
            for f in fs: q = os.path.relpath(d + '/' + f, s.dir).replace('\\', '/'); o[q] = rd(d + '/' + f)
        return o
    def is_old(s): return s.now() == s.files
    def is_new(s): return s.now() == {**s.files, **T_NEW, s.exe: NEW}
    def whole(s): x = s.dir + '/' + s.exe; return os.path.exists(x) and rd(x) in (OLD, NEW)
    def kept(s): return all(rd(s.data + '/' + n) == b for n, b in SAVE.items() if n == 'dwm.sav') and all(s.now().get(n) == b for n, b in s.files.items() if n in FOREIGN)
    def end(s):
        s.ok('saves and other files as they were', s.kept())
        if not A.keep:
            for i in range(20):
                try: shutil.rmtree(s.top); break
                except OSError: time.sleep(0.3)
        return s.res

def part(k, n):
    """every n-th case from the k-th on: the long lists run side by side"""
    c = itertools.count(); return lambda f, *a, **kw: f(*a, **kw) if next(c) % n == k else []
def stays(name, api, z=GOOD, say='error', auto='yes', what=None, zips=None, fault=None, **k):
    """an update that doesn't happen: the folder as it was, nothing left behind"""
    c = Case(name); sv = Server(api, z, **k); c.go(sv, auto, fault); c.ok(what or f'says: {say}', c.said(say)); c.ok('nothing changed', c.is_old())
    if zips is not None: c.ok('downloads', sv.zips() == zips)
    sv.close(); return c.end()
def t_update(name='good update', **k):
    c = Case(name, **k); sv = Server(release()); c.go(sv, 'yes'); c.ok('the new version runs', c.said('0.2.2 start') and c.said('Updated to version 0.2.2')); c.ok('its files, whole', c.is_new())
    h = sv.hits[0][1]; c.ok('says nothing about the PC', set(h) <= {'Connection', 'Accept', 'User-Agent', 'Host'} and h['User-Agent'] == 'dwm-thor-updater')
    z = c.dir + '/' + c.exe + ':Zone.Identifier'; c.ok('marked as from the internet', b'ZoneId=3' in rd(z) if os.path.exists(z) else False)
    n = len(sv.hits); c.go(sv); c.ok('looks again after 6 hours only', len(sv.hits) == n); sv.close(); return c.end()
def t_quiet(k):
    r = []; L = (('no update', release('v0.2.1')), ('rate limited', 403), ('status 500', 500), ('not JSON', b'<html>'), ('half an answer', json.dumps(release()).encode()[:900]), ('no zip', release(assets=[asset('v0.2.2', b'a', 'dwm-thor-v0.2.2.apk')])),
                      ('no files', release(assets=[])), ('another zip', release(assets=[asset('v0.2.2', name='dwm-thor-v0.2.1-windows.zip'), asset('v0.2.2', name='source.zip')])), ('zip from elsewhere', release(assets=[asset('v0.2.2', browser_download_url='https://example.com/dwm-thor-v0.2.2-windows.zip')])),
                      ('a draft', release(draft=True)), ('bad tag', release('v0.2.2/../x')))
    for name, api in L[k::4]:
        c = Case('quiet: ' + name); sv = Server(api); c.go(sv, 'yes'); c.ok('nothing shown, nothing loaded', len(sv.hits) == 1 and not c.said('found') and not c.said('error') and not c.said('no-answer') and c.is_old()); sv.close(); r += c.end()
    if k: return r
    c = Case('quiet: offline'); c.go(None, 'yes'); c.ok('nothing shown', c.said('checking') and not c.said('no-answer') and not c.said('error') and c.is_old()); return r + c.end()
def t_versions(k):
    r = []
    for tag, want in (('v0.2', 0), ('v0.2.1', 0), ('v0.2.2', 1), ('v0.2.10', 1), ('v0.3', 1), ('v0.1.9', 0), ('v1.0', 1), ('v0.1.10', 0))[k::2]:
        c = Case('version ' + tag); sv = Server(release(tag)); c.go(sv); c.ok('offered' if want else 'not offered', c.said('0.2.1 found ' + tag[1:]) == bool(want)); sv.close(); r += c.end()
    return r
def t_order():
    a, z = asset('v0.2.2', b'a', 'dwm-thor-v0.2.2.apk'), asset('v0.2.2'); r = []
    for n, l in (('apk first', [a, z]), ('zip first', [z, a]), ('among others', [asset('v0.2.2', b'q', 'dwm-thor-v0.2.2-windows.zip.txt'), a, asset('v0.2.2', b'q', 'a.zip'), z])):
        c = Case('order: ' + n); sv = Server(release(assets=l)); c.go(sv, 'yes'); c.ok('the zip is taken', c.is_new() and sv.hits[1][0].endswith('/v0.2.2/dwm-thor-v0.2.2-windows.zip')); sv.close(); r += c.end()
    return r
def t_later():
    c = Case('later'); sv = Server(release()); c.go(sv, 'no'); c.ok('nothing loaded', sv.zips() == 0 and c.is_old()); p = c.data + '/update.txt'; t = open(p).read(); c.ok('the version is kept as put off', 'skipped=v0.2.2' in t)
    open(p, 'w').write('last_check=0\nskipped=v0.2.2\n'); n = len(c.lines()); c.go(sv, 'no'); c.ok('not offered again', len(sv.hits) == 2 and not any('found' in l for l in c.lines()[n:]))
    sv.api = release('v0.2.3'); open(p, 'w').write('last_check=0\nskipped=v0.2.2\n'); c.go(sv); c.ok('the next one is', c.said('found 0.2.3'))
    open(p, 'w').write(f'last_check={int(time.time()) + 10 ** 6}\nskipped=\n'); n = len(sv.hits); c.go(sv); c.ok('a last look in the future counts for nothing', len(sv.hits) == n + 1); sv.close(); return c.end()
def t_download(k):
    r = []; me = part(k, 3)
    for cut in (0, 1000, len(GOOD) // 2, len(GOOD) - 1): r += me(stays, f'cut off at {cut}', release(), cut=cut, zips=1, what='says it stopped', say='The download')
    r += me(stays, 'zip gone', release(), code=404, say='the server said 404'); r += me(stays, 'longer than said', release(), z=GOOD + b'x' * 70000, say='file GitHub describes')
    bad = bytearray(GOOD); bad[len(bad) // 2] ^= 1
    r += me(stays, 'wrong digest', release(), z=bytes(bad), say='file GitHub describes')
    for n, d in (('no digest', None), ('another kind of digest', 'sha512:' + 'a' * 128), ('half a digest', 'sha256:abc')): r += me(stays, n, release(assets=[asset('v0.2.2', digest=d)]), say='no checksum', zips=0)
    return r
def link():
    i = zipfile.ZipInfo('DQM-DWM Recomp/licences/link.txt'); i.create_system = 3; i.external_attr = 0o120777 << 16; return i
def t_zip(k):
    r = []; me = part(k, 6); no = lambda n, z: me(stays, 'zip: ' + n, release(z=z), z=z, say="damaged or isn't this game")
    bad = bytearray(GOOD); bad[len(bad) // 2] ^= 0xff
    r += no('damaged inside', bytes(bad)); r += no('its end is gone', GOOD[:-60]); r += no('not a zip', b'hello' * 1000)
    for n in ('../evil.txt', '..\\evil.txt', '/evil.txt', 'C:\\evil.txt', 'C:evil.txt', 'DQM-DWM Recomp/../evil.txt', 'DQM-DWM Recomp/licences/../../evil.txt', 'DQM-DWM Recomp/licences\\..\\evil.txt', 'DQM-DWM Recomp/evil.dll', 'DQM-DWM Recomp/README.txt:x', 'DQM-DWM Recomp/licences/con.txt', 'DQM-DWM Recomp/readme.TXT', 'evil.txt'):
        i = zipfile.ZipInfo('x'); i.filename = n; r += no(n, make_zip({EXE: b'MZ', **T_NEW}, extra=[(i, b'evil')]))
    r += no('a link', make_zip({EXE: b'MZ', **T_NEW}, extra=[(link(), b'C:/Windows')]))
    r += no('no program', make_zip(T_NEW)); r += no('no licence', make_zip({k: v for k, v in FILES.items() if k != 'LICENSE.txt'})); r += no('another top folder', make_zip({EXE: b'MZ', **T_NEW}, top='Other/')); r += no('program is a text', make_zip({EXE: b'hello ' * 200, **T_NEW}))
    big = bytearray(make_zip({EXE: b'MZ' + bytes(900), **T_NEW})); at = big.rindex(b'PK\1\2'); at = big.index(b'PK\1\2'); big[at + 24:at + 28] = struct.pack('<I', 0x7fffffff); r += no('sizes that lie', bytes(big))
    return r
def t_starts(k):
    # the new version is no good: found before anything is changed, or put back
    r = []; me = part(k, 3); broken = NEW[:0x600] + bytes(len(NEW) - 0x600); z = make_zip({EXE: broken, **T_NEW}); r += me(stays, 'new version: broken program', release(z=z), z=z, say="doesn't start on this PC")
    z = make_zip({EXE: OLD, **T_NEW}); r += me(stays, 'new version: says it is another', release(z=z), z=z, say="doesn't start on this PC")
    r += me(stays, 'new version: check fails', release(), fault='check-fails', say="doesn't start on this PC"); r += me(stays, 'new version: hangs', release(), fault='check-hangs', say="doesn't start on this PC"); r += me(stays, 'Windows blocks it', release(), fault='blocked', say='Windows blocked the new version')
    for n, f, say in (('new version: dies at its start', 'start-dies', "didn't start on this PC, so version 0.2.1 is back"), ('Windows blocks it later', 'blocked-late', "didn't start on this PC"), ('a file cannot be put in place', 'swap-fails', "couldn't be put in place")): r += me(stays, n, release(), fault=f, say=say)
    return r
def t_disk(k):
    r = []; me = part(k, 2)
    for n in (0, 200000, len(GOOD) + 2000, len(GOOD) + 3000000): r += me(stays, f'disk full after {n}', release(), fault=f'full:{n}', say="isn't enough room")
    return r
def t_folder():
    c = Case('read-only folder'); me = os.environ['USERNAME']; sv = Server(release()); subprocess.run(['icacls', os.path.abspath(c.dir), '/deny', f'{me}:(CI)(WD,AD,DC)'], capture_output=True)
    try: p = c.start(sv, 'yes'); p.wait(40)
    finally: subprocess.run(['icacls', os.path.abspath(c.dir), '/remove:d', me, '/T'], capture_output=True)
    c.ok('says so', c.said('may not change its own folder')); c.ok('nothing changed, nothing loaded', c.is_old() and sv.zips() == 0); sv.close(); r = c.end()
    c = Case('something else is called dwm-update'); os.makedirs(c.dir + '/dwm-update/new'); c.files['dwm-update/new/README.txt'] = b'mine'; open(c.dir + '/dwm-update/new/README.txt', 'wb').write(b'mine'); sv = Server(release()); c.go(sv, 'yes'); c.ok('left alone', c.said('in the way') and c.is_old()); sv.close(); r += c.end()
    c = Case('another copy is open'); sv = Server(release()); os.makedirs(c.top + '/data2'); q = c.start(None, end=9000, data=c.top + '/data2'); time.sleep(1.5); p = c.start(sv, 'yes'); p.wait(30); c.ok('says so', c.said('Another copy of the game is open')); q.wait(30); c.ok('nothing changed', c.is_old()); sv.close(); r += c.end()
    c = Case('the program alone in a folder', own=False); T = {'README.txt': b'somebody else', 'LICENSE.txt': b'other'}
    for n, b in T.items(): open(c.dir + '/' + n, 'wb').write(b)
    c.files.update(T); sv = Server(release()); c.go(sv, 'yes'); c.ok('only the program changes', c.now() == {**c.files, EXE: NEW}); sv.close(); return r + c.end()
def t_names():
    r = t_update('spaces and letters', folder='Meine Spiele & Zoë 竜 \'x\' 100%'); r += t_update('the program renamed', exe='Дракон quest.exe'); return r + t_update('no other files', foreign=False)
def t_review(k):
    # what a review found (12-24)
    if k == 0:
        c = Case('a text that cannot be put back'); sv = Server(release()); c.go(sv, 'yes', 'start-dies,texts-stay'); sv.close(); n = c.now()
        c.ok('the old program, the old texts kept', n[EXE] == OLD and n['README.txt'] == T_NEW['README.txt'] and n['dwm-update/old/README.txt'] == T_OLD['README.txt'])
        c.go(None, end=1500); c.ok('put back at the next start', c.is_old()); return c.end()
    if k == 1:
        c = Case('the note that it works comes late'); sv = Server(release()); c.go(sv, 'yes', 'works-late', end=4000); sv.close(); c.ok('the new version stays', c.is_new() and c.said('Updated to version 0.2.2')); return c.end()
    if k == 2:
        r = []
        for more, good in ((150, True), (185, False)):
            root = len(B + '/a_long_path_000/'); c = Case('a long path', folder='x' * (more - root)); sv = Server(release()); c.go(sv, 'yes'); sv.close()
            c.ok(f'{more} letters', c.is_new() if good else c.is_old() and c.said('too long a path')); r += c.end()
        return r
    if k == 3:
        c = Case('options for one start'); other = bytes(reversed(range(256))) * 32; open(c.top + '/old save.sav', 'wb').write(other); sv = Server(release())
        c.go(sv, 'yes', args=['--import-sav', c.top + '/old save.sav']); c.ok('updated, the save taken over', c.is_new() and rd(c.data + '/dwm.sav') == other)
        c.ok('and not again', c.said('0.2.2 with') and not any('0.2.2 with' in l and 'import' in l for l in c.lines()) and any('0.2.2 with' in l and '--data' in l for l in c.lines())); open(c.data + '/dwm.sav', 'wb').write(SAVE['dwm.sav']); sv.close(); return c.end()
    if k == 4:
        c = Case('another program of ours in the folder'); shutil.copy(c.dir + '/' + EXE, c.dir + '/copy.exe'); c.files['copy.exe'] = OLD; sv = Server(release()); p = c.start(sv, 'yes', 'pause-ready')
        t = time.time()
        while not c.said('ready') and time.time() - t < 40: time.sleep(0.05)
        os.makedirs(c.top + '/d2'); q = subprocess.Popen([c.dir + '/copy.exe', ROM, '--hidden', '--no-resume', '--start-screen', '--size', '640x480', '--data', c.top + '/d2'], env=dict(c.env(None, None, None, 12000), DWM_UPDATE_LOG=c.top + '/log2.txt'), cwd=c.dir, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        p.wait(40); q.wait(60); c.quiet(); sv.close(); c.go(None, end=1500); c.ok('the new version stays', c.is_new()); return c.end()
    c = Case('cancel while the new version is tried'); sv = Server(release()); t = time.time(); c.go(sv, end=1500, fault='check-hangs,long', args=['--pace', '60:real', '--key', '240:Return', '--key', '600:Return']); sv.close(); c.ok('stops at once', time.time() - t < 25 and c.is_old() and not c.said('error')); return c.end()
def t_tls():
    # a server that can't prove who it is: Windows' own check says no
    import tempfile
    k, crt = B + '/k.pem', B + '/c.pem'; git = r'C:\Program Files\Git\usr\bin\openssl.exe'; ssl_exe = git if os.path.exists(git) else 'openssl'
    subprocess.run([ssl_exe, 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-keyout', k, '-out', crt, '-days', '2', '-subj', '/CN=127.0.0.1', '-addext', 'subjectAltName=IP:127.0.0.1'], capture_output=True, check=True)
    x = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); x.load_cert_chain(crt, k); c = Case('a false certificate'); sv = Server(release(), tls=x); c.go(sv, 'yes'); c.ok('refused', not sv.hits and not c.said('found') and c.is_old()); sv.close(); return c.end()
KILLS = ['staging', 'download', 'downloaded', 'unpack', 'kept', 'ready', 'wait', 'swapping', 'text', 'texts', 'exe', 'trying', 'start', 'works', 'good', 'start-dies,kill-back', 'start-dies,kill-back-exe', 'swap-fails,kill-back', 'trying+start-dies']
def t_kill(k):
    """ended from outside at one step, as in a power cut: a whole program is there, and the next start makes it one version"""
    twice = k.endswith('+start-dies'); f = 'kill-trying' if twice else k if ',' in k else 'kill-' + k; c = Case('killed: ' + k.replace(',kill-', ', then ')); sv = Server(release()); c.go(sv, 'yes', f); sv.close()
    c.ok('a whole program is there', c.whole())
    if twice: c.go(None, fault='start-dies'); c.ok('still whole', c.whole()); c.go(None); c.ok('back to the old version', c.is_old()); c.ok('says so', c.said("didn't start"))
    else:
        c.go(None, end=1500); c.ok('one version, nothing left behind', c.is_old() or c.is_new()); n = len(c.lines()); c.go(None); c.ok('it starts', len(c.lines()) > n and (c.is_old() or c.is_new()))
        if k in ('staging', 'download', 'downloaded', 'unpack', 'kept', 'ready', 'wait', 'swapping', 'text', 'texts', 'start', 'works') or ',' in k: c.ok('the old one', c.is_old())
        else: c.ok('the new one', c.is_new())
    return c.end()
def t_window(k):
    # the window with real keys, a controller and the mouse (640x480: the button's place)
    key = lambda f, n: ('--key', f'{f}:{n}'); hit = lambda f, y, x=112: ('--mouse', f'{f}:{x}:{y}')
    name, args, want = [('keyboard', key(240, 'Right') + key(270, 'Left') + key(300, 'Return') + key(700, 'Return'), 'new'), ('controller', ('--pad', 'xbox', '--pad-press', '240:0:a:6', '--pad-press', '700:0:a:6'), 'new'), ('mouse', hit(240, 368) + hit(700, 286), 'new'), ('elsewhere', hit(240, 5, 5) + key(300, 'K') + hit(360, 470, 630), 'nothing'),
                        ('Esc', key(240, 'Escape'), 'later'), ('Later at the end', key(240, 'Return') + key(700, 'Right') + key(730, 'Return'), 'old'), ('cancel', key(240, 'Return') + key(300, 'Return'), 'stopped')][k]
    c = Case('window: ' + name); sv = Server(release(), slow=0.05 if want == 'stopped' else 0); c.go(sv, end=9000 if want == 'new' else 6000, args=['--pace', '60:real', *args]); sv.close()
    if want == 'new': c.ok('Update, then Install', c.is_new())
    elif want == 'later': c.ok('is Later', c.is_old() and 'skipped=v0.2.2' in open(c.data + '/update.txt').read())
    elif want == 'nothing': c.ok('a click or a key beside the buttons does nothing', c.is_old() and not sv.zips() and c.said('found') and 'skipped=v' not in open(c.data + '/update.txt').read())
    elif want == 'stopped': c.ok('stops the download', sv.zips() == 1 and c.is_old() and not c.said('error'))
    else: c.ok('put off: the old one stays', c.said('ready') and c.whole()); c.go(None, end=1500); c.ok('nothing left behind', c.is_old())
    return c.end()
def t_release():
    c = Case('release build'); b = rd(A.release)
    for w in (b'DWM_UPDATE_SERVER', b'DWM_UPDATE_FAULT', b'DWM_UPDATE_AUTO', b'DWM_UPDATE_LOG', b'DWM_UPDATE_END', b'http://127', b'https://127'): c.ok(f'{w.decode()} is not in it', w not in b and (w in OLD or b'http' in w))
    c.ok('it has the updater', b'api.github.com' in b and b'--update-finish' in b); open(c.dir + '/' + EXE, 'wb').write(b); c.files[EXE] = b
    sv = Server(release()); p = c.start(sv, 'yes', args=['--shot', '200:' + c.top + '/x.png']); p.wait(60); c.ok('it never asks the test server', not sv.hits and not c.lines()); sv.close(); return c.end()

# what the first start makes, once for all
PREP = {}
c = Case('prepare'); shutil.copy(ROM, c.top); c.start(None, end=12000).wait(60)
PREP = {n: rd(c.data + '/' + n) for n in os.listdir(c.data) if n in ('title_logo.rgba', 'sgb_borders.bin')}; shutil.rmtree(c.top)
if len(PREP) < 2: print('prepare: only', list(PREP))
JOBS = {'later': t_later, 'folder': t_folder, 'names': t_names, 'order': t_order, 'update': t_update, 'tls': t_tls}
for n, f, parts in (('review', t_review, 6), ('window', t_window, 7), ('starts', t_starts, 3), ('zip', t_zip, 6), ('quiet', t_quiet, 4), ('versions', t_versions, 2), ('download', t_download, 3), ('disk', t_disk, 2)):
    for k in range(parts): JOBS[f'{n}-{k}'] = lambda f=f, k=k: f(k)
for k in KILLS: JOBS['kill-' + k] = lambda k=k: t_kill(k)
if A.release: JOBS['release'] = t_release
SLOW = []
def run(k):
    t = time.time()
    try: return JOBS[k]()
    except Exception: return [(k, traceback.format_exc()[-400:], False)]
    finally: SLOW.append((round(time.time() - t), k))
t0 = time.time(); names = [k for k in JOBS if k.startswith(A.only)]
with ThreadPoolExecutor(A.jobs) as p: res = [x for l in p.map(run, names) for x in l]
for n, w, v in res:
    if not v: print('WRONG', n + ':', w)
print(f'{sum(v for *_, v in res)} ok, {sum(not v for *_, v in res)} wrong, {time.time() - t0:.0f} s; longest', *sorted(SLOW)[-3:])
if not A.keep: shutil.rmtree(B, ignore_errors=True)
sys.exit(any(not v for *_, v in res) or not res)
