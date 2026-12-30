// dwm-headless: run the game without a window, for tests.
//
//   dwm-headless ROM [--frames N] [--hooks off|on|shadow] [--sav FILE] [--state-in FILE]
//                    [--state-out FILE] [--press FRAME:BUTTONS[:HOLD]]... [--shot FRAME:PATH]...
//                    [--report] [--report-all] [--json PATH] [--disable FILE] [--hash]
//
// BUTTONS is a list joined with '+': a b select start right left up down.
// --hooks adopt: see hooks.h. --hashlog FILE writes a hash of memory and registers after each
// frame, to find where two runs part. --only NAME,... leaves every other hook off.
// --hash prints a hash of memory and the picture at the end, to compare two runs.
// --panel PAGE[:ARG] prints a page of the Thor's lower screen at the end (party, farm, library,
// breed:RECORD, map), the text panel_data.c builds; it may be given more than once.
// --profile PATH writes how much time each routine took (app/profile.h); --symbols FILE (the decomp's
// config/symbols.txt) lets it follow jumps into routines, such as FarCall's.
// --replay PATH plays a recording the app made (PATH.state and PATH.inputs, or either file's name):
// from its state, with its buttons, every frame of it unless --frames is less.
// --statelog FILE writes, after each frame, a hash of the whole machine as a save state holds it
// (registers, clocks, PPU and APU state, both pictures, every bank) and a hash of the sound samples
// that frame made, then one line for the whole run: two cores are the same if their logs are.
#include "app/panel_data.h"
#include "diorama/diorama.h"
#include "diorama/world.h"
#include "app/assist.h"
#include "app/profile.h"
#include "core/gb.h"
#include "core/sgb.h"
#include "app/avatar.h"
#include "hooks/hooks.h"
#include "hooks/ff_music.h"
#include "app/png.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct { long frame, hold; uint8_t buttons; } Press;
typedef struct { long frame; const char *path; } Shot;

static uint8_t *read_file(const char *path, size_t *n) {
  FILE *f = fopen(path, "rb");
  if (!f) return NULL;
  fseek(f, 0, SEEK_END);
  long len = ftell(f);
  fseek(f, 0, SEEK_SET);
  uint8_t *buf = malloc((size_t)len + 1);
  if (buf && fread(buf, 1, (size_t)len, f) != (size_t)len) { free(buf); buf = NULL; }
  fclose(f);
  if (n) *n = (size_t)len;
  return buf;
}

static bool write_file(const char *path, const void *data, size_t n) {
  FILE *f = fopen(path, "wb");
  if (!f) return false;
  bool ok = fwrite(data, 1, n, f) == n;
  fclose(f);
  return ok;
}

static uint8_t parse_buttons(const char *s) {
  static const struct { const char *name; uint8_t bit; } names[] = {
    {"a", JOY_A}, {"b", JOY_B}, {"select", JOY_SELECT}, {"start", JOY_START},
    {"right", JOY_RIGHT}, {"left", JOY_LEFT}, {"up", JOY_UP}, {"down", JOY_DOWN}};
  uint8_t v = 0;
  char buf[128];
  snprintf(buf, sizeof buf, "%s", s);
  for (char *t = strtok(buf, "+"); t; t = strtok(NULL, "+")) {
    bool found = false;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
      if (!strcmp(t, names[i].name)) { v |= names[i].bit; found = true; }
    if (!found) { fprintf(stderr, "unknown button %s\n", t); exit(2); }
  }
  return v;
}

static void shot(const GB *gb, const char *path) {
  static uint8_t rgba[FB_W * FB_H * 4], rgb[FB_W * FB_H * 3];
  framebuffer_to_rgba(gb->frame, rgba);
  for (int i = 0; i < FB_W * FB_H; i++) memcpy(rgb + i * 3, rgba + i * 4, 3);
  if (!png_write_rgb(path, rgb, FB_W, FB_H)) fprintf(stderr, "cannot write %s\n", path);
}

static uint64_t fnv(const void *p, size_t n, uint64_t h) {
  const uint8_t *b = p;
  for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; }
  return h;
}

// (eight bytes a step, for the big pictures of --statelog's .aux; a rest under eight bytes by fnv)
static uint64_t fnv64(const void *p, size_t n, uint64_t h) {
  const uint8_t *b = p;
  size_t i = 0;
  for (; i + 8 <= n; i += 8) { uint64_t w; memcpy(&w, b + i, 8); h = (h ^ w) * 1099511628211ull; h ^= h >> 29; }
  return fnv(b + i, n - i, h);
}

// --diorama-dump FRAME:PREFIX: Diorama mode's scene at that frame as pictures: PREFIX_colour.png (the
// map's colours), PREFIX_height.png (grey by height, red where there is nothing) and PREFIX_ui.png
// (what stays flat over it)
static void diorama_colour(uint16_t c, uint8_t out[3]) {
  int r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
  out[0] = (uint8_t)(r << 3 | r >> 2), out[1] = (uint8_t)(g << 3 | g >> 2), out[2] = (uint8_t)(b << 3 | b >> 2);
}

// one scene for --diorama-every and --diorama-dump: the scene keeps what it built (and its caches are
// shared), so a dump after every-frame builds shows what the app would show
static DioramaScene diorama_view;

static void diorama_dump(GB *gb, const char *prefix) {
  DioramaScene *vp = &diorama_view;
#define v (*vp)
  uint64_t before = gb->mcycles;
  v.hide_status = getenv("HEADLESS_HIDE_STATUS") != NULL;   // as with the app's party cards on
  if (!diorama_scene_build(&v, gb, diorama_colour)) { fprintf(stderr, "diorama: not a field frame\n"); return; }
  if (gb->mcycles != before) fprintf(stderr, "diorama: the machine was not put back\n");
  // HEADLESS_TILES=PATH: the map's screens, tileset and video memory (tools/tiles)
  const char *tiles = getenv("HEADLESS_TILES");
  if (tiles && !diorama_scene_tiles_dump(&v, gb, tiles)) fprintf(stderr, "diorama: no tiles dump\n");
  // HEADLESS_DESCRIBE=x,z (map pixels): what a flag report would say about that block
  const char *at = getenv("HEADLESS_DESCRIBE");
  int dx, dz;
  if (at && sscanf(at, "%d,%d", &dx, &dz) == 2) {
    static char text[8192];
    diorama_scene_describe(&v, dx, dz, text, sizeof text);
    fputs(text, stdout);
  }
  static uint8_t rgb[DIORAMA_MAX_W * DIORAMA_MAX_H * 3];
  char path[1024];
  for (int i = 0; i < v.w * v.h; i++) memcpy(&rgb[i * 3], &v.rgba[i], 3);
  snprintf(path, sizeof path, "%s_colour.png", prefix);
  png_write_rgb(path, rgb, v.w, v.h);
  for (int i = 0; i < v.w * v.h; i++) {
    int h = v.height[i];
    if (h == DIORAMA_VOID) { rgb[i * 3] = 255, rgb[i * 3 + 1] = rgb[i * 3 + 2] = 0; continue; }
    int g = 100 + h * 8;
    g = g < 0 ? 0 : g > 255 ? 255 : g;
    rgb[i * 3] = rgb[i * 3 + 1] = rgb[i * 3 + 2] = (uint8_t)g;
    if ((v.rgba[i] >> 24) == DIORAMA_MAT_WATER) rgb[i * 3 + 2] = 255;
    if ((v.rgba[i] >> 24) == DIORAMA_MAT_LEAVES) rgb[i * 3 + 1] = 255;
  }
  snprintf(path, sizeof path, "%s_height.png", prefix);
  png_write_rgb(path, rgb, v.w, v.h);
  for (int i = 0; i < v.w * v.h; i++) {      // the bushes stood up, over the ground darkened
    uint32_t c = v.foliage_rgba[i] >> 24 ? v.foliage_rgba[i] : (v.rgba[i] >> 2) & 0x3f3f3fu;
    memcpy(&rgb[i * 3], &c, 3);
  }
  snprintf(path, sizeof path, "%s_bushes.png", prefix);
  png_write_rgb(path, rgb, v.w, v.h);
  for (int i = 0; i < 160 * 144; i++) memcpy(&rgb[i * 3], &v.ui_rgba[i * 4], 3);
  snprintf(path, sizeof path, "%s_ui.png", prefix);
  png_write_rgb(path, rgb, 160, 144);
  printf("diorama: map %dx%d, %d sprites, player %.0f,%.0f, fade %.2f, %d bushes, %d fronts, map $%02x\n", v.w, v.h, v.sprites, v.player_x, v.player_z,
         v.fade, v.foliage, v.fronts, gb->mem[0xc968]);
  for (int i = 0; i < v.fronts; i++) printf("  front %d..%d at %d\n", v.front[i].x0, v.front[i].x1, v.front[i].z);
  for (int i = 0; i < v.stands; i++)
    printf("  stand %d..%d at %d, %d tall%s\n", v.stand[i].x0, v.stand[i].x1, v.stand[i].z, v.stand[i].h, v.stand[i].inset ? " (inset)" : "");
  for (int i = 0; i < v.sprites; i++) printf("  card %.2f,%.2f lift %.0f h %.0f\n", v.sprite[i].x, v.sprite[i].z, v.sprite[i].lift, v.sprite[i].h);
#undef v
}

// HEADLESS_BREAK (see main)
static unsigned brk_bank;
static uint16_t brk_addr;
static long brk_now, *brk_frame;
static void brk_watch(GB *gb, uint16_t old_pc, uint16_t old_sp) {
  (void)old_pc; (void)old_sp;
  if (gb->pc != brk_addr || (brk_addr >= 0x4000 && brk_addr < 0x8000 && gb->rom_bank != brk_bank)) return;
  printf("break %02x:%04x frame %ld: A %02x F %02x BC %02x%02x DE %02x%02x HL %02x%02x SP %04x bank %02x\n",
         brk_bank, brk_addr, *brk_frame, gb->a, gb->f, gb->b, gb->c, gb->d, gb->e, gb->h, gb->l, gb->sp,
         (unsigned)gb->rom_bank);
}

static bool breed_check;   // --breed-check: the Library's breeding tables against the game's own routine
int main(int argc, char **argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: dwm-headless ROM [--frames N] [--hooks off|on|shadow] [--sav F] [--press F:BTN[:HOLD]] [--shot F:PATH] [--report]\n");
    return 2;
  }
  const char *panels[8];
  int npanels = 0;
  long panel_at = -1;     // --panel-at FRAME: build every page then (breeding for each record), to
                          // check that doing so leaves no trace in the run
  unsigned stop_addr = 0, stop_val = 0;   // --stop-when ADDR=VAL (hex): stop after the first frame that byte has that value
  const char *mem_dump = NULL;   // --mem-dump PATH: after the run, $0000-$ffff (WRAM bank 1 at $d000), then VRAM 0 and 1, then WRAM banks 1-7
  const char *rom_path = argv[1], *sav = NULL, *state_in = NULL, *state_out = NULL, *json = NULL, *disable = NULL, *hashlog = NULL, *statelog = NULL, *only = NULL, *sgb_dump = NULL, *avatar_dump = NULL, *ui_dump = NULL;
  long frames = 600;
  bool frames_given = false;
  const char *replay = NULL, *profile = NULL, *symbols = NULL;
  HookMode mode = HOOK_OFF;
  bool report = false, report_all = false, hash = false;
  long random_from = -1;            // --random FRAME:SEED: wander about from that frame on
  unsigned random_seed = 1;
  uint8_t random_keys = 0;          // --random-keys a+up+down...: only these, evenly (menus: no B/Start)
  Press presses[256];
  Shot shots[64];
  long diorama_frame = -1, diorama_built = 0;
  bool diorama_every = false;   // --diorama-every: build the Diorama scene after every frame (it must change nothing)
  bool yield_test = false;   // --yield-test: run gb_hw_yield until an interrupt is taken, after the state loads
  long missing_test = -1;    // --missing-test ADDR: run the home-bank routine at ADDR through gb_hw_missing_routine and directly; compare
  bool glide = false;        // --glide: seamless screen scrolls on every frame (app/assist.h), as with Diorama up
  bool run = false;
  bool world = false;        // --world: world_step after every frame, as the app in HD Enhanced and Diorama          // --run: hold-B running (app/assist.h), armed whenever B and a direction are held on the field
  bool debug_shortcut = false;   // --debug-shortcut: A+B held + Select opens the game's DEBUG MODE menu
  const char *diorama_prefix = NULL;
  int np = 0, ns = 0;
  // --poke FRAME:ADDR=VAL: write a byte before that frame runs (test plays: the debug screens' fields)
  static struct { long frame; uint16_t addr; uint8_t val; } pokes[1024];
  int npk = 0;
  // --reopen ADDR=VAL,ADDR=VAL...: write these bytes whenever the field has been quiet for 60 frames
  // (game mode 1, no field mode flags, map change, script, fade or text): a service the decomp's
  // reach recipes open, opened again each time random input closes it. Sets split by ';' are used
  // in turn (a script start or a warp each); --reopen-wait N: quiet frames before the next
  static struct { uint16_t addr; uint8_t val; uint8_t last; char op; } reopen[4096];
  int nro = 0, quiet = 0, ro_next = 0, ro_wait = 60, busy = 0;
  // --when "COND:POKES" (on the frame COND becomes true) and --while "COND:POKES" (every frame it
  // holds), each repeatable, checked before each frame runs. COND: ADDR=VAL, ADDR!VAL, ADDR<VAL,
  // ADDR>VAL joined by ','; POKES: ADDR=VAL, ADDR^VAL (xor), ADDR|VAL, ADDR&VAL, joy&VAL (only those
  // buttons of the input this frame), joy|VAL. POKES split by ';' are sets used in turn, the next
  // one each time the rule fires (round 3: the next item in the bag each time the menu shows). Hex; $d000-$dfff is work RAM bank 1. Test plays: the
  // decomp's round 2 recipes (a menu cursor held, a record changed while it arrives over the link).
  enum { RULE_TERMS = 48, RULE_POKES = 1024, RULE_SETS = 128 };
  typedef struct { uint16_t addr; char op; uint8_t val; } RuleTerm;
  static struct {
    bool every; bool was; int nc, np, nsets, next;
    RuleTerm c[RULE_TERMS], p[RULE_POKES];
    int set_at[RULE_SETS + 1];        // set k is p[set_at[k] .. set_at[k + 1])
  } rules[32];
  int nrules = 0;
  bool ro_keys = false;      // --reopen-keys: random input goes on while the field is quiet
  bool ro_unstick = false;   // --reopen-unstick: open the window for a waiting message; after 1500
                             // busy field frames clear the script and field flags (script plays)
  // --force-actions HEX,HEX...: each time a battle's command menu comes up ($d9ec = 04), the game's
  // own debug forced action (wGameModeState $c88b non-zero: AIApplyDebugForcedAction 58:5a20)
  // with the next action number, cycling; HP and MP 999 for slots 0-2 and 4-6, allies obey
  // (wildness 0), enemies at intelligence rank 2 (the decomp's battle reach recipes, Method F)
  uint8_t force[128];
  int nforce = 0, force_next = 0;
  bool menu_was = false;
  bool battle_s = false;     // --battle-s: the round 2 keep-alive at each command menu (battle.md S)
  for (int i = 2; i < argc; i++) {
    const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
    if (!strcmp(a, "--frames") && v) { frames = atol(v); frames_given = true; i++; }
    else if (!strcmp(a, "--replay") && v) { replay = v; i++; }
    else if (!strcmp(a, "--profile") && v) { profile = v; i++; }
    else if (!strcmp(a, "--symbols") && v) { symbols = v; i++; }
    else if (!strcmp(a, "--hooks") && v) {
      mode = !strcmp(v, "on") ? HOOK_ON : !strcmp(v, "shadow") ? HOOK_SHADOW : !strcmp(v, "adopt") ? HOOK_ADOPT : HOOK_OFF; i++;
    }
    else if (!strcmp(a, "--sav") && v) { sav = v; i++; }
    else if (!strcmp(a, "--state-in") && v) { state_in = v; i++; }
    else if (!strcmp(a, "--state-out") && v) { state_out = v; i++; }
    else if (!strcmp(a, "--json") && v) { json = v; i++; }
    else if (!strcmp(a, "--disable") && v) { disable = v; i++; }
    else if (!strcmp(a, "--hashlog") && v) { hashlog = v; i++; }
    else if (!strcmp(a, "--statelog") && v) { statelog = v; i++; }
    else if (!strcmp(a, "--only") && v) { only = v; i++; }
    else if (!strcmp(a, "--sgb-dump") && v) { sgb_dump = v; i++; }
    else if (!strcmp(a, "--avatar-dump") && v) { avatar_dump = v; i++; }
    else if (!strcmp(a, "--ui-dump") && v) { ui_dump = v; i++; }
    else if (!strcmp(a, "--diorama-dump") && v) { diorama_frame = atol(v); diorama_prefix = strchr(v, ':') ? strchr(v, ':') + 1 : v; i++; }
    else if (!strcmp(a, "--breed-check")) breed_check = true;
    else if (!strcmp(a, "--panel") && v && npanels < 8) { panels[npanels++] = v; i++; }
    else if (!strcmp(a, "--panel-at") && v) { panel_at = atol(v); i++; }
    else if (!strcmp(a, "--adopt-regs") && v) {
      // which of the C's registers adopt mode takes, as letters: AFBCDEHL, or Z for only the
      // Z and C flags of F
      static const char order[] = "AFBCDEHL";
      hook_adopt_mask = 0;
      for (const char *p = v; *p; p++) {
        if (*p == 'Z' || *p == 'z') { hook_adopt_mask |= 0x100; continue; }
        const char *q = strchr(order, *p >= 'a' ? *p - 32 : *p);
        if (q) hook_adopt_mask |= 1u << (q - order);
      }
      i++;
    }
    else if (!strcmp(a, "--press") && v && np < 256) {
      char buf[160], *p1, *p2;
      snprintf(buf, sizeof buf, "%s", v);
      p1 = strchr(buf, ':');
      if (!p1) { fprintf(stderr, "--press FRAME:BUTTONS[:HOLD]\n"); return 2; }
      *p1++ = 0;
      p2 = strchr(p1, ':');
      if (p2) *p2++ = 0;
      presses[np].frame = atol(buf);
      presses[np].buttons = parse_buttons(p1);
      presses[np].hold = p2 ? atol(p2) : 6;
      np++;
      i++;
    }
    else if (!strcmp(a, "--poke") && v && npk < 1024) {
      long fr; unsigned ad, va;
      if (sscanf(v, "%ld:%x=%x", &fr, &ad, &va) != 3) { fprintf(stderr, "--poke FRAME:ADDR=VAL (hex)\n"); return 2; }
      pokes[npk].frame = fr; pokes[npk].addr = (uint16_t)ad; pokes[npk].val = (uint8_t)va;
      npk++;
      i++;
    }
    else if (!strcmp(a, "--shot") && v && ns < 64) {
      const char *c = strchr(v, ':');
      // allow drive letters: the frame is the part before the first ':' only if it is all digits
      shots[ns].frame = atol(v);
      shots[ns].path = c ? c + 1 : v;
      ns++;
      i++;
    }
    else if (!strcmp(a, "--random") && v) { sscanf(v, "%ld:%u", &random_from, &random_seed); i++; }
    else if (!strcmp(a, "--reopen") && v) {
      for (const char *t = v; *t && nro < 4096; ) {
        unsigned ad, va; int len = 0; char op;
        if (sscanf(t, "%x%c%x%n", &ad, &op, &va, &len) != 3 || !strchr("=|&^", op)) {
          fprintf(stderr, "--reopen ADDR=VAL,...;... (hex; also | & ^)\n"); return 2;
        }
        t += len;
        reopen[nro].addr = (uint16_t)ad; reopen[nro].val = (uint8_t)va; reopen[nro].op = op;
        reopen[nro].last = *t == ';' || !*t;
        nro++;
        if (*t) t++;
      }
      i++;
    }
    else if ((!strcmp(a, "--when") || !strcmp(a, "--while")) && v && nrules < 32) {
      rules[nrules].every = a[4] == 'i';
      int *n = &rules[nrules].nc;
      RuleTerm *tm = rules[nrules].c;
      int cap = RULE_TERMS;
      for (const char *t = v; *t; ) {
        unsigned ad, va; char op; int len = 0;
        if (!strncmp(t, "joy", 3)) { ad = 0x10000; t += 3; }
        else if (sscanf(t, "%x%n", &ad, &len) != 1) { fprintf(stderr, "%s COND:POKES (hex)\n", a); return 2; }
        else t += len;
        if (sscanf(t, "%c%x%n", &op, &va, &len) != 2 || *n >= cap) { fprintf(stderr, "%s: bad term at %s\n", a, t); return 2; }
        t += len;
        tm[*n].addr = ad > 0xffff ? 0 : (uint16_t)ad; tm[*n].op = ad > 0xffff ? (op == '&' ? 'J' : 'K') : op; tm[*n].val = (uint8_t)va;
        (*n)++;
        if (*t == ':') { n = &rules[nrules].np; tm = rules[nrules].p; cap = RULE_POKES; rules[nrules].set_at[0] = 0; rules[nrules].nsets = 1; }
        else if (*t == ';' && rules[nrules].nsets < RULE_SETS) rules[nrules].set_at[rules[nrules].nsets++] = *n;
        if (*t) t++;
      }
      rules[nrules].set_at[rules[nrules].nsets] = rules[nrules].np;
      nrules++;
      i++;
    }
    else if (!strcmp(a, "--link-partner")) link_partner.on = true;
    else if (!strcmp(a, "--link-reply") && v) {
      // --link-reply MODE:STATE=R,...: the fake partner answers R while $c88b = MODE, $c8d2 = STATE
      link_partner.on = true;
      for (const char *t = v; *t && link_partner.nover < 16; ) {
        unsigned m, st, r; int len = 0;
        if (sscanf(t, "%x:%x=%x%n", &m, &st, &r, &len) != 3) { fprintf(stderr, "--link-reply MODE:STATE=R,... (hex)\n"); return 2; }
        link_partner.over[link_partner.nover].mode = (uint8_t)m;
        link_partner.over[link_partner.nover].state = (uint8_t)st;
        link_partner.over[link_partner.nover].reply = (uint8_t)r;
        link_partner.nover++;
        t += len;
        if (*t) t++;
      }
      i++;
    }
    else if (!strcmp(a, "--reopen-wait") && v) { ro_wait = atoi(v); i++; }
    else if (!strcmp(a, "--reopen-unstick")) ro_unstick = true;
    else if (!strcmp(a, "--reopen-keys")) ro_keys = true;
    else if (!strcmp(a, "--battle-s")) battle_s = true;
    else if (!strcmp(a, "--force-actions") && v) {
      char buf[600];
      snprintf(buf, sizeof buf, "%s", v);
      for (char *t = strtok(buf, ","); t && nforce < 128; t = strtok(NULL, ","))
        force[nforce++] = (uint8_t)strtoul(t, NULL, 16);
      i++;
    }
    else if (!strcmp(a, "--random-keys") && v) { random_keys = parse_buttons(v); i++; }
    else if (!strcmp(a, "--report")) report = true;
    else if (!strcmp(a, "--report-all")) report = report_all = true;
    else if (!strcmp(a, "--hash")) hash = true;
    else if (!strcmp(a, "--diorama-every")) diorama_every = true;
    else if (!strcmp(a, "--yield-test")) yield_test = true;
    else if (!strcmp(a, "--missing-test") && v) { missing_test = strtol(v, NULL, 16); i++; }
    else if (!strcmp(a, "--glide")) glide = true;
    else if (!strcmp(a, "--run")) run = true;
    else if (!strcmp(a, "--world")) world = true;   // the continuous world's ghost screens (diorama/world.h) after each frame       // hold-B running as the app does (B held with a direction)
    else if (!strcmp(a, "--debug-shortcut")) debug_shortcut = true;
    else if (!strcmp(a, "--mem-dump") && v) { mem_dump = v; i++; }
    else if (!strcmp(a, "--stop-when") && v) { sscanf(v, "%x=%x", &stop_addr, &stop_val); i++; }
    else { fprintf(stderr, "unknown option %s\n", a); return 2; }
  }

  size_t rom_size;
  uint8_t *rom = read_file(rom_path, &rom_size);
  if (!rom) { fprintf(stderr, "cannot read %s\n", rom_path); return 1; }
  if (debug_shortcut && rom_size > 0x3f6 && rom[0x3f6] == 0x18) {
    // the developers' shortcut in VBlankHandler (00:03f8, behind `jr $044d` at 00:03f6): as
    // `jr nz`, holding A+B and pressing Select opens the DEBUG MODE menu (game mode 7), and
    // Start+Select with A+B the tile viewer (mode 12). Test runs only: never in the app's play.
    rom[0x3f6] = 0x20;
  }
  static GB gb;
  gb_init(&gb);
  if (!gb_load_rom(&gb, rom, rom_size)) { fprintf(stderr, "not a ROM this engine runs\n"); return 1; }
  if (ui_dump) {
    // --ui-dump PNG: the menus' tiles (the font, then the window tiles), colour 0 white to 3 black
    static uint8_t px[UI_TILES_W * UI_TILES_H], rgb[UI_TILES_W * UI_TILES_H * 3];
    if (!ui_tiles(rom, rom_size, px)) { fprintf(stderr, "no menu tiles in this ROM\n"); return 1; }
    static const uint8_t shade[4] = {255, 170, 85, 0};
    for (int i = 0; i < UI_TILES_W * UI_TILES_H; i++) rgb[i * 3] = rgb[i * 3 + 1] = rgb[i * 3 + 2] = shade[px[i]];
    png_write_rgb(ui_dump, rgb, UI_TILES_W, UI_TILES_H);
    return 0;
  }
  if (avatar_dump) {
    // --avatar-dump PNG: every species' six sprite frames, one species per row
    int rows = 0xd7, w = AVATAR_W * AVATAR_FRAMES, h = AVATAR_H * rows;
    uint8_t *rgb = calloc((size_t)w * h, 3), frames[AVATAR_FRAMES * AVATAR_W * AVATAR_H * 4];
    int ok = 0;
    for (int sp = 0; sp < rows; sp++) {
      if (!avatar_rgba(rom, rom_size, (uint8_t)sp, frames)) continue;
      ok++;
      for (int f = 0; f < AVATAR_FRAMES; f++)
        for (int y = 0; y < AVATAR_H; y++)
          for (int x = 0; x < AVATAR_W; x++) {
            const uint8_t *s = frames + ((f * AVATAR_H + y) * AVATAR_W + x) * 4;
            uint8_t *o = rgb + (((size_t)sp * AVATAR_H + y) * w + f * AVATAR_W + x) * 3;
            for (int c = 0; c < 3; c++) o[c] = s[3] ? s[c] : 255;
          }
    }
    printf("avatars: %d species\n", ok);
    png_write_rgb(avatar_dump, rgb, w, h);
    return 0;
  }
  if (sgb_dump) {
    // --sgb-dump PREFIX: capture the four SGB borders and write PREFIX0.png .. PREFIX3.png
    static SgbBorder borders[SGB_BORDERS];
    static uint8_t rgba[SGB_W * SGB_H * 4], rgb[SGB_W * SGB_H * 3];
    int n = sgb_capture_borders(&gb, borders);
    printf("sgb: %d of %d borders complete\n", n, SGB_BORDERS);
    for (int b = 0; b < SGB_BORDERS; b++) {
      sgb_border_rgba(&borders[b], rgba);
      for (int i = 0; i < SGB_W * SGB_H; i++)
        for (int c = 0; c < 3; c++) rgb[i * 3 + c] = rgba[i * 4 + 3] ? rgba[i * 4 + c] : (c == 1 ? 96 : 0);
      char path[512];
      snprintf(path, sizeof path, "%s%d.png", sgb_dump, b);
      printf("  border %d: have %d -> %s\n", b, borders[b].have, path);
      png_write_rgb(path, rgb, SGB_W, SGB_H);
    }
    return 0;
  }
  gb_reset(&gb);
  if (sav) {
    size_t n;
    uint8_t *s = read_file(sav, &n);
    if (!s) { fprintf(stderr, "cannot read %s\n", sav); return 1; }
    gb_sram_set(&gb, s, n);
    free(s);
  }
  if (state_in) {
    size_t n;
    uint8_t *s = read_file(state_in, &n);
    if (!s || !gb_state_load(&gb, s, n)) { fprintf(stderr, "cannot load state %s\n", state_in); return 1; }
    free(s);
  }
  if (missing_test >= 0) {
    // the original run straight by the CPU (a `call` from here), then the same through
    // gb_hw_missing_routine from the same state: memory and registers must come out the same
    uint16_t addr = (uint16_t)missing_test, pc = gb.pc, sp = gb.sp;
    size_t size = gb_state_size();
    uint8_t *start = malloc(size), *direct = malloc(0x10000);
    gb_state_save(&gb, start);
    gb.sp = (uint16_t)(sp - 2);
    bus_write(&gb, (uint16_t)(gb.sp + 1), (uint8_t)(pc >> 8));
    bus_write(&gb, gb.sp, (uint8_t)pc);
    gb.pc = addr;
    long steps = 0;
    while (steps < 50000000 && !(gb.pc == pc && gb.sp == sp)) { gb_step(&gb); steps++; }
    for (int a = 0; a < 0x10000; a++) direct[a] = bus_read(&gb, (uint16_t)a);
    uint8_t dr[8] = {gb.a, gb.f, gb.b, gb.c, gb.d, gb.e, gb.h, gb.l};
    gb_state_load(&gb, start, size);
    hook_missing_test(&gb, addr);
    uint8_t mr[8] = {gb.a, gb.f, gb.b, gb.c, gb.d, gb.e, gb.h, gb.l};
    int diffs = 0, first = -1;
    for (int a = 0x8000; a < 0x10000; a++) {
      if (a >= 0xff00 && a < 0xff80) continue;      // registers move with time (the same time here)
      if (bus_read(&gb, (uint16_t)a) != direct[a]) { if (first < 0) first = a; diffs++; }
    }
    printf("missing test %04x: %ld steps, memory %d bytes differ%s%04x, registers %s, pc %04x sp %04x\n", addr, steps,
           diffs, diffs ? " from " : " ", diffs ? first : 0, memcmp(dr, mr, 8) ? "DIFFER" : "same", gb.pc, gb.sp);
    free(start);
    free(direct);
  }
  if (yield_test) {
    // gb_hw_yield's interrupt path: the handler must come back to the same PC, SP and registers
    uint16_t pc = gb.pc, sp = gb.sp;
    uint8_t a = gb.a, f = gb.f, b = gb.b, c = gb.c, d = gb.d, e = gb.e, h = gb.h, l = gb.l;
    uint64_t irq = gb.irq_count;
    int passes = hook_yield_test(&gb, 100000);
    bool same = gb.pc == pc && gb.sp == sp && gb.a == a && gb.f == f && gb.b == b && gb.c == c &&
                gb.d == d && gb.e == e && gb.h == h && gb.l == l;
    printf("yield test: %d passes, %llu interrupts, ime %d, pc %04x sp %04x %s\n", passes,
           (unsigned long long)(gb.irq_count - irq), gb.ime, gb.pc, gb.sp, same ? "restored" : "NOT RESTORED");
  }
  uint8_t *rec = NULL;
  long rec_frames = 0;
  if (replay) {
    char base[1024], path[1100];
    snprintf(base, sizeof base, "%s", replay);
    char *dot = strrchr(base, '.');
    if (dot && (!strcmp(dot, ".state") || !strcmp(dot, ".inputs"))) *dot = 0;
    size_t n;
    snprintf(path, sizeof path, "%s.state", base);
    uint8_t *s = read_file(path, &n);
    if (!s || !gb_state_load(&gb, s, n)) { fprintf(stderr, "cannot load state %s\n", path); return 1; }
    free(s);
    snprintf(path, sizeof path, "%s.inputs", base);
    rec = read_file(path, &n);
    if (!rec || n < REC_HEADER || memcmp(rec, REC_MAGIC, 8)) { fprintf(stderr, "not a recording: %s\n", path); return 1; }
    rec_frames = (long)((n - REC_HEADER) / 2);
    static const char *const modes[] = {"off", "on", "shadow", "adopt"};
    printf("replay %s: %ld frames, played with hooks %s\n", base, rec_frames, rec[8] < 4 ? modes[rec[8]] : "?");
    if (!frames_given || frames > rec_frames) frames = rec_frames;
  }
  hooks_init(mode);
  if (only && !strcmp(only, "verified")) {
    // --only verified: what the app turns on (src/hooks/verified.txt, compiled into the table)
    for (int i = 0; i < hook_count; i++) hooks_enable(hook_table[i].name, hook_table[i].verified);
  } else if (only) {
    // --only NAME[,NAME...] or --only @FILE (names split by commas, spaces or lines): every other
    // hook stays off. verify_hooks.py passes thousands of names, past a command line's length.
    hooks_enable("*", false);
    char *buf = NULL;
    if (only[0] == '@') {
      FILE *f = fopen(only + 1, "rb");
      if (!f) { fprintf(stderr, "--only: cannot read %s\n", only + 1); return 2; }
      fseek(f, 0, SEEK_END);
      long n = ftell(f);
      fseek(f, 0, SEEK_SET);
      buf = malloc((size_t)n + 1);
      if (buf) { buf[fread(buf, 1, (size_t)n, f)] = 0; }
      fclose(f);
    } else buf = strdup(only);
    for (char *t = buf ? strtok(buf, ", \r\n\t") : NULL; t; t = strtok(NULL, ", \r\n\t"))
      if (t[0] != '#') hooks_enable(t, true);
    free(buf);
  }
  if (disable) printf("disabled %d hooks from %s\n", hooks_disable_file(disable), disable);
  FILE *hl = hashlog ? fopen(hashlog, "w") : NULL;
  FILE *sl = statelog ? fopen(statelog, "w") : NULL;
  uint8_t *sl_state = sl ? malloc(gb_state_size()) : NULL;
  // FILE.aux: what the machine's hash doesn't hold, a line a frame: the other screens' people as --world drew them,
  // and the scene --diorama-every built (its figures, their pictures, the game's windows)
  FILE *sl_aux = NULL;
  if (sl && (world || diorama_every)) {
    char p[1100];
    snprintf(p, sizeof p, "%s.aux", statelog);
    sl_aux = fopen(p, "w");
  }
  uint64_t sl_all = 1469598103934665603ull, sl_sound = 1469598103934665603ull;
  unsigned long long sl_samples = 0;
  if (profile && !profile_start(&gb, symbols)) { fprintf(stderr, "no memory for the profile\n"); return 1; }

  {
    // HEADLESS_BREAK=BB:AAAA: the registers each time the CPU reaches that address (bank BB for
    // $4000-$7fff; any bank below), with the frame (research; the original only, not the C)
    const char *br = getenv("HEADLESS_BREAK");
    unsigned bb = 0, aa = 0;
    if (br && sscanf(br, "%x:%x", &bb, &aa) == 2 && !profile) {
      brk_bank = bb;
      brk_addr = (uint16_t)aa;
      brk_frame = &brk_now;
      step_watch = brk_watch;
    }
  }
  clock_t t0 = clock();
  uint64_t start_frame = gb.frame_count;
  bool world_on = false;
  int diorama_result = DIORAMA_NONE;
  for (long f = 0; f < frames && !gb.hung; f++) {
    brk_now = f;
    uint8_t joy = 0;
    bool poked = false;
    for (int i = 0; i < npk; i++)
      if (pokes[i].frame == f) {
        poked = true;
        uint16_t ad = pokes[i].addr;
        if (ad >= 0xd000 && ad < 0xe000) gb_wram_bank(&gb, 1)[ad - 0xd000] = pokes[i].val;
        else gb.mem[ad] = pokes[i].val;
      }
    // test pokes (rules, reopen sets, the battle keep-alive) wait for the screen to be on: a
    // routine that runs across frames with the LCD off (a screen set-up) would see them as its own
    // writes. They land on the same frames in every mode; a checked call open across one is left
    // uncompared (hook_shadow_poked).
    bool poke_ok = (gb.mem[0xff40] & 0x80) != 0;
    if ((nforce || battle_s) && poke_ok) {
      uint8_t *w1 = gb_wram_bank(&gb, 1);
      #define W1(ad) w1[(ad) - 0xd000]
      bool menu = gb.mem[0xc88a] == 2 && W1(0xd9ec) == 4;
      if (menu && !menu_was) {
        poked = true;
        if (nforce) {
          gb.mem[0xc88b] = 1; gb.mem[0xc88c] = 0; gb.mem[0xc88d] = force[force_next];
          force_next = (force_next + 1) % nforce;
        }
        for (int sl = 0; sl < 7; sl++) {
          if (sl == 3) continue;
          W1(0xdba3 + 2 * sl) = 0xe7; W1(0xdba4 + 2 * sl) = 3;
          W1(0xdbb3 + 2 * sl) = 0xe7; W1(0xdbb4 + 2 * sl) = 3;
          W1(0xdbc3 + 2 * sl) = 0xe7; W1(0xdbc4 + 2 * sl) = 3;
          W1(0xdbd3 + 2 * sl) = 0xe7; W1(0xdbd4 + 2 * sl) = 3;
          if (sl < 3) { W1(0xdc23 + 2 * sl) = 0; W1(0xdc24 + 2 * sl) = 0; }
          else W1(0xdd0b + sl) = 2;
        }
        if (battle_s) {
          // round 2's S: every slot intelligence rank 1 (rank 0 skips the AI target pickers, 2
          // rethinks the forced action), no conditions (paralysis, sleep and freeze turn a forced
          // action into an attack on oneself), enemy resistances 0 (status skills take)
          for (int a2 = 0xdd0b; a2 <= 0xdd12; a2++) W1(a2) = 1;
          for (int a2 = 0xdb02; a2 <= 0xdb41; a2++) W1(a2) = 0;
          for (int a2 = 0xdd44; a2 <= 0xdd58; a2++) W1(a2) = 0;
        }
      }
      menu_was = menu;
      #undef W1
    }
    bool field_quiet = false;
    if (nro && poke_ok) {
      uint8_t *w1 = gb_wram_bank(&gb, 1);
      bool q = gb.mem[0xc88a] == 1 && gb.mem[0xc8eb] == 0 && gb.mem[0xc88f] == 0 && w1[0xd8d7 - 0xd000] == 0
            && gb.mem[0xc850] == 0 && gb.mem[0xc825] == 0;
      quiet = q ? quiet + 1 : 0;
      field_quiet = q;
      if (ro_unstick && gb.mem[0xc88a] == 1 && !q) {
        busy++;
        // a script message waiting with no window (scripts_items_maps.md 1.3, the F+1 poke)
        if ((w1[0xd8d7 - 0xd000] & 2) && gb.mem[0xc8eb] == 0 && gb.mem[0xc825] == 0 && gb.mem[0xc88f] == 0
            && gb.mem[0xc850] == 0 && busy % 30 == 29) {
          gb.mem[0xc917] = 0xff; gb.mem[0xc918] = 0xff; gb.mem[0xc915] = 0; gb.mem[0xc916] = 0;
          gb.mem[0xc8eb] = 1;
          poked = true;
        }
        if (busy >= 1500) {
          poked = true;
          w1[0xd8d7 - 0xd000] = 0; gb.mem[0xc8eb] = 0; gb.mem[0xc905] = 0; busy = 0;
        }
      } else busy = 0;
      if (quiet >= ro_wait) {
        if (getenv("DWM_REOPEN_TRACE"))   // research: which set opens at which machine frame
          fprintf(stderr, "reopen: frame %llu, entry %d\n", (unsigned long long)gb.frame_count, ro_next);
        poked = true;
        for (int i = ro_next; i < nro; i++) {
          uint16_t ad = reopen[i].addr;
          uint8_t *bp = ad >= 0xd000 && ad < 0xe000 ? &w1[ad - 0xd000] : &gb.mem[ad];
          uint8_t va = reopen[i].val;
          *bp = reopen[i].op == '|' ? (uint8_t)(*bp | va) : reopen[i].op == '&' ? (uint8_t)(*bp & va)
              : reopen[i].op == '^' ? (uint8_t)(*bp ^ va) : va;
          if (reopen[i].last) { ro_next = i + 1 < nro ? i + 1 : 0; break; }
        }
        quiet = 0;
      }
    }
    for (int i = 0; i < np; i++)
      if (f >= presses[i].frame && f < presses[i].frame + presses[i].hold) joy |= presses[i].buttons;
    if (random_from >= 0 && f >= random_from) {
      // a new choice every 12 frames: mostly walking, some A and B, now and then Start
      static uint8_t held;
      if ((f - random_from) % 12 == 0) {
        random_seed = random_seed * 1103515245u + 12345u;
        unsigned r = (random_seed >> 16) % 100;
        if (random_keys) {
          // one of the given buttons, evenly, or none (a pause) one time in eight
          uint8_t keys[8]; int nk = 0;
          for (int b = 0; b < 8; b++)
            if (random_keys & (1 << b)) keys[nk++] = (uint8_t)(1 << b);
          held = r % 8 == 7 ? 0 : keys[(r / 8) % nk];
        } else
          held = r < 15 ? JOY_UP : r < 30 ? JOY_DOWN : r < 45 ? JOY_LEFT : r < 60 ? JOY_RIGHT
               : r < 80 ? JOY_A : r < 96 ? JOY_B : r < 98 ? JOY_START : 0;
      }
      joy |= (f - random_from) % 12 < 8 ? held : 0;
    }
    if (field_quiet && !ro_keys) joy = 0;   // --reopen: no walking or field menu between services
    for (int k = 0; k < nrules && poke_ok; k++) {
      uint8_t *w1 = gb_wram_bank(&gb, 1);
      #define RB(ad) (*((ad) >= 0xd000 && (ad) < 0xe000 ? &w1[(ad) - 0xd000] : &gb.mem[(ad)]))
      bool ok = true;
      for (int c = 0; c < rules[k].nc && ok; c++) {
        const RuleTerm *t = &rules[k].c[c];
        uint8_t b = RB(t->addr);
        ok = t->op == '=' ? b == t->val : t->op == '!' ? b != t->val : t->op == '<' ? b < t->val
           : t->op == '>' ? b > t->val : false;
      }
      if (ok && (rules[k].every || !rules[k].was)) {
        if (getenv("DWM_RULE_TRACE")) fprintf(stderr, "rule %d: frame %ld\n", k, f);
        int set = rules[k].next;
        rules[k].next = (set + 1) % rules[k].nsets;
        for (int c = rules[k].set_at[set]; c < rules[k].set_at[set + 1]; c++) {
          const RuleTerm *t = &rules[k].p[c];
          if (t->op == 'J') { joy &= t->val; continue; }
          if (t->op == 'K') { joy |= t->val; continue; }
          uint8_t *b = &RB(t->addr);
          poked = true;
          *b = t->op == '=' ? t->val : t->op == '^' ? (uint8_t)(*b ^ t->val) : t->op == '|' ? (uint8_t)(*b | t->val)
             : t->op == '&' ? (uint8_t)(*b & t->val) : *b;
        }
      }
      rules[k].was = ok;
      #undef RB
    }
    if (poked && hook_shadow_depth) hook_shadow_poked();
    gb.joy = joy;
    gb.glide_armed = glide && glide_wanted(&gb);
    gb.run_armed = run && run_wanted(&gb);
    if (!rec && getenv("HEADLESS_INSTANT_TEXT")) instant_text_step(&gb);
    bool original = false, hooked = hook_active;
    if (rec) {
      const uint8_t *r = rec + REC_HEADER + f * 2;
      static OptnState optn;
      gb.joy = r[0];
      if (r[1] & REC_INSTANT_TEXT) instant_text_step(&gb);
      original = rec_original(&gb, r[1]);
      gb.run_armed = (r[1] & REC_RUN) != 0 && !original;
      gb.glide_armed = (r[1] & REC_GLIDE) != 0;
      world_on = (r[1] & REC_WORLD) != 0;
      if (r[1] & REC_MENU) field_menu_open(&gb);
      if (r[1] & REC_SORT_MASK) {
        static uint8_t rank[256];
        static bool ranked;
        if (!ranked) panel_item_rank(&gb, rank), ranked = true;
        bag_sort(&gb, ((r[1] & REC_SORT_MASK) >> REC_SORT_SHIFT) - 1, rank);
      }
      if (r[1] & REC_OPTN) optn_step(&gb, &optn, f ? r[-2] : 0, &gb.joy, NULL);
    } else {
      world_on = world;
      // HEADLESS_OPTN: OPTN's SETTINGS row as the app does it (assist.h optn_step), for tests
      static OptnState optn;
      static uint8_t optn_prev;
      static const char *optn_env = (const char *)1;
      if (optn_env == (const char *)1) optn_env = getenv("HEADLESS_OPTN");
      uint8_t pad = gb.joy;
      if (optn_env) optn_step(&gb, &optn, optn_prev, &gb.joy, NULL);
      optn_prev = pad;
    }
    if (original) hook_active = false;
    static int music_check = -1;       // HEADLESS_MUSIC=1: fast forward's own sound driver beside the game's, byte for byte
    if (music_check < 0) music_check = getenv("HEADLESS_MUSIC") != NULL;
    unsigned resets = gb_sound_resets;
    if (music_check && !f) ff_music_start(&gb);
    gb_run_frame(&gb);
    hook_active = hooked;
    if (music_check) {
      static long bad, pieces;
      ff_music_frame(&gb, false, gb_sound_resets != resets);
      pieces += gb_sound_resets != resets;
      int at = ff_music_check(&gb);
      if (at >= 0 && bad++ < 8) printf("music: frame %ld differs at %03x (piece %02x; %d updates, %d resets, %02x)\n", f, at, gb.mem[0xc8b5], ff_music_updates, gb_sound_resets - resets, at < 0x100 ? gb_wram_bank(&gb, 1)[0xd80 + at] : gb.apu.regs[at - 0x100]);
      if (at >= 0) ff_music_start(&gb);
      if (f == frames - 1) printf("music: %ld frames differ, the sound started again %ld times\n", bad, pieces);
    }
    gb.run_armed = false;
    if (world_on) world_step(&gb);
    panel_track(&gb);
    {
      // HEADLESS_WATCH=c91e,ff92,...: those bytes each frame (research)
      static const char *watch = (const char *)1;
      if (watch == (const char *)1) watch = getenv("HEADLESS_WATCH");
      if (watch) {
        printf("%ld joy %02x:", f, gb.joy);
        for (const char *p = watch; *p;) {
          char *end;
          unsigned a = (unsigned)strtoul(p, &end, 16);
          if (end == p) break;
          printf(" %02x", gb.mem[a & 0xffff]);
          p = *end == ',' ? end + 1 : end;
        }
        printf("\n");
      }
    }
    if (stop_addr) {
      uint8_t b = stop_addr >= 0xd000 && stop_addr < 0xe000 ? gb_wram_bank(&gb, 1)[stop_addr - 0xd000] : gb.mem[stop_addr & 0xffff];
      if (b == stop_val) { printf("stop-when: $%04x = $%02x after frame %ld\n", stop_addr, stop_val, f + 1); frames = f + 1; }
    }
    if (f == panel_at) {
      static char scratch[64 * 1024];
      for (int k = 0; k < PANEL_PAGES; k++)
        for (int r = (k == PANEL_BREED ? 0 : -1); r < (k == PANEL_BREED ? 20 : 0); r++) panel_build(&gb, k, r, scratch, sizeof scratch);
    }
    if (sl && sl_state) {
      // the samples first (reading them moves ring_r, which the state holds), then the machine;
      // the ROM's address in this process is no part of it
      uint64_t hs = 1469598103934665603ull;
      static int16_t pcm[2048];
      for (uint32_t n; (n = apu_read_samples(&gb.apu, pcm, 1024)) != 0;) {
        hs = fnv(pcm, n * 4, hs);
        sl_sound = fnv(pcm, n * 4, sl_sound);
        sl_samples += n;
      }
      gb_state_save(&gb, sl_state);
      memset(sl_state + 16 + offsetof(GB, rom), 0, sizeof gb.rom);
      {
        // io_read_all (what converted routines are shown) must be io_read, register for register
        uint8_t all[0x80];
        io_read_all(&gb, all);
        for (int r = 0; r < 0x80; r++)
          if (all[r] != io_read(&gb, (uint8_t)r)) {
            fprintf(stderr, "io_read_all: $ff%02x is %02x, io_read gives %02x (frame %ld)\n", r, all[r], io_read(&gb, (uint8_t)r), f);
            fprintf(sl, "%ld io_read_all differs at $ff%02x\n", f, r);
          }
      }
      uint64_t h = fnv(sl_state, gb_state_size(), 1469598103934665603ull);
      sl_all = fnv(&h, sizeof h, sl_all);
      fprintf(sl, "%ld %016llx %016llx\n", f, (unsigned long long)h, (unsigned long long)hs);
    }
    gb.apu.ring_r = gb.apu.ring_w;    // nobody listens
    if (hl) {
      // memory only: a register that differs but is never read again is no difference at all.
      // The stack below SP is dead too (a `push af` leaves flag bits there that nobody reads), so
      // the 512 bytes under it count as zero.
      static uint8_t m[0x10000];
      memcpy(m, gb_mem, sizeof m);
      for (int k = 1; k <= 0x200; k++) m[(uint16_t)(gb.sp - k)] = 0;
      uint64_t h = fnv(m + 0x8000, 0x7f00, 1469598103934665603ull);
      h = fnv(m + 0xff80, 0x7f, h);
      // a C call parked at the frame's end (on mode): the CPU is at its entry, the original may be
      // deeper (in the VBlank handler), so the dead stack under SP is another window: marked, for
      // a comparison to skip
      fprintf(hl, "%ld %016llx%s\n", f, (unsigned long long)h, hook_c_busy() ? " parked" : "");
    }
    for (int i = 0; i < ns; i++)
      if (shots[i].frame == f) shot(&gb, shots[i].path);
    if (f == diorama_frame) diorama_dump(&gb, diorama_prefix);
    if (diorama_every) {
      // a build slow enough to be felt (a hitch), with the frame it was on
      diorama_view.flat = getenv("HEADLESS_FLAT") != NULL;             // HD Enhanced's
      diorama_view.hide_status = getenv("HEADLESS_HIDE_STATUS") != NULL;
      clock_t c0 = clock();
      int r = diorama_scene_build(&diorama_view, &gb, diorama_colour);
      double ms = (clock() - c0) * 1000.0 / CLOCKS_PER_SEC;
      if (ms > 4) printf("diorama: frame %ld: build %.1f ms (%s)\n", f, ms, r == DIORAMA_BUILT ? "built" : r == DIORAMA_HELD ? "held" : "none");
      // HEADLESS_SCENE=1: what the scene was each frame (a transition's timeline)
      if (getenv("HEADLESS_SCENE"))
        printf("scene %ld: %s crumble %.2f battle %.2f fade %.2f sprites %d mode %02x flags %02x\n", f,
               r == DIORAMA_BUILT ? "built" : r == DIORAMA_HELD ? "held " : "none ", diorama_view.crumble, diorama_view.battle,
               diorama_view.fade, diorama_view.sprites, gb.mem[0xc88a], gb.mem[0xc8eb]);
      // HEADLESS_CARDS=1: every sprite card each frame (x z lift h depth_z refl_dz)
      if (getenv("HEADLESS_CARDS"))
        for (int i = 0; i < diorama_view.sprites; i++) {
          const DioramaSprite *s = &diorama_view.sprite[i];
          printf("card %ld %d %.3f %.3f %.0f %.0f %.3f %.2f\n", f, i, s->x, s->z, s->lift, s->h, s->depth_z, s->refl_dz);
        }
      diorama_built += r != DIORAMA_NONE;
      diorama_result = r;
    }
    if (sl_aux) {
      uint64_t hg = 1469598103934665603ull, hv = hg;
      if (world_on) {
        const WorldGhost *g;
        int n = world_ghosts(&g);
        hg = fnv(&n, sizeof n, hg);
        for (int i = 0; i < n; i++) {
          hg = fnv(&g[i].screen, sizeof g[i].screen, hg), hg = fnv(&g[i].n, sizeof g[i].n, hg);
          for (int k = 0; k < g[i].n; k++) {
            hg = fnv(&g[i].spr[k].x, 2, hg), hg = fnv(&g[i].spr[k].y, 2, hg);
            hg = fnv(&g[i].spr[k].tile, 1, hg), hg = fnv(&g[i].spr[k].attr, 1, hg);
          }
          hg = fnv64(g[i].vram, sizeof g[i].vram, hg), hg = fnv(g[i].ob_pal, sizeof g[i].ob_pal, hg);
          uint8_t tall = g[i].tall;
          hg = fnv(&tall, 1, hg), hg = fnv(&g[i].swirl, sizeof g[i].swirl, hg);
        }
      }
      if (diorama_every) {
        const DioramaScene *s = &diorama_view;
        int head[8] = {diorama_result, s->w, s->h, s->sprites, s->flat_sprites, s->ui_any, s->fx_any, s->ui_panels};
        hv = fnv(head, sizeof head, hv);
        if (diorama_result != DIORAMA_NONE) {
          hv = fnv(&s->heights_version, sizeof s->heights_version, hv), hv = fnv(&s->colours_version, sizeof s->colours_version, hv);
          for (int i = 0; i < s->sprites; i++) {
            uint8_t behind = s->sprite[i].behind;
            hv = fnv(&s->sprite[i], offsetof(DioramaSprite, behind), hv), hv = fnv(&behind, 1, hv);
          }
          hv = fnv64(s->atlas, sizeof s->atlas, hv);
          for (int i = 0; i < s->flat_sprites; i++) {
            const DioramaFlatSprite *q = &s->flat_sprite[i];
            hv = fnv(&q->x, 8, hv), hv = fnv(&q->h, 3, hv), hv = fnv(&q->ax, 4, hv);
          }
          if (s->flat) hv = fnv64(s->flat_atlas, sizeof s->flat_atlas, hv);
          if (s->ui_any) hv = fnv64(s->ui_rgba, sizeof s->ui_rgba, hv);
        }
      }
      fprintf(sl_aux, "%ld %016llx %016llx\n", f, (unsigned long long)hg, (unsigned long long)hv);
    }
  }
  if (sl_aux) fclose(sl_aux);
  if (hl) fclose(hl);
  if (sl) {
    fprintf(sl, "all %016llx sound %016llx samples %llu\n", (unsigned long long)sl_all, (unsigned long long)sl_sound, sl_samples);
    fclose(sl);
    printf("statelog machine %016llx sound %016llx samples %llu\n", (unsigned long long)sl_all, (unsigned long long)sl_sound, sl_samples);
  }
  if (diorama_every) printf("diorama: scene built on %ld frames\n", diorama_built);
  if (profile) {
    profile_stop(&gb);
    FILE *pf = fopen(profile, "w");
    if (pf) { profile_write(pf); fclose(pf); }
    else fprintf(stderr, "cannot write %s\n", profile);
  }
  double secs = (double)(clock() - t0) / CLOCKS_PER_SEC;
  long ran = (long)(gb.frame_count - start_frame);
  printf("ran %ld frames in %.2fs (%.0f fps)%s%s\n", ran, secs, secs > 0 ? ran / secs : 0.0,
         gb.hung ? ", stopped: " : "", gb.hung ? gb.stop_reason : "");
  if (breed_check) printf("breed check: %d wrong\n", panel_breed_check(&gb));
  for (int i = 0; i < npanels; i++) {
    static const char *const names[PANEL_PAGES] = {"party", "farm", "library", "breed", "map"};
    char page[32];
    int arg = -1;
    snprintf(page, sizeof page, "%s", panels[i]);
    char *colon = strchr(page, ':');
    if (colon) { *colon = 0; arg = atoi(colon + 1); }
    for (int k = 0; k < PANEL_PAGES; k++)
      if (!strcmp(page, names[k])) {
        static char text[64 * 1024];
        panel_build(&gb, k, arg, text, sizeof text);
        printf("--- panel %s %d ---\n%s", names[k], arg, text);
      }
  }
  if (hash) {
    gb_sync_stores(&gb);
    uint64_t h = fnv(gb_mem + 0x8000, 0x8000 - 0x80, 1469598103934665603ull);   // not IO
    h = fnv(gb_mem + 0xff80, 0x80, h);
    h = fnv(gb.wram, sizeof gb.wram, h);
    h = fnv(gb.vram, sizeof gb.vram, h);
    printf("hash memory %016llx picture %016llx\n", (unsigned long long)h,
           (unsigned long long)fnv(gb.frame, sizeof gb.frame, 1469598103934665603ull));
  }
  if (mem_dump) {
    FILE *md = fopen(mem_dump, "wb");
    if (md) {
      static uint8_t m[0x10000];
      memcpy(m, gb.mem, sizeof m);
      if (gb.wram_mapped != 1) memcpy(m + 0xd000, gb.wram[1], 0x1000);   // the mapped bank lives in mem
      fwrite(m, 1, sizeof m, md);
      fwrite(gb_vram_bank(&gb, 0), 1, 0x2000, md);
      fwrite(gb_vram_bank(&gb, 1), 1, 0x2000, md);
      for (int b = 1; b < 8; b++) fwrite(b == gb.wram_mapped ? gb.mem + 0xd000 : gb.wram[b], 1, 0x1000, md);
      fclose(md);
    }
  }
  if (state_out) {
    size_t n = gb_state_size();
    uint8_t *s = malloc(n);
    gb_state_save(&gb, s);
    if (!write_file(state_out, s, n)) fprintf(stderr, "cannot write %s\n", state_out);
    free(s);
  }
  if (report) hooks_report(stdout, report_all);
  if (json) {
    FILE *f = fopen(json, "w");
    if (f) { hooks_report_json(f); fclose(f); }
  }
  return gb.hung ? 1 : 0;
}
