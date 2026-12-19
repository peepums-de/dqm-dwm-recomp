#!/usr/bin/env python3
"""Find which converted routines are safe to run as C in real play.

    python tools/verify_hooks.py ROM [--sav SAV] [--frames N] [--seed S] [--jobs J] [--write]
    python tools/verify_hooks.py ROM --replay RECORDING [--frames N] ...
    python tools/verify_hooks.py ROM --state STATE [--frames N] [--seed S] ...

The play is random input from the battery save (--sav), a recording of real play the app made
(--replay: recordings/NAME.state and NAME.inputs from the app's data folder; every frame of it unless
--frames is less), or random input from a saved state (--state: a save-state slot at some point in
the game, to reach places random input from the start never does).

1. A reference run with every hook off writes a hash of memory after each frame.
2. A shadow run lists the routines that were called, and any whose results differ from the
   original's (those are broken outright).
3. The called routines then run in `adopt` mode: the original code with its exact timing, but the
   C's registers left behind when it returns. If that run's memory matches the reference on every
   frame, nothing the play reached depends on a register the C leaves differently. All of them
   are adopted in one run; a group that differs is split in halves until each routine that makes
   a difference is found alone, and the ones that pass are run together once more (in `on` mode
   they all run together), so a few runs do the work of one per routine.

Steps 1 and 2 run at the same time.

With --write, the routines that pass every step are written to src/hooks/verified.txt, the list
the apps enable in `on` mode. Routines the play never called stay off: nobody has seen them run.
Several seeds and saves can be combined by running this repeatedly with --merge.
"""
import argparse
import concurrent.futures
import json
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
EXE = os.path.join(ROOT, "build-win", "dwm-headless.exe" if os.name == "nt" else "dwm-headless")
VERIFIED = os.path.join(ROOT, "src", "hooks", "verified.txt")
# Routines a play has shown wrong at least once. A later play that happens to miss the case would
# otherwise put them back with --merge; this list keeps them off until someone removes the line.
EXCLUDED = os.path.join(ROOT, "src", "hooks", "excluded.txt")


def read_names(path):
    if not os.path.exists(path):
        return set()
    with open(path) as f:
        return {l.split("#")[0].strip() for l in f if l.split("#")[0].strip()}


RUN_LIMIT = 900   # seconds; a run takes about 2 minutes. C that spins on a byte only
                  # an interrupt sets (SendLinkSyncByte) would otherwise hang the check.


def run(args):
    try:
        r = subprocess.run([EXE] + args, capture_output=True, text=True, timeout=RUN_LIMIT)
    except subprocess.TimeoutExpired as e:   # subprocess.run kills the child
        out = (e.stdout or "") + (e.stderr or "")
        if isinstance(out, bytes):
            out = out.decode(errors="replace")
        return -1, out + "\nverify_hooks: run passed %d s, stopped (a hook that never returns?)\n" % RUN_LIMIT
    return r.returncode, r.stdout + r.stderr


def first_diff(a, b):
    with open(a) as fa, open(b) as fb:
        for la, lb in zip(fa, fb):
            if la != lb:
                return int(la.split()[0])
    return None


def search(names, diff, adopt):
    """Splits a group that differs (at frame `diff`) until each routine to blame is alone.
    Returns {name: first differing frame} for those."""
    if len(names) == 1:
        return {names[0]: diff}
    halves = [names[:len(names) // 2], names[len(names) // 2:]]
    with concurrent.futures.ThreadPoolExecutor(2) as ex:
        diffs = list(ex.map(adopt, halves))
    bad = {}
    for half, d in zip(halves, diffs):
        if d is not None:
            bad.update(search(half, d, adopt))
    if not bad:
        # each half passes, the two together do not: routines in both halves make the difference
        # only together. Find one in the right half that, added to the left half, makes it, and
        # drop that one (adopt_groups tries the rest again).
        left, right = halves
        lo, hi = 0, len(right)        # left + right[:lo] passes, left + right[:hi] differs
        while hi - lo > 1:
            mid = (lo + hi) // 2
            d = adopt(left + right[:mid])
            if d is None:
                lo = mid
            else:
                hi, diff = mid, d
        bad = {right[hi - 1]: diff}
    return bad


def adopt_groups(names, adopt):
    """Adopts all of `names` at once; while that run differs, finds the routines to blame and
    tries the rest together again. Returns {name: first differing frame} for the ones that fail.
    `adopt(names)` gives the first frame whose memory differs, or None."""
    failed = {}
    passing = list(names)
    while passing:
        diff = adopt(passing)
        if diff is None:
            break
        failed.update(search(passing, diff, adopt))
        passing = [n for n in passing if n not in failed]
    return failed


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("rom")
    ap.add_argument("--sav")
    ap.add_argument("--frames", type=int)
    ap.add_argument("--replay", help="a recording the app made (NAME, NAME.state or NAME.inputs)")
    ap.add_argument("--state", help="start from this save state, then random input")
    ap.add_argument("--seed", type=int, default=7)
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    ap.add_argument("--write", action="store_true", help="write src/hooks/verified.txt")
    ap.add_argument("--merge", action="store_true", help="keep routines already in verified.txt")
    ap.add_argument("--random-keys", help="random input from only these buttons (a+up+down: menus without B)")
    ap.add_argument("--reopen", help="dwm-headless --reopen: bytes that open a service again whenever the field is quiet")
    ap.add_argument("--reopen-wait", type=int, help="quiet frames before the next --reopen set (60)")
    ap.add_argument("--headless-args", help="more dwm-headless arguments, space separated (--force-actions ..., --press ...)")
    ap.add_argument("--result", help="write this play's findings as JSON ({ok, bad}) for tools/verify_all.py")
    a = ap.parse_args()

    tmp = tempfile.mkdtemp(prefix="dwm-verify-")
    if a.replay:
        rec = a.replay
        for ext in (".state", ".inputs"):
            if rec.endswith(ext):
                rec = rec[:-len(ext)]
        frames = (os.path.getsize(rec + ".inputs") - 9) // 2
        if a.frames:
            frames = min(frames, a.frames)
        base = [a.rom, "--frames", str(frames), "--replay", rec]
    elif a.state:
        base = [a.rom, "--frames", str(a.frames or 20000), "--state-in", a.state, "--random", "0:%d" % a.seed]
        if a.random_keys:
            base += ["--random-keys", a.random_keys]
        if a.reopen:
            base += ["--reopen", a.reopen]
        if a.reopen_wait:
            base += ["--reopen-wait", str(a.reopen_wait)]
        if a.headless_args:
            base += a.headless_args.split()
    else:
        base = [a.rom, "--frames", str(a.frames or 20000), "--press", "900:start", "--press", "1200:a",
                "--press", "1500:a", "--random", "2400:%d" % a.seed]
        if a.sav:
            base += ["--sav", a.sav]
    ref = os.path.join(tmp, "ref.txt")
    js = os.path.join(tmp, "shadow.json")
    with concurrent.futures.ThreadPoolExecutor(2) as ex:
        f_ref = ex.submit(run, base + ["--hooks", "off", "--hashlog", ref])
        f_shadow = ex.submit(run, base + ["--hooks", "shadow", "--json", js])
        code, out = f_ref.result()
        f_shadow.result()
    for line in out.strip().splitlines()[:2]:
        print("reference: " + line)
    with open(js) as f:
        stats = json.load(f)
    # every routine the play reached, compared or not: one that always leaves by returning past
    # its caller (a state step that pops its caller's return) is never compared in shadow, but
    # adopt (the C in its place, the machine compared frame by frame) still decides it
    called = [s for s in stats if s["calls"] > 0]
    broken = {s["name"]: s["first"] for s in stats if s["mismatches"] > 0}
    print("shadow: %d routines called, %d with wrong results" % (len(called), len(broken)))
    for n, why in broken.items():
        print("  WRONG %s: %s" % (n, why))

    runs = [0]

    def adopt(names):
        """First frame whose memory differs with these routines adopted together, or None."""
        runs[0] += 1
        log = os.path.join(tmp, "adopt_%d.txt" % runs[0])
        only = log[:-4] + "_only.txt"             # a file: thousands of names pass a command line's length
        with open(only, "w") as f:
            f.write("\n".join(names))
        run(base + ["--hooks", "adopt", "--only", "@" + only, "--hashlog", log])
        diff = first_diff(ref, log)
        print("adopt run %d: %d routines, %s" % (runs[0], len(names), "same" if diff is None else "differs from frame %d" % diff))
        os.remove(log)
        os.remove(only)
        return diff

    candidates = [s["name"] for s in called if s["name"] not in broken]
    # adopt with nothing adopted must be the reference run: if it isn't, the play itself differs
    # between modes (12-18: test pokes that waited for no open call) and every group would fail,
    # a search of hours that blames every routine
    d0 = adopt([])
    if d0 is not None:
        sys.exit("verify_hooks: adopt with no routine adopted differs from off at frame %d: the play "
                 "is not the same in both modes, nothing to search" % d0)
    failed = adopt_groups(candidates, adopt)
    results = {n: failed.get(n) for n in candidates}
    for name in candidates:
        diff = results[name]
        print("  %-34s %s" % (name, "ok" if diff is None else "memory differs from frame %d" % diff))
    print("adopt: %d runs for %d routines" % (runs[0], len(candidates)))
    ok = sorted(n for n, d in results.items() if d is None)
    print("%d of %d called routines are safe as C in this play" % (len(ok), len(called)))

    # For each routine that is not, which register (or the flags) do its callers read afterwards?
    # Adopting one register at a time shows which one makes the difference.
    def reg_test(job):
        name, reg, upto = job
        log = os.path.join(tmp, "adopt_%s_%s.txt" % (name, reg))
        args = list(base)
        args[args.index("--frames") + 1] = str(upto + 60)
        run(args + ["--hooks", "adopt", "--only", name, "--adopt-regs", reg, "--hashlog", log])
        return name, reg, first_diff(ref, log)

    jobs = [(n, r, d) for n, d in results.items() if d is not None for r in "AFBCDEHL"]
    needs = {}
    with concurrent.futures.ThreadPoolExecutor(a.jobs) as ex:
        for name, reg, diff in ex.map(reg_test, jobs):
            if diff is not None:
                needs.setdefault(name, []).append(reg)
    for name in sorted(needs):
        regs = "".join(r for r in "AFBCDEHL" if r in needs[name])
        print("  %-34s callers read %s after it returns (%s)" % (
            name, regs, "the flags" if regs == "F" else "not in its @out" if "F" not in regs else "flags and registers"))
    for name in sorted(n for n, d in results.items() if d is not None and n not in needs):
        print("  %-34s no single register explains it (a combination, or timing)" % name)
    if a.result:
        bad = sorted(set(broken) | {n for n, d in results.items() if d is not None})
        with open(a.result, "w", newline="\n") as f:
            json.dump({"ok": ok, "bad": bad, "wrong": broken, "called": sorted(s["name"] for s in called)}, f, indent=1)
    if a.write:
        keep = set()
        if a.merge and os.path.exists(VERIFIED):
            with open(VERIFIED) as f:
                keep = {l.split("#")[0].strip() for l in f if l.split("#")[0].strip()}
        keep -= set(broken) | {n for n, d in results.items() if d is not None}
        keep |= set(ok)
        keep -= read_names(EXCLUDED)
        with open(VERIFIED, "w", newline="\n") as f:
            f.write("# Converted routines that run as C in `on` mode, one per line.\n"
                    "# Written by tools/verify_hooks.py: each was called in recorded play, gave the\n"
                    "# original's results, and left no difference the game could see.\n")
            for n in sorted(keep):
                f.write(n + "\n")
        print("wrote %s (%d routines)" % (os.path.relpath(VERIFIED, ROOT), len(keep)))


if __name__ == "__main__":
    main()
