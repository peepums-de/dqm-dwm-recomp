#!/usr/bin/env python3
"""Make test states through the game's developer DEBUG MODE, then check the hooks from them.

    python tools/debug_plays.py ROM [--make] [--verify] [--frames N] [--only NAME]

--make writes local/debug/NAME.state for every play below (and NAME.png, the screen when it was
saved, to check by eye). --verify runs tools/verify_hooks.py --state on each with --write --merge,
so the routines they reach join src/hooks/verified.txt (src/hooks/excluded.txt still applies).

Every play starts from local/diorama/throne.state and opens DEBUG MODE with dwm-headless's
--debug-shortcut (test runs only; see AGENTS.md). The edit screens' eight fields are bytes from
$c0a0 (ref/dwm-decomp c/bank55/debug_edit_frames.c); --poke sets them, Start applies them.

  BATTLE EDIT: $c0a0 enemies - 1 (0..2), then each enemy's template number, low and high byte
               (high 0..1). Start: a battle against them, the player with the test party.
  GAME EDIT:   $c0a0 floor flag, $c0a1 map, $c0a2 party count, $c0a3..5 party record numbers,
               $c0a6 h_ffd5, $c0a7 debug party (not 0: all 20 monster records random, the gold and
               items 1 to 8). Start: the field there.
"""
import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
EXE = os.path.join(ROOT, "build-win", "dwm-headless.exe" if os.name == "nt" else "dwm-headless")
OUT = os.path.join(ROOT, "local", "debug")
START = os.path.join(ROOT, "local", "diorama", "throne.state")

OPEN = ["--debug-shortcut", "--press", "10:a+b:120", "--press", "40:select:6", "--press", "80:select:6"]


def menu(item, at=120):
    """Down `item` times on the debug menu, then A (0 GOTO PROGRAM .. 4 BATTLE EDIT)."""
    args = []
    for i in range(item):
        args += ["--press", "%d:down:4" % (at + i * 12)]
    return args + ["--press", "%d:a:4" % (at + 60)]


def fields(frame, values):
    args = []
    for i, v in enumerate(values):
        args += ["--poke", "%d:%x=%x" % (frame, 0xc0a0 + i, v)]
    return args


def battle(templates):
    t = list(templates)
    vals = [len(t) - 1]
    for n in t + [0] * (3 - len(t)):
        vals += [n & 0xff, n >> 8]
    return OPEN + menu(4) + fields(230, vals) + ["--press", "240:start:4"]


def game_edit(floor_flag, map_no, party, records, debug_party):
    vals = [floor_flag, map_no, party] + list(records) + [0, debug_party]
    # the screen's init copies the game's own values into the fields, so poke well after it
    return OPEN + menu(2) + fields(230, vals) + ["--press", "240:start:4"]


# name: (start state or None for throne, arguments, frames to run before saving)
PLAYS = {
    # battles against three enemies each, across the template list (late ones know more skills)
    "be_early": (None, battle([0x010, 0x030, 0x050]), 700),
    "be_mid1": (None, battle([0x080, 0x0a0, 0x0c0]), 700),
    "be_mid2": (None, battle([0x0e0, 0x100, 0x120]), 700),
    "be_late1": (None, battle([0x140, 0x160, 0x180]), 700),
    "be_late2": (None, battle([0x1a0, 0x1c0, 0x1e0]), 700),
    # a gate floor with the debug party (20 random monsters in the records): random encounters
    "ge_floor": (None, game_edit(1, 0x10, 3, (0, 1, 2), 1), 900),
}
# then a second GAME EDIT from ge_floor's state, the party made of records 5, 7 and 9 (farm
# records), on the same floor (the castle, map 0, empties the party on entry): the monster info
# screen for records past 2
PLAYS["ge_farm_party"] = ("ge_floor", game_edit(1, 0x10, 3, (5, 7, 9), 0), 900)


def recruit():
    # one weak enemy (template 1); the recruit points ($db83-$db84, what meat raises) set to the
    # top so the beaten enemy offers to join; A pressed every 12 frames (FIGHT, then yes). With all
    # 20 records full (the test party) the join goes to the release list: saved at frame 836, with
    # the list waiting for a choice (join sequence step $0c, $d9f4)
    args = battle([0x001])
    args += ["--poke", "300:db83=ff", "--poke", "300:db84=7f"]
    for i in range(44):
        args += ["--press", "%d:a:4" % (300 + i * 12)]
    return args


PLAYS["recruit_list"] = (None, recruit(), 836)

# Services (the decomp's reach recipes, services.md). svc_base: GAME EDIT onto the farm map (4, a
# town: no encounters) with the debug party: 3 in the party, 17 at the farm, 87,040 gold, items 1-8.
# Each svc_ play is svc_base with its setup bytes; its verify runs random menu input and
# dwm-headless --reopen opens the service again whenever the field has been quiet 60 frames.
# Recipe B runs the NPC's own script from the service line (wScriptGroup, wScriptNumber, wScriptPos
# = start word - 1, an empty message window): it also reaches ScriptCmdStartService and the commands
# before it. Recipe A sets the service type and message base and bit 4 of wFieldModeFlags.
PLAYS["svc_base"] = (None, game_edit(0, 0x04, 3, (0, 1, 2), 1), 900)


def recipe_b(group, script, pos):
    return ("d8d3=%x,d8d4=%x,d8d5=%x,d8d6=%x,c917=ff,c918=ff,c915=0,c916=0,c8eb=1,d8d7=1"
            % (group, script, pos & 0xff, pos >> 8))


def recipe_a(kind, base):
    return "c8ef=%x,c8f0=%x,c8f1=%x,c905=0,c8eb=10" % (kind, base & 0xff, base >> 8)


def pokes(text, frame=1):
    args = []
    for p in text.split(","):
        if p:
            args += ["--poke", "%d:%s" % (frame, p)]
    return args


# records: +00 state, +0b gender, +4b level, +63 egg; record N at $cac1 + N*$95
EGGS = "d474=1,d509=1,d59e=1"                       # records 16-18 farm eggs
PAIR = "cccb=a,cd60=a,cc8b=0,cd20=1"                # records 3, 4: level 10, male and female
SERVICES = {
    # name: (setup bytes, reopen bytes)
    "svc_farm": (EGGS, recipe_b(0x04, 0x1a, 0x28)),
    "svc_shrine": (EGGS + "," + PAIR, recipe_b(0x09, 0x05, 0x1d) + "," + PAIR),
    "svc_npcbreed": ("cba1=a,cc36=a", recipe_b(0x06, 0x0b, 0x78) + ",cba1=a,cc36=a"),
    "svc_egg": (EGGS, recipe_b(0x0c, 0x05, 0x12) + "," + EGGS),
    "svc_library": (",".join("%x=ff" % a for a in range(0xca94, 0xcab4)), recipe_b(0x12, 0x0f, 0x12)),
    "svc_namer": ("", recipe_b(0x1a, 0x02, 0x07)),
    "svc_medal": ("", recipe_b(0x16, 0x02, 0x0c) + ",ca59=1e,c903=c,c904=0,d9e1=0,d5d0=0"),
    "svc_shop": ("", recipe_b(0x02, 0x0c, 0xffff)),
    "svc_vault": ("ca65=1,ca66=2,ca67=3,ca4e=10,ca4f=27", recipe_b(0x0f, 0x01, 0x0a)),
    "svc_arena": ("", recipe_a(0x04, 0x0710)),
    "svc_gate": ("d99b=80,d9a1=ff", recipe_a(0x0d, 0x0000)),
    "svc_hatched": ("", recipe_a(0x0b, 0x06f0) + ",ca40=5"),
}
# Battle skills (the decomp's battle.md, Method F): BATTLE EDIT against one template-1 enemy, saved
# just before Start (so the verify also runs the battle's set-up); dwm-headless --force-actions puts
# the next action number in the game's debug forced action at each command menu, HP and MP 999,
# and A picks FIGHT. The battle plan's lists; the endings (actions that can end the battle or fell
# the user) a short battle each.
FORCE = {
    "bf_spells": "00 03 06 09 0c 0f 5a 5b 64 65 5c 60 58 59 4f 57 6b 6c 6a 72 74",
    "bf_support": "15 17 18 1a 1b 1c 1e 1f 20 22 24 25 26 27 28 6e 6f 70 75 77 78 79 7a 7b 7d 7f 91 92 da 19",
    "bf_guards": "2a 2b 2e 33 34 35 36 81 88 89 8a 8b 8c 8d 8e 8f 90 93 94 95 dc 54 41 43 39 a3 ae",
    "bf_physical": "3a 3b 3c 3d 3f 42 44 45 46 47 48 49 4a 4b 4c 4d 4e 50 51 52 55 56 67 68 69 d6 d7 d8 d9 dd 98 99 9a 9b 9c 9e 9f",
    "bf_forms": "29 80 aa 80 d5 80 83 84 a5 82 a2 a4 a6 a7 a8 a9 ab ac af",
    # situations (battle.md section 5): TakeMagic then a spell, TailWind then a breath, ChargeUp
    # and SuckAir before a spell and a breath, Curse for rounds, LegSweep, an empty action, fog
    "bf_situations": "1b 00 8a 5c 41 00 43 5c 6f 3a 3a 3a 3a 7b 3a ff 83 00 88 3a 42 3a 95 3a 19 3a 90 3a 8c 3a",
}
ENDINGS = {"bf_end_12": "12 30 ad", "bf_end_14": "14", "bf_end_32": "32", "bf_end_96": "96",
           "bf_end_3e": "3e", "bf_end_66": "66", "bf_end_97": "97", "bf_end_db": "db"}

# extra verify_hooks arguments per play
VERIFY_ARGS = {}
for _n, _acts in list(FORCE.items()) + list(ENDINGS.items()):
    PLAYS[_n] = (None, battle([0x001]), 236)
    VERIFY_ARGS[_n] = ["--random-keys", "a", "--headless-args",
                       "--press 5:start:4 --force-actions " + ",".join(_acts.split())]
    if _n in ENDINGS:
        # record 3 (at the farm after BATTLE EDIT's set-up) at its level cap with 9,999,999 exp:
        # the won battle's silent level-ups go past the cap (LowerMonster*, battle.md section 9)
        VERIFY_ARGS[_n][-1] += "".join(" --poke 120:%s" % p for p in
                                       "cc80=1 cccb=a cccc=a cccd=7f ccce=96 cccf=98".split())
        VERIFY_ARGS[_n] += ["--frames", "5000"]

# an ordinary battle against three enemies (templates 1-3) with random menu input: PLAN, COMMAND,
# ITEM (BATTLE EDIT's bag has items 1-8), RUN
PLAYS["bf_plain"] = (None, battle([0x001, 0x002, 0x003]), 236)
VERIFY_ARGS["bf_plain"] = ["--random-keys", "a+b+up+down+left+right", "--headless-args", "--press 5:start:4"]

# event scripts (scripts_items_maps.md 1.4, Poke B): each command at an example site, the script run
# from there on the farm map; the window opened as the A handler does. Commands no ROM script uses
# (and a few others) from a script written to $c700 (Poke C). Three plays, a third of the list each.
import reach_data  # noqa: E402

# A script that moves objects or patches the screen needs its own map (run on the farm map, objects
# that aren't there walked and animated from garbage), so each runs after a warp to its map
# (scripts_items_maps.md 3.1) when that map has a start position; floor scripts ($70) run in place.
_WINDOW = "c917=ff,c918=ff,c915=0,c916=0,c8eb=1"


def _warp(m):
    return "c96d=%x,c96e=0,c96f=%x,c970=%x,c971=%x,c972=%x,c96c=1,c88f=1" % ((m,) + reach_data.MAP_STARTS[m])


_runs = []        # each: the sets of one script run (a warp, then the start)
for _c, (_r, _g, _s, _p) in sorted(reach_data.SCRIPT_SITES.items()):
    _start = "d8d3=%x,d8d4=%x,d8d5=%x,d8d6=%x,d8d8=0,%s,d8d7=1" % (_g, _s, _p & 0xff, _p >> 8, _WINDOW)
    _runs.append(([_warp(_g)] if _g in reach_data.MAP_STARTS else []) + [_start])
for _c, _bytes in sorted(reach_data.RAM_SCRIPTS.items()):
    _b = ",".join("%x=%s" % (0xc700 + i, x) for i, x in enumerate(_bytes.split()))
    _runs.append([_warp(0x02), _b + ",d8d3=0,d8d4=0,d8d5=88,d8d6=42,d8d8=0,d8d7=1"])
for _i in range(3):
    _n = "sc_scripts%d" % (_i + 1)
    PLAYS[_n] = ("svc_base", [], 8)
    VERIFY_ARGS[_n] = ["--random-keys", "a+b+up+down", "--reopen", ";".join(x for r in _runs[_i::3] for x in r),
                       "--headless-args=--reopen-unstick"]

# maps (3.1, 3.2): a warp to each map of the warp list in turn (its entry script runs), 120 quiet
# frames on each for its tile animation; two plays
_warps = ["c96d=%x,c96e=0,c96f=%x,c970=%x,c971=%x,c972=%x,c96c=1,c88f=1" % ((_m,) + _xy)
          for _m, _xy in reach_data.WARPS]
for _i in range(2):
    _n = "mp_warps%d" % (_i + 1)
    PLAYS[_n] = ("svc_base", [], 8)
    VERIFY_ARGS[_n] = ["--random-keys", "a", "--reopen-wait", "120", "--reopen", ";".join(_warps[_i::2]),
                       "--headless-args=--reopen-unstick"]

# field items (2.1, 2.2): the bag filled with items 1-20, 21-40 and 41-43, random input in the field
# (A where nothing is ahead opens the field menu; ITEM is to its right)
_BAGS = {"it_bag1": range(0x01, 0x15), "it_bag2": range(0x15, 0x29), "it_bag3": list(range(0x29, 0x2c)) + [0xff] * 17}
for _n, _items in _BAGS.items():
    PLAYS[_n] = ("svc_base", pokes(",".join("%x=%x" % (0xca51 + i, v) for i, v in enumerate(_items))), 8)
    VERIFY_ARGS[_n] = ["--random-keys", "a+b+up+down+left+right"]

# other game modes, started from the field with the generic mode change (battle.md section 12):
# wGameMode, its state, then wGameModeChangeRequest
MODES = {"md_lesson": (0x09, 0), "md_menulesson": (0x0a, 0), "md_evt0": (0x03, 0), "md_evt1": (0x03, 1),
         "md_evt2": (0x03, 2), "md_evt3": (0x03, 3), "md_staff": (0x04, 0), "md_staffsave": (0x04, 1),
         "md_effect": (0x05, 0), "md_objtest": (0x08, 0), "md_msgdebug": (0x0b, 0), "md_tiles": (0x0c, 0)}
for _n, (_m, _st) in MODES.items():
    # the mode change is poked in the verify run (12-18), so the mode's init runs where it is checked
    PLAYS[_n] = ("svc_base", [], 2)
    VERIFY_ARGS[_n] = ["--random-keys", "a+b+up+down+left+right", "--headless-args=" + " ".join(
        "--poke 1:%s" % p for p in ("c88a=%x,c88b=%x,c88c=0,c88d=0,c88e=1" % (_m, _st)).split(","))]
# the NEST's map scene: GAME EDIT to map 8, then the scene's work area cleared and its trigger
PLAYS["md_mapscene"] = (None, game_edit(0, 0x08, 3, (0, 1, 2), 1) +
                        pokes(",".join("%x=0" % a for a in range(0xc0d8, 0xc100)) + ",d951=7", 890), 900)
VERIFY_ARGS["md_mapscene"] = ["--random-keys", "a"]
for _n, (_setup, _reopen) in SERVICES.items():
    PLAYS[_n] = ("svc_base", pokes(_setup), 30)
    VERIFY_ARGS[_n] = ["--random-keys", "a+b+up+down+left+right", "--reopen", _reopen]

# ---- round 2 of the decomp's reach recipes (12-18: work/reach/round2/*.md in its scratch folder) ----
_SAV = os.path.join(ROOT, "local", "sameboy.sav")
_ALL = "a+b+up+down+left+right"


def _v(name, *args, keys=_ALL, headless=""):
    VERIFY_ARGS[name] = ["--random-keys", keys] + list(args) + (["--headless-args=" + headless] if headless else [])


def _ram(text, at=0xc700):
    return ",".join("%x=%s" % (at + i, b) for i, b in enumerate(text.split()))


# link.md: the fake link partner in the core (dwm-headless --link-partner) answers as a second Game
# Boy. From the title of a cold boot with the save (state lk_base): the start menu's cursor held on
# VS MODE (2) or BREEDING (3) with only A let through there, the party monsters unmarked and at
# level 10 in work memory while the link lists are up (the save's four are three party monsters,
# levels 2-6: refused); after BREEDING's new monster (the field, map 8) back to the start menu.
# The breeding record 21 change (link.md 4: the partner's gender flipped and personality 18) while
# the exchange block's last 44 bytes arrive. Overrides: the partner quits or refuses in a state.
_UNMARK = "cac1=1,cb0c=a,cba1=a,cbeb=1,cc36=a,cc80=1,cccb=a"
_TOMENU = "c88a=1:c88a=0,c88b=1,c88c=0,c88d=0,c88e=1"
PLAYS["lk_base"] = ("COLD", [], 300)
for _n, _cur, _reply in (("lk_vs", 2, ""), ("lk_vs_q", 2, "2:17=fd,2:21=fe"), ("lk_vs_r", 2, "2:1b=fe"),
                         ("lk_br", 3, ""), ("lk_br_q", 3, "3:15=fe"), ("lk_br_r", 3, "3:17=fe")):
    PLAYS[_n] = ("lk_base", [], 2)
    _h = ("--link-partner --while c88a=0,c88b=1:c8e0=%d,joy&1 --while c88a=0,c88b=%d,c8d2<b:%s --when %s"
          % (_cur, _cur, _UNMARK, _TOMENU))
    if _cur == 3:
        _h += " --when c88a=0,c88b=3,c8d2=a,c872=0,c871<2d:d705^1,d75e=0,d75f=ff,d761=ff"
    if _reply:
        _h += " --link-reply " + _reply
    _v(_n, keys="a+b+up+down", headless=_h)

# link.md 6: the link result screen, game mode 6, needs no cable. From the field (svc_base, party of
# records 0-2): the prize (record 21, or record 20 lost) a copy of record 0, mode 6 started each time
# the field or the title is quiet. rs_full makes the farm look full while the outcome shows (release
# or replace); state $13 (the replace list) goes to $1f once each time (its redraw has no setter).
_REC0 = "02 2e 2c 37 24 f0 00 00 00 31 02 01 6e 86 9c f0 f0 f0 f0 f0 3d 29 24 25 28 2f 3c f0 f0 f0 f0 00 26 38 2f f0 f0 f0 f0 f0 00 1e 56 ff ff ff ff ff ff 6b ff ff ff ff ff ff ff ff ff ff ff ff ff ff ff ff ff ff ff ff ff ff ff ff 00 11 28 68 1a 00 53 00 53 00 36 00 36 00 52 00 67 00 23 00 3a 00 4b 00 00 00 8f 2c 32 88 00 00 00 00 00 00 00 01 00 00 00 01 02 02 00 00 00 00 01 01 01 02 02 02 03 03 00 2e 2c 37 28 f0 f0 f0 f0 00 36 24 39 3c f0 f0 f0 f0 00"
_r21 = " ".join("--poke 2:%x=%s" % (0xd6fa + i, b) for i, b in enumerate(_REC0.split()))
_r20 = " ".join("--poke 2:%x=%s" % (0xd665 + i, b) for i, b in enumerate(_REC0.split()))
_TEAM = "c8c3=3,c8c4=0,c8c5=1,c8c6=2"
_FULL = ",".join("%x=1" % (0xcac1 + n * 0x95) for n in range(3, 20))
for _n, _out, _rec, _full in (("rs_win", "db55=0", _r21, False), ("rs_full", "db55=0", _r21, True),
                              ("rs_lose", "db55=1,c8ba=14", _r20, False)):
    PLAYS[_n] = ("svc_base", [], 2)
    _go = "c88a=6,c88b=0,c88c=0,c88d=0,c88e=1,%s,%s" % (_TEAM, _out)
    _h = (_rec + " --when c88a=1,c8eb=0,c88f=0,c850=0:" + _go + " --when c88a=0,c850=0:" + _go +
          "")   # 12-18: no rule on $c8d2 (one that sent each list draw to $1f kept $13 from ever running)
    if _full:
        _h += " --while c88a=6,c8d2>0,c8d2<c:" + _FULL
    _v(_n, keys="a+b+up+down", headless=_h)

# round 4 link_items.md 1 (Recipe LR): the link result screen walked step by step. Only A at random;
# the farm full and every level 10 (the tens digit) once the screen is up; at the MON/EGG menu ($1d)
# first EGG with no eggs ("No egg.", $1e), then EGG with records 18 and 19 made eggs (egg bytes 2 and 1), then MON; in the list ($13) first a
# one-shot $1f (the redraw), then B, then the MON list; at INFO/OK ($16) first INFO (B closes the info
# screen at its stats page), then OK: the prize replaces a farm monster (the battery save is written
# in memory only: dwm-headless never writes the .sav).
_LEV = ",".join("%x=a" % (0xcb0c + n * 0x95) for n in range(20))
_FULLE = ",".join("%x=1,%x=0" % (0xcac1 + n * 0x95, 0xcb24 + n * 0x95) for n in range(3, 20))
PLAYS["rs_walk"] = ("svc_base", [], 2)
_go = "c88a=6,c88b=0,c88c=0,c88d=0,c88e=1,%s,db55=0" % _TEAM
_v("rs_walk", keys="a", headless=_r21 + " --when c88a=1,c8eb=0,c88f=0,c850=0:" + _go +
   " --when c88a=0,c850=0:" + _go +
   " --when c88a=6,c8d2=2:" + _FULLE + "," + _LEV +
   " --when c88a=6,c8d2=1d:c8e0=1;c8e0=1,%x=2,%x=1;c8e0=0" % (0xcb24 + 18 * 0x95, 0xcb24 + 19 * 0x95) +
   # (not in the egg list: its state $1f goes on to $20, past the state table, and the game restarts from
   # inside the interrupt; a C call never returns from that)
   " --when c88a=6,c8d2=13,c825=0,c8e0!81:c8d2=1f;joy&0,joy|2;joy|0" +
   " --when c88a=6,c8d2=17,c90e=3:joy&0,joy|2" +
   " --when c88a=6,c8d2=16:joy|0;c8df=1")

# round 4 link_items.md 2, Recipe Z: a cold boot with no save (cartridge RAM all 00): Start at the
# title runs ResetSaveRAMIfInvalid, which zero-fills save memory ("BLANK": no --sav)
PLAYS["z4_nosave"] = ("BLANK", [], 2)
_v("z4_nosave", keys="start+a")
# Recipe C (poke form): with the save, once the start menu is up (its set-up has checked the save),
# the party count in save memory ($a1c7) made 1: CONTINUE's summary blanks two slots
PLAYS["c4_party1"] = ("COLD", [], 2)
_v("c4_party1", keys="start+a", headless="--when c88a=0,c88b=1,c8d2=1:a1c7=1")
# Recipes L1, L2 (lk_vs's set-up): OK on the prize list's first entry, record 0 made a party monster
# again (the set-up unmarks it; state byte 02: the "can't" text, state $23), then at FIGHT/PRIZE/EXIT ($1b) record 21 made in use and PRIZE chosen (the
# opponent's prize info), closed with B at its stats page
PLAYS["lk4_prize"] = ("lk_base", [], 2)
_v("lk4_prize", keys="a+b+up+down", headless=(
    "--link-partner --while c88a=0,c88b=1:c8e0=2,joy&1 --while c88a=0,c88b=2,c8d2<b:%s --when %s"
    " --when c88a=0,c88b=2,c8d2=13:c8dc=1,cac1=2;joy|0 --when c88a=0,c88b=2,c8d2=1b:d6fa=1,c8dd=1"
    " --when c88a=0,c88b=2,c8d2=1c,c90e=3:joy&0,joy|2" % (_UNMARK, _TOMENU)))

# battle.md: three enemies (two of one species, group kind 3), S each round (--battle-s: HP/MP 999,
# rank 1, no conditions, resistances 0), Start pressed at frame 5.
_S = "--press 5:start:4 --battle-s "
_B4 = "4f 58 59 72 6c 6b 74 82 82 54 98 ab af a6 ac a7 a8 dd 9e 9f 30 a4"
_BAG = ",".join("%x=%x" % (0xca51 + i, v) for i, v in enumerate([0x13, 0x16, 0x18, 0x1a, 0x1b, 0x25, 0x07, 0x26]))
_LIST1 = ",".join("%x=%x" % (0xdc64 + i, v) for i, v in enumerate(
    [1, 0x37, 1, 2, 3, 0x2b, 1, 0, 3, 0x32, 1, 3, 0, 0xff, 0, 0xff]))
_LIST2 = ",".join("%x=%x" % (0xdc64 + i, v) for i, v in enumerate([3, 0x32, 3, 0x89] + [0, 0xff] * 6))
BATTLE2 = {
    # B4: the skill effects one round each; B5 the summons (the side's summoned bit cleared)
    "bf_skills2": ("a", "--force-actions " + ",".join(_B4.split())),
    "bf_summons": ("a", "--force-actions 84,85,86,87 --while c88a=2,d9ec=4:db00&fb,db01&fb"),
    # B6: enemies with BladeD and the counter / shield boost bits, ally 0 ramming ally 1 at rank 0,
    # every other round Kamikaze
    "bf_counter": ("a", "--force-actions 3a,3e --while c88a=2,d9ec=7:db29=4,db31=4,db39=4,db46=28,db47=28,"
                        "db48=28,dcec=3c,dced=1,dd0b=0"),
    # B1: no forced action; ally 0 with StepGuard, Blazemost, Heal, Blaze, Farewell, Blazemore and
    # MP 5 (field-only, not enough MP, page turn, enemy and ally target menus), random menu input
    "bf_menus": (_ALL + "+start", "--while c88a=2,d9ec=4:%s,dbc3=5,dbc4=0" % _LIST1),
    # B2: one ally left with Farewell and Guardian: "cannot use this skill in this battle"
    "bf_single": (_ALL, "--while c88a=2,d9ec=4:dd1c=ff,dd1d=ff,%s" % _LIST2),
    # B3: meat, BadMeat, staffs, the one-enemy staff, an antidote with enemy 4 poisoned, BeastTail
    "bf_items": (_ALL, "--while c88a=2,d9ec=4:%s,db22=1" % _BAG),
}
for _n, (_k, _a) in BATTLE2.items():
    PLAYS[_n] = (None, battle([0x001, 0x002, 0x003]), 236)
    _v(_n, keys=_k, headless=_S + _a)

# text_home.md 1: a RAM script ($c700) of 27 messages, one from each number range, then the enemy team
# roll ($5c, 8); 9-10: the plain and Super Game Boy palette fades (wIsCGB 0, wIsSGB 1), each pass
# set back when the fade ends
_MSGS = ("01 00 71 00 e4 00 05 01 70 01 a0 01 fb 01 00 02 48 02 c0 02 00 03 90 03 cb 03 01 04 78 04 e0 04 "
         "00 05 17 05 b6 05 e0 05 00 06 00 07 c6 07 0d 08 6a 08 ca 08 00 09 ff ff")
_POKEC = "d8d3=0,d8d4=0,d8d5=88,d8d6=42,d8d8=0,d8d7=1"
PLAYS["tx_msgs"] = ("svc_base", [], 2)
_v("tx_msgs", "--reopen", _ram(_MSGS) + "," + _POKEC + ";" + _ram("5c ff ff ff") + "," + _POKEC,
   keys="a", headless="--reopen-unstick")
_FADE = "c853=d2,c854=d2,c855=e2,c856=4,c857=0,c858=0,c81c=0,c81d=0,c850=ff"
_SGB = "c852=1f,c856=5,c857=0,c858=0,c81d=0,c81c=1,c850=ff"
PLAYS["tx_fades"] = ("svc_base", [], 2)
_v("tx_fades", "--reopen", ";".join([_FADE + ",c851=7", _FADE + ",c851=87", _SGB + ",c851=7", _SGB + ",c851=87"]),
   keys="a", headless="--when c81d=0,c850=0:c81d=1,c81c=0,c851=7")
# text_home.md 2, 12: field items on a hurt party (record 0 at 1 HP and 0 MP, record 1 knocked out),
# set again each time the field menu closes
_HEAL = ",".join("%x=%x" % (0xca51 + i, v) for i, v in enumerate(
    [0x01, 0x04, 0x06, 0x0c, 0x0f, 0x1f, 0x21, 0x23, 0x22, 0x24, 0x10, 0x11, 0x12, 0x0d, 0x0e, 0xff, 0xff, 0xff, 0xff, 0xff]))
PLAYS["it_heal"] = ("svc_base", [], 2)
_v("it_heal", headless="--when c88a=1,c8eb=0:%s,cb11=1,cb12=0,cb15=0,cb16=0,cba0=80,cba6=0,cba7=0" % _HEAL)
# text_home.md 3: poison while walking on MAZEWOD ($53)
PLAYS["fd_poison"] = ("svc_base", pokes("c96d=53,c96e=0,c96f=48,c970=0,c971=68,c972=0,c96c=1,c88f=1"), 8)
_v("fd_poison", keys="up+down+left+right", headless="--while c88a=1:cb0b|4,cb11=a")

# field.md 1: the area map on a gate floor, BeastTail in the bag and every screen visited (WarpStaff
# too, 10); Select opens it, any button closes it
PLAYS["fd_areamap"] = ("ge_floor", [], 2)
_v("fd_areamap", keys="a+b+up+down+left+right+select",
   headless="--while c88a=1:ca51=26,ca52=27," + ",".join("%x=1" % a for a in range(0xc950, 0xc960)))
# field.md 2: special floors, a random roll per floor change: floor 1 set, then the stairs' warp
# (bit 7 keeps the gate), again whenever the field is quiet (gates $11 battle room, $04 item room,
# $1b single item)
for _g in (0x11, 0x04, 0x1b):
    _n = "fd_gate%02x" % _g
    PLAYS[_n] = (None, game_edit(1, _g, 3, (0, 1, 2), 1), 900)
    _v(_n, "--reopen", "c939=1,c96d=0,c96e=80,c96c=1,c88f=1")
# field.md 3: map object movement legs, by poke on map object 1 of the farm: types 3, 4, 8, 9 with
# each leg, then 0e and 0f with each facing ($c926 = the screen, $c925 = 05)
_legs = []
for _t, _k in ((3, 4), (4, 8), (8, 2), (9, 2)):
    for _l in range(_k):
        _legs.append("d7f2&f0,d7f2|%x,d7f7&bf,d7fa=%x,d7f9=0" % (_t, _l))
for _t in (0x0e, 0x0f):
    for _d in range(4):
        _legs.append("c926=5,d7f2&f0,d7f2|%x,d7f7&bf,d7f8&fc,d7f8|%x,d7f9=0" % (_t, _d))
PLAYS["fd_legs"] = ("svc_base", [], 2)
_v("fd_legs", "--reopen", ";".join(_legs), "--reopen-wait", "90", keys="a")
# field.md 4b: SKIL heal spells (HealUs, HealAll, Heal and five more to turn the page) with record 0
# hurt and MP 99, set again each time the field menu closes
PLAYS["fd_healspell"] = ("svc_base", [], 2)
_v("fd_healspell", headless="--when c88a=1,c8eb=0:caea=2e,caeb=2d,caec=2b,caed=2c,caee=2f,caef=30,caf0=31,"
                            "caf1=33,cb15=63,cb16=0,cb11=1,cb12=0")
# field.md 8: map patches from RAM (tiles and attributes) through each script bank ($0d, $0e, $0f)
_PATCH = (_ram("24 ff 20 c7 61 ff 30 c7 ff ff") + "," + _ram("21 00 00 00 d8 00 00 d9", 0xc720) + "," +
          _ram("21 00 00 00 d8 00 00 d9", 0xc730))
PLAYS["fd_mappatch"] = ("svc_base", [], 2)
_v("fd_mappatch", "--reopen", ";".join("%s,d8d3=%x,d8d4=0,d8d5=%x,d8d6=42,d8d8=0,d8d7=1" % (_PATCH, g, p)
                                       for g, p in ((0x06, 0x76), (0x20, 0x61), (0x40, 0x28))), keys="a",
   headless="--reopen-unstick")
# field.md 9, 11: the coliseum's enemy roll (Poke B at COLISUM $52) and the debug test party
# ($c8ab, made on the next map load), each after a warp
PLAYS["fd_misc"] = ("svc_base", [], 2)
_v("fd_misc", "--reopen", "c96d=52,c96e=0,c96f=68,c970=0,c971=68,c972=0,c96c=1,c88f=1;"
   "d8d3=52,d8d4=0,d8d5=38,d8d6=0,d8d8=0,c917=ff,c918=ff,c915=0,c916=0,c8eb=1,d8d7=1;"
   "c8ab=1,c96d=4,c96e=0,c96f=68,c970=0,c971=68,c972=0,c96c=1,c88f=1", "--reopen-wait", "120", keys="a",
   headless="--reopen-unstick")
# field.md 12c: the effect test's screen effects row: quake with flashes (8) and wave (9)
PLAYS["md_effect2"] = ("svc_base", [], 2)
_v("md_effect2", headless="--poke 1:c88a=5 --poke 1:c88b=0 --poke 1:c88c=0 --poke 1:c88d=0 --poke 1:c88e=1 "
                          "--while c88a=5,c8da=3,c8e1<8:c8e1=8 --while c88a=5,c8da=3,c8e1>9:c8e1=9")

# ---- round 3 of the decomp's reach recipes (12-18: work/reach/round3/*.md in its scratch folder) ----
# Rules (--when) with sets split by ';' use the next set each time they fire; joy|0 is a set that
# does nothing (a round left alone).
_NOP = "joy|0"


def _bag(*items):
    items = list(items) + [0xff] * (20 - len(items))
    return ",".join("%x=%x" % (0xca51 + i, v) for i, v in enumerate(items))


# items.md F: every field item once on a gate floor (ge_floor: party position 0 is record 0), the
# field menu's cursor held on ITEM, only A pressed. Each time the field is quiet, the next item in
# bag slot 0 with record 0 hurt (HP 1, MP 0, max MP 10) and its condition made true.
_HURT = "cb0b=0,cb11=1,cb12=0,cb15=0,cb16=0,cb17=a,cb18=0"
_F = [(0x01, ""), (0x04, ""), (0x05, ""), (0x06, ""), (0x07, "cb0b=1f"), (0x08, "cb0b=1f"), (0x09, "cb0b=1f"),
      (0x0a, "cb0b=1f"), (0x0b, "cb0b=1f"), (0x0c, "cb0b=80,cb11=0"), (0x0d, ""), (0x0e, ""), (0x0f, ""),
      (0x10, ""), (0x11, ""), (0x12, ""), (0x16, ""), (0x17, "")]
_F += [(i, "cb25=80,cb26=80,cb28=80") for i in (0x1f, 0x21, 0x22, 0x23, 0x24)]
_F += [(None, ""), (0x26, ""), (0x28, "c93e&fd"), (0x2a, ""), (0x2b, ""), (0x27, ""), (0x29, ""), (0x1d, "")]
_fsets = []
for _i, _c in _F:
    _fsets.append(",".join(x for x in ((_bag(_i) if _i is not None else _bag()), _HURT, _c) if x))
_FIELD_ITEM = "--while c88a=1,c90d=2:c8da=1"
PLAYS["it3_field"] = ("ge_floor", [], 2)
# (12-18: the next set each time the field menu's main input is back; the menu never closes, so
# "the field quiet" (c8eb=0) came only once and the play used one item)
_v("it3_field", keys="a", headless=_FIELD_ITEM + " --when c88a=1,c90d=2:" + ";".join(_fsets))
# items.md F, swap: a Herb chosen, then on the target screen ($c90e = 6) slot 0 changed to the item
# (SageStone a few times for its 20% falls-apart text, the staffs, TinyMedal, item 0); the item
# list's unused state $0b once (then back to 0)
_swap = ["ca51=3"] * 4 + ["ca51=%x" % i for i in (0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1e, 0x25, 0x00)] + ["ca51=3"] * 4
PLAYS["it3_swap"] = ("ge_floor", [], 2)
_v("it3_swap", keys="a", headless=_FIELD_ITEM + " --when c88a=1,c90d=2:" + _bag(1) + "," + _HURT +
   " --when c88a=1,c90d=3,c90e=6:" + ";".join(_swap) +
   " --when c88a=1,c90d=3,c90e=2:c90e=b;" + ";".join([_NOP] * 40) + " --when c90e=b:c90e=0")
# items.md B: every battle item once, three enemies, S each round (--battle-s), the battle menu's
# cursor held on ITEM while the bag has something, only A. LifeAcorn's "can't use" text turns slot 0
# into an Antidote; a meat at enemy 4 as species $d7 ("nothing happens"); last an empty bag (the
# cursor goes back to FIGHT once the main menu is back: 12-18, poking it while the item step was $0b
# dispatched FIGHT with step $0b, off the end of its two-entry table); one round in four the action phase's unused state $0f.
_bsets = [_bag(0x0d), _bag(0x08), _bag(0x09), _bag(0x0a), _bag(0x0b), _bag(0x0c), _bag(0x13), _bag(0x16),
          _bag(0x18), _bag(0x19), _bag(0x1a), _bag(0x1b), _bag(0x1c), _bag(0x25), _bag(0x26),
          _bag(0x13) + ",dc40=d7", _bag()]
PLAYS["it3_battle"] = (None, battle([0x001, 0x002, 0x003]), 236)
_v("it3_battle", keys="a", headless=_S + "--while c88a=2,d9ec=4,d9f4=1,ca51!ff:c8da=2 --when c88a=2,d9ec=4,d9f4=1:" +
   ";".join(_bsets) + " --when c88a=2,d9f5=a:ca51=7 --when c88a=2,d9ec=4,d9f4=1,ca51=ff:c8da=0")
# items.md B17, B18: a Herb whose action becomes LifeAcorn's ($bc, "none") once the turn starts, every
# other round an empty bag, and the action phase's unused state $0f once in a while
PLAYS["it3_bnone"] = (None, battle([0x001, 0x002, 0x003]), 236)
_v("it3_bnone", keys="a", headless=_S + "--while c88a=2,d9ec=4,d9f4=1,ca51!ff:c8da=2 --when c88a=2,d9ec=4,d9f4=1:" +
   _bag(0x01) + ";" + _bag() + " --when c88a=2,d9ec>4,d9ec<8,ca51=1:db78=bc --when c88a=2,d9ec=4,d9f4=1,ca51=ff:c8da=0"
   " --when c88a=2,d9ec=7,d9ed=0:" + ";".join([_NOP] * 3 + ["d9ed=f"]))
# round 4 link_items.md 3. I1: WarpWing alone (it warps, so nothing comes after it in a bag sequence)
PLAYS["it4_warp"] = ("ge_floor", [], 2)
_v("it4_warp", keys="a", headless=_FIELD_ITEM + " --when c88a=1,c90d=2:" + _bag(0x1d))
# I2: LifeAcorn (can't be used in battle) ahead of a Herb: "Can't use this item in battle!", step $0a
PLAYS["it4_cant"] = (None, battle([0x001, 0x002, 0x003]), 236)
_v("it4_cant", keys="a", headless=_S + "--while c88a=2,d9ec=4,d9f4=1:c8da=2 --when c88a=2,d9ec=4,d9f4=1:" +
   _bag(0x0d, 0x01))
# I3: an Antidote on ally slot 0 made fallen in the ally menu (step 6), back once the text is out
PLAYS["it4_ally"] = (None, battle([0x001, 0x002, 0x003]), 236)
_v("it4_ally", keys="a", headless=_S + "--while c88a=2,d9ec=4,d9f4=1:c8da=2 --when c88a=2,d9ec=4,d9f4=1:" +
   _bag(0x07) + " --when c88a=2,d9f5=6:dd1b=1;dd1b=0")
# I4: three enemies (be_early's templates: 1-3 give one), an Antidote aimed at the enemy side (the
# side question, step 4, cursor $c8dd): the enemy menu (step 8); enemy slot 4 made fallen there
PLAYS["it4_enemy"] = (None, battle([0x010, 0x030, 0x050]), 236)
_v("it4_enemy", keys="a", headless=_S + "--while c88a=2,d9ec=4,d9f4=1:c8da=2 --when c88a=2,d9ec=4,d9f4=1:" +
   _bag(0x07) + " --when c88a=2,d9f5=4:c8dd=1 --when c88a=2,d9f5=8:dd1f=1;dd1f=0")
# I5: the item list's state $0b held two frames (a --while's sets, one a frame), then 0
PLAYS["it4_noop"] = ("ge_floor", [], 2)
_v("it4_noop", keys="a", headless=_FIELD_ITEM + " --when c88a=1,c90d=2:" + _bag(0x01) +
   " --when c88a=1,c90d=3,c90e=2:c90e=b --while c88a=1,c90e=b:joy|0;joy|0;c90e=0")
# I6: the shop (svc_shop's reopen) with the bag emptied at its main menu and the cursor on SELL
PLAYS["it4_sell"] = ("svc_base", [], 2)
_v("it4_sell", "--reopen", recipe_b(0x02, 0x0c, 0xffff), keys="a",
   headless="--when c905=2:" + _bag() + ",c8da=1")
# items.md P (seven script commands in one RAM script, party position 2 leaves), Q (the shop's SELL
# with an empty bag), field.md S1, S2 (RAM scripts), S3 ($44 at the arena desk's message), S4 (the
# castle's mode change, event demo 3), S5 (LIFECOD's prepared battle), field.md 6 (services by
# Recipe A: close, medal man's next reward, vault with nothing, take-hatched into a party of 2,
# library with an empty family), each when the field is quiet
_P = _ram("25 ff 51 ff 57 ff 59 ff 00 00 5c ff 5d ff 37 ff 01 00 ff ff") + ",d8e1=2," + _POKEC
_S1 = (_ram("0c ff 00 00 02 00 53 ff 50 ff 28 ff 0e c7 2b ff 12 c7 30 ff 00 00 18 c7 32 ff 00 00 1e c7 "
            "34 ff 00 00 24 c7 40 ff 00 00 2a c7 5f ff 00 00 30 c7 64 ff 34 c7 60 ff 38 c7 5e ff 65 ff ff ff") +
       ",ca40=0,cb19=64,caca=af,caea=f," + _POKEC)
_S2 = _ram("62 ff 63 ff 18 ff 01 00 ff ff") + ",d5d0=0," + _POKEC
_S3 = "c901=0,c902=1,c8f0=10,c8f1=7,d8d3=6,d8d4=0,d8d5=73,d8d6=2,d8d8=0,d8d7=1"
_S4 = "d8d3=0,d8d4=0,d8d5=ea,d8d6=2,d8d8=0,d8d7=1"
_S5 = "c96d=3f,c96e=0,c96f=48,c970=0,c971=38,c972=0,c96c=1,c88f=1;d8d3=3f,d8d4=1,d8d5=c,d8d6=0,d8d8=0,d8d7=1"
_SHOPQ = _bag() + "," + recipe_b(0x02, 0x0c, 0xffff)
_SV = ";".join([recipe_a(0x01, 0x0000), "d9e1=0,c903=0,c904=0," + recipe_a(0x0a, 0x0720),
                "ca65=0," + recipe_a(0x02, 0x06a0), "ca8d=2,ca90=ff,cbeb=1,ca40=5," + recipe_a(0x0b, 0x06f0),
                "ca94=0,ca95=0,ca96&f," + recipe_a(0x08, 0x0740)])
PLAYS["sc3_scripts"] = ("svc_base", [], 2)
_v("sc3_scripts", "--reopen", ";".join([_S1, _S2, _P, _S3, _SHOPQ, _SV, _S5, _S4]), keys="a+b+down",
   headless="--reopen-unstick")
# field.md 6.3: the monster namer with the owner's name changed on record 0; 6.4 the refused name
# (the keyboard's state 5 by poke)
PLAYS["sc3_namer"] = ("svc_base", [], 2)
_v("sc3_namer", "--reopen", "cacd=1," + recipe_b(0x1a, 0x02, 0x07) + ";" + recipe_b(0x1a, 0x02, 0x07),
   headless="--when c905=3,c825=0:c905=5;" + ";".join([_NOP] * 20))
# field.md S6: skip floors (floor event 4) on a gate floor
PLAYS["fd3_skip"] = ("ge_floor", [], 2)
_v("fd3_skip", "--reopen", "d8d3=70,d8d4=4,d8d5=9,d8d6=0,d8d8=0," + _WINDOW + ",d8d7=1", keys="a")
# field.md 2: the special floors of gates 9, 1, 5 and $0c
for _g in (0x09, 0x01, 0x05, 0x0c):
    _n = "fd_gate%02x" % _g
    PLAYS[_n] = (None, game_edit(1, _g, 3, (0, 1, 2), 1), 900)
    _v(_n, "--reopen", "c939=1,c96d=0,c96e=80,c96c=1,c88f=1")
# field.md 3: pace-three-tiles and slide, leg 1
PLAYS["fd3_legs"] = ("svc_base", [], 2)
_v("fd3_legs", "--reopen", "d7f2&b0,d7f2|5,d7f7&bf,d7f9=0,d7fa=1;d7f2&b0,d7f2|a,d7f7&bf,d7f9=0,d7fa=1;"
   "d7d2&b0,d7d2|5,d7d7&bf,d7d9=0,d7da=1;d7d2&b0,d7d2|a,d7d7&bf,d7d9=0,d7da=1", "--reopen-wait", "90", keys="a")
# field.md 4: the farm (svc_base is State F: 17 farm monsters, no eggs) with random menu input; the
# sleep question's unused repeat step by poke; a farm with nobody (SLEEP's finish)
_FARM = recipe_a(0x03, 0x06c0)
PLAYS["fm3_plain"] = ("svc_base", [], 2)
_v("fm3_plain", "--reopen", _FARM, headless="--when c8ef=3,c906=2,c825=0:c906=4;" + ";".join([_NOP] * 6))
_EMPTY = ",".join("%x=0" % (0xcac1 + n * 0x95) for n in range(3, 20))
PLAYS["fm3_empty"] = ("svc_base", [], 2)
_v("fm3_empty", "--reopen", _EMPTY + ",ca41&7f," + _FARM)
# field.md 5.2: breeding with the pedigree's and partner's resistances all 3 / 3, 3 / 2, 2 / 2 (one
# play each), 5.3: the hatch's skipped states 6-8 by poke
for _n, (_a, _b) in (("sh3_res6", (3, 3)), ("sh3_res5", (3, 2)), ("sh3_res4", (2, 2))):
    _res = (",".join("%x=%x" % (0xcce8 + i, _a) for i in range(27)) + "," +
            ",".join("%x=%x" % (0xcd7d + i, _b) for i in range(27)))
    PLAYS[_n] = ("svc_base", pokes(EGGS + "," + PAIR), 30)
    _v(_n, "--reopen", recipe_b(0x09, 0x05, 0x1d) + "," + PAIR + "," + _res)
PLAYS["sh3_hatch"] = ("svc_base", pokes(EGGS), 30)
_v("sh3_hatch", "--reopen", recipe_b(0x0c, 0x05, 0x12) + "," + EGGS,
   headless="--when c906=5,c825=0:c906=6;" + ";".join([_NOP] * 4))
# field.md 7: the INFO page's unused back step
PLAYS["fd3_info"] = ("svc_base", [], 2)
_v("fd3_info", headless="--while c88a=1,c90d=2:c8da=0 --when c88a=1,c90d=3,c90e=1:c90e=5;" + ";".join([_NOP] * 3))
# field.md 8.1: OBJTEST's sprite on animation list $54 (its stop command); 9: the warp effect's
# unused cases (7) for one frame during a warp
PLAYS["md_objanim"] = ("svc_base", [], 2)
_v("md_objanim", headless="--poke 1:c88a=8 --poke 1:c88b=0 --poke 1:c88c=0 --poke 1:c88d=0 --poke 1:c88e=1 "
   "--when c88a=8,c0d8=0:dd62=0,dd63=54,dd64=0,dd65=0")
PLAYS["fd3_warpfx"] = ("svc_base", [], 2)
_v("fd3_warpfx", "--reopen", _ram("3b ff 04 00 e8 00 a8 00 ff ff") + "," + _POKEC, keys="a",
   headless="--when c88a=1,c905=2:c905=7;" + _NOP + " --when c905=7:c905=2")

# battle.md K1, K2, K4, K6, K7: one round each of TwinSlash (the attacker blinks), Kamikaze with enemy
# 6 at 1 HP, LifeSong on the second turn with ally 2 and enemy 6 down, Defence with enemy 5 poisoned
# at 1 HP, then Defence with four cursed at 1 HP
_K = [("3b", _NOP), ("3e", "dbaf=1,dbb0=0"),
      ("95", "dd1d=1,dba7=0,dba8=0,dd21=1,dbaf=0,dbb0=0,db07=10,db0f=10,db27=10,db2f=10"),
      ("8d", "dd1d=0,dd21=0,db2a=1,dbad=1,dbae=0")]
_K += [("8d", "db0a=20,db12=20,db2a=20,db32=20,dba5=1,dba6=0,dba7=1,dba8=0,dbad=1,dbae=0,dbaf=1,dbb0=0")] * 6
PLAYS["bf3_steps"] = (None, battle([0x001, 0x002, 0x003]), 236)
_v("bf3_steps", keys="a", headless=_S + "--force-actions " + ",".join(a for a, _ in _K) +
   " --when c88a=2,d9ec=4:" + ";".join(p for _, p in _K))
# battle.md A1: enemy 4's AI with the slayer skills, ally 0 a different family each round
_A1 = ("dd0f=2,dc48=ff,dc50=96,dc58=96," + _ram("01 49 01 4b 01 4c 01 4d 01 4e 01 d7 01 d8 01 4f", 0xdca4) +
       "," + ",".join("%x=0" % a for a in range(0xdd28, 0xdd3d)))
PLAYS["bf3_slayer"] = (None, battle([0x001, 0x002, 0x003]), 236)
_v("bf3_slayer", keys="a", headless=_S + "--force-actions 8d --when c88a=2,d9ec=4:" +
   ";".join(_A1 + ",dc3c=%x" % s for s in (0x14, 0x46, 0x82, 0x9b, 0xaf, 0x6e, 0x5a)))
# battle.md M1, M2: PLAN with the allies paralysed, ally 0 with no skills and ally 1 with Heal only,
# the give-up question (a scripted battle's kind and group), random menu input
_M = ["db02=40,db0a=40,db12=40", _ram("00 ff " * 8, 0xdc64) + "," + _ram("03 2b " + "00 ff " * 7, 0xdc74)]
PLAYS["bf3_menus"] = (None, battle([0x001, 0x002, 0x003]), 236)
_v("bf3_menus", headless=_S + "--while c88a=2,d9ec=4:db73=2,d8d3=5d --when c88a=2,d9ec=4:" + ";".join(_M))
# battle.md L1: record 0 with eight skills, a pending one learned at level 13, at level 50 with the
# exp for more; the battle won by attack 999 (the forget-a-skill screens)
_L1 = (_ram("00 03 06 09 0c 0f 12 15 01", 0xcaea) + "," + ",".join("%x=ff" % a for a in range(0xcaf3, 0xcb0b)) +
       ",cb0c=32,cb0d=63,cb0e=7f,cb0f=96,cb10=98")
PLAYS["bf3_forget"] = (None, battle([0x001]), 236)
_v("bf3_forget", "--frames", "6000", keys="a+b+up+down", headless="--press 5:start:4 --force-actions 3a " +
   " ".join("--poke 120:" + p for p in _L1.split(",")) + " --while c88a=2,d9ec=4:dbe3=e7,dbe4=3,dbe5=e7,dbe6=3")
# battle.md E1: the effect test's screen effect row, every type (0 to $0c) in turn
PLAYS["md_effect3"] = ("svc_base", [], 2)
_v("md_effect3", headless="--poke 1:c88a=5 --poke 1:c88b=0 --poke 1:c88c=0 --poke 1:c88d=0 --poke 1:c88e=1 "
   "--when c88a=5,c8da=3:" + ";".join("c8e1=%x" % t for t in (0, 1, 7, 8, 9, 0xa, 0xb, 0xc)))
# battle.md D1: the debug menu's GOTO PROGRAM and SOUND TEST screens (Start not pressed in GOTO)
for _n, _st in (("md_goto", 1), ("md_sound", 4)):
    PLAYS[_n] = ("svc_base", [], 2)
    _v(_n, keys="a+b+up+down+left+right", headless="--poke 1:c88a=7 --poke 1:c88b=%x --poke 1:c88c=0 "
       "--poke 1:c88d=0 --poke 1:c88e=1" % _st)
# battle.md D4: the intro from power on with no button that skips it (scene 5)
PLAYS["md_intro"] = ("COLD", [], 2)
_v("md_intro", "--frames", "4000", keys="select")

# battle.md D2, T1: the message debug screen opening each text bank's first number and the number
# that runs on into the next bank (entry and number poked, B pressed), every 256 frames
_MD = [(0x0f, 0), (0x0f, 0xe2), (0x10, 0), (0x10, 0x98), (0x11, 0), (0x11, 0x44), (0x12, 0), (0x12, 0xc8),
       (0x13, 0), (0x13, 0x74), (0x14, 0), (0x14, 0x12), (0x14, 0xf2), (0x16, 0), (0x16, 0xc0), (0x17, 0),
       (0x17, 0x68), (0x18, 0), (0x18, 0xf0), (0x19, 0), (0x21, 0), (0x23, 0), (0x24, 0)]
PLAYS["md_msgdbg2"] = ("svc_base", [], 2)
_v("md_msgdbg2", "--frames", "7000", keys="a", headless="--poke 1:c88a=b --poke 1:c88b=0 --poke 1:c88c=0 "
   "--poke 1:c88d=0 --poke 1:c88e=1 --when c88a=b,c8a4=0:" +
   ";".join("df00=%x,df01=%x,df02=%x,df03=%x,joy|2" % (e, n, e & 0xfc, e & 3) for e, n in _MD))

# ---- round 4, parts 2 and 3 (12-18: work/reach/round4/field.md and battle.md) ----
# field.md F0: the debug test party made in a verified play (svc_base already is State F, but its
# set-up ran in --make): $c8ab poked, then a warp to the farm map
PLAYS["f4_debugparty"] = ("svc_base", [], 2)
_v("f4_debugparty", "--reopen", "c8ab=1," + _warp(0x04), keys="a")
# N1: the Monster Namer with record 0's owner not the player (ask again), the owner put back at step 8,
# then the naming keyboard with a forbidden name and the cursor on END
PLAYS["sc4_namer"] = ("svc_base", [], 2)
_v("sc4_namer", "--reopen", "cacd=6f," + recipe_b(0x1a, 0x02, 0x07), keys="a",
   headless="--when c8ef=9,c906=8:cacd=6e --when c8ef=f,c905=3,c825=0:c0c8=62,c0c9=62,c0ca=62,c0cb=62,"
   "c0cc=9f,c8da=d,c8db=4")
# K1-K5: the farm (State F), one command per play, each step's box cursor set as it opens; a viewer
# closed with B one frame in four
_VIEW = ";".join(["joy&0,joy|2"] + ["joy&0"] * 3)
PLAYS["fm4_pickup"] = ("svc_base", [], 2)
_v("fm4_pickup", "--reopen", _FARM, keys="a", headless=(
   "--while c8ef=3,c905=2:c8da=1 --while c8ef=3,c905=3,c906=c:c8dd=0 --when c8ef=3,c905=3,c906=1c:c8dc=0;c8dc=1 "
   "--when c8ef=3,c905=3,c906=12:c8dc=0;c8dc=1 --while c8ef=3,c905=3,c906=1d:" + _VIEW +
   " --while c8ef=3,c905=3,c906=15:" + _VIEW))
PLAYS["fm4_separate"] = ("svc_base", [], 2)
_v("fm4_separate", "--reopen", _FARM, keys="a", headless=(
   "--while c8ef=3,c905=2:c8da=3 --while c8ef=3,c905=3,c906=2:c8db=0 --when c8ef=3,c905=3,c906=8:c8de=0;c8de=1 "
   "--while c8ef=3,c905=3,c906=b:" + _VIEW))
PLAYS["fm4_checkegg"] = ("svc_base", [], 2)
_v("fm4_checkegg", "--reopen", "cb24=1," + _FARM, keys="a+b",
   headless="--while c8ef=3,c905=2:c8da=2 --while c8ef=3,c905=3,c906=2:c8db=1")
PLAYS["fm4_sleepfin"] = ("svc_base", [], 2)
_v("fm4_sleepfin", "--reopen", _EMPTY + ",ca41&7f," + _FARM, keys="a", headless="--while c8ef=3,c905=2:c8da=4")
PLAYS["fm4_sleeprep"] = ("svc_base", [], 2)
_v("fm4_sleeprep", "--reopen", _FARM, keys="a+b",
   headless="--while c8ef=3,c905=2:c8da=4 --when c8ef=3,c905=3,c906=2,c825=0:c906=4,joy&0")
# B1, B2: breeding with every record level 10, even records male and odd female (any pair a breeding
# pair), plus 98, no eggs, the resistances of even and odd records 3 / 3, 3 / 2, 2 / 2
for _n, (_a, _b) in (("sh4_res6", (3, 3)), ("sh4_res5", (3, 2)), ("sh4_res4", (2, 2))):
    _p = []
    for _r in range(20):
        _o = 0xcac1 + _r * 0x95
        _p += ["%x=a" % (_o + 0x4b), "%x=62" % (_o + 0x62), "%x=0" % (_o + 0x63),
               "%x%s" % (_o + 0x0b, "|1" if _r & 1 else "&fe")]
        _p += ["%x=%x" % (_o + 0x68 + i, _b if _r & 1 else _a) for i in range(27)]
    PLAYS[_n] = ("svc_base", [], 2)
    _v(_n, "--reopen", ",".join(_p) + "," + recipe_b(0x09, 0x05, 0x1d))
# B3: record 10 an egg, HATCH (the shrine's second row), its INFO/OK box sent to the unused state 6
PLAYS["sh4_hatch"] = ("svc_base", [], 2)
_v("sh4_hatch", "--reopen", "d0f6=1,d0f5=0," + recipe_b(0x09, 0x05, 0x1d), keys="a",
   headless="--while c8ef=6,c905=2:c8da=1 --when c8ef=6,c905=3,c8da=81,c906=5,c825=0:c906=6,joy&0")
# B4: script command $3a (hatch record $ca40, a warp to the NEST) from a script at $c700
PLAYS["sc4_hatchwarp"] = ("svc_base", [], 2)
_v("sc4_hatchwarp", "--reopen", "ca40=0," + _ram("4e ff 3a ff ff ff") + "," + _POKEC, keys="a")
# E1 (and battle.md X3): the effect test's row 3 (the cursor starts there) with each screen effect in
# turn as the last one ends, the actor blink by poke; then row 0 (start an effect), row 1 (the
# picture), and Up / Down onto row 3. E2: the blink with the link flag on every other time.
_MODE5 = "--poke 1:c88a=5 --poke 1:c88b=0 --poke 1:c88c=0 --poke 1:c88d=0 --poke 1:c88e=1 "
_BLINK = "c8e1=d,db88=4,dd1f=0,c863&fd"
PLAYS["md4_fx"] = ("svc_base", [], 2)
_v("md4_fx", keys="a", headless=_MODE5 + "--while c88a=5:c8da=3 --when c88a=5,da82=1:" +
   ";".join(["c8e1=%x" % t for t in (8, 9, 0xa, 0, 1, 7, 0xb, 0xc)] + [_BLINK]))
PLAYS["md4_blink"] = ("svc_base", [], 2)
_v("md4_blink", keys="a", headless=_MODE5 + "--while c88a=5:c8da=3 --when c88a=5,da82=1:" + _BLINK +
   ",c86c=0 --when c88a=5,da82=0:c86c=1;joy|0")
PLAYS["md4_fxrows"] = ("svc_base", [], 2)
_v("md4_fxrows", keys="a+right+up+down", headless=_MODE5 + "--when c88a=5,c8da=0:joy|0;c8da=1;c8da=3")
# M1: farm object 0 a wanderer that checks the player, its screen the special one, no treasure list,
# a window with no script (message $0211); M2: message $0217 on a floor (the mimic battle); M3: bit 7
# of $c8eb (the naming keyboard between two screen-state swaps)
PLAYS["fd4_mapobj"] = ("svc_base", [], 2)
_v("fd4_mapobj", "--reopen", "d7d2=e,d7d7&bf,c926=5,d793=ff,c917=11,c918=2,c915=0,c916=0,c8eb|1", keys="a")
PLAYS["fd4_mimic"] = ("ge_floor", [], 2)
_v("fd4_mimic", "--reopen", "c917=17,c918=2,c915=0,c916=0,c8eb|1", keys="a")
PLAYS["fd4_swapscr"] = ("svc_base", [], 2)
_v("fd4_swapscr", "--reopen", "c8f2=c2,c8f3=ca,c8eb|80", keys="a+b+up+down+left+right+start")
# D1: a gate floor of gate $0c (layouts with damage tiles), random walking; D2: record 0 (party
# position 0) at HP 0 without the fainted bit, one step
PLAYS["ge_floor_c"] = (None, game_edit(1, 0x0c, 3, (0, 1, 2), 1), 900)
PLAYS["fd4_damage"] = ("ge_floor_c", [], 2)
_v("fd4_damage", keys="a+up+down+left+right")
PLAYS["fd4_faint"] = ("ge_floor", [], 2)
_v("fd4_faint", "--reopen", "cb11=0,cb12=0,cb0b&7f", keys="a+up+down+left+right")
# J1, J2: the save summaries with one monster in the save's party count (save RAM $a1c7)
PLAYS["fd4_journal"] = ("svc_base", [], 2)
_v("fd4_journal", keys=_ALL + "+start", headless="--when c88a=1,c90d=2:a1c7=1")
PLAYS["svc4_npcsave"] = ("svc_base", pokes("cba1=a,cc36=a"), 30)
_v("svc4_npcsave", "--reopen", recipe_b(0x06, 0x0b, 0x78) + ",cba1=a,cc36=a,a1c7=1")
# G2: the Super Game Boy flag on: a message window opened and closed, warps across map $30 (borders)
PLAYS["fd4_sgb"] = ("svc_base", [], 2)
_v("fd4_sgb", "--reopen", "c81c=1,c917=11,c918=2,c915=0,c916=0,c8eb|1;c81c=1," + _warp(0x31) + ";c81c=1," +
   _warp(0x04) + ";c81c=0", keys="a")
# V1, V2: the vault with 1,000 banked and an empty vault list; the gold amount poked at its entry
PLAYS["svc4_vault"] = ("svc_base", [], 2)
_v("svc4_vault", "--reopen", "ca4e=e8,ca4f=3,ca50=0,ca65=0," + recipe_a(0x02, 0x06a0), keys="a+b+up+down",
   headless="--when c8ef=2,c905=3,c906=2:c8df=1,c8e0=0,c8e1=0")
# section 11: fd3_warpfx put $c905 back in the same frame (rules run in order): the restore rule first
PLAYS["fd4_warpfx"] = ("svc_base", [], 2)
_v("fd4_warpfx", "--reopen", _ram("3b ff 04 00 e8 00 a8 00 ff ff") + "," + _POKEC, keys="a",
   headless="--when c905=7:c905=2 --when c88a=1,c8eb=20,c905=2:c905=7")
# A1, A2 (and battle.md X4): OBJTEST's states by poke, then animation list $6e script 1 from $cd20
PLAYS["md4_objtest"] = ("svc_base", [], 2)
_v("md4_objtest", "--frames", "3000", keys="select", headless=(
   "--poke 1:c88a=8 --poke 1:c88b=0 --poke 1:c88c=0 --poke 1:c88d=0 --poke 1:c88e=1 --poke 61:c0d8=3 "
   "--poke 71:c0d8=4 --poke 81:c0d8=1 " + " ".join("--poke 150:" + p for p in
   (_ram("00 01 fe 01 fe 00 ff ff", 0xcd20) + ",dd63=6e,dd64=1,dd65=0,dd62=0").split(","))))

# battle.md: three enemies, S each round, the join question answered B (a won battle ends there)
_JOIN = " --when c88a=2,d9ec=d,d9f4=3:joy&0,joy|2"
_BATTLE4 = {
    "bf4_blink": ("3b", "--when c88a=2,d9ec=4:dbeb=c8,dbec=0,dbed=c8,dbee=0,dbef=c8,dbf0=0"),
    "bf4_twinself": ("8d", "--when c88a=2,d9ec=4:dcf4=3b,dcf5=5,dd17=2"),
    "bf4_counter": ("3a", "--when c88a=2,d9ec=4:db29=4,db31=4,db39=4,db46=8,db47=8,db48=8,dbe3=c8,dbe4=0,"
                          "dbe5=c8,dbe6=0,dbe7=c8,dbe8=0,dd1b=0 --when c88a=2,d9ec=7:joy|0;dba3=1,dba4=0"),
    "bf4_cmiss": ("3a", "--when c88a=2,d9ec=4:db29=4,db31=4,db39=4,db46=8,db47=8,db48=8,dbe3=c8,dbe4=0,"
                        "dbe5=c8,dbe6=0,dbe7=c8,dbe8=0 --while c88a=2,d9ed=13,d9ee=1:db56=1,db57=0"),
    "bf4_kami": ("8d", "--when c88a=2,d9ec=4:dcf8=3e,dcf9=0,dd19=2,dbaf=1,dbb0=0"),
    "bf4_life": ("95", "--when c88a=2,d9ec=4:" + _K[2][1]),
    "bf4_poison": ("8d", "--when c88a=2,d9ec=4:" + _K[3][1]),
    "bf4_curse": ("8d", "--when c88a=2,d9ec=4:" + _K[4][1]),
    "bf4_sk9f": ("8d", "--when c88a=2,d9ec=4:dcf4=9f,dcf5=4,dd17=2,dcf6=9f,dcf7=5,dd18=2,dcf8=9f,dcf9=6,dd19=2"),
    "bf4_revive": ("31", "--when c88a=2,d9ec=4:dd1d=1,dba7=0,dba8=0"),
    "bf4_smash": ("a2,a4", ""),
    "bf4_rd1": ("5c,5c,00,3a,3a", "--when c88a=2,d9ec=4:db01=40,db4b=4;db24=40,db2c=40,db34=40;"
                "db24=20,db2c=20,db34=20;db28=8,db30=8,db38=8;db28=10,db29=50,db30=10,db31=60,db38=10,db39=40"),
    "bf4_rd2": ("51,3a,5c,17,3a", "--when c88a=2,d9ec=4:db03=8,db0b=8,db13=8;db27=40,db2f=40,db37=40;"
                "db25=40,db2d=40,db35=40;db25=80,db2d=80,db35=80;joy|0 "
                "--when c88a=2,d9ec=7:joy|0;joy|0;joy|0;joy|0;db26=40"),
    "bf4_demagic": ("52,80", ""),
    "bf4_surge": ("81", "--when c88a=2,d9ec=4:db02=80,db22=80"),
    "bf4_rethink": ("00", "--when c88a=2,d9ec=4:dd0f=2,dbcb=0,dbcc=0 --when c88a=2,d9ec=7:c88b=0 "
                          "--while c88a=2,d9ec=7:dd72=0"),
    "bf4_default": ("8d", "--when c88a=2,d9ec=7:dcf8=ff,db32=40"),
    "bf4_biattack": ("51", "--while c88a=2,db8a=51,d9ee=b,db88<3:dd1f=1,dd20=1,dd21=1 "
                           "--when c88a=2,d9ec=4:dd1f=0,dd20=0,dd21=0"),
    "bf4_ai2": ("8d", "--when c88a=2,d9ec=4:dd0f=2,dc48=96,dc50=ff,dc58=96," +
                _ram("02 24 02 82 02 25 02 22 02 91 02 26 02 8a 02 1c", 0xdca4) + "," +
                _ram("01 5c 01 6e 01 3a ff ff ff ff ff ff ff ff ff ff", 0xdc64) + "," +
                ",".join("%x=0" % a for a in range(0xdd28, 0xdd3d))),
    "bf4_ai3": ("8d", "--when c88a=2,d9ec=4:dd0f=2,dc48=96,dc50=96,dc58=ff,db2a=30," +
                _ram("03 35 03 36 03 81 ff ff ff ff ff ff ff ff ff ff", 0xdca4)),
    "bf4_obey": ("8d", "--when c88a=2,d9ec=4:dc2b=f0,c1ca=ff --when c88a=2,d9ec=5:c8da=81"),
}
for _sk in ("a6", "a7", "a8", "ac", "dd", "9e"):
    _BATTLE4["bf4_sk" + _sk] = (_sk, "")
for _n, (_acts, _h) in _BATTLE4.items():
    PLAYS[_n] = (None, battle([0x001, 0x002, 0x003]), 236)
    _v(_n, keys="a", headless=_S + "--force-actions " + _acts + (" " + _h if _h else "") + _JOIN)
# SP3: enemies whose skills hold RUN ($db), Transform; SP4: enemies with Ironize variants, then slot 5's
# first skill $97 and slot 6 at 1 HP (its reload substitutes); SP7: three of one species, FireAir
for _n, _t, _acts, _h in (("bf4_transform", (0x01e, 0x0b5, 0x001), "29", ""),
                          ("bf4_variants", (0x0a5, 0x0c6, 0x001), "3a", "--when c88a=2,d9ec=4:dcb5=97,dbaf=1,dbb0=0"),
                          ("bf4_group", (0x001, 0x001, 0x001), "5c", "")):
    PLAYS[_n] = (None, battle(list(_t)), 236)
    _v(_n, keys="a", headless=_S + "--force-actions " + _acts + (" " + _h if _h else "") + _JOIN)
# IT1: an item each round (bag slot 0) with its condition, ITEM held on the main menu, A and Down
# (the side question and target rows by chance), three of one species
_IT = [_bag(0x1b) + ",dd44=c,dd4b=c,dd52=c,dd1d=0", _bag(0x1a) + ",dd46=3,dd4d=3,dd54=3",
       _bag(0x0b) + ",db0a=80,db12=80", _bag(0x07) + ",db22=1", _bag(0x0c) + ",dd1d=1,dba7=0,dba8=0",
       _bag(0x13) + ",dd1d=0"]
PLAYS["bf4_items"] = (None, battle([0x001, 0x001, 0x001]), 236)
_v("bf4_items", keys="a+down", headless=_S + "--while c88a=2,d9ec=4,d9f4<3:c8da=2,db73=1 --when c88a=2,d9ec=4:" +
   ";".join(_IT) + " --when c88a=2,d9f5=4,ca51=7:c8dd=1" + _JOIN)
# MN1: menus with random keys, PLAN held on the main menu: RUN only says no ($db73=1); ally 0 with StepGuard, Farewell, Blaze and
# MP 1, ally 1 with no skills; confusion every other PLAN, a tactics pick confused, Farewell's target
# knocked out or the side emptied (put back when the round starts)
PLAYS["bf4_menus"] = (None, battle([0x001, 0x002, 0x003]), 236)
_v("bf4_menus", keys=_ALL + "+start", headless=_S + "--while c88a=2,d9ec=4,d9f4<3:c8da=1 "
   "--when c88a=2,d9ec=4:db73=1,dbc3=1,dbc4=0," +
   _ram("01 37 03 32 01 00 00 ff 00 ff 00 ff 00 ff 00 ff", 0xdc64) + "," + _ram("00 ff " * 8, 0xdc74) +
   " --when c88a=2,d9f4=2:db02=10,db0a=10,db12=10;joy|0 --when c88a=2,d9f4=9:db02=0,db0a=0,db12=0"
   " --when c88a=2,d9f4=3,d9f5=4:db12=10 --when c88a=2,d9f7=6:dd1d=1 --when c88a=2,d9f7=4:dd1c=ff,dd1d=ff;joy|0"
   " --when c88a=2,d9ec=5:dd1c=0,dd1d=0" + _JOIN)
# MN2: the give-up question (a scripted battle's kind and group), RUN held, A and B only
PLAYS["bf4_giveup"] = (None, battle([0x001, 0x002, 0x003]), 236)
_v("bf4_giveup", keys="a+b", headless=_S + "--when c88a=2,d9ec=4:db73=2,d8d3=5d --while c88a=2,d9ec=4,d9f4=2:c8da=3")
# RC1: a recruit into the full roster (BATTLE EDIT's 20 records): one enemy, offered to join (recruit
# points at the top), beaten by attack 999; the party panel's status view and ally 0 poisoned until
# the join question, no eggs at first; the chooser: EGG (none), EGG (two made, the list closed with B),
# MON; the release list's fourth row (record 3), release; the party made full before "take it with
# you?", the swap list's first monster INFO then send to the farm
_NOEGG = ",".join("%x=0" % (0xcb24 + n * 0x95) for n in range(20))
PLAYS["rc4_recruit"] = (None, battle([0x001]), 236)
_v("rc4_recruit", "--frames", "6000", keys="a", headless=(
   "--press 5:start:4 --force-actions 3a --when c88a=2,d9ec=4:db83=ff,db84=7f,dbe3=e7,dbe4=3,dbe5=e7,dbe6=3,"
   "dbe7=e7,dbe8=3 --while c88a=2,d9ec>9,d9ec<d:d9f3=1,db02=1 --when c88a=2,d9ec=d:db02=1," + _NOEGG +
   " --when c88a=2,d9ec=d,d9f4=21:c8e4=1;c8e4=1,cd78=2,ce0d=1;c8e4=0 --when c88a=2,d9ec=d,d9f4=9:joy&0,joy|2;c8dc=3"
   " --when c88a=2,d9ec=d,d9f4=c:c8dd=1 --when c88a=2,d9ec=d,d9f4=e:ca8d=3,ca8e=0,ca8f=1,ca90=2,cac1=2,cb56=2,cbeb=2"
   " --when c88a=2,d9ec=d,d9f4=17:joy|0;c8e0=1"))
# LK1: lk_vs lost with a staked monster
PLAYS["lk4_stake"] = ("lk_base", [], 2)
_v("lk4_stake", keys="a+b+up+down", headless=(
   "--link-partner --while c88a=0,c88b=1:c8e0=2,joy&1 --while c88a=0,c88b=2,c8d2<b:%s --when %s "
   "--while c88a=2,d9ec=11:c8ba=5,db55=1" % (_UNMARK, _TOMENU)))

# scripted recordings (NAME.state from PLAYS, NAME.inputs written here): verify_hooks --replay.
# recruit_list: down the release list one entry at a time to the 12th (records past 2), each
# opened (A) and its pages turned with A until the screen closes, then the next.
JOY = {"a": 1, "b": 2, "select": 4, "start": 8, "right": 16, "left": 32, "up": 64, "down": 128}


def recruit_list_inputs():
    # the list ("Choose a monster to release", four records a page) takes Down and Right held 10
    # frames; A on a monster gives INFO / OK, A again the info screen. There A turns the page
    # (states 3 to 9 of wSubmenuState $c90e) and B goes back one; B on the first page closes it.
    # B held 12 frames goes from INFO / OK back to the list. One cycle is 500 frames.
    seq = [0] * 300

    def at(t, b, n):
        for k in range(n):
            seq[t + k] |= JOY[b]

    # records 3, then 4..7 (page 2), 8..11, 12..15, 16..19
    moves = [["down"] * 3] + ([["right"]] + [["down"]] * 3) * 4
    for m in moves:
        t = len(seq)
        d = 30 * (len(m) - 1)
        seq.extend([0] * (500 + d))
        for i, b in enumerate(m):
            at(t + 20 + i * 30, b, 10)
        for off in (50, 80, 130, 170, 210):
            at(t + d + off, "a", 6)
        for off in (260, 300, 340, 380):
            at(t + d + off, "b", 6)
        at(t + d + 460, "b", 12)
    return seq


RECORDINGS = {"recruit_list": recruit_list_inputs}


def write_inputs(name):
    seq = RECORDINGS[name]()
    with open(os.path.join(OUT, name + ".inputs"), "wb") as f:
        f.write(b"DWMREC1\0" + bytes([0]))      # REC_MAGIC, played with hooks off
        for j in seq:
            f.write(bytes([j, 0]))


def make(rom, name):
    start, args, frames = PLAYS[name]
    src = START if start is None else os.path.join(OUT, start + ".state")
    state = os.path.join(OUT, name + ".state")
    png = os.path.join(OUT, name + ".png")
    first = ["--sav", _SAV] if start == "COLD" else [] if start == "BLANK" else ["--state-in", src]
    cmd = [EXE, rom] + first + args + ["--frames", str(frames), "--state-out", state,
                                                  "--shot", "%d:%s" % (frames - 1, png)]
    r = subprocess.run(cmd, capture_output=True, text=True)
    ok = r.returncode == 0 and os.path.exists(state)
    print("%-14s %s" % (name, "made" if ok else "FAILED\n" + r.stdout + r.stderr))
    return ok


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("rom")
    ap.add_argument("--make", action="store_true")
    ap.add_argument("--verify", action="store_true")
    ap.add_argument("--frames", type=int, default=20000)
    ap.add_argument("--only")
    a = ap.parse_args()
    names = [a.only] if a.only else list(PLAYS)
    os.makedirs(OUT, exist_ok=True)
    if a.make:
        for n in names:
            if not make(a.rom, n):
                return 1
            if n in RECORDINGS:
                write_inputs(n)
    if a.verify:
        for n in names:
            log = os.path.join(ROOT, "local", "verify_debug_%s.log" % n)
            play = (["--replay", os.path.join(OUT, n)] if n in RECORDINGS else
                    ["--frames", str(a.frames), "--state", os.path.join(OUT, n + ".state")])
            with open(log, "w") as f:
                subprocess.run([sys.executable, os.path.join(HERE, "verify_hooks.py"), a.rom] + play +
                               VERIFY_ARGS.get(n, []) + ["--write", "--merge"], stdout=f, stderr=subprocess.STDOUT)
            with open(log) as f:
                for line in f:
                    if "WRONG" in line or "wrote" in line or "safe as C" in line:
                        print("%-14s %s" % (n, line.rstrip()))
    return 0


if __name__ == "__main__":
    sys.exit(main())
