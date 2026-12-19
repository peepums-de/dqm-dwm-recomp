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
// argument: for PANEL_BREED the record number of the pedigree (the first monster chosen), or -1.
// PANEL_BREED runs game code and puts the machine back exactly as it was.
size_t panel_build(GB *gb, int page, int arg, char *out, size_t size);

// Call once a frame: remembers the walls of each screen of a gate floor as the player sees it.
void panel_track(GB *gb);

// a species' name from the ROM ("" past the table)
const char *panel_species_name(GB *gb, int species);

// an item's name from the ROM (1 Herb to 43; "" for 0, $ff and past the table)
const char *panel_item_name(GB *gb, int item);

// each item number's place in alphabetical order of the names (empty slots last): assist.h's bag sort
void panel_item_rank(GB *gb, uint8_t rank[256]);
#endif
