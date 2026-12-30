// Play aids the app and the headless replay share, so a recording replays exactly.
#ifndef DWM_ASSIST_H
#define DWM_ASSIST_H
#include "core/gb.h"

// Instant text: the game prints a page at once when a button is newly pressed during a message: it
// sets the "hurry" bit (bit 7 of wTextPrinterFlags2). Setting it before every frame prints every page
// at once. Never while the printer waits for a button or a yes/no (bit 2) or a timed wait (bit 6):
// the printer would loop inside the interrupt for ever. Not during a link session.
// Text code $ff (TextCodeAskYesNo) clears the hurry bit, then copies the screen's map to $c500 a byte
// at a time (that takes frames) and only then sets bit 2. A frame can end in that copy: bit 2 isn't
// set yet, so the bit was set again, and the yes/no then waited with it set: no cursor, the game
// stuck. So: never while the last control code is $ff or $e6 (a yes/no is being asked or answered;
// the next control code ends that), and if a yes/no waits with the bit set, clear it (unsticks a game
// saved in that state).
enum { W_TEXT_FLAGS = 0xc825, W_TEXT_FLAGS2 = 0xc826, W_TEXT_LAST_CODE = 0xc83a, W_LINK_ACTIVE = 0xc86c };

static inline void instant_text_step(GB *gb) {
  uint8_t f = gb->mem[W_TEXT_FLAGS], cc = gb->mem[W_TEXT_LAST_CODE];
  bool yes_no = cc == 0xff || cc == 0xe6;
  if (yes_no && (f & 0x04)) gb->mem[W_TEXT_FLAGS2] &= 0x7f;
  else if (!gb->mem[W_LINK_ACTIVE] && f && !(f & 0x44) && !yes_no) gb->mem[W_TEXT_FLAGS2] |= 0x80;
}

// A recording of play, for tests (tools/verify_hooks.py --replay): NAME.state, the machine when it
// starts, and NAME.inputs: REC_MAGIC (8 bytes), the hook mode it was played in (HookMode, 1 byte),
// then 2 bytes a frame: the joypad as the game got it (turbo included), and REC_* flags for what
// else the app did before that frame. Anything else that changes the machine (a rewind, a state
// loaded, a reset) ends the recording and starts a new one.
#define REC_MAGIC "DWMREC1"
// REC_WORLD: diorama/world.h stepped after the frame; REC_MENU: field_menu_open before it; REC_SORT_*:
// bag_sort before it, the order (BAG_SORT_*) + 1 in those two bits; REC_OPTN: optn_step before it
// (REC_RUN in a battle, where nobody runs: the frame ran the original code, diorama/battle_ahead.h)
enum { REC_HEADER = 9, REC_INSTANT_TEXT = 1, REC_RUN = 2, REC_GLIDE = 4, REC_WORLD = 8, REC_MENU = 16,
       REC_SORT_SHIFT = 5, REC_SORT_MASK = 0x60, REC_OPTN = 0x80 };
static inline bool rec_original(const GB *gb, uint8_t flags) { return (flags & REC_RUN) && gb->mem[0xc88a] == 2; }

// Running: B held with a direction on the field makes the player move twice a frame (1.5 pixels
// instead of 0.75), by the game's own move run once more after UpdatePlayerMovement (cpu.c's trap
// at 01:4eef: RecordPlayerTrail, then MovePlayerByVelocity) -- what the game itself does on every
// frame of a screen scroll. The stop at a block's centre is tested after each move, so a step still
// ends where it should and its counters (encounters) run once per block; the followers keep their
// spacing (a trail entry per move). B does nothing else on the field. Not in a menu, a message, a
// script, a scroll, a forced move or a link session.
enum { W_JOY_HELD = 0xc842, W_FIELD_MODE_FLAGS = 0xc8eb, W_SCRIPT_FLAGS = 0xd8d7, H_PLAYER_FLAGS = 0xff90,
       W_GAME_MODE_RUN = 0xc88a };

static inline bool run_wanted(GB *gb) {
  if ((gb->joy & JOY_B) == 0 || (gb->joy & 0xf0) == 0) return false;
  uint8_t script = gb->wram_mapped == 1 ? gb->mem[W_SCRIPT_FLAGS] : gb->wram[1][W_SCRIPT_FLAGS - 0xd000];
  return gb->mem[W_GAME_MODE_RUN] == 1 && gb->mem[W_FIELD_MODE_FLAGS] == 0 && script == 0 &&
         (gb->mem[H_PLAYER_FLAGS] & 0xc2) == 0 && !gb->mem[W_LINK_ACTIVE];
}

// Seamless screen scrolls, while the Diorama view is up (the whole map is on screen there, so the
// game's slide from one screen to the next is only a pause): the slide runs in one frame (cpu.c's
// trap at FieldScrollScreen runs its steps back to back and writes each queued strip straight into
// VRAM), the status bar is not put in the window for it, the followers are not pulled onto the
// player at its end, and the player finishes the step that crossed the edge at walking speed
// before the game looks for a scroll again. Recordings mark these frames with REC_GLIDE.
static inline bool glide_wanted(GB *gb) { return !gb->mem[W_LINK_ACTIVE]; }

// WRAM bank 1's byte (the CPU may have another bank mapped at $d000)
static inline uint8_t wram1_byte(GB *gb, uint16_t a) { return gb->wram_mapped == 1 ? gb->mem[a] : gb->wram[1][a - 0xd000]; }

// The field menu on a button of its own (Start, the Thor's X): what the game does when A is newly
// pressed with nothing in front of the player (FieldUpdateInputAndModes, 06:6034, at .l_6247), under
// the same conditions (no map change, menu, message, script, pause, fade; a party), done before a
// frame: that frame runs the menu's set-up. Recordings mark it with REC_MENU.
enum { W_FADE_MODE = 0xc850, W_MAP_CHANGE = 0xc88f, W_PAUSE_TIMER = 0xc8a8, W_DEBUG_PAUSE = 0xc8aa,
       W_QUEUED_SOUND = 0xc8b8, W_MENU_CURSORS = 0xc8da, W_FIELD_MENU_STATE = 0xc90d, W_SUBMENU_STATE = 0xc90e,
       W_MENU_LIST_COUNT = 0xc90f, W_C910 = 0xc910, W_MENU_PLAYER_INFO = 0xc92f, W_INVENTORY = 0xca51,
       W_PARTY_COUNT = 0xca8d, W_FIELD_IGNORE_JOY = 0xd9e8 };

static inline bool field_menu_allowed(GB *gb) {
  return gb->mem[W_GAME_MODE_RUN] == 1 && gb->mem[W_MAP_CHANGE] == 0 && gb->mem[W_FIELD_MODE_FLAGS] == 0 &&
         wram1_byte(gb, W_FIELD_IGNORE_JOY) == 0 && wram1_byte(gb, W_SCRIPT_FLAGS) == 0 && gb->mem[W_PAUSE_TIMER] == 0 &&
         (gb->mem[H_PLAYER_FLAGS] & 1) == 0 && gb->mem[W_DEBUG_PAUSE] == 0 && gb->mem[W_FADE_MODE] == 0 &&
         gb->mem[W_PARTY_COUNT] != 0 && !gb->mem[W_LINK_ACTIVE];
}

static inline void field_menu_open(GB *gb) {
  gb->mem[W_FIELD_MODE_FLAGS] |= 0x02;
  gb->mem[W_FIELD_MENU_STATE] = gb->mem[W_SUBMENU_STATE] = gb->mem[W_MENU_LIST_COUNT] = gb->mem[W_C910] = 0;
  gb->mem[W_QUEUED_SOUND] = 0x59;
}

// The field menu is up (bit 1 of wFieldModeFlags, bank $07's RunFieldMenu running)
static inline bool field_menu_up(GB *gb) { return gb->mem[W_GAME_MODE_RUN] == 1 && (gb->mem[W_FIELD_MODE_FLAGS] & 0x02); }

// ITEM's list waiting for a button (field menu state 3, command 1, ItemMenuListInput: sub-state 2)
static inline bool item_list_up(GB *gb) {
  return field_menu_up(gb) && gb->mem[W_FIELD_MENU_STATE] == 3 && (gb->mem[W_MENU_CURSORS] & 0x7f) == 1 &&
         gb->mem[W_SUBMENU_STATE] == 2;
}

// Sorting the bag from the item list (Select there): what ItemMenuListInput does (SortInventory, the
// cursor and page to 0, back to sub-state 0 to draw it all again, sound $59), in another order:
// BAG_SORT_NUMBER the game's own (item number), BAG_SORT_NAME alphabetical (rank from
// panel_item_rank), BAG_SORT_COUNT the items held most first. Empty slots ($00, $ff) go last as $ff.
enum { BAG_SORT_NUMBER, BAG_SORT_NAME, BAG_SORT_COUNT, BAG_SORTS };

static inline void bag_sort(GB *gb, int order, const uint8_t rank[256]) {
  uint8_t *bag = gb->mem + W_INVENTORY;
  int count[256] = {0};
  for (int i = 0; i < 20; i++) {
    if (bag[i] == 0) bag[i] = 0xff;
    count[bag[i]]++;
  }
  for (int i = 1; i < 20; i++)
    for (int j = i; j > 0; j--) {
      uint8_t a = bag[j - 1], b = bag[j];
      long ka = a, kb = b;   // the game's order: by number, $ff last
      if (order == BAG_SORT_NAME) ka = rank[a] * 256L + a, kb = rank[b] * 256L + b;
      else if (order == BAG_SORT_COUNT && a != 0xff && b != 0xff) ka = (20 - count[a]) * 256L + a, kb = (20 - count[b]) * 256L + b;
      if (ka <= kb) break;
      bag[j - 1] = b, bag[j] = a;
    }
  gb->mem[W_MENU_CURSORS + 1] = gb->mem[W_MENU_CURSORS + 2] = 0;
  gb->mem[W_SUBMENU_STATE] = 0;
  gb->mem[W_QUEUED_SOUND] = 0x59;
}

// Auto battle: at the battle's own command menu (battle state 4, menu state 2: bank $50's BattleMainMenuInput) the
// buttons are FIGHT's: the cursor brought to it (0 FIGHT, 1 PLAN, 2 ITEM, 3 RUN: up flips bit 0, left bit 1), then A.
// The monsters then act by their tactics. A press only counts new, so one is followed by a frame without. A battle's
// message that waits for a button (the win's too) is moved on once it has stood for `wait` frames. No other menu and no
// question is ever answered. The recording has the buttons as they reached the game.
enum { W_BATTLE_STATE = 0xd9ec, W_BATTLE_MENU = 0xd9f4 };
static inline bool auto_battle_menu(GB *gb) {
  return gb->mem[W_GAME_MODE_RUN] == 2 && !gb->mem[W_LINK_ACTIVE] && wram1_byte(gb, W_BATTLE_STATE) == 4 && wram1_byte(gb, W_BATTLE_MENU) == 2;
}
// (bit 2 of the printer's flags: it waits at a prompt; its last code $e6 or $ff: at a yes / no question)
static inline bool auto_battle_message(GB *gb) {
  return gb->mem[W_GAME_MODE_RUN] == 2 && !gb->mem[W_LINK_ACTIVE] && (gb->mem[W_TEXT_FLAGS] & 4) && gb->mem[W_TEXT_LAST_CODE] != 0xe6 &&
         gb->mem[W_TEXT_LAST_CODE] != 0xff;
}
static inline uint8_t auto_battle_joy(GB *gb, uint8_t joy, unsigned wait) {
  static uint64_t since, last;                // how long it has waited: from the first frame, or the press before
  uint64_t now = gb->frame_count;
  if (auto_battle_message(gb)) {
    if (now < last || now > last + 1) since = now;
    last = now;
    if (now - since < wait || joy) return joy;
    since = now;
    return JOY_A;
  }
  if (!auto_battle_menu(gb)) return joy;
  if (gb->mem[W_JOY_HELD]) return 0;
  int cur = gb->mem[W_MENU_CURSORS] & 0x7f;
  return cur & 1 ? JOY_UP : cur & 2 ? JOY_LEFT : JOY_A;
}

// OPTN's fifth row, SETTINGS (the port's settings page), after JOURNAL. The game's box (layout
// 07:7a61: screen rows 0-10, columns 5-15) and its cursor (wMenuCursors + 1, four rows at screen
// rows 3 5 7 9, column 6, FieldOptionsMenuInput 07:5cfa while wSubmenuState is 1) are the game's:
// the port draws the box two rows longer (rows 10-12: a blank row, SETTINGS, the bottom edge) into
// the menu tile buffer and the background map, as the game draws a menu, and owns a fifth cursor
// value, 4, which the game's own cursor routine draws nowhere (no row has it), moves from with Up
// (to 3) and Down (wraps to 0). Down newly pressed on JOURNAL sets it, A on it opens the page;
// those buttons are kept from the game until let go. Leaving the box with the cursor on 4 puts it
// back on 3 (the game would draw a cursor from past its table). Recordings mark every frame it ran
// with REC_OPTN, so a replay does the same (the buttons they hold are the pad's).
enum { W_SCREEN_TILE_BUFFER = 0xc500, W_MENU_BG_ORIGIN = 0xc911, W_MENU_BLINK = 0xc914,
       OPTN_ROW_SETTINGS = 4 };
typedef struct { uint8_t held; bool ours; } OptnState;

static inline bool optn_up(GB *gb) {
  return field_menu_up(gb) && gb->mem[W_FIELD_MENU_STATE] == 3 && (gb->mem[W_MENU_CURSORS] & 0x7f) == 3 &&
         gb->mem[W_SUBMENU_STATE] == 1;
}

// a tile at the menu's screen row and column: the tile buffer and the background map (bank 0), its
// colours (bank 1) those of the same column in row `like`
static inline void optn_put(GB *gb, int row, int col, uint8_t tile, int like) {
  uint16_t origin = (uint16_t)(gb->mem[W_MENU_BG_ORIGIN] | gb->mem[W_MENU_BG_ORIGIN + 1] << 8);
  int base = (origin - 0x9800) & 0x3ff, r0 = base / 32, c0 = base % 32;
  int at = ((r0 + row) & 31) * 32 + ((c0 + col) & 31), from = ((r0 + like) & 31) * 32 + ((c0 + col) & 31);
  gb->mem[W_SCREEN_TILE_BUFFER + row * 32 + col] = tile;
  uint8_t *v0 = gb_vram_bank(gb, 0), *v1 = gb_vram_bank(gb, 1);   // the mapped bank lives in mem
  v0[0x1800 + at] = tile;
  v1[0x1800 + at] = v1[0x1800 + from];
}

static inline void optn_draw(GB *gb) {
  static const uint8_t word[8] = {0xd6, 0xd5, 0x0b, 0x0b, 0x05, 0x08, 0xdd, 0xd6};   // S E T T I N G S
  bool on = (gb->mem[W_MENU_CURSORS + 1] & 0x7f) == OPTN_ROW_SETTINGS && !(gb->mem[W_MENU_BLINK] & 0x10);
  for (int c = 5; c <= 15; c++) {
    optn_put(gb, 10, c, c == 5 ? 0xfe : c == 15 ? 0xff : 0xe0, 9);
    optn_put(gb, 11, c, c == 5 ? 0xfe : c == 15 ? 0xff : c == 6 ? (on ? 0xe8 : 0xe0) : word[c - 7], 9);
    optn_put(gb, 12, c, c == 5 ? 0xfc : c == 15 ? 0xfd : 0xee, 9);
  }
}

// Before a frame, with the pad's buttons for it and the last frame's. Returns whether it ran
// (REC_OPTN); *open when A chose SETTINGS.
static inline bool optn_step(GB *gb, OptnState *s, uint8_t prev, uint8_t *joy, bool *open) {
  uint8_t raw = *joy, fresh = (uint8_t)(raw & ~prev);
  bool ran = false;
  if (open) *open = false;
  if (!optn_up(gb)) {
    if (s->ours && (gb->mem[W_MENU_CURSORS + 1] & 0x7f) == OPTN_ROW_SETTINGS) gb->mem[W_MENU_CURSORS + 1] = 3, ran = true;
    s->ours = false, s->held = 0;
    return ran;
  }
  uint8_t *cur = &gb->mem[W_MENU_CURSORS + 1];
  if ((*cur & 0x7f) == 3 && (fresh & JOY_DOWN)) *cur = OPTN_ROW_SETTINGS, gb->mem[W_MENU_BLINK] = 0, s->ours = true, s->held |= JOY_DOWN;
  else if ((*cur & 0x7f) == OPTN_ROW_SETTINGS && (fresh & JOY_A)) {
    s->held |= JOY_A;
    gb->mem[W_QUEUED_SOUND] = 0x59;
    if (open) *open = true;
  }
  s->held &= raw;
  *joy = (uint8_t)(raw & ~s->held);
  optn_draw(gb);
  return true;
}

#endif
