# Every scripted scene of the game, read from its event scripts (12-23, round 23).
#
#   python tools/scenes.py list            the scenes in story order: ID, place, kind, how it starts, what it does, first words
#   python tools/scenes.py script MM [NN]  the scripts of map MM as text: messages, moves, warps, battles, versions
#   python tools/scenes.py show ID         one scene: what has to be true for it, and its commands
#   python tools/scenes.py count
#
# The format is the decomp's docs/findings/scripts_events.md: 16-bit words in banks 0c-0f, ffff the end, ffNN
# command NN and its operands, anything else a message. A script begins by testing the story (flags, variables,
# the screen), and each way through those tests leads to a different thing on the screen: a "part". A part is
#
#   scene    something moves a character by itself, shows or hides one, plays the warp effect, changes the
#            map's picture, fights, fades, or goes to another map or game mode
#   chest    the map's picture changes only because a chest, a pot or a drawer opens: a patch and an item
#   talk     messages, turning round, shops, questions; nothing: no command that shows
#
# IDs: script_MM_NN the only scene of script NN of map MM, script_MM_NNa, b, ... when it has several, in
# the order of the tests. Scripts of several maps that start at the same address are listed once (the
# first map). Only what a player can start is listed: script 0 (arriving), and the numbers the map's people
# and tiles have; the rest is marked `unused`. scene_NAME: scenes outside the scripts (game modes 0, 3, 4).
import collections, os, re, sys
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
ROM = os.path.join(ROOT, "local", "dwm.gbc")
r = open(ROM, "rb").read()

# command: (name, operands, index of its jump target or None)
OPS = {
    0x00: ("if not flag", 2, 1), 0x01: ("if flag", 2, 1), 0x02: ("clear flag", 1), 0x03: ("set flag", 1), 0x04: ("service", 2),
    0x05: ("battle", 1), 0x06: ("close window", 0), 0x07: ("open window", 0), 0x08: ("frame", 0), 0x09: ("wait x8", 1),
    0x0a: ("walk x", 2), 0x0b: ("walk y", 2), 0x0c: ("face", 2), 0x0d: ("object byte", 3), 0x0e: ("if screen", 2, 1),
    0x0f: ("warp", 3), 0x10: ("walk to x", 2), 0x11: ("walk to y", 2), 0x12: ("write", 2), 0x13: ("write word", 2),
    0x14: ("jump", 1, 0), 0x15: ("if byte", 3, 2), 0x16: ("status bar", 0), 0x17: ("swap tiles", 0), 0x18: ("give monster", 1),
    0x19: ("wait moves", 0), 0x1a: ("move x", 2), 0x1b: ("move y", 2), 0x1c: ("move type", 1), 0x1d: ("keep facing", 0),
    0x1e: ("turn again", 0), 0x1f: ("arena enemies", 0), 0x20: ("arena battle", 0), 0x21: ("sound", 1), 0x22: ("fast", 0),
    0x23: ("if fire", 2, 1), 0x24: ("patch tiles", 1), 0x25: ("remove monster", 0), 0x26: ("fade out", 0), 0x27: ("heal", 0),
    0x28: ("if monsters full", 1, 0), 0x29: ("give monster", 1), 0x2a: ("give item", 1), 0x2b: ("if name", 1, 0),
    0x2c: ("if bag full", 1, 0), 0x2d: ("remark", 1), 0x2e: ("table", 1), 0x2f: ("add 1", 1), 0x30: ("if attack", 2, 1),
    0x31: ("if 100 species", 1, 0), 0x32: ("if jewelbag", 2, 1), 0x33: ("gold", 1), 0x34: ("if bolt", 2, 1), 0x35: ("heal", 0),
    0x36: ("mimic battle", 0), 0x37: ("give listed item", 1), 0x38: ("if call", 2, 1), 0x39: ("text", 1), 0x3a: ("hatch", 0),
    0x3b: ("warp with effect", 3), 0x3c: ("window bottom", 0), 0x3d: ("window top", 0), 0x3e: ("game mode", 0),
    0x3f: ("lead name", 0), 0x40: ("if species", 2, 1), 0x41: ("music", 1), 0x42: ("save return", 2), 0x43: ("return", 0),
    0x44: ("say after service", 0), 0x45: ("restore party", 0), 0x46: ("wait sound", 0), 0x47: ("face up", 1),
    0x48: ("face down", 1), 0x49: ("face left", 1), 0x4a: ("face right", 1), 0x4b: ("old music", 0), 0x4c: ("wait pad", 0),
    0x4d: ("wait", 1), 0x4e: ("save place", 0), 0x4f: ("go back", 0), 0x50: ("saved facing", 0), 0x51: ("count species", 0),
    0x52: ("party battle", 0), 0x53: ("face each other", 0), 0x54: ("random item", 0), 0x55: ("lose item", 0),
    0x56: ("lose gold", 0), 0x57: ("random meat", 0), 0x58: ("skip floors", 0), 0x59: ("raise stat", 1), 0x5a: ("battle 3", 1),
    0x5b: ("list battle", 0), 0x5c: ("roll teams", 0), 0x5d: ("prize", 0), 0x5e: ("nest scene", 0), 0x5f: ("if level cap", 2, 1),
    0x60: ("fee or jump", 1, 0), 0x61: ("patch colours", 1), 0x62: ("blank map", 0), 0x63: ("map back", 0),
    0x64: ("if healed", 1, 0), 0x65: ("wait music", 0)}
ENDS = {0x0f, 0x3a, 0x3b, 0x43, 0x4f, 0x58}
MOVES = {0x0a, 0x0b, 0x10, 0x11, 0x1a, 0x1b, 0x1c}
BATTLES = {0x05, 0x20, 0x36, 0x52, 0x5a, 0x5b}
WARPS = {0x0f, 0x3a, 0x3b, 0x43, 0x4f, 0x58}
SCREEN = {0x17, 0x26, 0x3e, 0x5e, 0x62, 0x63}
PATCH = {0x24, 0x61}
GIFTS = {0x2a, 0x37, 0x33, 0x54, 0x57, 0x29}
# tests of the story, and what may stand between them without showing
TESTS = {0x00, 0x01, 0x0e, 0x14, 0x15, 0x28, 0x31, 0x40, 0x5f, 0x64}
SILENT = {0x02, 0x03, 0x0c, 0x0d, 0x12, 0x13, 0x1d, 0x1e, 0x2e, 0x2f, 0x3c, 0x3d, 0x3f, 0x51} | {0x47, 0x48, 0x49, 0x4a}
YESNO, RESULT, LOST = 0xc83c, 0xd8e1, 0xdb55
FLAGS = 0xd99b


def bank_of(g): return 0xc if g < 6 else 0xd if g < 0x20 else 0xe if g < 0x40 else 0xf
def w16(b, a): o = b * 0x4000 + a - 0x4000; return r[o] | r[o + 1] << 8


def groups():
    """group -> its scripts' addresses, as many as the decomp counted: a table ends where the next thing starts"""
    out = {}
    for b, lo, hi in ((0xc, 0, 6), (0xd, 6, 0x20), (0xe, 0x20, 0x40), (0xf, 0x40, 0x71)):
        tabs = {g: w16(b, 0x41ba + 2 * g) for g in range(hi)}
        for g in range(lo, hi):
            t, n, first = tabs[g], 0, 0x8000
            others = [x for x in tabs.values() if x > t]
            while t + 2 * n < min([first] + others):
                a = w16(b, t + 2 * n)
                if not 0x41ba <= a < 0x8000: break
                if a > t: first = min(first, a)
                n += 1
            out[g] = [w16(b, t + 2 * i) for i in range(n)]
    return out


def instr(b, a):
    """(command or None for a message, operands, next address, jump target or None)"""
    w = w16(b, a)
    if w == 0xffff: return ("end", [], None, None)
    if w >> 8 != 0xff: return ("msg", [w], a + 2, None)
    c = w & 0xff
    o = OPS[c]
    args = [w16(b, a + 2 + 2 * i) for i in range(o[1])]
    tgt = args[o[2]] if len(o) > 2 else None
    nxt = None if c in ENDS or c == 0x14 else a + 2 + 2 * o[1]
    return (c, args, nxt, tgt)


def reach(b, a):
    """every command reached from address a"""
    seen, todo = {}, [a]
    while todo:
        x = todo.pop()
        if x in seen or x is None: continue
        i = seen[x] = instr(b, x)
        todo += [i[2], i[3]]
    return seen


# --- text ---------------------------------------------------------------------------------------------
CH = {0x5e: ",", 0x5f: ".", 0x62: " ", 0x63: "!", 0x64: "?", 0x67: "'t", 0x68: "'s", 0xa3: ":", 0x9f: "*", 0xee: " ", 0xef: " ", 0xf1: " ",
      0xf2: " ", 0xf3: " ", 0xf6: "PLAYER", 0xf7: " ", 0xfb: " ", 0xe6: "", 0xe7: "", 0xff: "", 0xfa: "", 0xea: "", 0xeb: "", 0x69: "'re"[:2], 0x6a: "'m", 0x66: "n't"[1:], 0xb6: "'ll"[:2], 0x5c: "&", 0x6c: "'v"}
CH.update({b: chr(48 + b) for b in range(10)}); CH.update({b: chr(65 + b - 0x24) for b in range(0x24, 0x3e)})
CH.update({b: chr(97 + b - 0x3e) for b in range(0x3e, 0x58)})
# message numbers: (first, last, bank, group list, group, first of the group)
TEXT = [(0x000, 0x070, 0x42, 0), (0x071, 0x0e1, 0x1a, 0), (0x0e2, 0x0ff, 0x43, 0), (0x100, 0x16f, 0x43, 1), (0x170, 0x197, 0x1a, 1),
        (0x198, 0x1f9, 0x44, 0), (0x1fa, 0x1ff, 0x1b, 0), (0x200, 0x243, 0x1b, 1), (0x244, 0x2bf, 0x45, 0), (0x2c0, 0x2ff, 0x1f, 0),
        (0x300, 0x38f, 0x46, 0), (0x390, 0x3c7, 0x1b, 2), (0x3c8, 0x3ff, 0x47, 0), (0x400, 0x473, 0x21, 0), (0x474, 0x4df, 0x48, 0),
        (0x4e0, 0x4ff, 0x1f, 1), (0x500, 0x511, 0x1f, 2), (0x512, 0x5af, 0x49, 0), (0x5b0, 0x5df, 0x18, 0), (0x5e0, 0x5ff, 0x4a, 0),
        (0x600, 0x6ff, 0x4a, 1), (0x700, 0x7bf, 0x22, 0), (0x7c0, 0x7ff, 0x4b, 0), (0x800, 0x867, 0x3f, 0), (0x868, 0x8bf, 0x4e, 0),
        (0x8c0, 0x8d8, 0x4f, 0), (0x900, 0x9ff, 0x4f, 1)]
LISTS = {0x3f: 0x4485, 0x18: 0x561d, 0x4f: 0x5010}


def string(b, a):
    s = ""
    for k in range(600):
        c = r[b * 0x4000 + a - 0x4000 + k]
        if c == 0xf0: break
        s += CH.get(c, "~")
    return re.sub(r"\s+", " ", s).strip()


def message(n):
    for lo, hi, b, g in TEXT:
        if lo <= n <= hi: return string(b, w16(b, w16(b, LISTS.get(b, 0x4007) + 2 * g) + 2 * (n - lo)))
    return "(no message %03x)" % n


def map_name(m):   # the developers' own names (bank 41, group 1)
    if m == 0x70: return "gate floors"
    return string(0x41, w16(0x41, w16(0x41, 0x4009) + 2 * (m + 4)))


# --- the maps' screens: who and what starts a script ----------------------------------------------------
def screens():
    """map -> [(screen index, selector address, version, [(kind, sprite, x, y, script)])], objects numbered from 1"""
    b = lambda a: r[0xb * 0x4000 + a - 0x4000]
    w = lambda a: b(a) | b(a + 1) << 8
    recs, starts = {}, set()
    for m in range(112):
        W, H, lst = r[0x26df + 8 * m] | r[0x26e0 + 8 * m] << 8, r[0x26e1 + 8 * m] | r[0x26e2 + 8 * m] << 8, w(0x4b43 + 2 * m)
        recs[m] = []
        if 0x4000 <= lst < 0x8000:
            for j in range(H // 128):
                for i in range(W // 160):
                    p = w(lst + 2 * (4 * j + i))
                    if 0x4000 <= p < 0x8000: recs[m].append((4 * j + i, p)); starts.add(p)
    out = {}
    for m, l in recs.items():
        out[m] = []
        for idx, p in l:
            end, a, n = min([x for x in starts if x > p] + [0x8000]), p + 2, 0
            while a + 6 <= end:
                ob, wp = w(a + 2), w(a + 4)
                if not (0x10 <= b(a + 1) < 0x40 and 0x4000 <= ob < 0x8000 and (0x4000 <= wp < 0x8000 or wp == 0xffff)): break
                end = min([end] + [x for x in (ob, wp) if p < x < 0x8000])
                es, q = [], ob
                while b(q) != 0xff and len(es) < 64:
                    es.append((b(q), b(q + 1), b(q + 2), b(q + 3), b(q + 4))); q += 5
                out[m].append((idx, w(p), n, es)); a += 6; n += 1
    return out


def warps_in():
    """map -> where the game's own scripts and doors put the player on it, (x, y)"""
    out = collections.defaultdict(collections.Counter)
    for g, l in groups().items():
        for a in set(l):
            for c, args, _, _ in reach(bank_of(g), a).values():
                if c in (0x0f, 0x3b): out[args[0] & 255][args[1], args[2]] += 1
    return out


# --- parts ---------------------------------------------------------------------------------------------
def parts(b, start):
    """[(address of the first thing that shows, what is true on the way there)], in the order of the tests. A
    condition: ("flag", n, set), ("byte", address, value, equal), ("screen", n, equal), ("other", text)"""
    out, seen = [], {}
    stack = [(start, ())]
    n = 0
    while stack and n < 200000:
        a, cond = stack.pop(0); n += 1
        c, args, nxt, tgt = instr(b, a)
        story = c in TESTS and not (c == 0x15 and args[0] in (YESNO, RESULT, LOST))
        if story:
            if c == 0x14: stack.insert(0, (tgt, cond)); continue
            if c in (0, 1): t = ("flag", args[0], c == 1); e = ("flag", args[0], c == 0)
            elif c == 0x15: t = ("byte", args[0], args[1] & 255, True); e = ("byte", args[0], args[1] & 255, False)
            elif c == 0x0e: t = ("screen", args[0] & 255, True); e = ("screen", args[0] & 255, False)
            else: t = ("other", OPS[c][0], c, True); e = ("other", OPS[c][0], c, False)
            def ok(x):
                for y in cond:
                    if y[:-1] == x[:-1] and y[-1] != x[-1]: return False
                    if y[0] == x[0] == "byte" and y[1] == x[1] and y[2] != x[2] and y[-1] and x[-1]: return False
                    if y[0] == x[0] == "screen" and y[1] != x[1] and y[-1] and x[-1]: return False
                return True
            todo = [(p, cond if x in cond else cond + (x,)) for p, x in ((nxt, e), (tgt, t)) if ok(x)]
            key = [(p, frozenset(q)) for p, q in todo]
            stack[0:0] = [q for q, k in zip(todo, key) if not (k in seen or seen.setdefault(k, False))]
            continue
        if c in SILENT and not (c == 0x0d and False): stack.insert(0, (nxt, cond)); continue
        if a not in [x[0] for x in out]: out.append((a, cond))
    return out


def kind(code, first):
    cs = [i[0] for i in code.values()]
    shown = any(i[0] == 0x0d and i[1][0] and i[1][1] == 0 for i in code.values())
    if any(c in MOVES | BATTLES | WARPS | SCREEN for c in cs) or shown and first != "end": return "scene"
    if any(c in PATCH for c in cs): return "chest" if any(c in GIFTS for c in cs) else "scene"
    return "talk" if "msg" in cs or 4 in cs else "nothing"


def does(code):
    c = collections.Counter(i[0] for i in code.values())
    n = lambda s: sum(c[x] for x in s)
    who = sorted({i[1][0] & 255 for i in code.values() if i[0] in MOVES})
    o = []
    if n(["msg"]): o.append("%d messages" % n(["msg"]))
    if who: o.append("%d moves (%s)" % (n(MOVES), ",".join("player" if x == 0 else "person %d" % x for x in who)))
    if any(i[0] == 0x0d and i[1][0] and i[1][1] == 0 for i in code.values()): o.append("people come or go")
    if n(PATCH): o.append("%d picture changes" % n(PATCH))
    if n(BATTLES): o.append("%d battles" % n(BATTLES))
    for i in code.values():
        if i[0] in (0x0f, 0x3b): o.append("%s to %02x" % (OPS[i[0]][0], i[1][0]))
    for x in sorted((WARPS | SCREEN) - {0x0f, 0x3b}):
        if c[x]: o.append(OPS[x][0])
    if c[4]: o.append("service")
    return ", ".join(collections.OrderedDict.fromkeys(o))


OTHER = [("scene_intro", "power on: the logos, the shooting stars, the DRAGON WARRIOR logo", (0, 0)), ("scene_title", "the title screen", (0, 0)),
         ("scene_start_menu", "CONTINUE / NEW GAME", (0, 1)),
         ("scene_shake_day", "the GreatTree by day shakes (scripts 00_00, 01_00)", (3, 3)),
         ("scene_night_tree", "the GreatTree at night, after the last arena (script 5d_00)", (3, 1)),
         ("scene_starry_night", "the shooting stars over the hill, the wish (script 04_00)", (3, 0)),
         ("scene_shake_night", "the GreatTree at night shakes: no script starts it", (3, 2)),
         ("scene_staff_roll", "the staff roll (script 2f_13)", (4, 0)), ("scene_to_be_continued", "TO BE CONTINUED, the save (script 2f_00)", (4, 1))]


def scenes():
    """[{id, map, script, bank, addr, first, cond, kind, code, starts}] of every part of every script"""
    G, S, seen, out = groups(), screens(), {}, []
    for g in sorted(G):
        starts = collections.defaultdict(list)
        for idx, sel, v, es in S.get(g, []):
            k = 0
            for e in es:
                if e[0] & 0x80: starts[e[4]].append(("step" if e[0] & 0xf0 == 0x90 else "examine", idx, sel, v, e, 0))
                else: k += 1; starts[e[4]].append(("person", idx, sel, v, e, k))
        for n, a in enumerate(G[g]):
            b = bank_of(g)
            if (b, a) in seen:
                for p in seen[b, a]:
                    p["also"].append((g, n))
                    if n in starts: p["used"] = True; p["starts"] += [(x[0], x[1], x[2], x[3], x[4], x[5], g) for x in starts[n]]
                continue
            ps = parts(b, a)
            made = []
            for first, cond in ps:
                code = reach(b, first)
                made.append(dict(map=g, script=n, bank=b, addr=a, first=first, cond=cond, code=code, kind=kind(code, code[first][0]),
                                 starts=list(starts.get(n, [])), used=n == 0 or n in starts or g == 0x70 or (g, n) == (0x54, 1), also=[]))
            sc = [p for p in made if p["kind"] == "scene"]
            for k, p in enumerate(sc): p["id"] = "script_%02x_%02x" % (g, n) + ("" if len(sc) == 1 else chr(97 + k) if k < 26 else chr(96 + k // 26) + chr(97 + k % 26))
            for p in made: p.setdefault("id", "script_%02x_%02x:%04x" % (g, n, p["first"]))
            out += made
            seen[b, a] = made
    return out


def order(p):
    """where in the story it comes, from what has to be true: the opening, the gates by their masters' maps (the
    King's words after one, d9e3 = its map, right behind it), the arenas, the ending, what comes after it"""
    f = {c[1] for c in p["cond"] if c[0] == "flag" and c[2]}
    y = {c[1]: c[2] for c in p["cond"] if c[0] == "byte" and c[3]}
    m, k = p["map"], (p["script"], p["first"])
    if f & {0xf0, 0xf1, 0xf2, 0xf5, 0x105, 0x106, 0x107, 0x110, 0x111, 0x103, 0xfe} and m != 0x2f: return (6, m) + k
    if f & {0xe4, 0xe5, 0xe7, 0xea, 0xec, 0xed, 0xee, 0xef} or p["bank"] == 0xc and m == 4 and p["script"] == 0x13: return (5, m) + k
    if y.get(0xd9ce) == 9: return (6, m) + k
    if y.get(0xd9ce) == 8: return (4, 0x5e) + k
    if m == 0x2f: return (0, 0) + k
    if m == 8: return (0, 1) + k if y.get(0xd951) in (0, 4, 5, 6) else (1, m) + k
    if y.get(0xd951) == 0xff: return (0, {9: 2, 1: 3, 0: 4}.get(m, 5)) + k
    if m == 0 and 0xd9e3 in y: return (2, y[0xd9e3] & 0x7f, 1) + k
    if m == 0: return (1, 0) + k
    if m in (0x52, 0x5d): return (4, m) + k
    if m < 0x10 or m == 0x12: return (1, m) + k
    if m >= 0x50: return (3, m) + k
    return (2, m, 0) + k


# whose job a scene is this round: the opening until the first gate, and the arenas
def owner(p):
    if order(p)[0] == 0: return "cards"
    return "walls" if p["map"] in (0x52, 0x5d) else ""


def wanted():
    """the IDs coverage.py wants watched: every scene a player can start, and those outside the scripts"""
    return [s[0] for s in OTHER] + [p["id"] for p in story() if p["kind"] == "scene" and p["used"]]


def story():
    return sorted(scenes(), key=order)


def cond_text(cond):
    o = []
    for c in cond:
        if c[0] == "flag": o.append(("" if c[2] else "no ") + "flag %02x" % c[1])
        elif c[0] == "byte": o.append("%04x%s%02x" % (c[1], "=" if c[3] else "!=", c[2]))
        elif c[0] == "screen": o.append("screen %s%d" % ("" if c[2] else "not ", c[1]))
        else: o.append(("" if c[3] else "not ") + c[1])
    return ", ".join(o)


def line(b, a, i):
    c, args, _, tgt = i
    if c == "end": return "%04x end" % a
    if c == "msg": return "%04x say %03x \"%s\"" % (a, args[0], message(args[0]))
    s = " ".join(("%04x" if x > 255 else "%02x") % x for x in args)
    if c in MOVES and c != 0x1c: s = "%d by %d" % (args[0], args[1] - 65536 if args[1] > 32767 else args[1])
    if c in (0x0f, 0x3b): s = "map %02x at %d, %d" % (args[0], args[1], args[2])
    return "%04x %s %s" % (a, OPS[c][0], s)


def main():
    c = sys.argv[1] if len(sys.argv) > 1 else ""
    sys.stdout.reconfigure(encoding="utf-8")
    if c == "script":
        g = int(sys.argv[2], 16); G = groups()[g]; b = bank_of(g)
        for n, a in enumerate(G):
            if len(sys.argv) > 3 and int(sys.argv[3], 16) != n: continue
            print("== map %02x %s script %02x at %02x:%04x" % (g, map_name(g), n, b, a))
            code = reach(b, a)
            for x in sorted(code): print("  " + line(b, x, code[x]))
    elif c == "show":
        for p in scenes():
            if p["id"] == sys.argv[2]:
                print(p["id"], map_name(p["map"]), p["kind"], "|", cond_text(p["cond"]), "|", does(p["code"]))
                for s in p["starts"][:12]: print("  started by", s[0], "screen %d version %04x=%d at block %d,%d" % (s[1], s[2], s[3], s[4][2], s[4][3]))
                for x in sorted(p["code"]): print("  " + line(p["bank"], x, p["code"][x]))
    elif c == "list":
        for i, what, (m, s) in OTHER: print("%-18s %s (game mode %d state %d)" % (i, what, m, s))
        for p in story():
            if p["kind"] != "scene": continue
            says = [i[1][0] for a, i in sorted(p["code"].items()) if i[0] == "msg"]
            print("%-14s %-10s %s%s | %s | %s" % (p["id"], map_name(p["map"]), "" if p["used"] else "UNUSED ", cond_text(p["cond"])[:300], does(p["code"]),
                                              message(says[0])[:70] if says else ""))
    elif c == "count":
        P = scenes(); G = groups()
        print("%d scripts in tables, %d different" % (sum(map(len, G.values())), len({(p["bank"], p["addr"]) for p in P})))
        print(collections.Counter((p["kind"], "used" if p["used"] else "unused") for p in P))
    else: sys.exit("scenes.py list | script MM [NN] | show ID | count")


if __name__ == "__main__": main()
