<div align="center">

# DQM-DWM Recomp

**Dragon Warrior Monsters (Dragon Quest Monsters) for Game Boy Color, rebuilt to run natively on Android**

[![Latest release](https://img.shields.io/github/v/release/peepums-de/dqm-dwm-recomp?label=latest%20release&color=bd9431)](https://github.com/peepums-de/dqm-dwm-recomp/releases/latest)
[![License: GPL v3](https://img.shields.io/badge/license-GPLv3-7b4a10)](LICENSE)
![Platform](https://img.shields.io/badge/platform-Android-5a7a3a)
![Coming soon](https://img.shields.io/badge/coming%20soon-Windows%20%7C%20macOS%20%7C%20Linux-8a8a8a)

[Download](https://github.com/peepums-de/dqm-dwm-recomp/releases/latest) · [What's in it](#whats-in-it) · [Install](#install) · [Updates](#updates) · [Building](#building) · [Contributing](CONTRIBUTING.md) · [Legal](#legal) · [AI disclosure](#ai-disclosure)

</div>

---

DQM-DWM Recomp plays Dragon Warrior Monsters (USA) with the game's own routines recompiled to C:
3,560 of them are checked frame for frame against the original and run natively. Around them sits a
small Game Boy Color core for whatever is still the original code. You bring your own cartridge dump.
Nothing in this repository or its releases contains game data.

It is built first for the **AYN Thor** (two screens: the game on top, a companion panel below) and runs
on any recent Android device. Windows, macOS and Linux are coming soon.

> **Status: early tester builds.** Expect rough edges, especially in the HD-2D display. Please report
> what you find in [Issues](https://github.com/peepums-de/dqm-dwm-recomp/issues).

## What's in it

### Three ways to see the game

| Display | What you get |
|---|---|
| **Original Gameboy** | The game exactly as the hardware draws it, with the Super Game Boy borders. |
| **HD Enhanced** | Widescreen. The whole map is loaded at once and the camera follows you, so there is no screen-by-screen slide. Smooth movement between frames and restyled menus in the game's own colours. |
| **HD-2D** | The world as a 3D diorama: standing walls and cliffs, upright props, water, sky and drifting clouds, depth of field. |

You choose a display when you start a new game, and you can change it any time in Settings.

### Playing

- **Start screen** with Continue, New Game (with a live preview of each display) and Settings.
- **Faster field menu**: Start or X opens it; the item list shows the whole bag at once and sorts by
  number, name or most held.
- **Settings in the game**: OPTN has a SETTINGS row after JOURNAL, and every change the port makes
  can be switched on or off there.
- **Hold B to run.**
- **Save states** and resume where you left off.
- **RetroAchievements** (casual), with sign-in before you start.

### The AYN Thor's lower screen

A companion panel with your **party**, the **farm**, the **library**, a **breeding planner**, a
**map** of the gate floor you are on, **save-state slots**, **achievements** and the **menu**.

## Install

1. Download the newest `.apk` from [Releases](https://github.com/peepums-de/dqm-dwm-recomp/releases/latest)
   and open it on your device. Android asks once to allow installs from your browser or file manager.
2. Start the app and pick your ROM: **Dragon Warrior Monsters (USA)**, a `.gbc` file
   - MD5 `1ca6579359f21d8e27b446f865bf6b83`
   - SHA-1 `728e458d4b13cdc8a0026dc28c5a14f1d72d9da4`
3. Optionally import a save: most emulators use the same 8 KB `.sav`.
4. The first start prepares your cartridge once, which takes a little while. After that the game opens straight
   to the start screen.

## Updates

The app checks this repository's releases when it starts and offers each new version with its notes.
Tap **Update** to download and install it; your saves stay where they are. You can also check by hand:
**Menu → UPDATES → CHECK** on the lower screen.

## Building

The recompiled routines come from the **[DWM Decomp](https://github.com/peepums-de/DWM-Decomp)**, a matching disassembly and C version
of the game. This repository builds alongside a clone of it in `ref/dwm-decomp`:

    git clone https://github.com/peepums-de/DWM-Decomp.git ref/dwm-decomp

The port is built and checked against decomp commit `e7216b0`. Nothing from the decomp is copied
into this repository: the build reads its C and symbols from the clone and writes generated files to
`src/gen` (not tracked). The port's own code is all here:

| Folder | What it is |
|---|---|
| `src/core` | the Game Boy Color core: CPU, PPU, APU, MBC5 |
| `src/hooks` | runs recompiled routines in place of the original, checks them, and the C stack that lets them wait across frames |
| `src/hd2d` | the HD Enhanced and HD-2D renderers |
| `src/app` | the app: start screen, menus, settings, panel data |
| `src/ra` | RetroAchievements |
| `android` | the Android app (lower-screen panel, launcher, updates) |
| `tools` | verification, scene tools for HD-2D, test-state builders |

How the checking works, the test tools and the full build steps are in
[docs/DEVELOPING.md](docs/DEVELOPING.md).

## Contributing

Bug reports, device testing and pull requests are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md).

## Legal

This project contains **no ROM, no game graphics and no game data**. You need your own dump of a
cartridge you own. Dragon Warrior Monsters and Dragon Quest are trademarks of Square Enix; Game Boy
Color is a trademark of Nintendo. This is an unofficial fan project, not affiliated with or endorsed
by either company.

The port's code is licensed under the [GNU General Public License v3](LICENSE).
[rcheevos](third_party/rcheevos) and [SDL](https://www.libsdl.org/) keep their own licences.

## AI disclosure

This port was built with heavy use of AI. Most of its code, tools and documentation were
written by Claude (Anthropic's AI model, through Claude Code), working under the
maintainer's direction and review. That includes the recompiled routines, the renderers and the
apps. AI agents also reviewed the HD-2D scenes against the original game.

AI-written code isn't trusted on its own word. Each recompiled routine ships only after it matches
the original game frame for frame in automated checks, and builds are tested on real hardware before
release. Even so, expect mistakes, and please report them.

