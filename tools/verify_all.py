#!/usr/bin/env python3
"""Run every verify play at the same time and write src/hooks/verified.txt once.

    python tools/verify_all.py ROM [--sav local/sameboy.sav] [--frames 20000] [--parallel N]
                               [--only NAME,NAME] [--merge] [--no-write]

The plays (each one tools/verify_hooks.py run, independent of the others):
  seed7, seed11, seed2   random input from the start (with --sav, the battery save)
  battle1, enc_6740      random input from local/diorama/battle1.state and enc_6740.state
  the debug plays        tools/debug_plays.py's states and recordings (local/debug/)
Each writes local/verify/NAME.log and NAME.json ({ok, bad}). Afterwards the list is every routine
some play found safe, minus every routine any play found wrong (wrong in one play is enough to keep
it off), minus src/hooks/excluded.txt. --merge starts from the current list instead of from nothing
(the old list's routines stay unless a play found them wrong).

Each play is two processes at first (reference and shadow), then one, so --parallel defaults to half
the CPU threads. A sequential run of the same plays took 45-60 minutes on 12-17.
"""
import argparse
import concurrent.futures
import json
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import debug_plays  # noqa: E402
from verify_hooks import EXCLUDED, VERIFIED, read_names  # noqa: E402

OUT = os.path.join(ROOT, "local", "verify")


def plays(a):
    """name -> verify_hooks arguments (after the ROM)."""
    sav = ["--sav", a.sav] if a.sav else []
    frames = ["--frames", str(a.frames)]
    p = {}
    for seed in (7, 11, 2):
        p["seed%d" % seed] = frames + ["--seed", str(seed)] + sav
    for st in ("battle1", "enc_6740"):
        p[st] = frames + ["--state", os.path.join(ROOT, "local", "diorama", st + ".state")]
    for n in debug_plays.PLAYS:
        if n in debug_plays.RECORDINGS:
            p[n] = ["--replay", os.path.join(debug_plays.OUT, n)]
        else:
            p[n] = frames + ["--state", os.path.join(debug_plays.OUT, n + ".state")] + debug_plays.VERIFY_ARGS.get(n, [])
    return p


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("rom")
    ap.add_argument("--sav", help="battery save for the seed plays (local/sameboy.sav)")
    ap.add_argument("--frames", type=int, default=20000)
    ap.add_argument("--parallel", type=int, default=max(1, (os.cpu_count() or 4) // 2))
    ap.add_argument("--only", help="comma-separated play names")
    ap.add_argument("--merge", action="store_true", help="start from the current verified.txt")
    ap.add_argument("--no-write", action="store_true", help="report only; leave verified.txt alone")
    ap.add_argument("--reuse", action="store_true",
                    help="take a play's existing local/verify/NAME.json instead of running it (a merge after a run that wasn't written)")
    a = ap.parse_args()

    todo = plays(a)
    if a.only:
        want = a.only.split(",")
        missing = [n for n in want if n not in todo]
        if missing:
            ap.error("unknown plays: %s (known: %s)" % (", ".join(missing), ", ".join(todo)))
        todo = {n: todo[n] for n in want}
    os.makedirs(OUT, exist_ok=True)
    before = read_names(VERIFIED) if os.path.exists(VERIFIED) else set()
    t0 = time.time()

    def one(item):
        name, args = item
        log, res = os.path.join(OUT, name + ".log"), os.path.join(OUT, name + ".json")
        if a.reuse and os.path.exists(res):
            with open(res) as f:
                return name, json.load(f), 0.0
        if os.path.exists(res):
            os.remove(res)
        start = time.time()
        with open(log, "w") as f:
            # --jobs 2: the register tests after a failed adopt run spread over a few threads only
            subprocess.run([sys.executable, "-u", os.path.join(HERE, "verify_hooks.py"), a.rom] + args +
                           ["--jobs", "2", "--result", res], stdout=f, stderr=subprocess.STDOUT)
        took = time.time() - start
        if not os.path.exists(res):
            return name, None, took
        with open(res) as f:
            return name, json.load(f), took

    results = {}
    with concurrent.futures.ThreadPoolExecutor(a.parallel) as ex:
        for name, r, took in ex.map(one, todo.items()):
            results[name] = r
            if r is None:
                print("%-14s FAILED after %.0fs (see local/verify/%s.log)" % (name, took, name), flush=True)
                continue
            print("%-14s %4d ok, %2d wrong (%.0fs)" % (name, len(r["ok"]), len(r["bad"]), took), flush=True)
            for n, why in sorted(r["wrong"].items()):
                print("%-14s   WRONG %s: %s" % ("", n, why[:110]), flush=True)

    failed = [n for n, r in results.items() if r is None]
    ok = set().union(*(r["ok"] for r in results.values() if r))
    bad = set().union(*(r["bad"] for r in results.values() if r))
    keep = (set(before) if a.merge else set()) | ok
    keep -= bad
    keep -= read_names(EXCLUDED)
    print("all plays: %.0fs; %d safe somewhere, %d wrong somewhere, %d in the list" % (
        time.time() - t0, len(ok), len(bad), len(keep)))
    print("lost: " + " ".join(sorted(before - keep)))
    print("new:  " + " ".join(sorted(keep - before)))
    if failed:
        print("not written: %s failed" % ", ".join(failed))
        return 1
    if not a.no_write:
        with open(VERIFIED, "w", newline="\n") as f:
            f.write("# Converted routines that run as C in `on` mode, one per line.\n"
                    "# Written by tools/verify_all.py (tools/verify_hooks.py per play): each was called in\n"
                    "# play, gave the original's results, and left no difference the game could see.\n")
            for n in sorted(keep):
                f.write(n + "\n")
        print("wrote %s (%d routines)" % (os.path.relpath(VERIFIED, ROOT), len(keep)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
