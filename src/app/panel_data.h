// The lower screen's pages, as text: built from the game's memory and its own ROM tables (names,
// skills, experience curves), and for breeding by running the game's own breeding routine. The
// Android panel (PanelPresentation.java) draws them; dwm-headless --panel prints them.
//
// Every page is lines of tab-separated fields; the first field says what the line is. The
// addresses and tables are in docs/panel_research.md.
#ifndef DWM_PANEL_DATA_H
#define DWM_PANEL_DATA_H
#include <stddef.h>
#include "core/gb.h"

enum { PANEL_PARTY, PANEL_FARM, PANEL_LIBRARY, PANEL_BREED, PANEL_MAP, PANEL_PAGES };

// Builds a page into out (always NUL-terminated); returns its length. `arg` is the page's
// argument: for PANEL_BREED the record number of the pedigree (the first monster chosen), for
// PANEL_LIBRARY the species whose card is open, or -1.
// PANEL_BREED runs game code and puts the machine back exactly as it was.
size_t panel_build(GB *gb, int page, int arg, char *out, size_t size);

// Call once a frame: remembers the walls of each screen of a gate floor as the player sees it.
void panel_track(GB *gb);

// The gate floor as the lower screen's Map shows it, for the minimap: the screens walked through ('#' wall, '.' floor, 0
// not seen) and the marks, in blocks of the whole floor: X the exit, * a chest, ! an item, ? the visitor, Y the player
// (way: 0 down, 1 left, 2 up, 3 right), the player last.
typedef struct {
  bool on;
  int gate, floor;
  char block[16][80];
  int marks;
  struct { int16_t x, y; char kind; uint8_t way; } mark[16];
} PanelMap;
void panel_map(GB *gb, PanelMap *m);

// a battle is on (the enemies are on the Party page then, and its HP and MP are the battle's)
bool panel_in_battle(const GB *gb);

// a test: how many pairs of species the Library's breeding tables get wrong against the game's own routine
int panel_breed_check(GB *gb);

// a species' name from the ROM ("" past the table)
const char *panel_species_name(GB *gb, int species);

// an item's name from the ROM (1 Herb to 43; "" for 0, $ff and past the table)
const char *panel_item_name(GB *gb, int item);

// each item number's place in alphabetical order of the names (empty slots last): assist.h's bag sort
void panel_item_rank(GB *gb, uint8_t rank[256]);
#endif
