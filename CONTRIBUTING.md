# Contributing to DQM-DWM Recomp

Thanks for helping. This is an early project, and the most useful thing right now is testing on real devices and reporting what you find.

## Reporting a problem

Open an [issue](https://github.com/peepums-de/dqm-dwm-recomp/issues) and include:

- the app version (on the lower screen's Menu tab under UPDATES, or in SETTINGS)
- your device and Android version
- the display you were using (Original Gameboy, HD Enhanced or HD-2D)
- what you did, what you expected and what happened instead
- a screenshot or a short video, if you can take one

Never attach a ROM, a save file or a save state. They contain game data, and issues that include them will be removed.

### Spots that look wrong in HD-2D

HD-2D has a built-in way to report a spot that renders badly:

1. Flag it: press R3, or tap FLAG on the Thor's lower screen. Then pick the block that looks wrong.
2. Open SETTINGS → Flag reports → Export, or EXPORT FLAGS on the Thor's lower screen. This copies your reports to the clipboard as plain text.
3. Paste the text into an issue, or send it to the maintainer in any message.

The reports hold only map numbers, positions and short descriptions, no pictures or game data. Once you've sent them, CLEAR FLAGS starts you fresh.

## Code

Pull requests for the port's own code are welcome: the Game Boy core, the Android and desktop apps, the HD displays, the tools.

- **Building:** the recompiled routines come from a decompilation that is still private, so a full build needs it alongside this repository (see [docs/DEVELOPING.md](docs/DEVELOPING.md)). Changes that don't touch the routines can still be reviewed and tested by the maintainer.
- **Size:** keep a pull request to one change, and say how you tested it.
- **Checking:** routines are only trusted once they match the original frame for frame. If your change touches the hooks or the core, run the checks described in DEVELOPING.md, or say that you couldn't.
- **No game data:** don't commit ROM contents, game graphics or anything extracted from the game. The repository's `.gitignore` keeps the usual folders out; please don't work around it.
- **Text:** keep anything players see in plain words.

## Ideas and requests

Feature ideas are welcome as issues. Before a big change, open an issue to talk it through first, so work isn't wasted on something that doesn't fit.

## Licence

By contributing you agree that your contribution is licensed under the [GNU General Public License v3](LICENSE), the same as the rest of the port.
