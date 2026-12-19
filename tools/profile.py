#!/usr/bin/env python3
"""Where the game's time goes, routine by routine: which to convert to C next.

    python tools/profile.py ROM [--sav SAV | --state STATE | --replay RECORDING] [--frames N]
                            [--seed S] [--hooks off|on] [--top N] [--unconverted]

Runs dwm-headless with --profile on the same kind of play as tools/verify_hooks.py (random input
from the battery save, from a state, or a recording of real play) and prints the routines that took
the most machine cycles themselves (not counting the routines they call), with:

    calls     how often it was called (or jumped into, as FarCall does)
    self %    its own share of all the cycles
    incl %    its share with everything it calls
    cyc/call  its own cycles a call
    hook      C = converted, V = converted and verified (on in `on` mode), blank = not converted

With --hooks on, the verified routines run as C and take almost no cycles, so the table shows what
is left. --unconverted lists only routines the decomp hasn't converted yet.
"""
import argparse
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
EXE = os.path.join(ROOT, "build-win", "dwm-headless.exe" if os.name == "nt" else "dwm-headless")
SYMBOLS = os.path.join(ROOT, "ref", "dwm-decomp", "config", "symbols.txt")


def load_names():
    names = {}
    with open(SYMBOLS, encoding="utf-8") as f:
        for line in f:
            if line.startswith("#") or " kind:function" not in line or " addr:" not in line:
                continue
            name = line.split()[0]
            bank, addr = line.split(" addr:")[1].split()[0].split(":")
            bank, addr = int(bank, 16), int(addr, 16)
            names[(0 if addr < 0x4000 else bank, addr)] = name
    return names


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("rom")
    ap.add_argument("--sav")
    ap.add_argument("--state")
    ap.add_argument("--replay")
    ap.add_argument("--frames", type=int)
    ap.add_argument("--seed", type=int, default=7)
    ap.add_argument("--hooks", default="off", choices=["off", "on"])
    ap.add_argument("--top", type=int, default=40)
    ap.add_argument("--unconverted", action="store_true")
    a = ap.parse_args()

    if a.replay:
        args = [a.rom, "--replay", a.replay] + (["--frames", str(a.frames)] if a.frames else [])
    elif a.state:
        args = [a.rom, "--frames", str(a.frames or 20000), "--state-in", a.state, "--random", "0:%d" % a.seed]
    else:
        args = [a.rom, "--frames", str(a.frames or 20000), "--press", "900:start", "--press", "1200:a",
                "--press", "1500:a", "--random", "2400:%d" % a.seed] + (["--sav", a.sav] if a.sav else [])
    out = os.path.join(tempfile.mkdtemp(prefix="dwm-profile-"), "profile.tsv")
    r = subprocess.run([EXE] + args + ["--hooks", a.hooks, "--profile", out, "--symbols", SYMBOLS],
                       capture_output=True, text=True)
    sys.stdout.write(r.stdout)
    if r.returncode or not os.path.exists(out):
        sys.stderr.write(r.stderr)
        return 1

    names = load_names()
    rows = []
    with open(out) as f:
        for line in f:
            where, calls, incl, self_, hook = line.rstrip("\n").split("\t")
            if where == "--:----":
                name, key = "(outside any call)", None
            else:
                bank, addr = (int(x, 16) for x in where.split(":"))
                key = (bank, addr)
                name = names.get(key, "func_%02x_%04x" % key if addr < 0x8000 else "(RAM %04x)" % addr)
            rows.append((name, where, int(calls), int(incl), int(self_), "" if hook == "-" else hook))
    total = sum(r[4] for r in rows) or 1
    unconverted = sum(r[4] for r in rows if not r[5] and r[1] != "--:----")
    converted = sum(r[4] for r in rows if r[5])
    print("%.0f M machine cycles: %.1f%% in routines not yet converted, %.1f%% in converted ones" % (
        total / 1e6, 100.0 * unconverted / total, 100.0 * converted / total))
    print("%-36s %-8s %10s %7s %7s %9s %s" % ("routine", "where", "calls", "self %", "incl %", "cyc/call", "hook"))
    shown = 0
    for name, where, calls, incl, self_, hook in rows:
        if a.unconverted and (hook or where == "--:----"):
            continue
        print("%-36s %-8s %10d %6.2f%% %6.2f%% %9.0f %s" % (
            name[:36], where, calls, 100.0 * self_ / total, 100.0 * incl / total, self_ / calls if calls else 0, hook))
        shown += 1
        if shown == a.top:
            break
    return 0


if __name__ == "__main__":
    sys.exit(main())
