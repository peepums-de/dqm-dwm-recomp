// The Controls page (SETTINGS, and CONTROLS on the lower screen), and the keys, the mouse and a finger on every
// menu. After the start screen in app.c.

// text in SDL's own small font: any letters a key's or a player's name has, and before there is a cartridge to
// take the game's font from
static void plain_text(SDL_Renderer *ren, const char *t, float x, float y, float size, const uint8_t c[3]) {
  float k = size / 8;
  SDL_SetRenderScale(ren, k, k);
  SDL_SetRenderDrawColor(ren, c[0], c[1], c[2], 255);
  SDL_RenderDebugText(ren, x / k, y / k, t);
  SDL_SetRenderScale(ren, 1, 1);
}
static int plain_wrapped(SDL_Renderer *ren, const char *t, float x, float y, float size, float pitch, int cols, const uint8_t c[3]) {
  int lines = 0;
  while (*t) {
    while (*t == ' ') t++;
    int n = (int)strlen(t);
    if (n > cols) {
      n = cols;
      while (n > 0 && t[n] != ' ') n--;
      if (n == 0) n = cols;
    }
    char line[160];
    snprintf(line, sizeof line, "%.*s", n < 159 ? n : 159, t);
    if (ren) plain_text(ren, line, x, y + lines * pitch, size, c);
    lines++;
    t += n;
  }
  return lines;
}

enum { ASK_NONE, ASK_SWAP, ASK_RESET };
static struct {
  bool on, pads;              // pads: the controllers' list, else the keyboard's
  int sel, col;               // col 0 and 1 an action's two buttons, 2 Clear
  bool wait; Uint64 since;    // waiting for a button or key
  bool down[PAD_CODES];       // held since before the wait: they don't count until they are up
  int ask, ask_sel, code;     // a question over the page
} cpage;
static const uint8_t act_order[] = {ACT_A, ACT_B, ACT_START, ACT_SELECT, ACT_UP, ACT_DOWN, ACT_LEFT, ACT_RIGHT, ACT_MENU, ACT_FF, ACT_AUTO, ACT_TEXT,
                                    ACT_TURBO, ACT_RW, ACT_STATES, ACT_FLAG,
#ifdef DESKTOP
                                    ACT_SAVE, ACT_LOAD, ACT_FULL, ACT_DISPLAY, ACT_BORDER, ACT_FILTER,
#endif
};
enum { ROW_DEVICE, ROW_ACTS, ROW_RESET = ROW_ACTS + (int)sizeof act_order, ROW_BACK, CONTROL_ROWS };
enum { WAIT_MS = 6000 };

static void controls_open(void) {
  memset(&cpage, 0, sizeof cpage);
  cpage.on = true;
  cpage.pads = pad_last || shown_pad();
  cpage.sel = ROW_ACTS;
}
static int (*own_list(void))[2] {
  if (cpage.pads && !pad_own) pad_usual(shown_pad(), pad_own_list), pad_own = true;
  if (!cpage.pads && !key_own) memcpy(key_own_list, key_usual, sizeof key_usual), key_own = true;
  return cpage.pads ? pad_own_list : key_own_list;
}
static void list_now(Binds out) {
  if (!cpage.pads) memcpy(out, KEY_LIST, sizeof key_usual);
  else if (pad_own) memcpy(out, pad_own_list, sizeof pad_own_list);
  else pad_usual(shown_pad(), out);
}
static const char *code_name(int c) { return cpage.pads ? pad_name(shown_pad(), c) : key_name(c); }
// Start and the field menu may be one button: the menu where it can open, the game's Start elsewhere
static bool may_share(int a, int b) { return (a == ACT_START && b == ACT_MENU) || (a == ACT_MENU && b == ACT_START); }

// what the button in question's owner gets for it: the action's old one, unless another still has that
static int swap_gives(const Binds t, int act) {
  int old = t[act][cpage.col];
  for (int a = 0; a < ACTS && old >= 0; a++) if (a != act && (t[a][0] == old || t[a][1] == old)) old = -1;
  return old;
}
static int code_owner(const Binds t, int act, int code) {
  for (int a = 0; a < ACTS; a++) if (a != act && !may_share(a, act) && (t[a][0] == code || t[a][1] == code)) return a;
  return -1;
}

static void bind_done(void) {
  cpage.wait = false, cpage.ask = ASK_NONE;
  pads_rest = true;
  save_settings();
}
static void bind_swap(void) {
  int act = act_order[cpage.sel - ROW_ACTS], code = cpage.code;
  Binds t;
  list_now(t);
  int give = swap_gives(t, act);
  t[act][cpage.col] = code;
  for (int a; (a = code_owner(t, act, code)) >= 0; ) {
    int s = t[a][0] == code ? 0 : 1;
    t[a][s] = give;
    if (t[a][0] < 0 && t[a][1] < 0 && ACT_NEEDED(a)) {
      char m[64];
      snprintf(m, sizeof m, "%s needs a button: give it another one first", act_names[a]);
      note(m, NULL);
      cpage.ask = ASK_NONE, pads_rest = true;
      return;
    }
  }
  memcpy(own_list(), t, sizeof t);
  bind_done();
}
// a button or key pressed while waiting
static void bind_to(int code) {
  int act = act_order[cpage.sel - ROW_ACTS];
  Binds t;
  list_now(t);
  cpage.wait = false, pads_rest = true;
  if (t[act][0] == code || t[act][1] == code) {
    if (t[act][cpage.col] != code) note("It has that button already", NULL);
    return;
  }
  if (code_owner(t, act, code) >= 0) { cpage.ask = ASK_SWAP, cpage.ask_sel = 0, cpage.code = code; return; }
  own_list()[act][cpage.col] = code;
  bind_done();
}

static void bind_clear(void) {
  int act = act_order[cpage.sel - ROW_ACTS], (*t)[2] = own_list();
  if (ACT_NEEDED(act)) {
    if (t[act][0] < 0) t[act][0] = t[act][1];
    char m[48];
    snprintf(m, sizeof m, "%s always keeps one button", act_names[act]);
    note(m, NULL);
  } else t[act][0] = -1;
  t[act][1] = -1;
  save_settings();
}

static void wait_start(void) {
  SDL_Gamepad *p[8];
  int n = pads_now(p);
  if (cpage.pads && !n) { note("Connect a controller first", NULL); return; }
  memset(cpage.down, 0, sizeof cpage.down);
  for (int i = 0; i < n; i++) for (int c = 0; c < PAD_CODES; c++) cpage.down[c] |= pad_held(p[i], c);
  cpage.wait = true, cpage.since = SDL_GetTicks();
}

static void controls_input(uint8_t pressed) {
  if (cpage.wait) {
    SDL_Gamepad *p[8];
    int n = cpage.pads ? pads_now(p) : 0;
    bool now[PAD_CODES] = {0};
    for (int i = 0; i < n; i++) for (int c = 0; c < PAD_CODES; c++) now[c] |= pad_held(p[i], c);
    for (int c = 0; c < PAD_CODES; c++) {
      if (now[c] && !cpage.down[c]) { bind_to(c); return; }
      cpage.down[c] = now[c];
    }
    if (SDL_GetTicks() - cpage.since > WAIT_MS) cpage.wait = false, pads_rest = true;
    return;
  }
  if (cpage.ask) {
    if (pressed & (JOY_LEFT | JOY_RIGHT | JOY_UP | JOY_DOWN)) cpage.ask_sel ^= 1;
    if (pressed & JOY_B) { cpage.ask = ASK_NONE; return; }
    if (!(pressed & (JOY_A | JOY_START))) return;
    if (cpage.ask_sel) cpage.ask = ASK_NONE;
    else if (cpage.ask == ASK_SWAP) bind_swap();
    else {
      if (cpage.pads) pad_own = false; else key_own = false;
      note(cpage.pads ? "The controller's buttons are the usual ones again" : "The keys are the usual ones again", NULL);
      bind_done();
    }
    return;
  }
  bool act = cpage.sel >= ROW_ACTS && cpage.sel < ROW_RESET;
  if (pressed & (JOY_B | JOY_START | JOY_SELECT)) { cpage.on = false; return; }
  if (pressed & JOY_UP) cpage.sel = (cpage.sel + CONTROL_ROWS - 1) % CONTROL_ROWS;
  if (pressed & JOY_DOWN) cpage.sel = (cpage.sel + 1) % CONTROL_ROWS;
  if (act && (pressed & JOY_LEFT)) cpage.col = (cpage.col + 2) % 3;
  if (act && (pressed & JOY_RIGHT)) cpage.col = (cpage.col + 1) % 3;
  if (cpage.sel == ROW_DEVICE && (pressed & (JOY_LEFT | JOY_RIGHT | JOY_A))) cpage.pads = !cpage.pads;
  else if (!(pressed & JOY_A)) return;
  else if (cpage.sel == ROW_BACK) cpage.on = false;
  else if (cpage.sel == ROW_RESET) cpage.ask = ASK_RESET, cpage.ask_sel = 1;
  else if (cpage.col == 2) bind_clear();
  else wait_start();
}

// a question over a page: its two answers side by side
static void ask_draw(SDL_Renderer *ren, int w, int h, float k, const char *q, const char *yes, const char *no, int sel) {
  hit_clear();
  SDL_FRect b = {(w - 38 * k) / 2, (h - 12 * k) / 2, 38 * k, 12 * k};
  dq_window(ren, b, k / 8, k * 0.8f);
  ink(font_tex, TH.ink);
  text_wrapped(ren, q, b.x + 2 * k, b.y + 2 * k, k, k * 1.7f, 34);
  for (int i = 0; i < 2; i++) {
    float tall = touch_shown() ? 4 : 2.6f;      // (a finger's)
    SDL_FRect a = {b.x + (i ? 20 : 2) * k, b.y + (7.6f - (tall - 2.6f) / 2) * k, 16 * k, tall * k};
    hit_add(a, i, 0);
    if (i == sel) round_rect(ren, a, k * 0.4f, TH.lit);
    card_text(ren, i ? no : yes, a.x + k, a.y + (tall - 1) / 2 * k, k, false);
  }
}

static void controls_draw(SDL_Renderer *ren, int w, int h) {
  if (!cpage.on || !ensure_font(ren)) return;
  hit_clear();
  float pitch_g = 1.62f, g = fminf(h / ((CONTROL_ROWS + 4.4f) * pitch_g), w / 60.0f), pitch = g * pitch_g, pw = 57 * g, ph = (CONTROL_ROWS + 3.6f) * pitch;
  SDL_FRect r = {(w - pw) / 2, (h - ph) / 2, pw, ph};
  SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
  dq_window(ren, r, g / 8, g * 0.8f);
  float x = r.x + 1.4f * g, y = r.y + pitch * 0.7f, cx[3] = {x + 15 * g, x + 31.5f * g, x + 48 * g}, cw[3] = {16 * g, 16 * g, 7 * g};
  ink(font_tex, TH.head);
  card_text(ren, "CONTROLS", x, y, g, false);
  y += pitch * 1.2f;
  Binds t;
  list_now(t);
  for (int i = 0; i < CONTROL_ROWS; i++, y += pitch) {
    if (i == ROW_ACTS || i == ROW_RESET) y += pitch * 0.25f;
    SDL_FRect row = {r.x + g * 0.8f, y - (pitch - g) / 2, r.w - g * 1.6f, pitch};
    ink(font_tex, TH.ink);
    if (i < ROW_ACTS || i >= ROW_RESET) {
      hit_add(row, i, cpage.col);
      if (i == cpage.sel) round_rect(ren, row, g * 0.4f, TH.lit);
      card_text(ren, i == ROW_DEVICE ? "Buttons for" : i == ROW_RESET ? "Reset to defaults" : "Back", x, y, g, false);
      if (i == ROW_DEVICE) {
        card_text(ren, cpage.pads ? "Controller" : "Keyboard", cx[0], y, g, false);
        ink(font_tex, TH.quiet);
        card_text(ren, cpage.pads ? "Left Right: the keyboard" : "Left Right: the controller", cx[1] - 3 * g, y, g * 0.8f, false);
      }
      continue;
    }
    int act = act_order[i - ROW_ACTS];
    card_text(ren, act_names[act], x, y, g, false);
    for (int c = 0; c < 3; c++) {
      SDL_FRect cell = {cx[c] - g * 0.6f, y - (pitch - g) / 2, cw[c], pitch};
      bool sel = i == cpage.sel && c == cpage.col, wait = sel && cpage.wait;
      hit_add(cell, i, c);
      if (sel) round_rect(ren, cell, g * 0.4f, TH.lit);
      char s[32];
      if (wait) snprintf(s, sizeof s, "%s %d", cpage.pads ? "Press it..." : "Press a key", (int)((WAIT_MS + 999 - (SDL_GetTicks() - cpage.since)) / 1000));
      else snprintf(s, sizeof s, "%.15s", c == 2 ? "Clear" : code_name(t[act][c]));
      if (c == 2) ink(font_tex, sel ? TH.ink : TH.quiet), card_text(ren, s, cx[c], y, g, false);
      else plain_text(ren, s, cx[c], y, g, wait ? TH.head : t[act][c] < 0 ? TH.quiet : TH.ink);
    }
  }
  ink(font_tex, TH.quiet);
  y += pitch * 0.25f;
  card_text(ren, cpage.wait ? (pad_last ? "Wait, and it stays as it was" : "Esc keeps it as it was") : keys_line("change"), x, y, g * 0.8f, false);
  if (!cpage.pads) card_text(ren, "The arrows, Enter and Esc always work in menus.", x + 20 * g, y, g * 0.75f, false);
  if (cpage.ask) {
    char q[128];
    const char *yes = "Reset";
    if (cpage.ask == ASK_RESET) snprintf(q, sizeof q, "Put every %s back as it was at first?", cpage.pads ? "controller button" : "key");
    else {
      int act = act_order[cpage.sel - ROW_ACTS], own = code_owner(t, act, cpage.code);
      bool gives = swap_gives(t, act) >= 0;
      yes = gives ? "Swap them" : "Use it";
      if (gives) snprintf(q, sizeof q, "%s is %s now. Swap the two?", code_name(cpage.code), act_names[own < 0 ? act : own]);
      else snprintf(q, sizeof q, "%s is %s now. Use it for %s instead?", code_name(cpage.code), act_names[own < 0 ? act : own], act_names[act]);
    }
    ask_draw(ren, w, h, g * 1.2f, q, yes, "Leave it", cpage.ask_sel);
  }
  SDL_SetTextureColorMod(font_tex, 255, 255, 255);
}

#ifdef DESKTOP
#include "app/desktop_pages.h"
#endif
#include "app/states_page.h"
#include "app/update_page.h"

// --- keys, mouse and touch on the menus --------------------------------------------------------------------------------

static bool login_up(void) {
#ifdef DESKTOP
#ifdef _WIN32
  return lpage.on || upage.on;
#else
  return lpage.on;
#endif
#else
  return false;
#endif
}
static bool edit_up(void);
static bool edit_input(uint8_t pressed);      // touch_edit.h
static bool menus_up(void) { return cpage.on || xpage.on || spage.on || start.on || login_up(); }

// the pages over SETTINGS and the start screen take the buttons first
static bool pages_input(uint8_t pressed) {
  if (edit_up()) return edit_input(pressed);
#ifdef _WIN32
  if (upage.on) { update_page_input(pressed); return true; }
#endif
  if (cpage.on) controls_input(pressed);
  else if (xpage.on) states_input(pressed);
#ifdef DESKTOP
  else if (lpage.on) login_input(pressed);
#endif
  else return false;
  return true;
}
static void pages_draw(SDL_Renderer *ren, int w, int h) {
  states_draw(ren, w, h);
  controls_draw(ren, w, h);
#ifdef DESKTOP
  login_draw(ren, w, h);
#endif
#ifdef _WIN32
  update_page_draw(ren, w, h);
#endif
}

#include "app/touch_input.h"

static bool mouse_point(float x, float y) {
  SDL_FPoint at = {x, y};
  for (int i = hit_count - 1; i >= 0; i--) {
    if (!SDL_PointInRectFloat(&at, &hits[i].r)) continue;
    int id = hits[i].id;
#ifdef _WIN32
    if (upage.on) { upage.sel = id; return true; }
#endif
    if (cpage.on) {
      if (cpage.ask) cpage.ask_sel = id;
      else if (!cpage.wait) cpage.sel = id, cpage.col = hits[i].col;
    }
    else if (xpage.on) {
      if (xpage.ask) xpage.ask_sel = id;
      else xpage.sel = id, xpage.col = id < STATE_SLOTS ? hits[i].col : xpage.col;
    }
#ifdef DESKTOP
    else if (lpage.on) lpage.sel = id;
#endif
    else if (spage.on) spage.sel = id;
    else start.sel = id;
    return true;
  }
  return false;
}

// an action done once a press
static void act_do(int act) {
  switch (act) {
  case ACT_FLAG: run_command(CMD_FLAG); break;
  case ACT_FF: run_command(CMD_FF_TOGGLE); break;
  case ACT_AUTO: battle_auto_flip(); break;
  case ACT_STATES: if (!flag.on) states_open(); break;
  case ACT_SAVE: run_command(CMD_SAVE_STATE); break;
  case ACT_LOAD: run_command(CMD_LOAD_STATE); break;
  case ACT_DISPLAY: run_command(CMD_DIORAMA_TOGGLE); break;
  case ACT_BORDER: run_command(CMD_BORDER_TOGGLE); break;
  case ACT_FILTER: run_command(CMD_FILTER_NEXT); break;
#ifdef DESKTOP
  case ACT_FULL: full_screen_toggle(); break;
#endif
  default: break;
  }
}

#ifndef DESKTOP
static Uint64 mouse_moved;
#endif
// An event the menus and the controls take themselves (true); the main loop has the rest.
static bool menu_event(SDL_Event *ev) {
  if (touch_event(ev)) return true;
  bool touch = (ev->type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev->button.which == SDL_TOUCH_MOUSEID) || (ev->type == SDL_EVENT_MOUSE_MOTION && ev->motion.which == SDL_TOUCH_MOUSEID);
  switch (ev->type) {
#ifdef DESKTOP
  case SDL_EVENT_TEXT_INPUT: if (lpage.on) login_type(ev->text.text); return true;
#endif
  case SDL_EVENT_MOUSE_MOTION:
    mouse_moved = SDL_GetTicks();
    SDL_ConvertEventToRenderCoordinates(app_ren, ev);
    if (menus_up()) mouse_point(ev->motion.x, ev->motion.y);
    return true;
  case SDL_EVENT_MOUSE_WHEEL:
    if (menus_up() && ev->wheel.y != 0) menu_keys |= ev->wheel.y > 0 ? JOY_UP : JOY_DOWN;
    return true;
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
    mouse_moved = SDL_GetTicks();
    if (!touch) pad_last = false;
    if (!menus_up()) {
      if (ev->button.button != SDL_BUTTON_LEFT || flag.on) return true;
      SDL_ConvertEventToRenderCoordinates(app_ren, ev);
      battle_switch_at(ev->button.x, ev->button.y);
      return true;
    }
    if (cpage.on && cpage.wait) { cpage.wait = false, pads_rest = true; return true; }
    if (ev->button.button == SDL_BUTTON_RIGHT) { menu_keys |= JOY_B; return true; }
    if (ev->button.button != SDL_BUTTON_LEFT) return true;
    SDL_ConvertEventToRenderCoordinates(app_ren, ev);
    if (mouse_point(ev->button.x, ev->button.y) || (start.on && start.phase == START_TITLE && !spage.on && !cpage.on && !login_up())) menu_keys |= JOY_A;
    return true;
  case SDL_EVENT_KEY_DOWN: break;
  default: return false;
  }
  SDL_Scancode sc = ev->key.scancode;
  if (ev->key.key == SDLK_AC_BACK) return false;           // the Thor's Back is the Game Boy's Select (read as a button)
  bool enter = sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER;
  pad_last = false;
  if (sc != SDL_SCANCODE_VOLUMEUP && sc != SDL_SCANCODE_VOLUMEDOWN && sc != SDL_SCANCODE_MUTE && sc != SDL_SCANCODE_UNKNOWN) used_last = USED_KEY;
  if (cpage.on && cpage.wait) {
    if (ev->key.repeat) return true;
    if (sc == SDL_SCANCODE_ESCAPE) cpage.wait = false, pads_rest = true;
    else if (!cpage.pads) bind_to(sc);
    return true;
  }
#ifdef DESKTOP
  if (!ev->key.repeat && enter && (ev->key.mod & SDL_KMOD_ALT)) { full_screen_toggle(); return true; }
  if (lpage.on) { login_key(ev); return true; }
#endif
  bool up = menus_up();
  int j = 0;
  if (up) {
    j = sc == SDL_SCANCODE_UP ? JOY_UP : sc == SDL_SCANCODE_DOWN ? JOY_DOWN : sc == SDL_SCANCODE_LEFT ? JOY_LEFT : sc == SDL_SCANCODE_RIGHT ? JOY_RIGHT : 0;
    if (!j && ev->key.repeat) return true;
    if (enter || sc == SDL_SCANCODE_SPACE) j = JOY_A;
    else if (sc == SDL_SCANCODE_ESCAPE) j = JOY_B;
  } else if (sc == SDL_SCANCODE_ESCAPE) {
    if (ev->key.repeat) return true;
    if (flag.on) flag_asked = true;                        // out of the flag mode
    else spage.on = true;
    return true;
  }
  const int (*list)[2] = KEY_LIST;
  for (int a = 0; a < ACTS && !j; a++) {
    if (list[a][0] != (int)sc && list[a][1] != (int)sc) continue;
    if (a < 8 && up) j = 1 << a;
    else if (a >= ACT_FLAG) {
      if (!ev->key.repeat && !up && !(sc == SDL_SCANCODE_TAB && (ev->key.mod & SDL_KMOD_ALT))) act_do(a);
      else if (!ev->key.repeat && up && a > ACT_STATES) act_do(a);     // (the PC's own keys work in menus too, as they did)
      return true;
    }
  }
  if (!up) return false;
  if (sc == SDL_SCANCODE_BACKSPACE && (!j || !key_own)) j = JOY_B;
  if (!j && start.on && start.phase == START_TITLE && !spage.on && !cpage.on && !login_up()) j = JOY_A;   // "any button"
  menu_keys |= (uint8_t)j;
  return j != 0;
}
