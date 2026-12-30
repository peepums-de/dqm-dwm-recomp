// Touch controls (12-27, a player's request; the layout and the rules are a designer's spec): a cross at the lower
// left, A and B at the lower right, a few small buttons along the top. This half: the settings, whether they show,
// and where everything is; what else is on the display asks here for its place while they show (touch_ui). What a
// finger does and how they are drawn is in touch_input.h. All sizes are millimetres of the real screen (tl.mm), so
// a thumb finds the same button on a phone and on a tablet.

enum { TOUCH_AUTO, TOUCH_ON, TOUCH_OFF };
#ifdef __ANDROID__
static bool touch_there = true;
#else
static bool touch_there;                      // a PC has none; tests: --touch PIXELS_A_MM[:LEFT,TOP,RIGHT,BOTTOM] (the cutouts)
#endif
static float touch_test_mm;
static int touch_test_cut[4];

// Auto goes by what was used last: a finger brings them, a controller's button or a key sends them away. Before
// either they show where there is no controller
enum { USED_NONE, USED_TOUCH, USED_PAD, USED_KEY };
static int used_last;
static void used_pad(void) { used_last = USED_PAD; }
static int pads_count;                        // controllers there now (touch_frame)
static bool touch_mode(void) { return touch_there && settings.touch != TOUCH_OFF; }
static bool touch_shown(void) {
  if (!touch_mode()) return false;
  if (settings.touch == TOUCH_ON) return true;
  return used_last == USED_TOUCH || (used_last != USED_KEY && pads_count == 0);
}

static bool touch_ui;                         // this picture is the game with the controls over it: windows make room

// where everything is, for the display's size now
static struct {
  int w, h;
  float mm, k;                                // pixels a millimetre; the same times the size setting
  SDL_FRect safe;                             // clear of the camera's hole
  SDL_FPoint pad, a, b;                       // the middles
  float arm, half, rad, rad_b;                // the cross: its arms' reach and half their width; A's and B's radius
  float kp;                                   // the cross's own pixels a millimetre
  SDL_FRect box[7];                           // T_PAD .. T_EXTRA (below), and each one's own size
  float size[7];
  bool own, held;                             // the player's own layout; the editor is up: nothing moves by itself
  float pad_touch, ab_touch;
  SDL_FRect menu, ff, fight, gear, extra, back;   // extra: SORT or MAP, over A
  float l, r;                                 // between the thumbs: where windows go
  float fit_l, fit_r;                         // the same for pages that begin at the top (the field menu's)
  float top_l, top_r;                         // the top row, from the edge (or the gear's place) to MENU
  float talk_l, talk_r;                       // the same to fast forward: MENU and the gear are away while people talk
  float row_y, row_h;
} tl;

#ifdef __ANDROID__
static int activity_int(const char *name, int arg) {
  int v = 0;
  JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
  jobject act = (jobject)SDL_GetAndroidActivity();
  if (env && act) {
    jclass c = (*env)->GetObjectClass(env, act);
    jmethodID m = c ? (*env)->GetStaticMethodID(env, c, name, "(I)I") : NULL;
    if (m) v = (*env)->CallStaticIntMethod(env, c, m, (jint)arg);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (c) (*env)->DeleteLocalRef(env, c);
    (*env)->DeleteLocalRef(env, act);
  }
  return v;
}
#endif
static bool cut_stale = true;                 // the display was turned or resized
static void touch_cutouts(int cut[4]) {
#ifdef __ANDROID__
  static int seen[4];
  static Uint64 asked;
  Uint64 now = SDL_GetTicks();
  if (cut_stale || now - asked > 2000) {
    for (int i = 0; i < 4; i++) seen[i] = activity_int("cutout", i);
    asked = now, cut_stale = false;
  }
  memcpy(cut, seen, sizeof seen);
#else
  memcpy(cut, touch_test_cut, sizeof touch_test_cut);
#endif
}

static SDL_FRect touch_flip(SDL_FRect r) {     // left-handed: everything mirrored
  if (settings.touch_left) r.x = 2 * tl.safe.x + tl.safe.w - r.x - r.w;
  return r;
}
// The layout editor's (touch_edit.h) seven things, each where the player put it: millimetres from a corner of the safe
// area to its middle, right-handed always (left-handed is mirrored when drawn), and its own size on top of the size setting
enum { T_PAD, T_A, T_B, T_FF, T_MENU, T_GEAR, T_EXTRA, T_N };          // T_MENU: AUTO's place too, in a battle
typedef struct { int corner; float x, y, size; int shown; } TouchPlace;       // corner: 1 right, 2 bottom
static struct { int own; TouchPlace at[T_N]; } touch_own;
static const char *const touch_key[T_N] = {"touch_cross", "touch_a", "touch_b", "touch_ff", "touch_menu", "touch_gear", "touch_sort"};
static bool touch_misfit;                     // the player's layout has no room on this display: the usual one is shown

static bool touch_line(const char *key, const char *v) {
  if (!strcmp(key, "touch_layout")) { touch_own.own = atoi(v) != 0; return true; }
  for (int i = 0; i < T_N; i++) {
    TouchPlace p;
    if (strcmp(key, touch_key[i])) continue;
    if (sscanf(v, "%d,%f,%f,%f,%d", &p.corner, &p.x, &p.y, &p.size, &p.shown) == 5 && p.corner >= 0 && p.corner < 4 && p.x >= 0 && p.x < 500 &&
        p.y >= 0 && p.y < 500 && p.size >= 0.5f && p.size <= 2) touch_own.at[i] = p;
    return true;
  }
  return false;
}
static int touch_write(char *o, size_t room) {
  int n = snprintf(o, room, "touch_layout=%d\n", touch_own.own);
  for (int i = 0; i < T_N && touch_own.own; i++) {
    const TouchPlace *p = &touch_own.at[i];
    n += snprintf(o + n, room - (size_t)n, "%s=%d,%.1f,%.1f,%.1f,%d\n", touch_key[i], p->corner, p->x, p->y, p->size, p->shown);
  }
  return n;
}

static bool touch_can_hide(int i) { return i == T_FF || i == T_EXTRA; }
static bool touch_has(int i) { return !touch_own.own || touch_own.at[i].shown || !touch_can_hide(i); }
static bool touch_meet(SDL_FRect a, SDL_FRect b, float gap) {
  return a.x < b.x + b.w + gap && b.x < a.x + a.w + gap && a.y < b.y + b.h + gap && b.y < a.y + a.h + gap;
}
// (A and B are round: they may stand closer corner to corner)
static bool touch_clash(int i, int j, SDL_FRect a, SDL_FRect b, float gap) {
  if ((i != T_A && i != T_B) || (j != T_A && j != T_B)) return touch_meet(a, b, gap);
  float dx = a.x + a.w / 2 - b.x - b.w / 2, dy = a.y + a.h / 2 - b.y - b.h / 2, d = (a.w + b.w) / 2 + gap;
  return dx * dx + dy * dy < d * d;
}
// half the size of thing i with its own size z
static SDL_FPoint touch_half(int i, float z) {
  static const float w[T_N] = {30, 13, 13, 12, 15, 8, 13}, h[T_N] = {30, 13, 13, 7.5f, 7.5f, 8, 6}, least[T_N] = {21, 9, 9, 6, 6, 6, 6};
  float k = tl.k * fmaxf(z, fminf(1, least[i] * tl.mm / (h[i] * tl.k)));
  return (SDL_FPoint){w[i] * k / 2, h[i] * k / 2};
}
static SDL_FRect touch_keep_in(SDL_FRect r) {
  float m = 2 * fminf(tl.mm, tl.k);
  r.x = fminf(fmaxf(r.x, tl.safe.x + m), tl.safe.x + tl.safe.w - m - r.w);
  r.y = fminf(fmaxf(r.y, tl.safe.y + m), tl.safe.y + tl.safe.h - m - r.h);
  return r;
}
// the widest stretch of [x0, x1] none of the things in `mask` stands in between y0 and y1
static void touch_free(float y0, float y1, float x0, float x1, int mask, float *l, float *r) {
  float at = x0, gap = 2 * tl.k;
  *l = *r = x0;
  for (;;) {
    float end = x1, next = x1;
    for (int i = 0; i < T_N; i++) {
      SDL_FRect q = tl.box[i];
      if (!(mask >> i & 1) || !touch_has(i) || q.y >= y1 || q.y + q.h <= y0) continue;
      if (q.x - gap <= at && q.x + q.w + gap > at) { at = q.x + q.w + gap, end = -1; break; }     // stands here: past it
      if (q.x - gap > at && q.x - gap < end) end = q.x - gap, next = q.x + q.w + gap;
    }
    if (at >= x1) return;
    if (end < 0) continue;
    if (end - at > *r - *l) *l = at, *r = end;
    if (end >= x1) return;
    at = next;
  }
}

static void touch_layout(int w, int h) {
  int cut[4];
  touch_cutouts(cut);
  tl.w = w, tl.h = h;
  tl.safe = (SDL_FRect){(float)cut[0], (float)cut[1], (float)(w - cut[0] - cut[2]), (float)(h - cut[1] - cut[3])};
  float mm = touch_test_mm > 0 ? touch_test_mm : app_win ? SDL_GetWindowDisplayScale(app_win) * 160 / 25.4f : 0;
  if (mm <= 0 || h / mm < 40 || h / mm > 250) mm = h / 62.0f;     // (no screen is that small or big: a wrong density)
  static const float sizes[3] = {0.85f, 1, 1.2f};
  float k = mm * sizes[settings.touch_size], sw = tl.safe.w, sh = tl.safe.h;
  k = fminf(k, fminf(0.46f * sh / 30, 0.20f * sh / 13));
  k = fminf(k, 0.92f * sw / 86);
  tl.mm = mm, tl.k = k;
  float x0 = tl.safe.x, y0 = tl.safe.y, x1 = x0 + sw, y1 = y0 + sh, e = 4 * fminf(mm, k);
  tl.row_y = y0 + e, tl.row_h = 7.5f * k;
  // the usual places. Fast forward in the corner: MENU, or AUTO in a battle, comes and goes beside it and it stays where it is
  const SDL_FPoint usual[T_N] = {{x0 + 23 * k, y1 - 23 * k}, {x1 - 13 * k, y1 - 27 * k}, {x1 - 29 * k, y1 - 15 * k}, {x1 - e - 6 * k, tl.row_y + 3.75f * k},
                                 {x1 - e - 22.5f * k, tl.row_y + 3.75f * k}, {x0 + e + 4 * k, tl.row_y + 4 * k}, {x1 - e - 6.5f * k, y1 - 40.5f * k}};
  for (int i = 0; i < T_N; i++) tl.size[i] = 1, tl.box[i] = (SDL_FRect){usual[i].x - touch_half(i, 1).x, usual[i].y - touch_half(i, 1).y, 2 * touch_half(i, 1).x, 2 * touch_half(i, 1).y};
  if (settings.diorama == DISPLAY_ORIGINAL && game_rect.h > 0) {
    // the Game Boy's picture has the party's numbers in its last two rows: B stands under them, or over them (12-27)
    SDL_FRect rows = {game_rect.x, game_rect.y + game_rect.h * 128 / 144, game_rect.w, game_rect.h * 16 / 144};
    // (the cross too, where it isn't only the tip of an arm)
    for (int i = T_PAD; i <= T_B; i++) {
      SDL_FRect *b = &tl.box[i];
      if (!touch_meet(rows, *b, 0) || (i == T_PAD && b->x + b->w - rows.x < b->w * 0.3f)) continue;
      float under = rows.y + rows.h + 0.8f * k, over = rows.y - 0.8f * k - b->h;
      b->y = under + b->h <= y1 - 0.8f * k ? under : over;
    }
  }
  tl.own = touch_own.own;
  if (tl.own) {
    SDL_FRect was[T_N];
    memcpy(was, tl.box, sizeof was);
    for (int i = 0; i < T_N; i++) {
      const TouchPlace *p = &touch_own.at[i];
      SDL_FPoint half = touch_half(i, p->size);
      tl.size[i] = p->size;
      tl.box[i] = touch_keep_in((SDL_FRect){(p->corner & 1 ? x1 - p->x * mm : x0 + p->x * mm) - half.x, (p->corner & 2 ? y1 - p->y * mm : y0 + p->y * mm) - half.y, 2 * half.x, 2 * half.y});
    }
    // another display or size: what stands on something else now is moved off it, the smaller of the two
    float gap = 1.9f * fminf(mm, k);
    bool met = !tl.held;
    for (int pass = 0; pass < 12 && met; pass++) {
      met = false;
      for (int i = 0; i < T_N; i++)
        for (int j = i + 1; j < T_N; j++) {
          SDL_FRect *a = &tl.box[i], *b = &tl.box[j];
          if (!touch_has(i) || !touch_has(j) || !touch_clash(i, j, *a, *b, gap)) continue;
          met = true;
          if (a->w * a->h < b->w * b->h) { SDL_FRect *t = a; a = b, b = t; }
          float dx = b->x + b->w / 2 - a->x - a->w / 2, dy = b->y + b->h / 2 - a->y - a->h / 2;
          float mx = (a->w + b->w) / 2 + gap * 1.05f - fabsf(dx), my = (a->h + b->h) / 2 + gap * 1.05f - fabsf(dy);
          SDL_FRect q = *b, v = *b;
          q.x += dx < 0 ? -mx : mx, v.y += dy < 0 ? -my : my;
          q = touch_keep_in(q), v = touch_keep_in(v);
          bool xs = !touch_meet(*a, q, gap), ys = !touch_meet(*a, v, gap);
          *b = xs && (!ys || mx <= my) ? q : v;
        }
    }
    if (met) {                                // no room for it here: the usual layout (the player's is kept in the file)
      memcpy(tl.box, was, sizeof was);
      for (int i = 0; i < T_N; i++) tl.size[i] = 1;
      tl.own = false;
    }
    touch_misfit = met;
  } else touch_misfit = false;

  // where the game's windows go: between what is at the bottom, and beside what is at the top
  tl.l = x0 + 38 * k + 2 * k, tl.r = x1 - 37.5f * k;
  tl.top_l = x0 + e, tl.top_r = tl.box[T_MENU].x - 3 * k, tl.talk_l = tl.top_l, tl.talk_r = tl.box[T_FF].x - 3 * k;
  tl.fit_l = tl.l, tl.fit_r = tl.r;
  if (tl.own) {
    float l, r, low = y0 + sh * 0.55f, deep = tl.row_y + fmaxf(tl.row_h, sh * 0.14f);
    touch_free(low, y1, x0 + e, x1 - e, (1 << T_N) - 1, &tl.l, &tl.r);
    touch_free(y0, deep, x0 + e, x1 - e, (1 << T_N) - 1, &tl.top_l, &tl.top_r);
    touch_free(y0, y0 + sh * 0.32f, x0 + e, x1 - e, 1 << T_PAD | 1 << T_A | 1 << T_B | 1 << T_FF, &tl.talk_l, &tl.talk_r);
    if (tl.talk_r - tl.talk_l < 60 * k) tl.talk_l = x0 + e, tl.talk_r = x1 - e;     // (nowhere: over the buttons, whole)
    // the field menu's pages reach from the top far down
    touch_free(y0, y0 + sh * 0.6f, x0 + e, x1 - e, (1 << T_N) - 1 - (1 << T_MENU) - (1 << T_EXTRA), &l, &r);
    if (r - l < 45 * k) l = tl.l, r = tl.r;
    if (r - l < 45 * k) l = x0 + sw / 2 - 30 * k, r = x0 + sw / 2 + 30 * k;
    tl.fit_l = l, tl.fit_r = r;
    if (tl.r - tl.l < 16 * k) tl.l = x0 + sw / 2 - 25 * k, tl.r = x0 + sw / 2 + 25 * k;
  }
  if (settings.touch_left) {
    float m = 2 * x0 + sw, t;
    for (int i = 0; i < T_N; i++) tl.box[i] = touch_flip(tl.box[i]);
    t = tl.l, tl.l = m - tl.r, tl.r = m - t;
    t = tl.fit_l, tl.fit_l = m - tl.fit_r, tl.fit_r = m - t;
    t = tl.top_l, tl.top_l = m - tl.top_r, tl.top_r = m - t;
    t = tl.talk_l, tl.talk_l = m - tl.talk_r, tl.talk_r = m - t;
  }
#define MID(i) (SDL_FPoint){tl.box[i].x + tl.box[i].w / 2, tl.box[i].y + tl.box[i].h / 2}
  tl.pad = MID(T_PAD), tl.a = MID(T_A), tl.b = MID(T_B);
#undef MID
  tl.kp = tl.box[T_PAD].w / 30, tl.arm = 15 * tl.kp, tl.half = 5 * tl.kp, tl.pad_touch = 24 * tl.kp;
  tl.rad = tl.box[T_A].w / 2, tl.rad_b = tl.box[T_B].w / 2, tl.ab_touch = 10 * k;
  tl.menu = tl.box[T_MENU], tl.ff = tl.box[T_FF], tl.gear = tl.box[T_GEAR], tl.extra = tl.box[T_EXTRA];
  tl.fight = tl.menu, tl.fight.w *= 0.8f;     // (12 mm, at fast forward's side of MENU's place)
  if (tl.ff.x > tl.menu.x) tl.fight.x += tl.menu.w - tl.fight.w;
  tl.back = touch_flip((SDL_FRect){x0 + e, tl.row_y, 15 * k, 8 * k});
}

// a whole game screen's place (FB_W wide) brought between the thumbs, smaller down to `least` of its size
static SDL_FRect touch_fit(SDL_FRect r, float least) {
  float room = tl.fit_r - tl.fit_l, s = fminf(1, fmaxf(least, room / r.w)), cy = r.y + r.h / 2;
  r.w *= s, r.h *= s;
  r.y = cy - r.h / 2;
  if (r.w >= room) r.x = tl.fit_l + (room - r.w) / 2;
  else r.x = fminf(fmaxf(r.x, tl.fit_l), tl.fit_r - r.w);
  return r;
}
