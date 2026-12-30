# Tile catalogs

What every tile of a tileset family is, as a role that decides its shape in Diorama. Read by
`tools/tiles/scene.py` (design: Fable's tool design, 12-18). One file per family, `FAMILY.txt`:

    family NAME tilesets BANK:ENTRY[,BANK:ENTRY...] view oblique|room|open
    KEYS[@PAL]   ROLE   WHAT   [PARAMS]
    stamp NAME WxH K K ... / K K ... ROLE WHAT [PARAMS]

- KEYS: tile numbers in hex (`050-058,0a0`; bank 1 tiles are `1xx`). `@PAL` limits a line to tiles drawn
  in that palette (the same tile number is a cloud in one palette and mist on bark in another). A
  line with `@PAL` wins over one without.
- A stamp is a group of tiles that is one thing (a door, a sign): rows split by `/`, `*` any tile.
  Stamps are found first; their tiles take the stamp's role.
- Roles (closed set):

| role | shape |
|---|---|
| ground | flat at its platform's height, walkable or not |
| top | the flat lid of something solid, at the height of the face under it |
| face | upright, 8 px a row, drawn once |
| void | nothing (`backdrop=`: cloud, dark) |
| backdrop | far off below, drawn out along the eye's ray (01's treetops) |
| backwall | scenery behind the whole map, upright on one plane behind the ground furthest back (4e's cave, 4c's dome) |
| fringe | the leaves round a floating meadow (02), a pixel at a time: sky-coloured ones are air, those over the ground lie flat, those under its edge hang from it |
| shore | the same leaves where they run down along the meadow's side: all of them lie flat, none hang |
| box | the front of a box on the ground (a chest): as deep as it is tall; its lid is the picture's rows above it, themselves `ground` |
| liquid | water, sunk |
| edge | half structure, half void: its `cut=` pixels are removed |
| decal | painted on a host (`on=face` / `on=ground`): a door, a sign, a ladder, a hatch. Never changes the host's shape; the host's structure is solved as if the decal were not there |
| stairs | joins two levels |
| slope | ground going evenly from the level over it to the level under it in its column (4a's path) |
| object | a stamp with its own shape (box, lathe, card) |
| canopy, bush | foliage |

- WHAT is a free name (bark, plank, door). PARAMS: `shape=`, `recess=`/`proud=` px, `cut=`, `backdrop=`, `h=`,
  `brink=1` (ground or face beside the open air: its pixels of the air's colour that join the air are
  nothing).

Map-specific fixes go in `tools/tiles/scenes/MM.txt` (`fix` lines); see scene.py.

In a `fix` line the role `keep` leaves what a tile is and gives only its `level=`.
