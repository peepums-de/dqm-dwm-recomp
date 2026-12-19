#!/usr/bin/env python3
"""Patched copies of a few of the decomp's C files, for the port's play aids.

    python tools/port_patches.py --decomp ref/dwm-decomp --out src/gen/patched   (writes the copies)
    python tools/port_patches.py --list                                         (the files, one a line)

Hold-B running and seamless screen scrolls (app/assist.h) were traps on ROM addresses inside the
field routines (cpu.c). Once those routines run as C, C calls C directly and the CPU never reaches
the trapped addresses, so the same steps go into the C here: each patch is an exact piece of the
decomp's text and what replaces it. A patch that no longer matches stops the build. The decomp
itself is never edited. With nothing armed (gb.run_armed, gb.glide_armed) the patched C does what
the original does; the port's calls are in src/hooks/assist_c.c.
"""
import argparse
import os
import sys

PATCHES = {
    # RunFieldFrame: a step that crossed into the new screen is finished first (cpu.c GLIDE_START)
    "c/bank01/field_frame.c": [
        ("DWM_API void RunFieldFrame(void)\n{",
         "int port_glide_hold_scroll(void);\n\nDWM_API void RunFieldFrame(void)\n{"),
        ("        UpdateFieldPlayer();\n        StartScreenScrollIfOffscreen();",
         "        UpdateFieldPlayer();\n        if (!port_glide_hold_scroll())\n            StartScreenScrollIfOffscreen();"),
    ],
    # UpdateFieldPlayer: hold-B running, the move once more (cpu.c RUN_TRAP_PC)
    "c/bank01/field_player_w21_01.c": [
        ("DWM_API void UpdateFieldPlayer(void)\n{",
         "void port_run_extra_move(void);\n\nDWM_API void UpdateFieldPlayer(void)\n{"),
        ("        UpdatePlayerMovement();\n        gb_far_call(0x06, 0x02, UpdateMapObjectsIfAllowed);",
         "        UpdatePlayerMovement();\n        port_run_extra_move();\n"
         "        gb_far_call(0x06, 0x02, UpdateMapObjectsIfAllowed);"),
    ],
    # FieldUpdateInputAndModes: every step of the scroll in one frame (cpu.c GLIDE_SCROLL)
    "c/bank06/field_input.c": [
        ("DWM_API void FieldUpdateInputAndModes(void)\n{",
         "bool port_glide_scroll_step(void);\n\nDWM_API void FieldUpdateInputAndModes(void)\n{"),
        ("    if (modes & MODE_SCROLL) {\n        jump_table(SCROLL_DIRECTIONS, mem[wScreenScrollDirection]);\n        return;\n    }",
         "    if (modes & MODE_SCROLL) {\n        do\n            jump_table(SCROLL_DIRECTIONS, mem[wScreenScrollDirection]);\n"
         "        while (port_glide_scroll_step());\n        return;\n    }"),
    ],
    # the status bar stays out of the window: a glided scroll has no frames to show it in (GLIDE_BAR)
    "c/bank06/status_bar_place_w13_01.c": [
        ("DWM_API void FieldScrollShowStatusBarInWindow(void)\n{",
         "bool port_glide_on(void);\n\nDWM_API void FieldScrollShowStatusBarInWindow(void)\n{\n"
         "    if (port_glide_on())\n        return;"),
    ],
    # FieldScrollFinish: the followers keep walking instead of all landing on the player (GLIDE_TRAIL)
    "c/bank06/field_scroll_steps.c": [
        ("DWM_API void FieldScrollFinish(void)\n{",
         "bool port_glide_on(void);\n\nDWM_API void FieldScrollFinish(void)\n{"),
        ("    for (int i = 0; i < TRAIL_ENTRIES; i++)\n        after = record_trail_entry(&wrapped);",
         "    if (!port_glide_on())\n        for (int i = 0; i < TRAIL_ENTRIES; i++)\n"
         "            after = record_trail_entry(&wrapped);"),
    ],
}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--decomp", default=os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "ref", "dwm-decomp"))
    ap.add_argument("--out")
    ap.add_argument("--list", action="store_true")
    a = ap.parse_args()
    if a.list:
        print(";".join(PATCHES))
        return
    for rel, edits in PATCHES.items():
        with open(os.path.join(a.decomp, rel), encoding="utf-8", newline="") as f:
            text = f.read().replace("\r\n", "\n")
        for old, new in edits:
            n = text.count(old)
            if n != 1:
                sys.exit("port_patches: %s: a patch matches %d times (the decomp changed?):\n%s" % (rel, n, old))
            text = text.replace(old, new)
        dest = os.path.join(a.out, rel)
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        old_text = None
        if os.path.exists(dest):
            with open(dest, encoding="utf-8", newline="") as f:
                old_text = f.read()
        if old_text != text:
            with open(dest, "w", encoding="utf-8", newline="") as f:
                f.write(text)


if __name__ == "__main__":
    main()
