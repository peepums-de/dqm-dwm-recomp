<div align="center">

# DQM-DWM Recomp

**Dragon Warrior Monsters (Dragon Quest Monsters) for Game Boy Color, rebuilt to run natively on Android and Windows**

[![Latest release](https://img.shields.io/github/v/release/peepums-de/dqm-dwm-recomp?label=latest%20release&color=bd9431)](https://github.com/peepums-de/dqm-dwm-recomp/releases/latest)
[![License: GPL v3](https://img.shields.io/badge/license-GPLv3-7b4a10)](LICENSE)
![Platform](https://img.shields.io/badge/platform-Android%20%7C%20Windows-5a7a3a)
![Coming soon](https://img.shields.io/badge/coming%20soon-macOS%20%7C%20Linux-8a8a8a)

[Download](https://github.com/peepums-de/dqm-dwm-recomp/releases/latest) · [What's in it](#whats-in-it) · [Install](#install) · [Updates](#updates) · [Building](#building) · [Contributing](CONTRIBUTING.md) · [Legal](#legal) · [AI disclosure](#ai-disclosure)

</div>

---

DQM-DWM Recomp plays Dragon Warrior Monsters (USA) with the game's own routines recompiled to C:
3,560 of them are checked frame for frame against the original and run natively. Around them sits a
small Game Boy Color core for whatever is still the original code. You bring your own cartridge dump.
Nothing in this repository or its releases contains game data.

It is built first for **dual screen Android** devices (the game on top, a companion panel below) and runs
on any recent Android device. There is a Windows version too. macOS and Linux are coming soon.

> **Status: early tester builds.** Expect rough edges, especially in the HD-2D display. Please report
> what you find in [Issues](https://github.com/peepums-de/dqm-dwm-recomp/issues).

## What's in it

### Displays

- **Original Game Boy**: the game exactly as the hardware draws it, with the Super Game Boy borders.
- **HD Enhanced**: widescreen, and the whole map loaded at once with the camera following you, so the
  screen never slides from one area to the next.
- **HD-2D**: the world as a 3D diorama, with standing walls and cliffs, upright props, water, sky,
  drifting clouds and depth of field.
- Pick a display when you start a new game, and change it any time in Settings.

### In the HD displays

- **Message window at the bottom of the screen**, wide like modern Dragon Quest games, with the
  speaker's name on a plate when the game names them.
- **Restyled menus** in the game's own colours: a compact field menu in the corner, and the other
  windows drawn as panels.
- **Status on a gate floor**: the classic bar with each monster's level, HP and MP at once, or a
  small card for each monster on the right (Settings: Status).
- **Battles in widescreen** (HD Enhanced): the monsters as standing cards with their attacks and
  hits animated, each enemy's name above it, on the game's own plain background.
- **Battle effects** (HD-2D): spells, breaths and slashes drawn anew in the 3D scene, with light on the ground and
  a moving camera. Beat, Defeat, Sacrifice, HighJump, K.O.Dance, LegSweep and BigTrip have effects too, where the
  original shows none. A monster of yours that falls is shown as a coffin until it is revived.
- **People stay where they belong**: people on the next screen keep moving before you reach them,
  and nobody is left behind in two places at once during a scene.
- **Smooth movement** between the game's frames.

### Playing

- **Start screen** with Continue, New Game (a live preview of each display) and Settings.
- **Faster field menu**: Start or X opens it.
- **Touch controls** on Android: a direction pad, A, B, Menu and fast forward on the screen. They come with a touch and go away when
  you use a controller. Settings, Touch controls: size, opacity, vibration, left-handed, and an editor to move and resize each button.
- **Your own controls** (Settings, Controls): every button and key, two for each action, a list for
  controllers and one for the keyboard.
- **Whole bag at once** in the item list, sorted by number, name or most held (Select). It shows how full the bag is (13/20),
  and so do the shop and the vault.
- **Hold B to run.**
- **Instant text** (hold L1, or always on) and **turbo A** (R1).
- **Fast forward** (L2: 1.5, 2 and 4 times as fast, then off), with a card that shows the speed. The music keeps its
  own speed. Battles have
  their own: there L2 turns it on and off, at the speed in Settings (Battle speed), and neither changes the other.
- **Auto battle** (R2 turns it on and off, in a battle): FIGHT is chosen for you each round, and messages
  that wait for a button go on by themselves. Two icons in the corner
  show whether it and fast forward are on.
- **Minimap** of the gate floor in the lower right (Settings: Minimap). On by default on devices with one screen.
- **Save states** in a window of their own (Settings: Save states): four slots, each with its picture, place, party and
  time. And resume where you left off.
- **Rewind**, once you give it a button in Controls.
- **Settings in the game**: OPTN has a SETTINGS row after JOURNAL. Every change the port makes can be switched on or
  off there, in groups, with a sentence for each choice.
- **Screen filters** (GBC colours, pixel grid, screen stripes), the SGB border, and a frame rate counter.
- **RetroAchievements** (casual), with sign-in before you start.
- **Updates from inside the app**, with a download bar.
- **Flag reports** for HD-2D: mark a spot that looks wrong and send the reports as text
  (see [CONTRIBUTING.md](CONTRIBUTING.md)).

### Dual Screen Android

A second screen beside the game:

- The title screen shows the game's logo there. Tap it to start.
- **Party**: each monster's stats, skills, parents and growth.
- **Farm** and **Library**: the monsters you keep and the ones you've seen. Tap a monster in the Library to see what it
  learns and which pairs of your monsters can make it.
- In a battle, the Party tab comes up by itself with each enemy's name, family and your monsters' HP and MP.
- **Breed**: a breeding planner.
- **Map**: the gate floor you're on. It comes up by itself on a floor.
- **States**: save-state slots with pictures.
- **Awards**: your achievements.
- **Menu**: the same Settings list as in the game, updates and flag reports.

## Install

### Android

1. Download the newest `.apk` from [Releases](https://github.com/peepums-de/dqm-dwm-recomp/releases/latest)
   and open it on your device. Android asks once to allow installs from your browser or file manager.
2. Start the app and pick your ROM: **Dragon Warrior Monsters (USA)**, a `.gbc` file
   - MD5 `1ca6579359f21d8e27b446f865bf6b83`
   - SHA-1 `728e458d4b13cdc8a0026dc28c5a14f1d72d9da4`
3. Optionally import a save: most emulators use the same 8 KB `.sav`.
4. The first start prepares your cartridge once, which takes a little while. After that the game opens straight
   to the start screen.

### Windows

1. Download the Windows `.zip` from [Releases](https://github.com/peepums-de/dqm-dwm-recomp/releases/latest)
   and unzip it anywhere. Nothing needs installing.
2. Open **DQM-DWM Recomp.exe**. The program isn't signed, so Windows may show a blue "Windows protected your PC"
   window the first time: choose **More info**, then **Run anyway**.
3. Choose your own ROM when it asks: the same **Dragon Warrior Monsters (USA)** `.gbc` file as above. If yours is
   in a zip, unpack it first. The file stays where it is, and you are asked only once.
4. Play with the keyboard or a controller. **Esc** opens Settings: window, full screen, sound, display and controls.

The usual keys, which you can change in Settings, Controls: arrows to move, **X** A, **Z** B, **Enter** Start and the
field menu, **Backspace** Select, **Tab** fast forward, **R** auto battle in a battle, **Q** instant text (hold),
**S** turbo A (hold), **F2** save state, **F4** load state, **F11** full screen.

HD-2D needs a graphics card with OpenGL 3.3. Your saves and settings are in `%APPDATA%\DWM-Thor\dwm`, so
deleting or replacing the program's folder leaves them alone.

## Updates

**Windows** (0.2.1 and later): the game checks this repository's releases when it starts, at most every 6 hours, and
offers each new version with its notes on the start screen. Choose **Update**, then **Install**: it downloads the zip,
checks it against GitHub's checksum, saves your place and opens again as the new version. If the new version doesn't
start, the old one comes back. You can also check by hand: **Settings → Updates**. From 0.2 or earlier, download the zip
from the [release page](https://github.com/peepums-de/dqm-dwm-recomp/releases/latest) once and replace the old folder.

**Android:** the app checks this repository's releases when it starts and offers each new version with its notes.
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

