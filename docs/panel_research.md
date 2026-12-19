# What the panel reads: DWM (USA) memory and ROM tables

These notes were gathered from the decomp (`ref/dwm-decomp`: `docs/findings/*.md` and `src/*.asm`) for the lower-screen panel. GB addresses; two-byte values are low byte first. ROM `BB:AAAA` is at file offset `BB*$4000 + AAAA - $4000`.

## Monster records

There are 20 records at `$cac1 + n*$95`. Records 20 and 21 at `$d665` and `$d6fa` are work records and are not saved.

| Offset | Size | Field |
|---|---|---|
| +$00 | 1 | state: 0 empty, 1 owned outside the party (farm or egg), 2 in the party |
| +$01 | 8 | name: 4 characters padded with $f0 |
| +$09 | 1 | species, 0-220 |
| +$0a | 1 | family, 0-9 |
| +$0b | 1 | bit 0: 0 male, 1 female. Bits 4-5: plan (0 CHARGE, 1 MIXED, 2 CAUTIOUS, 3 COMMAND) |
| +$0c | 8+1 | owner name and owner ID |
| +$15, +$16 | 1+1 | dad's and mom's species ($ff for none) |
| +$29 | 8 | known skills ($ff empty) |
| +$31 | 25 | skills still to learn |
| +$4a | 1 | status: bit 0 curse, 2 poison, 7 fainted (also 1 sleep, 3 paralysis, 4 confusion) |
| +$4b | 1 | level |
| +$4c | 1 | "fully grown" level: past it, stats drop on level-up |
| +$4d | 3 | experience, 24-bit |
| +$50 | 2 each | HP, max HP, MP, max MP, ATK, DEF, AGL, INT (to +$5e) |
| +$60 | 2 | wildness (0 tame; $f0 and up always disobeys) |
| +$62 | 1 | plus |
| +$63 | 1 | egg: 0 not an egg, 1 egg, 2 egg appraised |
| +$64 | 1 | bravery |
| +$65 | 1 | kindness |
| +$66 | 1 | unknown |
| +$67 | 1 | smarts |
| +$68 | 27 | resistances, 0-3 each |
| +$83 | 8 | dad's name |
| +$8b | 1 | dad's plus |
| +$8c | 8 | mom's name |
| +$94 | 1 | mom's plus |

- The farm is every record whose state is neither 0 nor 2 and whose egg byte is 0. There is no farm order array.
- Eggs are every record with state ≠ 0 and egg ≠ 0.
- The SRAM-only sleep storage (20 records) is at `$b124`; it is valid when bit 7 of `$ca41` is set.
- The personality number is 9·rate(bravery) + 3·rate(kindness) + rate(smarts), where rate(x) is 0 if x ≥ $c0, 1 if x ≥ $40, otherwise 2.
- During a battle, HP, MP and level are live only in the battler tables: `$dba3 + 2·slot` (HP), `$dbb3` (max HP), `$dbc3` (MP), `$dbd3` (max MP), `$db9b + slot` (level). The battle code also briefly maps WRAM bank 2 at `$d000`.

## Library

- `wSpeciesObtainedFlags` is at `$ca94`, 32 bytes. Species n is the bit at byte `$ca94 + n/8`, mask `$80 >> (n&7)`.
- The game counts bits 0-239.
- Families start at species 0, 20, 45, 70, 90, 110, 130, 155, 175, 200 and 215 (table 12:6294).
- Family names are not stored as text: 0 Slime, 1 Dragon, 2 Beast, 3 Bird, 4 Plant, 5 Bug, 6 Devil, 7 Zombie, 8 Material, 9 Boss.
- Library text is in bank $4d. The breeding-pair line is at 4d:400b (entry per species) and the description at 4d:420b.

## ROM tables

Text group list 41:4007. Each group is a table of 2-byte pointers into bank $41, and each string ends with $f0.

| Group | Contents | Pointer table | Entries |
|---|---|---|---|
| 5 | species names | 41:4339 | 221 |
| 6 | skill names | 41:4539 | 256 |
| 10 | personality names | 41:4997 | 27 |
| 8 | item names | 41:48e7 | |

- Species data `MonsterSpeciesData` 03:4461: 221 records × 43 bytes. Byte 0 family, 1 base grown level, 2 exp curve, 3 gender class, 6-8 natural skills, 15-41 resistances.
- Experience `MonsterExpTable` 13:41e6: 32 curves × 99 entries × 3 bytes. Entry i is the total experience for level i+1.
- MP costs 07:570c: 2 bytes per skill id. The value 999 means "all MP". Skill $70 uses entry $72 when gender bit 0 is 0.
- Text codes beyond the charmap: $9c `-`, $a2 `+`, $a7 male sign, $a8 female sign, $10-$19 family emblems, $d3-$d6 the "TERRY" picture.

## Breeding

- `PredictBreedResult` is at 16:45a3 (assembly only, no RNG).
  - Inputs: `$da6f` pedigree species, `$da70` partner species, `$da75`/`$da76` the two record numbers (their plus and level are read), `$c86c` link active.
  - Outputs: `$da71` species, `$da77` plus.
- The child's plus is the larger parent plus, plus 1, plus a bonus from the sum of the two levels: ≥40 +1, ≥60 +2, ≥76 +3, ≥100 +4. It is capped at 99, then any special-combo bonus is added and it is capped again.
- Species are checked in this order:
  1. `SpecialBreedComboTable` 16:4b30: 5 bytes per entry [pedigree, partner, minimum child plus, result, plus bonus], ended by $ff. Byte values $f0+family match a whole family. The first match wins.
  2. `BreedRecipeTable` 16:4974: [pedigree, partner] per result species, $ffff for none, ended by $0000. The priority is (exact, exact) > (pedigree family, partner exact) > (exact, partner family) > (family, family).
  3. Otherwise the child is the pedigree's species.
- The family used for matching is species-data byte 0.
- The egg's skill list (base forms through 16:4874, up to 25) is built from: the child species' 3 skills, the pedigree species' 3, the partner species' 3, then the pedigree's 8 known skills and the partner's 8.
- Stats: base = (pedigree + partner)/4; stat = base + base·N/50, where N is 0-6 (it counts parents with another owner).
- Both parents must be level 10 or more and of different genders. Either gender may be the pedigree. The party must not be left empty.

## Gate floors

- `wCurMapIsFloor` `$c969` is non-zero on a generated floor. `$c88f` is non-zero while a map loads. Special rooms are maps $50-$5c.
- `wDungeonNumber` `$c935` is the gate (0-31), `wDungeonFloor` `$c939` the floor (shown +1), `wDungeonFloorCount` `$c93a` the floor count, and `wFloorLayoutStyle` `$c93f` the style (0, 1 or 2).
- A floor is 4×4 screens. Each screen is 10×8 blocks of 16 px, so the floor is 40×32 blocks.
- `wFloorScreenLayouts` `$c940` holds 16 bytes, one per screen (row·4 + col): room type × 16 + variant; $fx means unused.
  - Exits per type (8 up, 4 down, 2 left, 1 right): 0 $f, 1 $7, 2 $b, 3 $d, 4 $e, 5 $3, 6 $5, 7 $6, 8 $9, 9 $a, A $c, B $8, C $4, D $2, E $1, F none.
- `wMapAreaVisitedFlags` `$c950`: 16 bytes, 1 = screen seen.
- The current screen's tiles are in `$c300` (32 bytes a row). The block at (bx, by) is walkable when the tile at row 2by+1, column 2bx+1 is $30 or more.
- Exit: `$c960` screen, `$c964` X and `$c966` Y (floor pixels, block centre).
- Treasures `$d793`: 4 bytes each, ended by $ff.
  - Byte 0: bit 7 opened; mask $78 non-zero is a box, zero a loose item.
  - Byte 1: 0 gold, $ff Mimic, otherwise an item.
  - Bytes 2-3: block X and Y.
- Special object: `$c926` screen ($ff for none). Its live position is `$d7ea` X and `$d7ec` Y.
- Player: `$ff92` X and `$ff95` Y (16-bit pixels), `$ff97`/`$ff98` block, `$ff8e` facing (0 down, 1 left, 2 up, 3 right), `$c925` screen.
- The screen's room picture for the in-game area map is at 19:4500[room>>4] + 20·(room&$f), 5×4 tiles.

## Text and input

- Text printer flags are at `$c825`: bit 2 waits for a button, bit 6 is a timed wait.
- Instant text: each frame, when `$c86c` = 0, `$c825` ≠ 0 and (`$c825` & $44) = 0, set bit 7 of `$c826`. Setting it while bit 2 is set hangs the game.
- Joypad (bits: 0 A, 1 B, 2 Select, 3 Start, 4 Right, 5 Left, 6 Up, 7 Down):
  - `$c842` held, `$c846` pressed. These are recomputed every frame.
  - `wFrameCounter` `$c8a4` advances once per full frame.
- The message speed `$c8ee` (0-7) changes only the pauses in messages, not how fast letters appear.
