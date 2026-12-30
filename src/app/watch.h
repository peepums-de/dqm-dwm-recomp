#pragma once
// A scripted scene watched from its start to its end (12-23, round 23; tools/tiles/watch_scenes.py), a test run only:
//   --watch LOG:GROUP:SCRIPT:OPTIONS     (hex numbers) waits until the field is quiet, starts that script
// (script 0 starts by itself on arriving: it is only waited for), answers its messages, wins its battles,
// and ends the run when the script is over and the field has been quiet for a while. OPTIONS, letters:
// n answers NO, l loses the battles, m only watches (a game mode: runs for the frames --watch-max gives).
// LOG gets a line for each thing that changes: the script's word (its address, for how much of the scene
// ran), the game mode, whether the picture is 3D; and for every person the Game Boy shows and the 3D
// picture doesn't: no card there, or a card outside the picture.
#include "diorama/diorama.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
  bool on, no, lose, mode_only, began, finished;
  FILE *log;
  int group, script, quiet, waits, busy, other, tail;
  long frame, max, began_at, last_change;
  unsigned word, mode, map, cmd;
  int shown;                 // the last line's: 1 3D, 0 the Game Boy's picture
  long missing, off, flat_frames, frames3d;
  uint8_t choice_done;
} watch;

static bool watch_open(const char *v) {
  char b[1100], *p[3] = {0};
  snprintf(b, sizeof b, "%s", v);
  for (int k = 2; k >= 0; k--) {
    if (!(p[k] = strrchr(b, ':'))) return false;
    *p[k]++ = 0;
  }
  watch.log = fopen(b, "w");
  if (!watch.log) return false;
  watch.group = (int)strtol(p[0], NULL, 16), watch.script = (int)strtol(p[1], NULL, 16);
  watch.no = strchr(p[2], 'n') != NULL, watch.lose = strchr(p[2], 'l') != NULL, watch.mode_only = strchr(p[2], 'm') != NULL;
  watch.on = true;
  watch.shown = -1;
  if (!watch.max) watch.max = 7000;
  return true;
}

static uint8_t *watch_at(GB *gb, unsigned a) { return a >= 0xd000 && a < 0xe000 ? &gb_wram_bank(gb, 1)[a - 0xd000] : &gb->mem[a]; }
#define W_(a) (*watch_at(gb, a))

// the address of the script's word now, in its bank (scripts_events.md 1)
static unsigned watch_word(GB *gb, const uint8_t *rom, unsigned *cmd) {
  int g = W_(0xd8d3), n = W_(0xd8d4), b = g < 6 ? 0xc : g < 0x20 ? 0xd : g < 0x40 ? 0xe : 0xf;
#define R16(a) (rom[b * 0x4000 + ((a) & 0x3fff)] | rom[b * 0x4000 + (((a) + 1) & 0x3fff)] << 8)
  unsigned s = (unsigned)R16(R16(0x41ba + 2 * g) + 2 * n);
  unsigned a = (s + 2u * (unsigned)(W_(0xd8d5) | W_(0xd8d6) << 8)) & 0xffff;
  *cmd = (unsigned)R16(a);
  return a;
#undef R16
}

// before a game frame: the buttons, the script's start
static uint8_t watch_joy(GB *gb, const uint8_t *rom) {
  uint8_t joy = 0;
  long f = watch.frame++;
  int mode = W_(0xc88a), flags = W_(0xc8eb), sf = W_(0xd8d7);
  bool changing = W_(0xc88f) || W_(0xc88e) || W_(0xc850) || W_(0xc96c);
  if (mode != 1) {
    watch.quiet = 0;
    if (mode == 2) {
      // a battle: its start is looked at, then it is over (won, or lost: w_db55, wBattleState 10)
      static long in;
      static long last;
      if (f != last + 1) in = 0;
      last = f, in++;
      // the party is kept on its feet, or a master's first blow ended the scene in the castle (HP, max HP; once the game has filled them in)
      if (!watch.lose)
        for (int m = 0; m < 3; m++)
          if (W_(0xdba3 + 2 * m) | W_(0xdba4 + 2 * m)) W_(0xdba3 + 2 * m) = W_(0xdbb3 + 2 * m) = 0xe7, W_(0xdba4 + 2 * m) = W_(0xdbb4 + 2 * m) = 3;
      if (W_(0xd9ec) == 4 && in > 260) W_(0xdb55) = watch.lose, W_(0xd9ec) = 10, W_(0xdd61) = 0;
      if (f % 16 < 5) joy = JOY_A;
    } else if (!watch.mode_only && f % 40 < 5 && mode == 4) joy = JOY_A;
    return joy;
  }
  if (watch.mode_only) return f % 24 < 5 && W_(0xc825) ? JOY_A : 0;
  bool q = !changing && !sf && !flags && !W_(0xc825);
  watch.quiet = q ? watch.quiet + 1 : 0;
  if (!watch.began) {
    if (watch.script == 0) {
      if (sf && W_(0xd8d3) == watch.group && W_(0xd8d4) == 0) watch.began = true, watch.began_at = f;
    } else if (watch.quiet >= 30) {
      W_(0xd8d3) = (uint8_t)watch.group, W_(0xd8d4) = (uint8_t)watch.script, W_(0xd8d5) = 0xff, W_(0xd8d6) = 0xff, W_(0xd8d8) = 0, W_(0xd8d7) = 1;
      // (what the scene asks for, again: arriving on the map clears some of it) DWM_WATCH_MEM=ADDR=VAL,...
      for (const char *e = getenv("DWM_WATCH_MEM"); e && *e; e = strchr(e, ',') ? strchr(e, ',') + 1 : NULL) {
        unsigned at_, v_;
        if (sscanf(e, "%x=%x", &at_, &v_) == 2 && at_ >= 0xc000 && at_ < 0xe000) W_(at_) = (uint8_t)v_;
      }
      watch.began = true, watch.began_at = f, watch.quiet = 0;
      fprintf(watch.log, "%ld started\n", f);
    }
  }
  // a message waiting with no window: the game's own start opens it (scripts_events.md 2)
  if ((sf & 2) && !flags && !W_(0xc825) && !changing) {
    if (++watch.waits >= 3) W_(0xc917) = 0xff, W_(0xc918) = 0xff, W_(0xc915) = 0, W_(0xc916) = 0, W_(0xc8eb) = 1, watch.waits = 0;
  } else watch.waits = 0;
  unsigned cmd;
  watch_word(gb, rom, &cmd);
  if ((flags & 0x10) && !W_(0xc825)) {
    // a service (a shop, a name to give): looked at, then left
    watch.busy++;
    int t = watch.busy % 400;
    if (watch.busy > 60 && f % 20 < 5) joy = t < 120 ? JOY_B : t < 170 ? JOY_START : t < 330 ? JOY_A : JOY_DOWN;
  } else {
    watch.busy = 0;
    // (a script waiting for the pad: the place in memory is still the command's before it)
    static unsigned at;
    static int still;
    still = sf && !flags && !W_(0xc825) && at == (unsigned)(W_(0xd8d5) | W_(0xd8d6) << 8) ? still + 1 : 0;
    at = (unsigned)(W_(0xd8d5) | W_(0xd8d6) << 8);
    if (sf && (cmd == 0xff4c || still > 90)) joy = f % 20 < 5 ? JOY_DOWN : 0;
    else if ((sf || (flags & 1)) && W_(0xc825)) {
      // the letters are left to print; a page stays a while (a picture of it is taken), then A
      if (f % 28 < 5) joy = watch.no ? JOY_B : JOY_A;
      else if (!watch.no && W_(0xc83c) == 1 && f % 28 >= 12 && f % 28 < 17) joy = JOY_UP;      // (a question with the cursor on NO: the coliseum's)
    } else if (!sf && (flags & 1)) joy = f % 28 < 5 ? JOY_A : 0;
  }
  // over: quiet for a while, or another map's own script has gone on for long
  if (watch.began && watch.quiet > 90) watch.finished = true;
  if (watch.began && sf && (W_(0xd8d3) != watch.group || W_(0xd8d4) != watch.script)) {
    if (++watch.other > 400) watch.finished = true;
  }
  return joy;
}

// after the picture: the log. True when the run is over
static bool watch_look(GB *gb, const uint8_t *rom, const DioramaScene *v, bool shown) {
  unsigned cmd = 0, word = watch_word(gb, rom, &cmd), mode = W_(0xc88a), map = W_(0xc968) | (W_(0xc969) ? 0x100u : 0);
  bool running = mode == 1 && W_(0xd8d7);
  long f = watch.frame;
  if (running && word != watch.word) fprintf(watch.log, "%ld word %02x %02x %04x\n", f, W_(0xd8d3), W_(0xd8d4), word), watch.word = word;
  if (mode != watch.mode || map != watch.map) fprintf(watch.log, "%ld mode %x map %03x\n", f, mode, map), watch.mode = mode, watch.map = map;
  if (watch.began || watch.mode_only) {
    shown ? watch.frames3d++ : watch.flat_frames++;
    if (shown != watch.shown) fprintf(watch.log, "%ld picture %s\n", f, shown ? "3D" : "GB"), watch.shown = shown;
  }
  // the people: every sprite on the Game Boy's screen against the cards
  if (watch.began && shown && mode == 1 && !W_(0xc88f) && !(W_(0xc8eb) & ~1) && v->battle <= 0 && (gb->mem[0xff40] & 0x80)) {
    int h = gb->mem[0xff40] & 4 ? 16 : 8, sx = W_(0xffb7) | W_(0xffb8) << 8, sy = W_(0xffbb) | W_(0xffbc) << 8;
    sx -= (uint8_t)((sx & 255) - gb->mem[0xff43]), sy -= (uint8_t)((sy & 255) - gb->mem[0xff42]);
    int gone = 0, off = 0, gx = 0, gy = 0, ox = 0, oy = 0, n = 0;
    for (int i = 0; i < 40; i++) {
      const uint8_t *e = &gb->mem[0xfe00 + i * 4];
      int x = e[1] - 8, y = e[0] - 16;
      if (e[0] == 0 || e[1] == 0 || x <= -8 || x >= 160 || y >= 128 || y + h <= 0) continue;
      int cx = x + 4 < 0 ? 0 : x + 4 > 159 ? 159 : x + 4, cy = y + h / 2 < 0 ? 0 : y + h / 2 > 127 ? 127 : y + h / 2;
      if (v->ui_mask[cy * 160 + cx]) continue;
      n++;
      int mx = sx + x, my = sy + y + h, best = 1 << 20, at = -1;
      for (int k = 0; k < v->sprites; k++) {
        const DioramaSprite *s = &v->sprite[k];
        float dy = (s->flat > 0 ? s->z : s->z - s->lift - (v->oblique ? s->rise : 0)) - (float)my, dx = s->x - (float)mx;
        // (one on a throne or a wall's step is stood further back or forward than it is drawn)
        int d = (int)((dx < 0 ? -dx : dx) * 4 + (dy < 0 ? -dy : dy));
        if (d < best) best = d, at = k;
      }
      if (at < 0 || best > 24) { gone++, gx = mx, gy = my; continue; }
      const DioramaSprite *s = &v->sprite[at];
      float u, w;
      if (!diorama_gl_project(s->x + s->w / 2, s->rise + s->lift + s->h / 2, s->z, &u, &w) || u < 0 || u > 1 || w < 0 || w > 1) off++, ox = mx, oy = my;
    }
    static int was_gone, was_off;
    if (gone != was_gone) fprintf(watch.log, "%ld missing %d of %d at %d,%d\n", f, gone, n, gx, gy), was_gone = gone;
    if (off != was_off) fprintf(watch.log, "%ld outside %d of %d at %d,%d\n", f, off, n, ox, oy), was_off = off;
    watch.missing += gone > 0, watch.off += off > 0;
  }
  // DWM_WATCH_SAVE=FRAME:PATH: the machine there as a state, for a picture of that moment by any build
  const char *sv = getenv("DWM_WATCH_SAVE"), *to = sv ? strchr(sv, ':') : NULL;
  if (to && atol(sv) == f) {
    static uint8_t buf[1 << 20];
    FILE *o = gb_state_size() <= sizeof buf ? fopen(to + 1, "wb") : NULL;
    if (o) gb_state_save(gb, buf), fwrite(buf, 1, gb_state_size(), o), fclose(o);
  }
  if (!watch.finished && f < watch.max) return false;
  fprintf(watch.log, "%ld end %s began %d frames3d %ld flat %ld missing %ld outside %ld\n", f, watch.finished ? "over" : "max", watch.began,
          watch.frames3d, watch.flat_frames, watch.missing, watch.off);
  fclose(watch.log);
  watch.on = false;
  return true;
}
#undef W_
