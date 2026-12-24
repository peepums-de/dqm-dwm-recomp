// The Windows version's update window (update.h): what the Android app's dialogs say and offer (Updater.java), in the
// menus' own look, with keys, controller, mouse and touch as on every menu. After states_page.h in controls_page.h.
#ifdef _WIN32

static struct {
  bool on;
  Uint64 since;               // a press meant for the window before doesn't count (Cancel comes up where Update was)
  int sel, state;             // the state it shows: another one starts on its own first button
  bool said, noted;           // what an update that didn't work has to say; a line in the game told of a new version
} upage;

static bool test_run;                       // (app.c)
static void update_page_input(uint8_t pressed);
static void update_web(void) {
  if (!test_run && !hidden && !update_tests()) SDL_OpenURL(UPDATE_PAGE_URL);
}

static bool update_tests_auto;
// tools/check_update.py (test builds only): what happens goes to a log, and DWM_UPDATE_AUTO=yes|no presses for the player
static void update_test_tick(const UpdateView *v) {
#ifdef DWM_UPDATE_TEST
  static int was = -1;
  static Uint64 since;
  static bool begun;
  static const char *const names[] = {"idle", "checking", "none", "no-answer", "found", "working", "ready", "error"};
  const char *log = getenv("DWM_UPDATE_LOG"), *aut = getenv("DWM_UPDATE_AUTO");
  if (!log) return;
  update_tests_auto = aut != NULL;
  FILE *f = begun && v->state == was ? NULL : fopen(log, "ab");
  bool bad;
  if (f) {
    if (!begun) {
      fprintf(f, "%s start %s\n%s with", DWM_VERSION, update_said(&bad), DWM_VERSION);
      for (int i = 1; i < __argc; i++) fprintf(f, " %s", __argv[i]);
      fprintf(f, "\n");
    }
    fprintf(f, "%s %s %s\n", DWM_VERSION, names[v->state], v->state == UP_FOUND ? v->version : v->text);
    fclose(f);
    since = SDL_GetTicks();
  }
  static bool told;
  if (!told && begun && update_said(&bad)[0]) {
    told = true;
    if ((f = fopen(log, "ab"))) fprintf(f, "%s says %s\n", DWM_VERSION, update_said(&bad)), fclose(f);
  }
  begun = true, was = v->state;
  static Uint64 paused;                          // (time for a second copy to open)
  if (v->state == UP_READY && !paused) paused = SDL_GetTicks();
  if (getenv("DWM_UPDATE_FAULT") && strstr(getenv("DWM_UPDATE_FAULT"), "pause-ready") && v->state == UP_READY && SDL_GetTicks() - paused < 3000) return;
  if (aut && upage.on && !upage.said && v->state == upage.state && (v->state == UP_FOUND || v->state == UP_READY)) update_page_input((upage.sel = strcmp(aut, "yes") != 0, JOY_A));
  // done: nothing more to come (a copy that cleans up has a moment for it)
  const char *end = getenv("DWM_UPDATE_END");
  if (end && v->state != UP_CHECKING && v->state != UP_WORKING && !(v->state == UP_READY && aut) && !(v->state == UP_FOUND && aut) && SDL_GetTicks() - since > strtoull(end, NULL, 10)) quit_asked = true;
#else
  (void)v;
#endif
}

typedef struct { const char *title, *a, *b; char text[1900]; } UpdateSay;
static void update_say(const UpdateView *v, UpdateSay *s) {
  char mb[48], had[48];
  snprintf(mb, sizeof mb, "%.1f MB", v->size / 1048576.0);
  snprintf(had, sizeof had, "%.1f MB", v->got / 1048576.0);
  s->title = "UPDATE", s->a = "OK", s->b = NULL, s->text[0] = 0;
  switch (v->state) {
  case UP_CHECKING: snprintf(s->text, sizeof s->text, "Checking for updates..."); break;
  case UP_NONE: snprintf(s->text, sizeof s->text, "%s", v->text[0] ? v->text : "Up to date (version " DWM_VERSION ")."); break;
  case UP_NO_ANSWER: snprintf(s->text, sizeof s->text, "Couldn't check for updates. Is the PC online?"); break;
  case UP_FOUND:
    s->title = "UPDATE AVAILABLE", s->a = "Update", s->b = "Later";
    snprintf(s->text, sizeof s->text, "Version %s is ready. You have " DWM_VERSION ". Download: %s.\n \n%s%sYour place in the game is saved before anything is replaced.", v->version, mb, v->notes, v->notes[0] ? "\n \n" : "");
    break;
  case UP_WORKING:
    s->a = "Cancel";
    if (v->downloading) snprintf(s->text, sizeof s->text, "Downloading version %s\n%d%%   %s of %s", v->version, v->size ? (int)(v->got * 100 / v->size) : 0, had, mb);
    else snprintf(s->text, sizeof s->text, "%s", v->text);
    break;
  case UP_READY:
    s->title = "INSTALL UPDATE", s->a = "Install", s->b = "Later";
    snprintf(s->text, sizeof s->text, "Version %s is downloaded and ready to install. The game saves your place, closes, and opens again as the new version.", v->version);
    break;
  case UP_ERROR: s->b = "Release page"; snprintf(s->text, sizeof s->text, "%s", v->text); break;
  default: break;
  }
}

static void update_page_open(int state) {
  upage.on = true, upage.sel = 0, upage.state = state, upage.since = SDL_GetTicks();
}
static void update_page_ask(void) {        // SETTINGS, Updates
  UpdateView v;
  update_check(true);
  update_view(&v);
  update_page_open(v.state);
}
static void update_page_close(void) { upage.on = false, update_idle(); }

static void update_page_input(uint8_t pressed) {
  UpdateView v;
  UpdateSay s;
  update_view(&v);
  if (v.state != upage.state || (SDL_GetTicks() - upage.since < 400 && !update_tests_auto)) return;                  // (what is shown isn't this any more: tick opens it anew)
  if (upage.said) {
    if (pressed & (JOY_UP | JOY_DOWN | JOY_LEFT | JOY_RIGHT)) upage.sel ^= 1;
    if ((pressed & JOY_A) && upage.sel == 1) update_web();
    if (pressed & (JOY_A | JOY_B | JOY_START)) upage.said = false, upage.on = false;
    return;
  }
  update_say(&v, &s);
  if ((pressed & (JOY_UP | JOY_DOWN | JOY_LEFT | JOY_RIGHT)) && s.b) upage.sel ^= 1;
  bool yes = (pressed & (JOY_A | JOY_START)) && upage.sel == 0, no = (pressed & (JOY_A | JOY_START)) && upage.sel == 1, back = (pressed & JOY_B) != 0;
  if (!yes && !no && !back) return;
  switch (v.state) {
  case UP_FOUND:
    if (yes) update_go();
    else update_later(), upage.on = false;
    break;
  case UP_WORKING: update_cancel(); break;
  case UP_READY:                                        // (put off: it stays ready until the game is closed)
    if (!yes) upage.on = false;
    else if (update_swap()) quit_asked = true;
    break;
  case UP_ERROR:
    if (no) update_web();
    update_page_close();
    break;
  default: update_page_close(); break;
  }
}

static void update_page_draw(SDL_Renderer *ren, int w, int h) {
  if (!upage.on || !ensure_font(ren)) return;
  enum { COLS = 58 };
  UpdateView v;
  UpdateSay s;
  update_view(&v);
  if (upage.said) {
    bool bad;
    s = (UpdateSay){"UPDATE", "OK", "Release page", ""};
    snprintf(s.text, sizeof s.text, "%s", update_said(&bad));
  } else update_say(&v, &s);
  // the lines first: the window is as high as they need
  int lines = 0;
  char t[sizeof s.text];
  snprintf(t, sizeof t, "%s", s.text);
  for (char *l = strtok(t, "\n"); l; l = strtok(NULL, "\n")) { int n = plain_wrapped(NULL, l, 0, 0, 1, 1, COLS, TH.ink); lines += n ? n : 1; }
  bool bar = v.state == UP_WORKING && v.downloading && !upage.said;
  float high = 10.2f + lines * 1.5f + (bar ? 2.6f : 0), g = fminf(h * 0.94f / high, fminf(h / 38.0f, w * 0.96f / (COLS + 4)));
  SDL_FRect r = {(w - (COLS + 4) * g) / 2, (h - high * g) / 2, (COLS + 4) * g, high * g};
  hit_clear();
  SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
  dq_window(ren, r, g / 8, g * 0.8f);
  float x = r.x + 2 * g, y = r.y + 1.8f * g;
  ink(font_tex, TH.head);
  card_text(ren, s.title, x, y, g, false);
  y += 2.6f * g;
  snprintf(t, sizeof t, "%s", s.text);
  for (char *l = strtok(t, "\n"); l; l = strtok(NULL, "\n")) {
    int n = plain_wrapped(ren, l, x, y, g, g * 1.5f, COLS, TH.ink);
    y += (n ? n : 1) * 1.5f * g;
  }
  if (bar) {
    SDL_FRect b = {x, y + 0.6f * g, r.w - 4 * g, 1.2f * g};
    round_ring(ren, b, g * 0.5f, g * 0.15f, (SDL_FColor){TH.ink[0] / 255.0f, TH.ink[1] / 255.0f, TH.ink[2] / 255.0f, 1});
    b.w *= v.size ? (float)v.got / (float)v.size : 0;
    if (b.w > g) round_rect(ren, b, g * 0.5f, TH.lit);
    y += 2.6f * g;
  }
  y = r.y + r.h - 4 * g;
  for (int i = 0; i < (s.b ? 2 : 1); i++) {
    SDL_FRect a = {x - g + i * 20 * g, y, 18 * g, 2.6f * g};
    hit_add(a, i, 0);
    if (i == upage.sel) round_rect(ren, a, g * 0.4f, TH.lit);
    ink(font_tex, TH.ink);
    card_text(ren, i ? s.b : s.a, a.x + g, a.y + 0.8f * g, g, false);
  }
  SDL_SetTextureColorMod(font_tex, 255, 255, 255);
}

// Each picture. A new version is offered on the start screen, where nothing is interrupted; in the game a line says it once.
static void update_tick(void) {
  static bool started, offered;
  UpdateView v;
  if (!started) {
    bool bad;
    const char *t = update_said(&bad);
    started = true;
    if (bad && t[0]) upage.said = true;
    // (a test run or a hidden one never asks GitHub)
    if (update_tests() || (!test_run && !hidden)) update_check(false);
  }
  {
    static bool told;
    bool bad;
    const char *t = (update_works(), update_said(&bad));
    if (t[0] && !bad && !told) told = true, note(t, NULL);
  }
  update_view(&v);
  update_test_tick(&v);
  bool calm = start.on && (start.phase == START_TITLE || start.phase == START_MAIN) && !spage.on && !cpage.on && !xpage.on && !lpage.on;
  if (upage.said && !upage.on && calm) update_page_open(v.state);
  if (upage.said && !upage.on && !start.on) {           // (straight into the game: a line)
    upage.said = false;
    note("The update didn't work.", "The version before is back.");
  }
  if (upage.said) { upage.state = v.state; return; }
  if (upage.on) {
    if (v.state == UP_IDLE) upage.on = false;           // (cancelled)
    else if (v.state != upage.state) update_page_open(v.state);
    offered |= v.state == UP_FOUND;
    return;
  }
  if (v.state == UP_FOUND && !offered) {
    static char line[64];
    if (calm) offered = true, update_page_open(v.state);
    else if (!start.on && !upage.noted) {
      upage.noted = true;
      snprintf(line, sizeof line, "Version %s is out", v.version);
      note(line, "Settings, Updates has it");
    }
  }
}
#endif
