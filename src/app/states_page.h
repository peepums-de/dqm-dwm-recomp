// The save states window (SETTINGS, or a button of its own): the four slots with their pictures, where each was,
// its party and when, and Save, Load and Delete. The game stands still while it is up. After controls_page.h's page.

enum { STATE_SAVE, STATE_LOAD, STATE_DELETE };
static struct {
  bool on;
  int sel, col;              // sel STATE_SLOTS: Back; col STATE_*
  int ask, ask_sel;          // STATE_* + 1: the question over it
} xpage;
static struct {
  bool there, bad, menu;     // a file; not one this version reads; saved on the game's own title or menu
  char place[32], when[32];
  int n, species[3], level[3];
  SDL_Texture *pic, *who[3];
} slot_info[STATE_SLOTS];

// a place in plain words: the gate's floor, or the map (numbers as the game has them, wCurrentMap)
static void place_name(char *out, size_t size, int map, bool floor, int gate, int level) {
  static const struct { uint8_t map; const char *name; } names[] = {
    {0x00, "Castle"}, {0x02, "Bazaar"}, {0x03, "Gate hall"}, {0x04, "Farm"}, {0x12, "Library"},
    {0x16, "Medal Man"}, {0x18, "In the well"}, {0x1e, "Bar"}, {0x2f, "Terry's house"}, {0x52, "Coliseum"}, {0x5d, "Arena"}};
  if (floor) { snprintf(out, size, "Gate %d, floor %d", gate, level); return; }
  for (size_t i = 0; i < sizeof names / sizeof *names; i++)
    if (names[i].map == map) { snprintf(out, size, "%s", names[i].name); return; }
  if (map >= 0x23 && map <= 0x2e) snprintf(out, size, "Gate room");
  else if (map >= 0x30 && map < 0x5e) snprintf(out, size, "Gate %d", gate);
  else snprintf(out, size, "GreatTree");
}

static void slot_path(char *out, size_t size, int slot, const char *kind) {
  char name[32];
  snprintf(name, sizeof name, "state%d.%s", slot + 1, kind);
  path_in_data(out, size, name);
}

static void slots_read(void) {
  for (int k = 0; k < STATE_SLOTS; k++) {
    typeof(slot_info[0]) *i = &slot_info[k];
    if (i->pic) SDL_DestroyTexture(i->pic);
    for (int j = 0; j < 3; j++) if (i->who[j]) SDL_DestroyTexture(i->who[j]);
    memset(i, 0, sizeof *i);
    char path[1100], file[32];
    slot_path(path, sizeof path, k, "state");
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(path, &info) || info.type != SDL_PATHTYPE_FILE) continue;
    i->there = true;
    SDL_DateTime t;
    if (SDL_TimeToDateTime(info.modify_time, &t, true)) {
      static const char *const month[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
      snprintf(i->when, sizeof i->when, "%d %s %d, %02d:%02d", t.day, month[(t.month + 11) % 12], t.year, t.hour, t.minute);
    }
    snprintf(file, sizeof file, "state%d.state", k + 1);
    int in = state_check(file);
    i->bad = in < 0, i->menu = in == 0;
    size_t n;
    uint8_t *b = read_file(path, &n);
    if (b && in > 0 && rom_is_usa && n > 0x10000) {
      const uint8_t *mem = b + n - 0x10000;                   // the 64 KB the program saw (gb_state_save)
      place_name(i->place, sizeof i->place, mem[0xc968], mem[0xc969] != 0, mem[0xc935] + 1, mem[0xc939] + 1);
      for (int j = 0; j < 3 && j < mem[W_PARTY_COUNT]; j++) {
        int r = mem[W_PARTY_ORDER + j];
        if (r == 0xff || (r & 0x7f) >= 20) continue;
        int at = W_RECORDS + (r & 0x7f) * RECORD_SIZE;
        i->species[i->n] = mem[at + M_SPECIES], i->level[i->n] = mem[at + M_LEVEL];
        static uint8_t frames[AVATAR_FRAMES * AVATAR_W * AVATAR_H * 4];
        if (avatar_rgba(rom, rom_size, (uint8_t)i->species[i->n], frames)) {
          SDL_Texture *p = SDL_CreateTexture(app_ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, AVATAR_W, AVATAR_H);
          if (p) SDL_UpdateTexture(p, NULL, frames, AVATAR_W * 4), SDL_SetTextureBlendMode(p, SDL_BLENDMODE_BLEND), SDL_SetTextureScaleMode(p, SDL_SCALEMODE_NEAREST);
          i->who[i->n] = p;
        }
        i->n++;
      }
    }
    SDL_free(b);
    slot_path(path, sizeof path, k, "thumb");
    b = read_file(path, &n);
    if (b && n == FB_W * FB_H * 4) {
      i->pic = SDL_CreateTexture(app_ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, FB_W, FB_H);
      if (i->pic) SDL_UpdateTexture(i->pic, NULL, b, FB_W * 4), SDL_SetTextureScaleMode(i->pic, SDL_SCALEMODE_LINEAR);
    }
    SDL_free(b);
  }
}

static void states_open(void) {
  memset(&xpage, 0, sizeof xpage);
  xpage.on = true;
  xpage.sel = state_slot - 1;
  xpage.col = start.on ? STATE_LOAD : STATE_SAVE;
  slots_read();
}

static void states_do(int what) {
  int k = xpage.sel;
  char line[48], path[1100], file[32];
  snprintf(file, sizeof file, "state%d.state", k + 1);
  if (what == STATE_SAVE) {
    state_slot = k + 1;
    run_command(CMD_SLOT_SAVE + k + 1);
  } else if (what == STATE_LOAD) {
    state_slot = k + 1;
    bool ok = load_place(file);
    snprintf(line, sizeof line, ok ? "Loaded slot %d" : "Slot %d can't be loaded", k + 1);
    note(line, NULL);
    if (ok) { xpage.on = spage.on = false; return; }
  } else {
    slot_path(path, sizeof path, k, "state");
    bool ok = SDL_RemovePath(path);
    slot_path(path, sizeof path, k, "thumb");
    SDL_RemovePath(path);
    snprintf(line, sizeof line, ok ? "Slot %d deleted" : "Could not delete slot %d", k + 1);
    note(line, NULL);
    if (start.on) start_find_source();
  }
  slots_read();
}

static void states_input(uint8_t pressed) {
  if (xpage.ask) {
    if (pressed & (JOY_LEFT | JOY_RIGHT | JOY_UP | JOY_DOWN)) xpage.ask_sel ^= 1;
    if (pressed & JOY_B) { xpage.ask = 0; return; }
    if (!(pressed & (JOY_A | JOY_START))) return;
    int what = xpage.ask - 1;
    xpage.ask = 0;
    if (!xpage.ask_sel) states_do(what);
    return;
  }
  if (pressed & (JOY_B | JOY_START | JOY_SELECT)) { xpage.on = false; return; }
  if (pressed & JOY_UP) xpage.sel = (xpage.sel + STATE_SLOTS) % (STATE_SLOTS + 1);
  if (pressed & JOY_DOWN) xpage.sel = (xpage.sel + 1) % (STATE_SLOTS + 1);
  if (xpage.sel < STATE_SLOTS && (pressed & JOY_LEFT)) xpage.col = (xpage.col + 2) % 3;
  if (xpage.sel < STATE_SLOTS && (pressed & JOY_RIGHT)) xpage.col = (xpage.col + 1) % 3;
  if (!(pressed & JOY_A)) return;
  if (xpage.sel == STATE_SLOTS) { xpage.on = false; return; }
  typeof(slot_info[0]) *i = &slot_info[xpage.sel];
  char line[48];
  if (xpage.col == STATE_SAVE && start.on) { note("Continue your game first,", "then save a state"); return; }
  if (xpage.col != STATE_SAVE && !i->there) { snprintf(line, sizeof line, "Slot %d is empty", xpage.sel + 1); note(line, NULL); return; }
  if (xpage.col == STATE_LOAD && i->bad) { note("This state is from another version", "and can't be loaded"); return; }
  // it asks before anything is lost: a slot written over or deleted, the game being played left
  if ((xpage.col == STATE_SAVE && !i->there) || (xpage.col == STATE_LOAD && start.on)) { states_do(xpage.col); return; }
  xpage.ask = xpage.col + 1, xpage.ask_sel = 1;
}

static void states_draw(SDL_Renderer *ren, int w, int h) {
  if (!xpage.on || !ensure_font(ren)) return;
  hit_clear();
  float g = fminf(h / 45.0f, w / 74.0f), rh = 8.8f * g, pw = 72 * g, ph = 42.4f * g;
  SDL_FRect r = {(w - pw) / 2, (h - ph) / 2, pw, ph};
  SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
  dq_window(ren, r, g / 8, g * 0.8f);
  float x = r.x + 1.6f * g, y = r.y + 1.2f * g;
  ink(font_tex, TH.head);
  card_text(ren, "SAVE STATES", x, y, g, false);
  y += 1.9f * g;
  static const char *const does[3] = {"Save", "Load", "Delete"};
  for (int k = 0; k < STATE_SLOTS; k++, y += rh) {
    const typeof(slot_info[0]) *i = &slot_info[k];
    SDL_FRect row = {r.x + 0.8f * g, y, r.w - 1.6f * g, rh - 0.4f * g}, pic = {x, y + 0.5f * g, 7.4f * FB_W / FB_H * g, 7.4f * g};
    if (k == xpage.sel) round_rect(ren, row, g * 0.5f, (SDL_FColor){TH.lit.r, TH.lit.g, TH.lit.b, TH.lit.a * 0.45f});
    round_rect(ren, grow(pic, g / 8), g / 8, TH.line);
    if (i->pic) SDL_RenderTexture(ren, i->pic, NULL, &pic);
    else {
      SDL_FColor p = TH.paper;
      p.a = 1;
      round_rect(ren, pic, 1, p);
    }
    float tx = x + pic.w + 1.4f * g;
    char t[32];
    snprintf(t, sizeof t, "Slot %d", k + 1);
    ink(font_tex, TH.head);
    card_text(ren, t, tx, y + 0.9f * g, g, false);
    ink(font_tex, i->there ? TH.ink : TH.quiet);
    card_text(ren, !i->there ? "Empty" : i->bad ? "Another version" : i->menu ? "Title screen" : i->place, tx, y + 3.4f * g, g, false);
    ink(font_tex, TH.quiet);
    card_text(ren, i->when, tx, y + 5.7f * g, g * 0.8f, false);
    for (int j = 0; j < i->n; j++) {
      SDL_FRect a = {x + (30.6f + j * 5.3f) * g, y + 0.9f * g, 4.6f * g, 4.6f * g};
      if (i->who[j]) SDL_RenderTexture(ren, i->who[j], NULL, &a);
      snprintf(t, sizeof t, "Lv%d", i->level[j]);
      ink(font_tex, TH.ink);
      card_text(ren, t, a.x + (a.w - strlen(t) * 0.9f * g) / 2, y + 6 * g, 0.9f * g, false);
    }
    for (int c = 0; c < 3; c++) {
      SDL_FRect b = {x + (47.6f + c * 7.2f) * g, y + 2.7f * g, 6.8f * g, 3 * g};
      if (touch_shown()) b.y = y + 0.9f * g, b.h = 6.6f * g;
      bool can = c == STATE_SAVE ? !start.on : i->there && !(c == STATE_LOAD && i->bad);
      hit_add(b, k, c);
      if (k == xpage.sel && c == xpage.col) round_rect(ren, b, g * 0.5f, (SDL_FColor){0.95f, 0.72f, 0.16f, settings.night_menus ? 0.5f : 0.9f});
      SDL_FColor line = TH.rule;
      line.a = can ? 0.8f : 0.25f;
      round_ring(ren, b, g * 0.5f, fmaxf(1, g / 10), line);
      SDL_SetTextureAlphaMod(font_tex, can ? 255 : 90);
      ink(font_tex, TH.ink);
      card_text(ren, does[c], b.x + (b.w - strlen(does[c]) * g) / 2, b.y + (b.h - g) / 2, g, false);
      SDL_SetTextureAlphaMod(font_tex, 255);
    }
  }
  SDL_FRect back = {r.x + 0.8f * g, y, 9 * g, 2.2f * g};
  hit_add(back, STATE_SLOTS, 0);
  if (xpage.sel == STATE_SLOTS) round_rect(ren, back, g * 0.4f, TH.lit);
  ink(font_tex, TH.ink);
  card_text(ren, "Back", x, y + 0.6f * g, g, false);
  // the quick buttons use the slot used last
  char quick[96] = "", sv[24], ld[24];
  snprintf(sv, sizeof sv, "%s", act_button(ACT_SAVE)), snprintf(ld, sizeof ld, "%s", act_button(ACT_LOAD));
  if (sv[0] && ld[0]) snprintf(quick, sizeof quick, "%s saves, %s loads: slot %d", sv, ld, state_slot);
  plain_text(ren, quick, x + 11 * g, y + 0.7f * g, g * 0.8f, TH.quiet);
  ink(font_tex, TH.quiet);
  card_text(ren, keys_line("choose"), r.x + r.w - 1.6f * g, y + 0.7f * g, g * 0.8f, true);
  if (xpage.ask) {
    char q[128];
    int what = xpage.ask - 1, n = xpage.sel + 1;
    if (what == STATE_SAVE) snprintf(q, sizeof q, "Slot %d has a state already. Save over it?", n);
    else if (what == STATE_LOAD) snprintf(q, sizeof q, "Load slot %d? The game you are playing goes back to it. Anything since your last save is lost.", n);
    else snprintf(q, sizeof q, "Delete the state in slot %d? It can't be brought back.", n);
    ask_draw(ren, w, h, g * 1.2f, q, what == STATE_SAVE ? "Save over it" : does[what], "Leave it", xpage.ask_sel);
  }
  SDL_SetTextureColorMod(font_tex, 255, 255, 255);
}
