#pragma once
// RetroAchievements through rcheevos' rc_client (third_party/rcheevos), casual (softcore) only: save
// states, fast-forward and mods stay. The achievement sets were made for the Game Boy Color, and the
// engine keeps the Game Boy's memory where the console has it (GB's wram banks, cart RAM, HRAM), so
// a set's conditions read the same values here. The game is identified by the MD5 of the ROM file
// the player added (RetroAchievements hashes Game Boy Color games whole), which the app keeps,
// since its cache only has the ROM with the code bytes zeroed.
//
// Everything here runs on the app's main thread except the web requests, which go to a thread of
// their own (src/sync/http.h); ra_pump hands their answers back to rc_client.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

struct GB;

// dir: the app folder (ra.ini keeps the user name and login token, ra/ the badges).
// product: "Name/Version" ("DWMThor/0.1.0"); ra_init adds the system and rcheevos and logs the
// result once: "DWMThor/0.1.0 (Android 14) rcheevos/12.x", sent with every RetroAchievements request.
void ra_init(const char *dir, const char *product);
// Every turn of every loop (menus too): web answers go back to rc_client, and while no game frame
// runs, rc_client's idle work (pings, retries).
void ra_pump(void);

typedef enum { RA_LOGGED_OUT, RA_LOGGING_IN, RA_LOGGED_IN, RA_LOGIN_FAILED } RaLogin;
void ra_login(const char *user, const char *password);
void ra_logout(void);
// The state, the user name, and a line for the settings page ("1234 points", the error).
RaLogin ra_login_state(char *user, size_t user_size, char *msg, size_t msg_size);

// A game starts: md5 is the ROM file's (lower-case hex; "" when unknown). Its set loads once logged in.
void ra_game_start(struct GB *gb, const char *md5);
void ra_game_end(void);
// After each frame the game ran.
void ra_frame(void);
// The game's state jumped (a save state loaded): progress made towards achievements starts over,
// so nothing triggers from the jump.
void ra_reset(void);
// The loaded game: "Oracle of Seasons", and "12 of 80 unlocked"; "" when none (or why not).
const char *ra_game_title(void);
// The same (kept for the panel's narrow header).
const char *ra_game_short_title(void);
const char *ra_game_line(void);
bool ra_game_loaded(void);

// Pop-ups, in order.
typedef enum { RA_TOAST_UNLOCK, RA_TOAST_GAME, RA_TOAST_MASTERED, RA_TOAST_PROGRESS, RA_TOAST_INFO } RaToastKind;
typedef struct {
  RaToastKind kind;
  char title[96], text[200];
  char badge[24];               // ra_badge's key, "" for none
  unsigned points;
} RaToast;
bool ra_take_toast(RaToast *t);

// The loaded game's achievements, for the achievements page and the second screen.
typedef enum { RA_UNLOCKED, RA_PROGRESS, RA_LOCKED, RA_BUCKETS } RaBucket;
typedef struct {
  uint32_t id;
  char title[96], desc[220];
  char progress[24];            // "3/8", "" when the achievement measures nothing
  float percent;                // 0..100
  unsigned points;
  RaBucket bucket;
  char badge[24];               // ra_badge's key (the locked picture for a locked one)
  time_t unlocked;              // 0 when locked
} RaEntry;
// Unlocked (latest first), in progress (closest first), then locked; malloc'd, *out NULL when none.
int ra_list(RaEntry **out);
// Bumps whenever an achievement's state changes, so a page can tell when to list again.
uint32_t ra_list_stamp(void);

// A badge's picture, RGB24 (64x64 for an achievement, transparency on black), or NULL until it is
// downloaded (the first call asks for it). stamp changes when the pixels arrive.
const uint8_t *ra_badge(const char *key, int *w, int *h, uint32_t *stamp);

// The MD5 of a ROM file, lower-case hex: how RetroAchievements identifies a Game Boy Color game.
void ra_md5_hex(const uint8_t *data, size_t size, char out[33]);
// Test hook (ORACLES_PANEL_TEST's "toast"): queues an unlock pop-up as if one had been earned.
void ra_test_toast(const char *title, const char *text, const char *badge, unsigned points);
