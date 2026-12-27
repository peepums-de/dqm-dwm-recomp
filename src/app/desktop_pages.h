// The PC's own pages: choosing the ROM the first time and RetroAchievements' sign-in; and what only a PC's window
// needs. Inside controls_page.h.

// --- the ROM --------------------------------------------------------------------------------------------
// The player's own file is left where it is; rom.txt in the data folder says where. A dwm.gbc in the data
// folder goes first, as before.

static void rom_remember(const char *path) {
  char p[1100];
  path_in_data(p, sizeof p, "rom.txt");
  write_file_safely(p, path, strlen(path));
}
static bool rom_remembered(char *out, size_t size) {
  char p[1100];
  path_in_data(p, sizeof p, "rom.txt");
  size_t n;
  char *t = (char *)read_file(p, &n);
  if (!t) return false;
  while (n && (t[n - 1] == '\n' || t[n - 1] == '\r')) n--;
  snprintf(out, size, "%.*s", (int)n, t);
  SDL_free(t);
  return out[0] != 0;
}
static bool file_there(const char *path) {
  SDL_PathInfo i;
  return SDL_GetPathInfo(path, &i) && i.type == SDL_PATHTYPE_FILE;
}
static const char *file_name(const char *path) {
  static char out[64];
  const char *b = path;
  for (const char *q = path; *q; q++) if (*q == '/' || *q == '\\') b = q + 1;
  int n = 0;
  for (; *b && n < 48; b++) if (((uint8_t)*b & 0xc0) != 0x80) out[n++] = (uint8_t)*b < 32 || (uint8_t)*b > 126 ? '?' : *b;
  out[n] = 0;
  return out;
}

// is it the game this port is made from? What is wrong otherwise, for the player
static bool rom_right(const char *path, char *why, size_t size) {
  size_t n = 0;
  const char *name = file_name(path);
  SDL_PathInfo info;
  if (!SDL_GetPathInfo(path, &info)) { snprintf(why, size, "%s is not there any more.", name); return false; }
  if (info.type != SDL_PATHTYPE_FILE) { snprintf(why, size, "That is a folder. Choose the game file inside it."); return false; }
  if (info.size > 64u << 20) { snprintf(why, size, "%s is not a Game Boy game.", name); return false; }
  uint8_t *d = read_file(path, &n);
  if (!d) { snprintf(why, size, "%s could not be opened. Is another program using it?", name); return false; }
  bool ok = false;
  uint8_t sum = 0;
  for (size_t i = 0x134; n > 0x150 && i < 0x14d; i++) sum = (uint8_t)(sum - d[i] - 1);
  if (n > 4 && (!memcmp(d, "PK\3\4", 4) || !memcmp(d, "7z\xbc\xaf", 4) || !memcmp(d, "Rar!", 4)))
    snprintf(why, size, "%s is a packed file. Unpack it first, then choose the .gbc file from inside it.", name);
  else if (n < 0x8000 || sum != d[0x14d]) snprintf(why, size, "%s is not a Game Boy game.", name);
  else {
    char md5[33], title[17];
    ra_md5_hex(d, n, md5);
    ok = !strcmp(md5, DWM_USA_MD5);
    int k = 0;
    for (; k < 15 && d[0x134 + k] >= 32 && d[0x134 + k] < 127; k++) title[k] = (char)d[0x134 + k];
    title[k] = 0;
    if (!ok && !strncmp(title, "DRAGON", 6) && strstr(title, "MON"))
      snprintf(why, size, "%s is Dragon Warrior Monsters, but another version of it, or a changed or damaged copy. This needs an unchanged copy of the USA version.", name);
    else if (!ok) snprintf(why, size, "%s is another game%s%s. This needs Dragon Warrior Monsters, the USA version.", name, title[0] ? ": " : "", title);
  }
  SDL_free(d);
  return ok;
}

static SDL_AtomicInt pick_state;     // 0 none, 1 the dialog is up, 2 a file, 3 none chosen, 4 no dialog here
static char pick_path[1100];
static void SDLCALL pick_done(void *user, const char *const *files, int filter) {
  (void)user, (void)filter;
  if (files && files[0]) snprintf(pick_path, sizeof pick_path, "%s", files[0]);
  SDL_SetAtomicInt(&pick_state, !files ? 4 : files[0] ? 2 : 3);
}
static const char *test_pick[8];     // --pick FILE (tests): what the dialog would have given, in turn
static int test_picks;

// Ask for the ROM until there is a right one (its path in `out`), or the window is closed (false).
static bool rom_ask(SDL_Window *win, SDL_Renderer *ren, char *out, size_t size, const char *problem) {
  static const SDL_DialogFileFilter kinds[] = {{"Game Boy Color game", "gbc;gb"}, {"All files", "*"}};
  static const uint8_t dark[3] = {28, 26, 18}, brown[3] = {123, 74, 16}, red[3] = {160, 24, 16}, cream[3] = {255, 255, 214};
  char why[300];
  int sel = 0, shown = 0, pick = 0;
  bool good = false, go = false;
  snprintf(why, sizeof why, "%s", problem);
  while (!good) {
    SDL_Event ev;
    int w, h;
    SDL_GetCurrentRenderOutputSize(ren, &w, &h);
    float g = fminf(h / 34.0f, w / 56.0f), pw = 50 * g, px = (w - pw) / 2, x = px + 2 * g;
    if (g < 8) g = 8;
    int cols = 46;
    static const char *const about = "Choose your own copy of Dragon Warrior Monsters for the Game Boy Color, the USA version: a file that ends in .gbc.";
    static const char *const after = "It stays where it is, and you are only asked once. You can also drop the file on this window.";
    int rows = plain_wrapped(NULL, about, 0, 0, g, 0, cols, dark) + plain_wrapped(NULL, after, 0, 0, g, 0, cols, dark) + (why[0] ? plain_wrapped(NULL, why, 0, 0, g, 0, cols, dark) + 1 : 0);
    float ph = g * (1.6f * rows + 13), py = (h - ph) / 2;
    SDL_FRect b[2];
    b[0] = (SDL_FRect){x, py + ph - g * 6.6f, 28 * g, 2.6f * g};
    b[1] = (SDL_FRect){px + pw - 14 * g, py + ph - g * 6.6f, 12 * g, 2.6f * g};
    while (SDL_PollEvent(&ev)) {
      if (ev.type == SDL_EVENT_QUIT || ev.type == SDL_EVENT_TERMINATING) return false;
      if (ev.type == SDL_EVENT_GAMEPAD_ADDED) SDL_OpenGamepad(ev.gdevice.which);
      if (ev.type == SDL_EVENT_DROP_FILE && ev.drop.data) snprintf(pick_path, sizeof pick_path, "%s", ev.drop.data), SDL_SetAtomicInt(&pick_state, 2);
      if (SDL_GetAtomicInt(&pick_state) == 1) continue;       // the dialog has the keys
      if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {
        SDL_Keycode k = ev.key.key;
        if (k == SDLK_LEFT || k == SDLK_RIGHT || k == SDLK_TAB || k == SDLK_UP || k == SDLK_DOWN) sel ^= 1;
        else if (k == SDLK_RETURN || k == SDLK_SPACE || k == SDLK_KP_ENTER) go = true;
        else if (k == SDLK_ESCAPE) return false;
      }
      if (ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        if (ev.gbutton.button >= SDL_GAMEPAD_BUTTON_DPAD_UP && ev.gbutton.button <= SDL_GAMEPAD_BUTTON_DPAD_RIGHT) sel ^= 1;
        else if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH || ev.gbutton.button == SDL_GAMEPAD_BUTTON_START) go = true;
      }
      if (ev.type == SDL_EVENT_MOUSE_MOTION || ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
        bool click = ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_LEFT;
        SDL_ConvertEventToRenderCoordinates(ren, &ev);
        SDL_FPoint at = click ? (SDL_FPoint){ev.button.x, ev.button.y} : (SDL_FPoint){ev.motion.x, ev.motion.y};
        for (int i = 0; i < 2; i++) if (SDL_PointInRectFloat(&at, &b[i])) sel = i, go = go || click;
      }
    }
    SDL_SetRenderDrawColor(ren, 24, 34, 52, 255);
    SDL_RenderClear(ren);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    dq_window(ren, (SDL_FRect){px, py, pw, ph}, g / 6, g);
    float y = py + g * 2;
    plain_text(ren, "Welcome! First, your game", x, y, g * 1.5f, brown);
    y += g * 3.2f;
    if (why[0]) y += (plain_wrapped(ren, why, x, y, g, g * 1.6f, cols, red) + 1) * g * 1.6f;
    y += plain_wrapped(ren, about, x, y, g, g * 1.6f, cols, dark) * g * 1.6f;
    plain_wrapped(ren, after, x, y, g, g * 1.6f, cols, brown);
    static const char *const names[2] = {"Choose the game file", "Close"};
    for (int i = 0; i < 2; i++) {
      round_rect(ren, b[i], g * 0.5f, (SDL_FColor){0.04f, 0.04f, 0.03f, 1});
      round_rect(ren, grow(b[i], -g / 6), g * 0.4f, i == sel ? (SDL_FColor){0.88f, 0.74f, 0.36f, 1} : (SDL_FColor){1, 1, 0.84f, 1});
      plain_text(ren, names[i], b[i].x + (b[i].w - strlen(names[i]) * g) / 2, b[i].y + g * 0.8f, g, dark);
    }
    plain_text(ren, shown_pad() ? "The mouse, the keyboard or the controller" : "The mouse, or the arrows and Enter", x, py + ph - g * 2.6f, g, brown);
    (void)cream;
    if (test_picks || hidden) {
      char p[1200];
      snprintf(p, sizeof p, "%ssetup_%d.png", data_dir, shown++);
      read_to_png(ren, p);
      if (pick >= test_picks) return false;
      snprintf(pick_path, sizeof pick_path, "%s", test_pick[pick++]);
      SDL_SetAtomicInt(&pick_state, 2);
    }
    SDL_RenderPresent(ren);
#ifdef _WIN32
    update_works();
#endif
    if (go && sel == 1) return false;
    if (go && SDL_GetAtomicInt(&pick_state) != 1) {
      const char *from = SDL_GetUserFolder(SDL_FOLDER_DOWNLOADS);
      SDL_SetAtomicInt(&pick_state, 1);
      SDL_ShowOpenFileDialog(pick_done, NULL, win, kinds, 2, from, false);
    }
    go = false;
    int st = SDL_GetAtomicInt(&pick_state);
    if (st > 1) {
      SDL_SetAtomicInt(&pick_state, 0);
      if (st == 2 && (good = rom_right(pick_path, why, sizeof why))) snprintf(out, size, "%s", pick_path);
      if (st == 4) snprintf(why, sizeof why, "Windows could not open its file window. Drop the game file on this window instead.");
    }
    if (!good) SDL_Delay(8);
  }
  rom_remember(out);
  return true;
}

// --- RetroAchievements' sign-in ---------------------------------------------------------------------------------

static struct { bool on; int sel; char text[2][64]; bool sent; } lpage;
enum { LOGIN_NAME, LOGIN_PASS, LOGIN_GO, LOGIN_BACK, LOGIN_ROWS };

static void login_open(void) {
  memset(&lpage, 0, sizeof lpage);
  lpage.on = true;
  if (app_win) SDL_StartTextInput(app_win);
}
static void login_close(void) {
  memset(&lpage, 0, sizeof lpage);     // the password isn't kept
  if (app_win) SDL_StopTextInput(app_win);
}
static void login_type(const char *t) {
  if (lpage.sel > LOGIN_PASS) return;
  char *s = lpage.text[lpage.sel];
  size_t n = strlen(s);
  for (; *t && n + 1 < sizeof lpage.text[0]; t++) if ((uint8_t)*t >= 32 && (uint8_t)*t < 127) s[n++] = *t;
  s[n] = 0;
}
static void login_input(uint8_t pressed) {
  char user[64], msg[128];
  RaLogin st = ra_login_state(user, sizeof user, msg, sizeof msg);
  if (lpage.sent && st == RA_LOGGED_IN) { login_close(); note("Signed in as", user); return; }
  if (pressed & JOY_B) { login_close(); return; }
  if (pressed & JOY_UP) lpage.sel = (lpage.sel + LOGIN_ROWS - 1) % LOGIN_ROWS;
  if (pressed & JOY_DOWN) lpage.sel = (lpage.sel + 1) % LOGIN_ROWS;
  if (!(pressed & JOY_A)) return;
  if (lpage.sel == LOGIN_BACK) { login_close(); return; }
  if (lpage.sel == LOGIN_NAME) { lpage.sel = LOGIN_PASS; return; }
  if (!lpage.text[0][0]) { lpage.sel = LOGIN_NAME; return; }
  if (!lpage.text[1][0]) { lpage.sel = LOGIN_PASS; return; }
  if (st == RA_LOGGING_IN) return;
  ra_login(lpage.text[0], lpage.text[1]);
  memset(lpage.text[1], 0, sizeof lpage.text[1]);
  lpage.sent = true;
}
static void login_draw(SDL_Renderer *ren, int w, int h) {
  if (!lpage.on || !ensure_font(ren)) return;
  hit_clear();
  float g = fminf(h / 34.0f, w / 50.0f), pw = 46 * g, ph = 20 * g;
  SDL_FRect r = {(w - pw) / 2, (h - ph) / 2, pw, ph};
  SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
  dq_window(ren, r, g / 8, g * 0.8f);
  float x = r.x + 2 * g, y = r.y + 1.6f * g;
  ink(font_tex, TH.head);
  card_text(ren, "RetroAchievements", x, y, g, false);
  y += 2.6f * g;
  static const char *const names[LOGIN_ROWS] = {"Name", "Password", "Sign in", "Back"};
  for (int i = 0; i < LOGIN_ROWS; i++, y += 2.4f * g) {
    SDL_FRect row = {r.x + g, y - 0.7f * g, pw - 2 * g, 2.3f * g};
    hit_add(row, i, 0);
    if (i == lpage.sel) round_rect(ren, row, g * 0.4f, TH.lit);
    ink(font_tex, TH.ink);
    card_text(ren, names[i], x, y, g, false);
    if (i > LOGIN_PASS) continue;
    char t[72];
    size_t n = strlen(lpage.text[i]);
    if (i == LOGIN_PASS) memset(t, '*', n), t[n] = 0;
    else snprintf(t, sizeof t, "%s", lpage.text[i]);
    if (i == lpage.sel && SDL_GetTicks() / 500 % 2) strcat(t, "_");
    int over = (int)strlen(t) - 30;
    plain_text(ren, t + (over > 0 ? over : 0), x + 11 * g, y, g, TH.ink);
  }
  char user[64], msg[128];
  RaLogin st = ra_login_state(user, sizeof user, msg, sizeof msg);
  y += 0.4f * g;
  if (st == RA_LOGGING_IN) plain_text(ren, "Signing in...", x, y, g * 0.9f, TH.head);
  else if (st == RA_LOGIN_FAILED && lpage.sent) plain_wrapped(ren, msg[0] ? msg : "That did not work.", x, y, g * 0.9f, g * 1.4f, 46, TH.head);
  else plain_text(ren, "The password goes to RetroAchievements only.", x, y, g * 0.9f, TH.quiet);
  SDL_SetTextureColorMod(font_tex, 255, 255, 255);
}

static void login_key(SDL_Event *ev) {
  char *s = lpage.sel <= LOGIN_PASS ? lpage.text[lpage.sel] : NULL;
  switch (ev->key.scancode) {
  case SDL_SCANCODE_BACKSPACE: if (s && s[0]) s[strlen(s) - 1] = 0; break;
  case SDL_SCANCODE_V:
    if (ev->key.mod & SDL_KMOD_CTRL) {
      char *t = SDL_GetClipboardText();
      if (t) login_type(t);
      SDL_free(t);
    }
    break;
  case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: if (!ev->key.repeat) menu_keys |= JOY_A; break;
  case SDL_SCANCODE_ESCAPE: menu_keys |= JOY_B; break;
  case SDL_SCANCODE_UP: menu_keys |= JOY_UP; break;
  case SDL_SCANCODE_TAB: case SDL_SCANCODE_DOWN: menu_keys |= JOY_DOWN; break;
  default: break;
  }
}

static Uint64 mouse_moved;
// the mouse's arrow goes after two seconds without moving, on the full screen
static void desktop_frame(void) {
  bool hide = full_screen() && SDL_GetTicks() - mouse_moved > 2000;
  if (hide == SDL_CursorVisible()) (hide ? SDL_HideCursor : SDL_ShowCursor)();
  if (SDL_GetWindowFlags(app_win) & SDL_WINDOW_MINIMIZED) SDL_Delay(5);   // (nothing waits for the screen then)
}

// two copies at once would write over each other's save
#ifdef _WIN32
__declspec(dllimport) void *__stdcall CreateMutexA(void *attr, int owner, const char *name);
__declspec(dllimport) unsigned long __stdcall GetLastError(void);
static bool already_open(void) {
  uint64_t k = 0xcbf29ce484222325ull;
  for (const char *p = data_dir; *p; p++) k = (k ^ (uint8_t)(*p == '\\' ? '/' : SDL_tolower(*p))) * 0x100000001b3ull;
  char name[48];
  snprintf(name, sizeof name, "DWM-Thor-%016llx", (unsigned long long)k);
  return CreateMutexA(NULL, 0, name) && GetLastError() == 183;    // ERROR_ALREADY_EXISTS
}
#else
static bool already_open(void) { return false; }
#endif

// Test runs' controllers (SDL's virtual ones): --pad xbox|ps|switch|small (no sticks, triggers or Start) adds one; --pad-press
// FRAME:PAD:NAME[:HOLD] presses SDL's NAME on it ("a", "dpup", "lefttrigger", "leftx-", "leftx+"; "lefttrigger=12500": so far, of 32767), by its place on an Xbox
// controller; --pad-off FRAME:PAD unplugs it
static struct { SDL_JoystickID id; SDL_Joystick *joy; } test_pad[4];
static struct { long frame; int pad, button, axis, way, hold, by; bool off, held; } test_pp[64];
static const char *test_pad_kind[4];
static int test_pads, test_pps;
static bool test_pad_arg(const char *kind, const char *v) {
  if (!strcmp(kind, "--pad")) {
    if (test_pads >= 4) return false;
    test_pad_kind[test_pads++] = v;
    return true;
  }
  char name[32] = "";
  long f;
  int p, hold = 4;
  if (test_pps >= 64 || sscanf(v, "%ld:%d:%31[^:]:%d", &f, &p, name, &hold) < 2 || p < 0 || p > 3) return false;
  test_pp[test_pps].frame = f, test_pp[test_pps].pad = p, test_pp[test_pps].hold = hold, test_pp[test_pps].axis = -1;
  test_pp[test_pps].off = kind[5] == '-' && kind[6] == 'o';
  if (!test_pp[test_pps].off) {
    char *by = strchr(name, '=');
    if (by) *by = 0, test_pp[test_pps].by = atoi(by + 1);
    size_t n = strlen(name);
    test_pp[test_pps].way = n && name[n - 1] == '-' ? -1 : 1;
    if (n && (name[n - 1] == '-' || name[n - 1] == '+')) name[n - 1] = 0;
    test_pp[test_pps].button = SDL_GetGamepadButtonFromString(name);
    test_pp[test_pps].axis = SDL_GetGamepadAxisFromString(name);
    if (test_pp[test_pps].button < 0 && test_pp[test_pps].axis < 0) return false;
  }
  test_pps++;
  return true;
}
static void test_pads_add(void) {
  for (int i = 0; i < test_pads; i++) {
    const char *k = test_pad_kind[i];
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.naxes = SDL_GAMEPAD_AXIS_COUNT, d.nbuttons = SDL_GAMEPAD_BUTTON_DPAD_RIGHT + 1;
    d.vendor_id = !strcmp(k, "ps") ? 0x054c : !strcmp(k, "switch") ? 0x057e : 0x045e;
    d.product_id = !strcmp(k, "ps") ? 0x0ce6 : !strcmp(k, "switch") ? 0x2009 : 0x02ea;
    d.button_mask = (1u << d.nbuttons) - 1, d.axis_mask = (1u << d.naxes) - 1;
    d.name = "Test controller";
    if (!strcmp(k, "small")) {
      d.naxes = 0, d.axis_mask = 0, d.nbuttons = 6;
      d.button_mask = 1u << SDL_GAMEPAD_BUTTON_SOUTH | 1u << SDL_GAMEPAD_BUTTON_EAST | 0xfu << SDL_GAMEPAD_BUTTON_DPAD_UP;
    }
    test_pad[i].id = SDL_AttachVirtualJoystick(&d);
    test_pad[i].joy = test_pad[i].id ? SDL_OpenJoystick(test_pad[i].id) : NULL;
    if (test_pad[i].id) SDL_OpenGamepad(test_pad[i].id);
    else fprintf(stderr, "test controller: %s\n", SDL_GetError());
  }
}
static void test_pads_run(void) {
  static long stood;                     // pictures of a rewind: the game's frames stand still
  if (was_rewinding) stood++;
  long now = test_frames + stood;
  for (int i = 0; i < test_pps; i++) {
    SDL_Joystick *j = test_pad[test_pp[i].pad].joy;
    if (!j || now < test_pp[i].frame) continue;
    if (test_pp[i].off) {
      SDL_CloseJoystick(j);
      SDL_DetachVirtualJoystick(test_pad[test_pp[i].pad].id);
      test_pad[test_pp[i].pad].joy = NULL;
      continue;
    }
    bool down = now < test_pp[i].frame + test_pp[i].hold;
    if (down == test_pp[i].held) continue;
    test_pp[i].held = down;
    if (test_pp[i].button >= 0) SDL_SetJoystickVirtualButton(j, test_pp[i].button, down);
    else {
      bool trigger = test_pp[i].axis >= SDL_GAMEPAD_AXIS_LEFT_TRIGGER;
      SDL_SetJoystickVirtualAxis(j, test_pp[i].axis, (Sint16)(down ? (test_pp[i].by ? (trigger ? test_pp[i].by * 2 - 32768 : test_pp[i].by) : test_pp[i].way * 32000) : trigger ? -32768 : 0));
    }
  }
  SDL_UpdateJoysticks();
}

// Test runs: --key FRAME:NAME (a key press by SDL's name), --text FRAME:TEXT, --mouse FRAME:X:Y[:l|r|m] (m only moves)
static struct { long frame; char kind; float x, y; char text[40]; } test_ev[64];
static int test_evs;
static bool test_event_arg(const char *kind, const char *v) {
  if (test_evs >= 64 || !strchr(v, ':')) return false;
  test_ev[test_evs].frame = atol(v);
  const char *t = strchr(v, ':') + 1;
  char b = 'l';
  if (!strcmp(kind, "--mouse")) {
    if (sscanf(t, "%f:%f:%c", &test_ev[test_evs].x, &test_ev[test_evs].y, &b) < 2) return false;
    test_ev[test_evs].kind = b;
  } else {
    test_ev[test_evs].kind = kind[2] == 'k' ? 'k' : 't';
    snprintf(test_ev[test_evs].text, sizeof test_ev[0].text, "%s", t);
    if (kind[2] == 'k' && !SDL_GetScancodeFromName(t)) return false;
  }
  test_evs++;
  return true;
}
static void test_fingers_run(void);      // (touch_input.h)
static void test_events(void) {
  test_pads_run();
  test_fingers_run();
  for (int i = 0; i < test_evs; i++) {
    if (!test_ev[i].kind || test_frames < test_ev[i].frame) continue;
    SDL_Event e = {0};
    char k = test_ev[i].kind;
    if (k == 'k') e.type = SDL_EVENT_KEY_DOWN, e.key.scancode = SDL_GetScancodeFromName(test_ev[i].text), e.key.key = SDL_GetKeyFromScancode(e.key.scancode, 0, true);
    else if (k == 't') e.type = SDL_EVENT_TEXT_INPUT, e.text.text = test_ev[i].text;
    else if (k == 'm') e.type = SDL_EVENT_MOUSE_MOTION, e.motion.x = test_ev[i].x, e.motion.y = test_ev[i].y, e.motion.windowID = SDL_GetWindowID(app_win);
    else e.type = SDL_EVENT_MOUSE_BUTTON_DOWN, e.button.button = k == 'r' ? SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT, e.button.x = test_ev[i].x, e.button.y = test_ev[i].y,
         e.button.windowID = SDL_GetWindowID(app_win);
    SDL_PushEvent(&e);
    test_ev[i].kind = 0;
    break;                                             // one a picture, in their order
  }
}
