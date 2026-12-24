// A PC's window, full screen and sound (12-23: the PC version opens by a double click, no command line). The PC's own
// pages (first run, sign-in) are in desktop_pages.h.
#ifdef DESKTOP
static SDL_AudioStream *app_audio;
static bool quit_asked;

static const struct { int w, h; } win_sizes[4] = {{800, 720}, {1280, 720}, {1600, 900}, {1920, 1080}};
static const float volumes[4] = {0, 0.25f, 0.5f, 1};

static bool full_screen(void) { return settings.full_screen; }
static void full_screen_set(bool on) {
  settings.full_screen = on;
  if (app_win && !(SDL_GetWindowFlags(app_win) & SDL_WINDOW_HIDDEN)) SDL_SetWindowFullscreen(app_win, on);   // (a test's window stays unseen)
}
static void volume_set(void) {
  if (app_audio) SDL_SetAudioStreamGain(app_audio, volumes[settings.volume]);
}
// the window as it is now, for the next launch
static void window_keep(void) {
  if (!app_win || (SDL_GetWindowFlags(app_win) & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED))) return;
  SDL_GetWindowSize(app_win, &settings.win_w, &settings.win_h);
  SDL_GetWindowPosition(app_win, &settings.win_x, &settings.win_y);
}
static bool window_fits(int w, int h) {
  SDL_Rect b;
  SDL_DisplayID d = app_win ? SDL_GetDisplayForWindow(app_win) : SDL_GetPrimaryDisplay();
  return !SDL_GetDisplayUsableBounds(d, &b) || (w <= b.w && h <= b.h);
}
static int window_index(void) {
  int w = settings.win_w, h = settings.win_h;
  if (app_win && !full_screen()) SDL_GetWindowSize(app_win, &w, &h);
  for (int i = 0; i < 4; i++)
    if (win_sizes[i].w == w && win_sizes[i].h == h) return i;
  return -1;
}
static void window_set(int i, int step) {
  for (int k = 0; k < 4 && !window_fits(win_sizes[i].w, win_sizes[i].h); k++) i = (i + (step < 0 ? 3 : 1)) % 4;
  settings.win_w = win_sizes[i].w, settings.win_h = win_sizes[i].h;
  if (!app_win) return;
  SDL_SetWindowSize(app_win, settings.win_w, settings.win_h);
  if (!full_screen()) SDL_SetWindowPosition(app_win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
}
// the first window: the largest of the sizes that leaves some of the desktop to see
static void window_first(void) {
  SDL_Rect b;
  if (settings.win_w >= 320 && settings.win_h >= 288) return;
  settings.win_w = win_sizes[1].w, settings.win_h = win_sizes[1].h;
  if (!SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &b)) return;
  for (int i = 1; i < 4; i++)
    if (win_sizes[i].w <= b.w * 0.85f && win_sizes[i].h <= b.h * 0.85f) settings.win_w = win_sizes[i].w, settings.win_h = win_sizes[i].h;
  if (settings.win_w > b.w || settings.win_h > b.h) settings.win_w = b.w * 3 / 4, settings.win_h = b.h * 3 / 4;
}
// where it was, if its title bar would still be on a screen
static void window_place(void) {
  int n = 0;
  if (settings.win_x == WIN_NOWHERE) return;
  SDL_DisplayID *ids = SDL_GetDisplays(&n);
  for (int i = 0; ids && i < n; i++) {
    SDL_Rect b;
    SDL_Point at = {settings.win_x + settings.win_w / 2, settings.win_y + 8};
    if (SDL_GetDisplayUsableBounds(ids[i], &b) && SDL_PointInRect(&at, &b)) { SDL_SetWindowPosition(app_win, settings.win_x, settings.win_y); break; }
  }
  SDL_free(ids);
}

static void full_screen_toggle(void) {
  if (!full_screen()) window_keep();
  full_screen_set(!full_screen());
  save_settings();
}
#endif
