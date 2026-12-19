#!/usr/bin/env python3
"""Hooked routines no play reached, by decomp file (local/unreached_by_file.txt).

Reached = in some play's "called" list (local/verify/*.json: the hook saw the original's PC at the
routine), in verified.txt (a play reached and checked it), or in local/reached_ever.txt (every name
an earlier run saw: a play re-made from a new state can go another way, 12-18). Hooked = every entry
of src/gen/hook_table.c. tools/unreachable.txt (the decomp's proofs) is counted apart. Optional: --targets FILE... (the decomp's
round input lists, lines "c/path  Name  <- ...") prints how many of their targets are still unreached.
"""
import argparse
import glob
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def hooked():
    table = open(os.path.join(ROOT, "src", "gen", "hook_table.c"), encoding="utf-8").read()
    out = {}
    for m in re.finditer(r'\{0x[0-9a-f]+, 0x[0-9a-f]+, "(\w+)", T_\w+, [^"]*"(c/[^"]+)"', table):
        out[m.group(1)] = m.group(2)
    return out


def reached():
    seen = set()
    for js in glob.glob(os.path.join(ROOT, "local", "verify", "*.json")):
        try:
            d = json.load(open(js))
        except (OSError, ValueError):
            continue
        seen.update(d.get("called", []))
    return seen


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--note", default="", help="first header line's tag (decomp commit, date)")
    ap.add_argument("--targets", nargs="*", default=[])
    ap.add_argument("--out", default=os.path.join(ROOT, "local", "unreached_by_file.txt"))
    a = ap.parse_args()
    hk = hooked()
    seen = reached()
    verified = [l.strip() for l in open(os.path.join(ROOT, "src", "hooks", "verified.txt"))
                if l.strip() and not l.startswith("#")]
    ever_path = os.path.join(ROOT, "local", "reached_ever.txt")
    ever = set()
    if os.path.exists(ever_path):
        ever = {l.strip() for l in open(ever_path) if l.strip()}
    now = seen
    seen = seen | ever | set(verified)
    with open(ever_path, "w", newline="\n") as fh:
        fh.write("\n".join(sorted(seen & set(hk))) + "\n")
    lost = sorted(n for n in (ever | set(verified)) & set(hk) if n not in now)
    cant = {l.strip() for l in open(os.path.join(ROOT, "tools", "unreachable.txt"))
            if l.strip() and not l.startswith("#")}
    never = {n: f for n, f in hk.items() if n not in seen and n not in cant}
    by_file = {}
    for n, f in never.items():
        by_file.setdefault(f, []).append(n)
    total = {}
    for f in hk.values():
        total[f] = total.get(f, 0) + 1
    unr = len(cant & set(hk))
    lines = ["# Never reached by any play (%s): %d of %d hooked routines; %d more can't happen in play "
             "(tools/unreachable.txt)." % (a.note, len(never), len(hk), unr),
             "# %d reached in some play (the hook saw the original's PC at its address: call, jp or jump table), "
             "%d verified; %d of those not reached by the current plays (an earlier run or state did)." % (
                 len(hk) - len(never) - unr, len(verified), len(lost)),
             "# Format: <never reached> of <hooked in the file>  <path>: <names>", ""]
    for f, names in sorted(by_file.items(), key=lambda x: (-len(x[1]), x[0])):
        lines.append("%4d of %4d  %s: %s" % (len(names), total[f], f, " ".join(sorted(names))))
    with open(a.out, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("\n".join(lines) + "\n")
    print("never reached %d of %d (+%d can't happen), verified %d, reached only before %d -> %s" % (
        len(never), len(hk), unr, len(verified), len(lost), a.out))
    for t in a.targets:
        names = []
        for l in open(t, encoding="utf-8"):
            p = l.split()
            if len(p) >= 2 and p[0].startswith("c/"):
                names.append(p[1])
        left = [n for n in names if n in never]
        print("%s: %d targets, %d still unreached: %s" % (os.path.basename(t), len(names), len(left), " ".join(left)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
