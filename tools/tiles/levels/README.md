# Levels files

Where each part of a cliff map (the great tree's trunk, map 01) stands in Diorama. One file per
fixed map, `MM.txt` (the map number in hex). `tiles.py header` embeds them in `src/diorama/materials.h`
(`diorama_levels`); the scene (`apply_levels` in diorama_scene.c) builds the map from it instead of
guessing.

    # comments
    map 01
    level A 272        # a letter and its height in pixels (8 a tile row)
    level B 176
    grid               # a character per 8 x 8 tile, a row per tile row
    AAAABBBB....

- A letter: the tile belongs to that level. Its walkable pixels (the game's collision) lie flat at
  that height. Its other pixels (bark, a wall, a door, a sign) stand upright: the back of that
  level's ledge below them in their column (rising from it), or the front of its ledge above them
  (hanging from its edge). A face never rises above the next ledge up; where the picture gives it
  more rows than the drop, it leans back evenly.
- `.`: open sky (nothing drawn; the sky colour behind). `?`: the port's own rules.
- Leaves over a face (the canopy) lie flat on the face's top.

Tools (`tools/tiles/levels.py`):

- `seed MM`: writes the file from the game's own data. The platforms are walkable tiles joined side
  by side, leaving out ladders and doors (materials.txt `ladder=` / `face=`). A ladder joins the
  platform at its top to the one at its foot, and its length is the drop. A face takes the platform
  below it in its column, a cloud what is beside it, anything else left over the nearest letter in
  its row. Needs the map's dump (`local/tiles/map_MM.bin`, harvest.sh).
- `overlay MM`: `local/tiles/levels_MM.png`, the map with every tile tinted and lettered by its level
  (walkable tiles strongly), red boxes round problems. Game graphics: never commit.
- `check [MM]`: one object (touching ladder, face or inset tiles of one material: a sign, a door) given
  two levels.

To fix a map: look at the overlay and the Diorama render, change letters, `tiles.py header`, rebuild,
render again. Test views without blur or clouds: `DWM_DIORAMA_VIEW=PITCH,YAW[,ZOOM]` on dwm-thor
(`50,0,2.2` the usual angle farther out, `15,70,2.2` from the side, `89,0` from above).
`DWM_LEVELS_DUMP=FILE` writes what the port's rules would make (to compare).
