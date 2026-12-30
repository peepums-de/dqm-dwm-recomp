"""Pictures of the lower screen (PanelPresentation.java) without a device: its own Java, drawn on this PC.

    python tools/panel_shots.py local/dwm.gbc OUTDIR SCRIPT    (SCRIPT: Shots.java's steps; {throne:party} is a page's text)

The texts come from dwm-headless on test states, the Settings list from the Windows app, the font and the monsters from the
ROM; Java and its compiler from the Android build's docker image. Pictures and data hold game graphics: keep OUTDIR in local/.
Each picture's line says what overlaps or runs off the page."""
import os, re, subprocess, sys
sys.stdout.reconfigure(encoding='utf8')
from PIL import Image
HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.dirname(HERE); SRC = ROOT + '/android/app/src/main/java/org/dwmthor/'
rom, out, script = (os.path.abspath(a) for a in sys.argv[1:4])
STATES = os.environ.get('DWM_STATES', os.path.dirname(rom))          # where diorama/ and debug/ are
EXE = ROOT + '/build/'
work = out + '/data'; os.makedirs(work + '/src', exist_ok=True); os.makedirs(work + '/files', exist_ok=True)
def put(name, text):
    p = f'{work}/src/{name}'; os.makedirs(os.path.dirname(p), exist_ok=True); open(p, 'w', encoding='utf8', newline='\n').write(text)

# the stubs, the two real classes (the letters written down for the checks) and DwmActivity's constants round plain values
for part in re.split(r'^= ', open(HERE + '/panel_shots/stubs.txt', encoding='utf8').read(), flags=re.M)[1:]:
    name, body = part.split('\n', 1); pkg, cls = name.strip().rsplit('.', 1)
    put(f'{pkg.replace(".", "/")}/{cls}.java', f'package {pkg};\n{body}')
ui = open(SRC + 'GameUi.java', encoding='utf8').read()
ui = ui.replace('        boolean animated;\n', '        boolean animated;\n        final List<Object[]> log = new ArrayList<>();\n', 1)
for n in ('text', 'textFaint', 'textInverse'):
    head = f'        void {n}(int x, int y, String s) {{\n            if (s == null || s.isEmpty()) return;\n'
    assert head in ui, n
    ui = ui.replace(head, head + '            log.add(new Object[] {x, y, s});\n')
put('org/dwmthor/GameUi.java', ui)
put('org/dwmthor/PanelPresentation.java', open(SRC + 'PanelPresentation.java', encoding='utf8').read())
put('org/dwmthor/Shots.java', open(HERE + '/panel_shots/Shots.java', encoding='utf8').read())
act = open(SRC + 'DwmActivity.java', encoding='utf8').read()
consts = re.findall(r'^    static final int (?:PAGE_|CMD_|SET_)[^;]*;', act, flags=re.M)
put('org/dwmthor/DwmActivity.java', 'package org.dwmthor;\nimport java.util.*; import java.nio.file.*;\npublic class DwmActivity extends android.app.Activity {\n' + '\n'.join(consts) + '''
  static final Map<String, String> pages = new HashMap<>(); static final List<Integer> commands = new ArrayList<>();
  static boolean battle; static int floor = -1, raStamp = 1, stamp; static String ra = "", want = "", list = read("list.txt"), toast = "";
  static String read(String n) { try { return Files.readString(Path.of(System.getProperty("data"), n)); } catch (Exception e) { throw new RuntimeException(e); } }
  static byte[] raw(String n) { try { return Files.readAllBytes(Path.of(System.getProperty("data"), n)); } catch (Exception e) { throw new RuntimeException(e); } }
  static final byte[] mons = raw("mons.bin"), tiles = raw("tiles.bin");
  static byte[] nativeAvatar(int s) { int n = 2 * 24 * 24 * 4; return (s + 1) * n > mons.length ? null : Arrays.copyOfRange(mons, s * n, (s + 1) * n); }
  static byte[] nativeUiTiles() { return tiles; }
  static boolean nativeUiPaletteInto(int[] c) { c[0] = c[1] = 0xffffda; c[2] = 0xde8400; c[3] = 0; return true; }
  static int nativeFloorKey() { return floor; }
  static boolean nativeInBattle() { return battle; }
  static final int INTRO_ON = 1, INTRO_TAP = 2, INTRO_LOGO = 4;
  static int intro; static int nativeIntro() { return intro; }
  static byte[] nativeLogo() { return Files.exists(Path.of(System.getProperty("data"), "title_logo.rgba")) ? raw("title_logo.rgba") : null; }
  static void nativeCommand(int c) { commands.add(c); if (c >= CMD_SET) set((c - CMD_SET) / 100, (c - CMD_SET) % 100); }
  static void set(int key, int v) { StringBuilder b = new StringBuilder(); for (String l : list.split("\\n")) { String[] f = l.split("\\t", -1); if (f[0].equals("" + key)) f[4] = "" + v; b.append(String.join("\\t", f)).append("\\n"); } list = b.toString(); }
  static void nativePanelRequest(int p, int a) { String w = p + "\\t" + a; if (!w.equals(want)) stamp++; want = w; }
  static int nativePanelStamp() { return stamp; }
  static String nativePanelText() { return pages.containsKey(want) ? want + "\\n" + pages.get(want) : null; }
  static int nativeRaStamp() { return raStamp; } static String nativeRaText() { return ra; }
  static String nativeTakeToasts() { String t = toast; toast = ""; return t; }
  static String nativePageList() { return list; }
  static String nativeSettings() { return "b_a=A\\nb_b=B\\nb_rewind=L1\\nb_text=R1\\nb_ff=R2\\nb_turbo=L2\\nb_flag=R3\\n"; }
  void openLogin() { } void openFiles() { }
  static List<Object[]> texts(GameUi.Page p) { return p.log; }
  static String overlaps(GameUi.Page p) {
    StringBuilder b = new StringBuilder();
    for (int i = 0; i < p.log.size(); i++) {
      Object[] s = p.log.get(i); int x = (Integer) s[0], y = (Integer) s[1], r = x + ((String) s[2]).length() * 8;
      if (r > p.width - 7 || x < 0) b.append(" [off the page: ").append(s[2]).append("]");
      for (int k = 0; k < i; k++) { Object[] t = p.log.get(k); int u = (Integer) t[0], v = (Integer) t[1];
        if (x < u + ((String) t[2]).length() * 8 && u < r && y < v + 8 && v < y + 8) b.append(" [").append(t[2]).append(" / ").append(s[2]).append("]"); } }
    return b.toString();
  }
}
''')

# the data
def headless(*a):
    r = subprocess.run([EXE + 'dwm-headless.exe', rom, *a], capture_output=True, timeout=60)
    if r.returncode: sys.exit(r.stderr.decode(errors='replace')[-500:])
    return r.stdout.decode('utf8', 'replace').replace('\r', '')
if not os.path.exists(work + '/mons.bin'):
    headless('--ui-dump', work + '/ui.png'); headless('--avatar-dump', work + '/mons.png')
    open(work + '/tiles.bin', 'wb').write(bytes((255 - v) // 85 for v in Image.open(work + '/ui.png').convert('L').tobytes()))
    im = Image.open(work + '/mons.png').convert('RGB'); b = bytearray()
    for sp in range(im.height // 24):
        for f in range(2):
            px = im.crop((f * 24, sp * 24, f * 24 + 24, sp * 24 + 24)).load()
            clear = {(x, y) for x in range(24) for y in range(24) if x in (0, 23) or y in (0, 23) if px[x, y] == (255, 255, 255)}
            todo = list(clear)                      # (the dump paints what is clear white: from the edge in)
            while todo:
                x, y = todo.pop()
                for q in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
                    if 0 <= q[0] < 24 and 0 <= q[1] < 24 and q not in clear and px[q] == (255, 255, 255): clear.add(q); todo.append(q)
            for y in range(24):
                for x in range(24): b += bytes(px[x, y]) + (b'\0' if (x, y) in clear else b'\xff')
    open(work + '/mons.bin', 'wb').write(b)
env = dict(os.environ, DWM_PAGE_LIST=work + '/list0.txt', SDL_AUDIO_DRIVER='dummy')
subprocess.run([EXE + 'dwm-thor.exe', rom, '--data', work + '/files', '--shot', f'2:{work}/x.png', '--touch', '14.6'], env=env, capture_output=True, timeout=60)
rows = [l.split('\t') for l in open(work + '/list0.txt', encoding='utf8').read().splitlines()]
rows = [r for r in rows if r[1] not in ('Full screen', 'Window', 'Sound', 'Quit')]          # (a PC's own)
open(work + '/list.txt', 'w', encoding='utf8', newline='\n').write('\n'.join('\t'.join(r) for r in rows) + '\n')

# {STATE:PAGE[:ARG][@FRAMES][+EXTRA ARGS]} in the script: a page's text from that state
IDS = {'party': 0, 'farm': 1, 'library': 2, 'breed': 3, 'map': 4}
def page(m):
    st, pg, arg, frames, extra = m.group(1), m.group(2), m.group(3) or '-1', m.group(4) or '2', (m.group(5) or '').split()
    t = headless('--state-in', f'{STATES}/{st}.state', '--frames', frames, *extra, '--panel', pg + (':' + arg if arg != '-1' else ''))
    name = re.sub(r'\W+', '_', m.group(0)); open(f'{work}/{name}.txt', 'w', encoding='utf8', newline='\n').write(t.split('---\n', 1)[1])
    return f'page {IDS[pg]} {arg} /out/data/{name}.txt'
text = re.sub(r'\{([\w/]+):(\w+)(?::(-?\d+))?(?:@(\d+))?(?:\+([^}]*))?\}', page, open(script, encoding='utf8').read())
open(work + '/steps.txt', 'w', encoding='utf8', newline='\n').write(text.replace('{out}', '/out/data'))
r = subprocess.run(['docker', 'run', '--rm', '-v', out.replace('\\', '/') + ':/out', 'oracles-android:latest', 'sh', '-c',
    'cd /out/data && rm -rf cls && mkdir cls && javac -encoding UTF-8 -nowarn -d cls $(find src -name "*.java") 2>&1 && '
    'java -Djava.awt.headless=true -Dfile.encoding=UTF-8 -Dfiles=/out/data/files -Ddata=/out/data -cp cls org.dwmthor.Shots steps.txt /out'],
    capture_output=True, text=True, encoding='utf8', errors='replace', timeout=170)
print(r.stdout[-6000:], r.stderr[-3000:]); sys.exit(r.returncode)
