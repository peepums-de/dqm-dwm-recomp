// Which button or key does what (12-23, the user: "a proper control remapper menu"): two for each action, one
// list for controllers and one for the keyboard, kept in settings.ini once the player changes one. The page
// that changes them is controls_page.h. Until then every controller has the usual buttons by the letters
// printed on it, as before (pad_usual).
#ifndef __ANDROID__
#define DESKTOP 1
#endif

static bool hidden;           // --hidden: everything as when a player opens it, but no window, sound or box is seen (tools/check_pc.py)

// the first eight are the Game Boy's, in the order of JOY_*'s bits
enum { ACT_A, ACT_B, ACT_SELECT, ACT_START, ACT_RIGHT, ACT_LEFT, ACT_UP, ACT_DOWN, ACT_MENU, ACT_RW, ACT_TEXT, ACT_TURBO,
       ACT_FLAG,              // from here on: done once a press (act_do)
       ACT_FF, ACT_AUTO, ACT_STATES, ACT_SAVE, ACT_LOAD, ACT_FULL, ACT_DISPLAY, ACT_BORDER, ACT_FILTER, ACTS };
static const char *const act_names[ACTS] = {"A", "B", "Select", "Start", "Right", "Left", "Up", "Down", "Field menu", "Rewind",
                                            "Instant text", "Turbo A", "Flag a tile", "Fast forward", "Auto battle", "Save states", "Save state", "Load state", "Full screen", "Change display",
                                            "SGB border", "Screen filter"};
static const char *const act_keys[ACTS] = {"a", "b", "select", "start", "right", "left", "up", "down", "menu", "rewind", "text", "turbo",
                                           "flag", "ff", "auto", "states", "save", "load", "full", "display", "border", "filter"};
// (these always keep one: A, B, Start and the directions)
#define ACT_NEEDED(A) ((A) < ACT_MENU && (A) != ACT_SELECT)

// a controller's button: what is printed on the four face buttons (PlayStation's shapes stand at the places of
// A, B, X, Y), SDL's number for the others, then the triggers and the sticks' ways
enum { PAD_A, PAD_B, PAD_X, PAD_Y, PAD_TRIGGER_L = 100, PAD_TRIGGER_R, PAD_LX_LESS, PAD_LX_MORE, PAD_LY_LESS, PAD_LY_MORE,
       PAD_RX_LESS, PAD_RX_MORE, PAD_RY_LESS, PAD_RY_MORE, PAD_CODES };
typedef int Binds[ACTS][2];   // -1: none

static const Binds key_usual = {
  {SDL_SCANCODE_X, -1}, {SDL_SCANCODE_Z, -1}, {SDL_SCANCODE_BACKSPACE, SDL_SCANCODE_RSHIFT}, {SDL_SCANCODE_RETURN, -1},
  {SDL_SCANCODE_RIGHT, -1}, {SDL_SCANCODE_LEFT, -1}, {SDL_SCANCODE_UP, -1}, {SDL_SCANCODE_DOWN, -1}, {SDL_SCANCODE_RETURN, -1},
  {-1, -1}, {SDL_SCANCODE_Q, -1}, {SDL_SCANCODE_S, -1}, {SDL_SCANCODE_F9, -1}, {SDL_SCANCODE_TAB, -1}, {SDL_SCANCODE_R, -1}, {-1, -1},
  {SDL_SCANCODE_F2, -1}, {SDL_SCANCODE_F4, -1}, {SDL_SCANCODE_F11, -1}, {SDL_SCANCODE_F7, -1}, {SDL_SCANCODE_F3, -1}, {SDL_SCANCODE_F6, -1}};
static Binds key_own_list, pad_own_list;
static bool key_own, pad_own;                 // the player's own lists; else the usual ones
static bool key_new, pad_new;                 // the file's list has "auto": it was written since 12-23 (controls_loaded)
#define KEY_LIST (key_own ? (const int (*)[2])key_own_list : key_usual)

static bool only_virtual;                     // test runs: a real controller on the desk is left alone
static SDL_JoystickID last_pad;               // the controller used last: its names are shown
static bool pad_last =                        // a controller was used last, not the keyboard or the mouse
#ifdef DESKTOP
    false;
#else
    true;
#endif

// --- a controller -------------------------------------------------------------------------------------------

static int face_code(SDL_Gamepad *p, int b) {
  switch (SDL_GetGamepadButtonLabel(p, (SDL_GamepadButton)b)) {
  case SDL_GAMEPAD_BUTTON_LABEL_A: case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return PAD_A;
  case SDL_GAMEPAD_BUTTON_LABEL_B: case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: return PAD_B;
  case SDL_GAMEPAD_BUTTON_LABEL_X: case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: return PAD_X;
  case SDL_GAMEPAD_BUTTON_LABEL_Y: case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: return PAD_Y;
  default: return b;                          // unlabelled: by its place, as on an Xbox controller
  }
}
static bool pad_held(SDL_Gamepad *p, int code) {
  if (code < 0) return false;
  if (code <= PAD_Y) {
    for (int b = 0; b < 4; b++) if (SDL_GetGamepadButton(p, (SDL_GamepadButton)b) && face_code(p, b) == code) return true;
    return false;
  }
  if (code < PAD_TRIGGER_L) return SDL_GetGamepadButton(p, (SDL_GamepadButton)code);
  if (code <= PAD_TRIGGER_R) {
    // down past 12000, up again under 7000: one hovering there is one press, as switches need (fast forward, auto battle)
    static bool down[16][2];
    bool *d = &down[SDL_GetGamepadID(p) % 16][code - PAD_TRIGGER_L];
    int t = SDL_GetGamepadAxis(p, code == PAD_TRIGGER_L ? SDL_GAMEPAD_AXIS_LEFT_TRIGGER : SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
    return *d = t > (*d ? 7000 : 12000);
  }
  int way = code - PAD_LX_LESS, v = SDL_GetGamepadAxis(p, (SDL_GamepadAxis)(SDL_GAMEPAD_AXIS_LEFTX + way / 2));
  return way & 1 ? v > 16000 : v < -16000;
}
static bool pad_has(SDL_Gamepad *p, int code) {
  if (code < 0) return false;
  if (code < PAD_TRIGGER_L) return SDL_GamepadHasButton(p, (SDL_GamepadButton)code);
  if (code <= PAD_TRIGGER_R) return SDL_GamepadHasAxis(p, code == PAD_TRIGGER_L ? SDL_GAMEPAD_AXIS_LEFT_TRIGGER : SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
  return SDL_GamepadHasAxis(p, (SDL_GamepadAxis)(SDL_GAMEPAD_AXIS_LEFTX + (code - PAD_LX_LESS) / 2));
}
// the usual buttons (12-23, the user: rewind has none; L2 fast forward and R2 auto battle as in The Withered World): Y is a spare A; X opens the field menu, and is a spare B on a controller without the letter
static void pad_usual(SDL_Gamepad *p, Binds out) {
  static const Binds usual = {
    {PAD_A, PAD_Y}, {PAD_B, -1}, {SDL_GAMEPAD_BUTTON_BACK, -1}, {SDL_GAMEPAD_BUTTON_START, -1}, {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, PAD_LX_MORE},
    {SDL_GAMEPAD_BUTTON_DPAD_LEFT, PAD_LX_LESS}, {SDL_GAMEPAD_BUTTON_DPAD_UP, PAD_LY_LESS}, {SDL_GAMEPAD_BUTTON_DPAD_DOWN, PAD_LY_MORE},
    {PAD_X, SDL_GAMEPAD_BUTTON_START}, {-1, -1}, {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, -1},
    {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, -1}, {SDL_GAMEPAD_BUTTON_RIGHT_STICK, -1}, {PAD_TRIGGER_L, -1}, {PAD_TRIGGER_R, -1}, {-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}};
  memcpy(out, usual, sizeof usual);
  bool x = !p;
  for (int b = 0; p && b < 4; b++) x |= SDL_GetGamepadButtonLabel(p, (SDL_GamepadButton)b) == SDL_GAMEPAD_BUTTON_LABEL_X;
  if (!x) out[ACT_B][1] = PAD_X, out[ACT_MENU][0] = -1;
}
// what this controller goes by: the player's list, unless it lacks a button that list needs (then the usual)
static void pad_list(SDL_Gamepad *p, Binds out) {
  bool whole = pad_own;
  for (int a = 0; p && whole && a < ACT_MENU; a++) if (ACT_NEEDED(a)) whole = pad_has(p, pad_own_list[a][0]) || pad_has(p, pad_own_list[a][1]);
  if (whole) memcpy(out, pad_own_list, sizeof pad_own_list);
  else pad_usual(p, out);
}

// the controllers there are (n of them), test runs' own ones only
static int pads_now(SDL_Gamepad *out[8]) {
  int count = 0, n = 0;
  SDL_JoystickID *ids = SDL_GetGamepads(&count);
  for (int i = 0; ids && i < count && n < 8; i++) {
    SDL_Gamepad *p = SDL_GetGamepadFromID(ids[i]);
    if (p && (!only_virtual || SDL_IsJoystickVirtual(ids[i]))) out[n++] = p;
  }
  SDL_free(ids);
  return n;
}
static SDL_Gamepad *shown_pad(void) {
  SDL_Gamepad *p[8];
  int n = pads_now(p);
  for (int i = 0; i < n; i++) if (SDL_GetGamepadID(p[i]) == last_pad) return p[i];
  return n ? p[0] : NULL;
}

// --- what is held now ----------------------------------------------------------------------------------------

static void used_pad(void);                   // (touch.h: the on-screen buttons go away)
static bool touch_shown(void);

static uint8_t menu_keys;     // pressed since the last look, as the menus know them (menu_event): arrows, Enter A, Esc B, a click A
static uint8_t menu_kb;       // the game's keys held while a menu is up: they don't reach the game when it closes
static bool pads_rest;        // no controller counts until all of its buttons are up (one was just chosen on the Controls page)

typedef struct { uint8_t joy; bool spare_b, on[ACTS]; } Held;   // spare_b: the field menu's own button, a B where no menu opens

static void held_add(Held *h, const Binds list, int act, int code) {
  h->on[act] = true;
  if (act < 8) h->joy |= (uint8_t)(1 << act);
  if (act != ACT_MENU) return;
  for (int a = 0; a < 8; a++) if (list[a][0] == code || list[a][1] == code) return;
  h->spare_b = true;
}

static void keys_held(Held *h) {
  const bool *k = SDL_GetKeyboardState(NULL);
  const int (*list)[2] = KEY_LIST;
  for (int a = 0; a < ACT_FLAG; a++)
    for (int s = 0; s < 2; s++) if (list[a][s] > 0 && k[list[a][s]]) held_add(h, list, a, list[a][s]);
}

// `menus`: a button the player gave nothing the Game Boy knows does what it usually does, so the menus can't be lost
static void pads_held(Held *h, bool menus) {
  SDL_Gamepad *pads[8];
  int n = pads_now(pads);
  if (pads_rest) {
    for (int i = 0; i < n; i++) for (int c = 0; c < PAD_CODES; c++) if (pad_held(pads[i], c)) return;
    pads_rest = false;
  }
  for (int i = 0; i < n; i++) {
    Binds list, usual;
    pad_list(pads[i], list);
    bool any = false;
    for (int a = 0; a < ACTS; a++)
      for (int s = 0; s < 2; s++) if (pad_held(pads[i], list[a][s])) held_add(h, list, a, list[a][s]), any = true;
    if (menus && pad_own) {
      pad_usual(pads[i], usual);
      for (int a = 0; a < 8; a++)
        for (int s = 0; s < 2; s++) {
          bool taken = usual[a][s] < 0;
          for (int b = 0; b < 8 && !taken; b++) taken = list[b][0] == usual[a][s] || list[b][1] == usual[a][s];
          if (!taken && pad_held(pads[i], usual[a][s])) h->joy |= (uint8_t)(1 << a), any = true;
        }
    }
    if (any) last_pad = SDL_GetGamepadID(pads[i]), pad_last = true, used_pad();
  }
  // a stick held diagonally must not press opposite directions on the pad
  if ((h->joy & JOY_LEFT) && (h->joy & JOY_RIGHT)) h->joy &= (uint8_t)~(JOY_LEFT | JOY_RIGHT);
  if ((h->joy & JOY_UP) && (h->joy & JOY_DOWN)) h->joy &= (uint8_t)~(JOY_UP | JOY_DOWN);
}

// --- names ---------------------------------------------------------------------------------------------------

static const char *pad_name(SDL_Gamepad *p, int code) {
  static const char *const letters[4] = {"A", "B", "X", "Y"}, *const shapes[4] = {"Cross", "Circle", "Square", "Triangle"};
  static const char *const more[] = {"L2", "R2", "L stick left", "L stick right", "L stick up", "L stick down",
                                     "R stick left", "R stick right", "R stick up", "R stick down"};
  bool ps = p && SDL_GetGamepadButtonLabel(p, SDL_GAMEPAD_BUTTON_SOUTH) == SDL_GAMEPAD_BUTTON_LABEL_CROSS;
  if (code < 0) return "-";
  if (code <= PAD_Y) return (ps ? shapes : letters)[code];
  if (code >= PAD_TRIGGER_L) return more[code - PAD_TRIGGER_L];
  switch (code) {
  case SDL_GAMEPAD_BUTTON_BACK: return "Select";
  case SDL_GAMEPAD_BUTTON_START: return "Start";
  case SDL_GAMEPAD_BUTTON_GUIDE: return ps ? "PS button" : "Home";
  case SDL_GAMEPAD_BUTTON_LEFT_STICK: return "L3";
  case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return "R3";
  case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return "L1";
  case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return "R1";
  case SDL_GAMEPAD_BUTTON_DPAD_UP: return "D-pad up";
  case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return "D-pad down";
  case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return "D-pad left";
  case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return "D-pad right";
  case SDL_GAMEPAD_BUTTON_LEFT_PADDLE1: return "L paddle 1";
  case SDL_GAMEPAD_BUTTON_LEFT_PADDLE2: return "L paddle 2";
  case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1: return "R paddle 1";
  case SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2: return "R paddle 2";
  case SDL_GAMEPAD_BUTTON_TOUCHPAD: return "Touchpad";
  default: {
    static char t[16];
    snprintf(t, sizeof t, "Button %d", code);
    return t;
  }
  }
}
static const char *key_name(int code) {
  if (code <= 0) return "-";
  if (code == SDL_SCANCODE_RETURN) return "Enter";
  const char *s = SDL_GetScancodeName((SDL_Scancode)code);
  return s[0] ? s : "?";
}
// what the player presses for an action, on what they used last; "" when nothing is set for it
static const char *act_button(int act) {
  if (pad_last) {
    Binds list;
    SDL_Gamepad *p = shown_pad();
    pad_list(p, list);
    int c = list[act][0] >= 0 ? list[act][0] : list[act][1];
    return c < 0 ? "" : pad_name(p, c);
  }
  int c = KEY_LIST[act][0] > 0 ? KEY_LIST[act][0] : KEY_LIST[act][1];
  return c <= 0 ? "" : key_name(c);
}
// what the menus say the buttons are: "A choose  B back" (a leading + leaves the first out)
static const char *keys_line(const char *does) {
  static char t[2][96];                       // (two of them may be drawn in one picture)
  static int n;
  char *s = t[n ^= 1], b[32];
  if (touch_shown()) {
    snprintf(s, sizeof t[0], "Tap to %s", does[0] == '+' ? "change" : does);
    return s;
  }
  snprintf(b, sizeof b, "%s", pad_last ? act_button(ACT_B) : "Esc");
  if (does[0] == '+') snprintf(s, sizeof t[0], "%s  %s back", does + 1, b);
  else snprintf(s, sizeof t[0], "%s %s  %s back", pad_last ? act_button(ACT_A) : "Enter", does, b);
  return s;
}

// --- settings.ini: key_ACTION=a,b and pad_ACTION=a,b, a list only once it is the player's own ----------------------------

static bool controls_line(const char *key, const char *value) {
  bool pad = !strncmp(key, "pad_", 4);
  if (!pad && strncmp(key, "key_", 4)) return false;
  for (int a = 0; a < ACTS; a++) {
    if (strcmp(key + 4, act_keys[a])) continue;
    int v[2] = {-1, -1};
    sscanf(value, "%d,%d", &v[0], &v[1]);
    bool *own = pad ? &pad_own : &key_own;
    int (*list)[2] = pad ? pad_own_list : key_own_list;
    if (!*own) {                              // an action missing from the file keeps its usual one
      if (pad) pad_usual(NULL, pad_own_list); else memcpy(key_own_list, key_usual, sizeof key_usual);
      *own = true;
    }
    if (a == ACT_AUTO) *(pad ? &pad_new : &key_new) = true;
    for (int s = 0; s < 2; s++) {
      bool ok = pad ? (v[s] >= 0 && v[s] < SDL_GAMEPAD_BUTTON_COUNT) || (v[s] >= PAD_TRIGGER_L && v[s] < PAD_CODES) : v[s] > 0 && v[s] < SDL_SCANCODE_COUNT;
      list[a][s] = ok ? v[s] : -1;
    }
  }
  return true;
}
// after the file is read. `start_menu_off`: a version up to 0.1.7 had "Menu button: A" set there: Start and X don't
// open the field menu, X stays the spare B it was then
static bool code_used(int (*t)[2], int code) {
  for (int a = 0; a < ACTS; a++) if (t[a][0] == code || t[a][1] == code) return true;
  return false;
}
static void controls_loaded(bool start_menu_off) {
  if (start_menu_off && !pad_own && !key_own) {
    pad_usual(NULL, pad_own_list);
    memcpy(key_own_list, key_usual, sizeof key_usual);
    pad_own_list[ACT_B][1] = PAD_X;
    pad_own_list[ACT_MENU][0] = pad_own_list[ACT_MENU][1] = key_own_list[ACT_MENU][0] = -1;
    pad_own = key_own = true;
  }
  // a list from before auto battle: rewind leaves its old button (L2, R) and keeps any other the player gave it. On a
  // controller fast forward goes from its old R2 to L2, unless L2 does something else there. Auto battle gets its usual
  // button (R2, R) if that is free then
  for (int l = 0; l < 2; l++) {
    if (l ? !pad_own || pad_new : !key_own || key_new) continue;
    int (*t)[2] = l ? pad_own_list : key_own_list, code = l ? (int)PAD_TRIGGER_L : (int)SDL_SCANCODE_R, *rw = t[ACT_RW];
    if (rw[0] == code) rw[0] = rw[1], rw[1] = -1;
    if (rw[1] == code) rw[1] = -1;
    if (rw[0] == code) rw[0] = -1;
    if (l && !code_used(t, PAD_TRIGGER_L))
      for (int s = 0; s < 2; s++) if (t[ACT_FF][s] == PAD_TRIGGER_R) { t[ACT_FF][s] = PAD_TRIGGER_L; break; }
    if (l) code = PAD_TRIGGER_R;
    t[ACT_AUTO][0] = t[ACT_AUTO][1] = -1;
    if (!code_used(t, code)) t[ACT_AUTO][0] = code;
  }
  for (int a = 0; a < ACT_MENU; a++) {
    if (!ACT_NEEDED(a)) continue;
    if (pad_own && pad_own_list[a][0] < 0 && pad_own_list[a][1] < 0) pad_own = false;
    if (key_own && key_own_list[a][0] < 0 && key_own_list[a][1] < 0) key_own = false;
  }
}
// rewind is on a button somewhere: only then is its history kept (12-23)
static bool rewind_mapped(void) {
  return (pad_own && (pad_own_list[ACT_RW][0] >= 0 || pad_own_list[ACT_RW][1] >= 0)) || KEY_LIST[ACT_RW][0] > 0 || KEY_LIST[ACT_RW][1] > 0;
}
static int controls_write(char *text, size_t size) {
  int n = 0;
  for (int l = 0; l < 2; l++)
    for (int a = 0; a < ACTS && (l ? pad_own : key_own); a++) {
      const int *b = l ? pad_own_list[a] : key_own_list[a];
      n += snprintf(text + n, size - (size_t)n, "%s_%s=%d,%d\n", l ? "pad" : "key", act_keys[a], b[0], b[1]);
    }
  return n;
}

// --- what the mouse or a finger can point at: the rows as the last picture drew them. A page over another starts anew.
static struct { SDL_FRect r; int id, col; } hits[96];
static int hit_count;
static void hit_clear(void) { hit_count = 0; }
static void hit_add(SDL_FRect r, int id, int col) {
  if (hit_count < 96) hits[hit_count].r = r, hits[hit_count].id = id, hits[hit_count++].col = col;
}
static SDL_Window *app_win;
static SDL_Renderer *app_ren;
