#!/usr/bin/env python3
"""The Diorama flag reports (the port's flag mode: F9, R3 or the panel's FLAG button).

  python tools/tiles/flags.py scan     pull the reports not seen yet off the Thor (adb) into
                                       local/diorama-reports/, list the new ones to fix, and file each
                                       "Flag for manual modeling" one in tools/tiles/manual/ (a folder each)
  python tools/tiles/flags.py import FILE   the same for a tester's pasted reports (the panel's EXPORT
                                       FLAGS: a "DWM-FLAGS 1" block on their clipboard, sent in any
                                       message); FILE is the pasted text, - reads it from stdin
  python tools/tiles/flags.py list     the reports not marked fixed yet
  python tools/tiles/flags.py done BASE...   mark reports fixed (BASE: the name without -3d.png etc.)

A report is three files: BASE.txt (what the scene made of the block), BASE-3d.png and BASE-flat.png,
BASE = YYYYMMDD-HHMMSS-map<NN>-<reason>. A manual-modeling folder holds them as report.txt, 3d.png
and flat.png, with block.png (the flagged block and 16 pixels round it, from the map's sheet, or
from the game's frame on a dungeon floor, whose layout changes) and where.txt (the sheet and the
pixels to box in the studio's File > Open Sprite Sheet). Game graphics: never commit or upload
local/ or tools/tiles/manual/.

import: the block is the .txt of each report (the pictures can't go on a clipboard):
    DWM-FLAGS 1 / version: V / device: D / reports: N / === BASE, the report's text, ... / === END
Chat apps' quote marks, > prefixes, code fences, extra or doubled blank lines and Windows line ends
are taken off; several blocks in one file are fine. Each new report becomes BASE.txt with BASE.from
beside it (version, device, when imported); reports already there are skipped. Then the two
pictures are made again on this machine where they can be: the party warped to the report's map
and position from local/diorama/throne.state (local/diorama/warp.py, as scene.py states does), 300 frames
in dwm-headless (BASE-flat.png, the game's frame) and the app's Diorama render, hidden (BASE-3d.png:
the scene round the player, without the lit block). A dungeon floor (a random layout) or a missing
ROM, state or build is skipped with the reason. --no-render skips them all.

adb: --adb PATH, else $DWM_ADB, else adb on the PATH; the device: --serial, else $ANDROID_SERIAL,
else the first one attached.
"""
import argparse
import datetime
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
INBOX = os.path.join(ROOT, "local", "diorama-reports")
MANUAL = os.path.join(HERE, "manual")
SHEETS = os.path.join(HERE, "sheets", "maps")
PKG = "org.dwmthor"
NAME = re.compile(r"^(\d{8}-\d{6})-map([0-9a-f]{2})-(.+)$")
PARTS = (".txt", "-3d.png", "-flat.png")
ROM = os.path.join(ROOT, "local", "dwm.gbc")
BASE_STATE = os.path.join(ROOT, "local", "diorama", "throne.state")
WARP = os.path.join(ROOT, "local", "diorama", "warp.py")
HEADLESS = os.path.join(ROOT, "build-win", "dwm-headless.exe")
APP = os.path.join(ROOT, "build-win", "dwm-thor.exe")


def fixed_path():
    return os.path.join(INBOX, "fixed.txt")


def adb_cmd(args):
    exe = args.adb or os.environ.get("DWM_ADB") or shutil.which("adb")
    if not exe:
        sys.exit("no adb: pass --adb or set DWM_ADB")
    serial = args.serial or os.environ.get("ANDROID_SERIAL")
    if not serial:
        out = subprocess.run([exe, "devices"], capture_output=True, text=True).stdout
        devs = [l.split()[0] for l in out.splitlines()[1:] if l.strip().endswith("device")]
        if not devs:
            sys.exit("no device attached (adb connect the Thor first)")
        serial = devs[0]
    return [exe, "-s", serial]


def remote_bases(adb):
    r = subprocess.run(adb + ["exec-out", "run-as", PKG, "ls", "files/diorama-reports"], capture_output=True)
    names = r.stdout.decode("utf-8", "replace").split()
    bases = set()
    for n in names:
        for p in PARTS:
            if n.endswith(p):
                bases.add(n[: -len(p)])
    return sorted(b for b in bases if NAME.match(b))


def pull(adb, base):
    os.makedirs(INBOX, exist_ok=True)
    for p in PARTS:
        r = subprocess.run(adb + ["exec-out", "run-as", PKG, "cat", f"files/diorama-reports/{base}{p}"], capture_output=True)
        if r.returncode == 0 and r.stdout:
            with open(os.path.join(INBOX, base + p), "wb") as f:
                f.write(r.stdout)


def info(base):
    """what the report says: reason, map, the block's map pixels, fixed map or floor, camera, player"""
    m = NAME.match(base)
    d = {"base": base, "when": m.group(1), "map": m.group(2), "reason": m.group(3)}
    try:
        text = open(os.path.join(INBOX, base + ".txt"), encoding="utf-8", errors="replace").read()
    except OSError:
        return d
    d["label"] = (re.search(r"^(?:Diorama|HD-2D) flag: (.+?) \(", text, re.M) or [None, d["reason"]])[1]
    b = re.search(r"flagged block: (\d+),(\d+) \(map pixels (\d+)\.\.\d+, (\d+)\.\.\d+\)", text)
    if b:
        d["block"] = (int(b.group(3)), int(b.group(4)))
    d["floor"] = "floor layout" in text
    c = re.search(r"camera: the screen's top-left at map pixel (-?\d+),(-?\d+)", text)
    if c:
        d["camera"] = (int(c.group(1)), int(c.group(2)))
    p = re.search(r"^player: map pixel (-?\d+),(-?\d+)", text, re.M)
    if p:
        d["player"] = (int(p.group(1)), int(p.group(2)))
    try:
        src = open(os.path.join(INBOX, base + ".from"), encoding="utf-8").read()
        dev = re.search(r"^device: (.*)$", src, re.M)
        ver = re.search(r"^version: (.*)$", src, re.M)
        d["from"] = ", ".join(x for x in ((dev and dev[1]), (ver and "version " + ver[1])) if x)
    except OSError:
        pass
    return d


def file_manual(d):
    """a folder in tools/tiles/manual/ for a "Flag for manual modeling" report"""
    from PIL import Image
    out = os.path.join(MANUAL, d["base"])
    os.makedirs(out, exist_ok=True)
    for p, name in zip(PARTS, ("report.txt", "3d.png", "flat.png")):
        src = os.path.join(INBOX, d["base"] + p)
        if os.path.exists(src):
            shutil.copyfile(src, os.path.join(out, name))
    where = [f"Flag for manual modeling, {d['when']}, map {d['map']}"]
    if d.get("from"):
        where.append(f"from a tester: {d['from']} (pictures made again here, not the device's)")
    if "block" in d:
        x, z = d["block"]
        sheet = os.path.join(SHEETS, f"map{d['map']}.png")
        if not d.get("floor") and os.path.exists(sheet):
            im = Image.open(sheet)
            box = (max(0, x - 16), max(0, z - 16), min(im.width, x + 32), min(im.height, z + 32))
            im.crop(box).save(os.path.join(out, "block.png"))
            where += [f"sheet: tools/tiles/sheets/maps/map{d['map']}.png (File > Open Sprite Sheet in the studio)",
                      f"flagged block: pixels {x},{z}, 16 x 16 (tiles {x // 8},{z // 8} to {x // 8 + 1},{z // 8 + 1})",
                      f"block.png: pixels {box[0]},{box[1]} to {box[2]},{box[3]} of that sheet: box the whole piece round it"]
        elif "camera" in d and os.path.exists(os.path.join(out, "flat.png")):
            im = Image.open(os.path.join(out, "flat.png"))
            sx, sz = x - d["camera"][0], z - d["camera"][1]
            box = (max(0, sx - 16), max(0, sz - 16), min(im.width, sx + 32), min(im.height, sz + 32))
            if box[0] < box[2] and box[1] < box[3]:
                im.crop(box).save(os.path.join(out, "block.png"))
            where += ["a dungeon floor (its layout changes): block.png is from the game's frame (flat.png)",
                      f"flagged block: map pixels {x},{z}, 16 x 16; on the frame at {sx},{sz}"]
    with open(os.path.join(out, "where.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(where) + "\n")
    return out


def fixed():
    try:
        return set(open(fixed_path(), encoding="utf-8").read().split())
    except OSError:
        return set()


def describe(d):
    blk = f" block {d['block'][0]},{d['block'][1]}" if "block" in d else ""
    src = f" [{d['from']}]" if d.get("from") else ""
    return f"{d['base']}: {d.get('label', d['reason'])}, map {d['map']}{' (floor)' if d.get('floor') else ''}{blk}{src}"


# --- import ------------------------------------------------------------------------------------------

QUOTES = "\"'`\u201c\u201d\u2018\u2019\u00ab\u00bb"
HEADER = re.compile(r"DWM-FLAGS\s+(\d+)")
SECTION = re.compile(r"^===\s*(\S+)")


def clean(raw):
    """the pasted text as plain lines: no BOM, zero-width or non-breaking spaces, CR, quote prefixes,
    code fences or curly quotes"""
    t = raw.replace("\ufeff", "").replace("\r\n", "\n").replace("\r", "\n")
    for zw in ("\u200b", "\u200c", "\u200d", "\u2060"):
        t = t.replace(zw, "")
    t = t.replace("\u00a0", " ").replace("\u2018", "'").replace("\u2019", "'").replace("\u201c", '"').replace("\u201d", '"')
    out = []
    for line in t.split("\n"):
        line = re.sub(r"^\s*(?:>\s?)+", "", line).rstrip()      # "> " quoting, at any depth
        if re.fullmatch(r"\s*```\w*\s*", line) or re.fullmatch(r"\s*~~~\w*\s*", line):
            continue                                            # code fences
        out.append(line)
    return out


def tidy_body(lines):
    """a report's lines back as the device wrote them: doubled spacing undone, runs of blank lines
    made one, no quote mark left over at the start or end"""
    while lines and not lines[0].strip():
        lines.pop(0)
    while lines and not lines[-1].strip():
        lines.pop()
    if lines:
        lines[0] = lines[0].lstrip(QUOTES)
        lines[-1] = lines[-1].rstrip(QUOTES).rstrip()
    filled = [bool(l.strip()) for l in lines]
    doubled = sum(filled) >= 4 and not any(a and b for a, b in zip(filled, filled[1:]))
    out, run = [], 0
    for l, f in zip(lines, filled):
        if not f:
            run += 1
            continue
        if run:
            keep = (run - 1) // 2 if doubled else 1
            out += [""] * min(keep, 1)
        run = 0
        out.append(l)
    return "\n".join(out) + "\n" if out else ""


def parse(raw):
    """[(meta, base, text)] from a pasted block (or several)"""
    meta, reports = {}, []
    cur, body = None, []

    def close():
        if cur:
            reports.append((dict(meta), cur, tidy_body(body)))

    for line in clean(raw):
        h = HEADER.search(line)
        if h and not SECTION.match(line.strip(QUOTES + " ")):
            close()
            cur, body = None, []
            meta = {"format": h.group(1)}
            continue
        s = SECTION.match(line.strip().lstrip(QUOTES))
        if s:
            close()
            cur, body = None, []
            name = s.group(1).strip(QUOTES)
            if name.upper() == "END":
                continue
            if NAME.match(name):
                cur = name
            else:
                print(f"  skipped a section named {name!r} (not a report's name)")
            continue
        if cur is None:
            m = re.match(r"^\s*(version|device|reports):\s*(.*?)[\s" + re.escape(QUOTES) + r"]*$", line)
            if m and m.group(1) != "reports":
                meta[m.group(1)] = m.group(2)
            continue
        body.append(line)
    close()
    return reports


def render_report(d):
    """BASE-flat.png and BASE-3d.png made again on this machine; None, or why not"""
    if d.get("floor"):
        return "a dungeon floor: its layout is random, so it can't be made again"
    if "player" not in d:
        return "the report has no player position"
    for path, what in ((ROM, "the ROM (local/dwm.gbc)"), (BASE_STATE, "local/diorama/throne.state"), (WARP, "local/diorama/warp.py"),
                       (HEADLESS, "build-win/dwm-headless.exe"), (APP, "build-win/dwm-thor.exe")):
        if not os.path.exists(path):
            return f"no {what}"
    base = os.path.join(INBOX, d["base"])
    px, py = d["player"]
    tmp = tempfile.mkdtemp(prefix="dwm-flag-")
    try:
        w, st = os.path.join(tmp, "w.state"), os.path.join(tmp, "s.state")
        subprocess.run([sys.executable, WARP, BASE_STATE, w, str(int(d["map"], 16)), "0", str(px), str(py)], check=True,
                       capture_output=True, timeout=60)
        subprocess.run([HEADLESS, ROM, "--state-in", w, "--frames", "300", "--state-out", st, "--shot", "299:" + base + "-flat.png"],
                       capture_output=True, timeout=300)
        if not os.path.exists(st):
            return "dwm-headless made no state"
        env = dict(os.environ)
        env.pop("DWM_DIORAMA_VIEW", None)
        # --shot opens the window hidden; a data folder of its own (the app writes resume.state there)
        subprocess.run([APP, ROM, "--no-resume", "--data", os.path.join(tmp, "data"), "--state", st, "--diorama", "--size", "1280x720",
                        "--shot", "60:" + base + "-3d.png"], env=env, capture_output=True, timeout=300)
        missing = [p for p in ("-flat.png", "-3d.png") if not os.path.exists(base + p)]
        if missing:
            return "no " + " or ".join(p[1:] for p in missing) + " came out"
        return None
    except (subprocess.SubprocessError, OSError) as e:
        return f"{type(e).__name__}: {e}"
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def do_import(args):
    raw = sys.stdin.buffer.read() if args.file == "-" else open(args.file, "rb").read()
    raw = raw.decode("utf-8-sig", "replace") if not raw.startswith((b"\xff\xfe", b"\xfe\xff")) else raw.decode("utf-16")
    reports = parse(raw)
    if not reports:
        sys.exit("no flag reports in it (it should start with DWM-FLAGS and have a === line per report)")
    os.makedirs(INBOX, exist_ok=True)
    new, old = [], 0
    for meta, base, text in reports:
        path = os.path.join(INBOX, base + ".txt")
        if os.path.exists(path) or base in (b for _, b in new):
            old += 1
            continue
        if not text.startswith(("Diorama flag:", "HD-2D flag:")):
            print(f"  note: {base} doesn't start with 'Diorama flag:' (cut short in the paste?)")
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        with open(os.path.join(INBOX, base + ".from"), "w", encoding="utf-8", newline="\n") as f:
            f.write(f"version: {meta.get('version', '?')}\ndevice: {meta.get('device', '?')}\n"
                    f"imported: {datetime.datetime.now():%Y-%m-%d %H:%M} from "
                    f"{'stdin' if args.file == '-' else os.path.basename(args.file)}\n")
        new.append((meta, base))
    print(f"{len(reports)} report(s) in the paste: {len(new)} new, {old} already here")
    if not new:
        return
    to_fix, manual, skipped = [], [], []
    for meta, b in new:
        d = info(b)
        if not args.no_render:
            why = render_report(d)
            if why:
                skipped.append((b, why))
        if d["reason"] == "manual-model":
            manual.append((d, file_manual(d)))
        else:
            to_fix.append(d)
    for d in to_fix:
        print("  to fix  " + describe(d))
    for d, out in manual:
        print("  manual  " + describe(d) + " -> " + os.path.relpath(out, ROOT))
    if args.no_render:
        print("pictures: not made (--no-render)")
    else:
        print(f"pictures made again for {len(new) - len(skipped)} of {len(new)}" + (":" if skipped else ""))
        for b, why in skipped:
            print(f"  no pictures for {b}: {why}")


def main():
    global INBOX, MANUAL
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=["scan", "import", "list", "done"])
    ap.add_argument("bases", nargs="*", help="done: the reports' names; import: the pasted file (- for stdin)")
    ap.add_argument("--adb")
    ap.add_argument("--serial")
    ap.add_argument("--no-render", action="store_true", help="import: don't make the pictures again")
    ap.add_argument("--inbox", help="the reports' folder (local/diorama-reports; another for tests)")
    ap.add_argument("--manual", help="the manual-modeling folder (tools/tiles/manual; another for tests)")
    args = ap.parse_args()
    if args.inbox:
        INBOX = os.path.abspath(args.inbox)
    if args.manual:
        MANUAL = os.path.abspath(args.manual)
    if args.cmd == "done":
        os.makedirs(INBOX, exist_ok=True)
        with open(fixed_path(), "a", encoding="utf-8") as f:
            for b in args.bases:
                f.write(b + "\n")
        return
    if args.cmd == "import":
        if len(args.bases) != 1:
            sys.exit("import FILE (or - for stdin)")
        args.file = args.bases[0]
        do_import(args)
        return
    if args.cmd == "list":
        done = fixed()
        bases = sorted({n[: -len(p)] for n in os.listdir(INBOX) for p in PARTS if n.endswith(p)} if os.path.isdir(INBOX) else [])
        for b in bases:
            if NAME.match(b) and b not in done:
                d = info(b)
                print(("MANUAL " if d["reason"] == "manual-model" else "to fix ") + describe(d))
        return
    adb = adb_cmd(args)
    new = [b for b in remote_bases(adb) if not os.path.exists(os.path.join(INBOX, b + ".txt"))]
    if not new:
        print("no new flags")
        return
    to_fix, manual = [], []
    for b in new:
        pull(adb, b)
        d = info(b)
        if d["reason"] == "manual-model":
            manual.append((d, file_manual(d)))
        else:
            to_fix.append(d)
    print(f"{len(new)} new flag(s)")
    for d in to_fix:
        print("  to fix  " + describe(d))
    for d, out in manual:
        print("  manual  " + describe(d) + " -> " + os.path.relpath(out, ROOT))


if __name__ == "__main__":
    main()
