// What a single screen gets over the game (12-23, the user): the gate floor's map as a card in the lower right (as
// the Thor's lower screen has it), the fast forward card in the top right, and in a battle the two switches in the
// lower right, auto battle and fast forward. After party_cards in app.c.

static bool scene_drawn, cards_drawn;      // this picture: an HD display drew it; with the party cards
static bool auto_battle;                   // FIGHT is chosen each round (assist.h auto_battle_joy); off at launch

static bool second_screen(void) {
#ifdef __ANDROID__
  static Uint64 asked;
  static bool has;
  Uint64 now = SDL_GetTicks();
  if (asked && now - asked < 3000) return has;
  asked = now ? now : 1;
  JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
  jobject act = (jobject)SDL_GetAndroidActivity();
  if (env && act) {
    jclass c = (*env)->GetObjectClass(env, act);
    jmethodID m = c ? (*env)->GetStaticMethodID(env, c, "hasSecondScreen", "()Z") : NULL;
    if (m) has = (*env)->CallStaticBooleanMethod(env, c, m);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    if (c) (*env)->DeleteLocalRef(env, c);
    (*env)->DeleteLocalRef(env, act);
  }
  return has;
#else
  return false;
#endif
}
// on where there is no second screen, until the player says
static bool minimap_on(void) { return settings.minimap < 0 ? !second_screen() : settings.minimap != 0; }

// a gate floor with nothing over it: no battle, scene, message, menu or fade
static bool minimap_shown(void) {
  if (!rom || !rom_is_usa || !minimap_on() || !ram1(0xc969) || ram1(0xc88a) != 1 || ram1(0xc88f) || ram1(W_MODE_FLAGS) || ram1(W_TEXT_FLAGS) ||
      ram1(W_FADE_MODE) || gb.mem[W_LINK_ACTIVE]) return false;
  static uint64_t since, last;              // (a script of a few frames is no scene: cards_shown)
  uint64_t now = gb.frame_count;
  if (now < last || now > last + 20) since = 0;
  last = now;
  if (!ram1(W_SCRIPT_FLAGS)) since = 0;
  else if (!since) since = now;
  if (since && now >= since + 8) return false;
  return !scene_drawn || !diorama_scene || (diorama_scene->battle <= 0 && diorama_scene->crumble <= 0);
}

static float overlay_unit(int h) { return h / 220.0f * 0.66f; }        // the party cards' measure

// Touch controls: the top row beside the gear, the minimap first when it is up, is the party's (party_cards, the
// classic bar). With the map there, or where a small display has too little of it left, the party's is under the row of buttons
static bool minimap_place(int h, SDL_FRect *r) {
  if (!minimap_shown()) return false;
  float u = overlay_unit(h), cw = 100 * u, ch = 91 * u, foot = tl.own ? tl.safe.y + tl.safe.h * 0.5f : tl.pad.y - tl.arm - 1.5f * tl.k, y = tl.row_y;
  float s = fminf(1, (foot - y) / ch), e = 11 * tl.k;
  if (tl.own) *r = (SDL_FRect){settings.touch_left ? tl.top_r - cw * s : tl.top_l, y, cw * s, ch * s};
  else *r = (SDL_FRect){settings.touch_left ? tl.gear.x - 3 * tl.k - cw * s : tl.gear.x + e, y, cw * s, ch * s};
  return true;
}
static SDL_FRect touch_slot(int h) {
  float l = tl.top_l, r = tl.top_r, e = tl.own ? 0 : 11 * tl.k;
  SDL_FRect map;
  bool left = settings.touch_left, there = minimap_place(h, &map);
  if (left) r = there ? map.x - 2 * tl.k : r - e;
  else l = there ? map.x + map.w + 2 * tl.k : l + e;
  if (!there && r - l >= 310 * overlay_unit(h) * 0.6f) return (SDL_FRect){l, tl.row_y, r - l, tl.row_h};
  float x0 = tl.safe.x + 2 * tl.k, x1 = tl.safe.x + tl.safe.w - 2 * tl.k;
  if (left) x1 = r; else x0 = l;
  return (SDL_FRect){x0, tl.row_y + tl.row_h + 2 * tl.k, x1 - x0, tl.row_h};
}

// --- shapes of our own ---

static void shape(SDL_Renderer *ren, const SDL_FPoint *p, int n, SDL_FColor c) {      // a convex shape
  SDL_Vertex v[16];
  int idx[42], k = 0;
  for (int i = 0; i < n; i++) v[i] = (SDL_Vertex){p[i], c, {0, 0}};
  for (int i = 1; i + 1 < n; i++) idx[k++] = 0, idx[k++] = i, idx[k++] = i + 1;
  SDL_RenderGeometry(ren, NULL, v, n, idx, k);
}
static void stroke(SDL_Renderer *ren, float x0, float y0, float x1, float y1, float t, SDL_FColor c) {
  float dx = x1 - x0, dy = y1 - y0, l = sqrtf(dx * dx + dy * dy);
  if (l <= 0) return;
  dx *= t / 2 / l, dy *= t / 2 / l;
  shape(ren, (SDL_FPoint[]){{x0 - dx - dy, y0 - dy + dx}, {x1 + dx - dy, y1 + dy + dx}, {x1 + dx + dy, y1 + dy - dx}, {x0 - dx + dy, y0 - dy - dx}}, 4, c);
}
static void round_ring(SDL_Renderer *ren, SDL_FRect r, float rad, float t, SDL_FColor c) {
  enum { SEG = 6, N = 4 * (SEG + 1) };
  SDL_Vertex v[2 * N];
  int idx[6 * N], k = 0;
  const float corner[4][3] = {{r.x + r.w - rad, r.y + rad, -90}, {r.x + r.w - rad, r.y + r.h - rad, 0}, {r.x + rad, r.y + r.h - rad, 90}, {r.x + rad, r.y + rad, 180}};
  for (int i = 0; i < N; i++) {
    const float *q = corner[i / (SEG + 1)];
    float a = (q[2] + 90.0f * (i % (SEG + 1)) / SEG) * 3.14159265f / 180;
    for (int s = 0; s < 2; s++) v[2 * i + s] = (SDL_Vertex){{q[0] + cosf(a) * (rad - s * t), q[1] + sinf(a) * (rad - s * t)}, c, {0, 0}};
    int b = (i + 1) % N;
    idx[k++] = 2 * i, idx[k++] = 2 * i + 1, idx[k++] = 2 * b, idx[k++] = 2 * i + 1, idx[k++] = 2 * b, idx[k++] = 2 * b + 1;
  }
  SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
  SDL_RenderGeometry(ren, NULL, v, 2 * N, idx, k);
}
static void minimap_draw(SDL_Renderer *ren, int w, int h, const SDL_FRect *game) {
  if (!minimap_shown() || (touch_shown() && menus_up()) || !ensure_font(ren)) return;
  static PanelMap m;
  panel_map(&gb, &m);
  if (!m.on) return;
  // the floor as a picture, a pixel a block
  static SDL_Texture *tex;
  static uint32_t px[32][40];
  if (!tex) {
    tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, 40, 32);
    if (!tex) return;
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
  }
  uint32_t wall = 0xff000000u | TH.ink[0] | (uint32_t)TH.ink[1] << 8 | (uint32_t)TH.ink[2] << 16;
  for (int y = 0; y < 32; y++)
    for (int x = 0; x < 40; x++) {
      char b = m.block[(y / 8) * 4 + x / 10][(y % 8) * 10 + x % 10];
      px[y][x] = b == '#' ? wall : 0;
    }
  SDL_UpdateTexture(tex, NULL, px, sizeof px[0]);
  float u = overlay_unit(h);
  if (!scene_drawn && w - 108 * u < game->x + game->w) u *= 0.75f;      // smaller over the Game Boy's own picture
  float c = 2.25f * u, mw = 40 * c, mh = 32 * c, head = 6 * u, cw = mw + 10 * u, ch = mh + head + 13 * u;
  SDL_FRect r = {w - 8 * u - cw, h - 8 * u - ch, cw, ch};
  // the Game Boy's own picture has the party's rows at its bottom: above them where the two meet
  if (!scene_drawn && r.x < game->x + game->w) r.y = fminf(r.y, game->y + game->h * 15 / 18 - ch);
  if (scene_drawn && SDL_HasRectIntersectionFloat(&r, &strip_shown)) r.y = strip_shown.y - 3 * u - ch;
  SDL_FRect at_touch;
  if (touch_ui && minimap_place(h, &at_touch)) {
    if (!scene_drawn && SDL_HasRectIntersectionFloat(&at_touch, &picture_rect)) return;   // (never over the Game Boy's own picture)
    float to = at_touch.w / r.w;
    u *= to, c *= to, mw *= to, mh *= to, head *= to, cw *= to, ch *= to;
    r = (SDL_FRect){at_touch.x, at_touch.y, cw, ch};
  }
  win_note('m', r);
  dq_window(ren, r, u * 0.9f, 7 * u);
  char t[24];
  snprintf(t, sizeof t, "Gate %d", m.gate);
  ink(font_tex, TH.ink);
  card_text(ren, t, r.x + 6 * u, r.y + 5 * u, head, false);
  snprintf(t, sizeof t, "Floor %d", m.floor);
  ink(font_tex, TH.head);
  card_text(ren, t, r.x + cw - 6 * u, r.y + 5 * u, head, true);
  float ox = r.x + 5 * u, oy = r.y + 8 * u + head;
  SDL_FRect at = {ox, oy, mw, mh};
  SDL_RenderTexture(ren, tex, NULL, &at);
  // where one screen meets the next
  SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
  SDL_SetRenderDrawColor(ren, 222, 132, 0, 110);
  for (int i = 1; i < 4; i++) {
    SDL_FRect v = {roundf(ox + i * 10 * c), oy, fmaxf(1, roundf(u * 0.4f)), mh}, l = {ox, roundf(oy + i * 8 * c), mw, fmaxf(1, roundf(u * 0.4f))};
    SDL_RenderFillRect(ren, &v), SDL_RenderFillRect(ren, &l);
  }
  // the marks, each on a patch of paper so a wall doesn't swallow it; the player last, over the others
  float g = 6.5f * u;
  SDL_FColor paper = TH.paper;
  paper.a = 0.9f;
  for (int i = 0; i < m.marks; i++) {
    float x = ox + (m.mark[i].x + 0.5f) * c, y = oy + (m.mark[i].y + 0.5f) * c;
    x = fminf(fmaxf(x, ox + g / 2), ox + mw - g / 2), y = fminf(fmaxf(y, oy + g / 2), oy + mh - g / 2);
    int k = m.mark[i].kind;
    if (k == 'Y') {                           // the player: an arrowhead the way they face, dark and then red
      static const float dir[4][2] = {{0, 1}, {-1, 0}, {0, -1}, {1, 0}};
      float dx = dir[m.mark[i].way & 3][0], dy = dir[m.mark[i].way & 3][1];
      for (int p = 0; p < 2; p++) {
        float a = p ? 3.4f * u : 5.2f * u, b = p ? 2.4f * u : 3.6f * u, e = p ? 2.9f * u : 4.4f * u;
        shape(ren, (SDL_FPoint[]){{x + dx * a, y + dy * a}, {x - dx * b - dy * e, y - dy * b + dx * e}, {x - dx * b + dy * e, y - dy * b - dx * e}}, 3,
              p ? (SDL_FColor){0.86f, 0.12f, 0.10f, 1} : (SDL_FColor){1, 1, 1, 1});
      }
      continue;
    }
    round_rect(ren, (SDL_FRect){x - g * 0.55f, y - g * 0.55f, g * 1.1f, g * 1.1f}, g * 0.3f, paper);
    ink(font_tex, k == 'X' ? TH.head : TH.ink);
    int code = k == 'X' ? 0xac : k == '*' ? GLYPH_STAR : font_code((char)k);
    glyph(ren, code, x - g / 2, y - g / 2, g);
  }
  SDL_SetTextureColorMod(font_tex, 255, 255, 255);
}

// two arrowheads, s high, `fat` more all round (for the dark line behind)
static void ff_heads(SDL_Renderer *ren, float x, float y, float s, float fat, SDL_FColor c, int n) {
  for (int k = 0; k < n; k++) {
    float x0 = x + k * s * 0.72f - fat, x1 = x + (k + 1) * s * 0.72f + fat * 1.3f;
    shape(ren, (SDL_FPoint[]){{x0, y - fat * 1.6f}, {x1, y + s / 2}, {x0, y + s + fat * 1.6f}}, 3, c);
  }
}
static void ff_shape(SDL_Renderer *ren, float x, float y, float s, float fat, SDL_FColor c) { ff_heads(ren, x, y, s, fat, c, 2); }
// auto battle: a sword with an arrow going round it
static void auto_shape(SDL_Renderer *ren, float x, float y, float s, float fat, SDL_FColor c) {
  float cx = x + s * 0.72f, cy = y + s / 2, rad = s * 0.52f, t = s * 0.13f + 2 * fat;
  for (int half = 0; half < 2; half++) {
    float a0 = half * 3.14159265f - 0.35f, a1 = a0 + 2.1f, px = 0, py = 0;
    for (int i = 0; i <= 10; i++) {
      float a = a0 + (a1 - a0) * i / 10, qx = cx + cosf(a) * rad * 1.25f, qy = cy + sinf(a) * rad;
      if (i) stroke(ren, px, py, qx, qy, t, c);
      px = qx, py = qy;
    }
    float dx = -sinf(a1) * 1.25f, dy = cosf(a1), l = sqrtf(dx * dx + dy * dy), k = s * 0.2f + fat * 1.5f;
    dx /= l, dy /= l;
    shape(ren, (SDL_FPoint[]){{px + dx * k * 1.5f, py + dy * k * 1.5f}, {px - dy * k - dx * fat, py + dx * k - dy * fat}, {px + dy * k - dx * fat, py - dx * k - dy * fat}}, 3, c);
  }
  float b = s * 0.24f;
  stroke(ren, cx - b, cy + b, cx + b * 1.15f, cy - b * 1.15f, s * 0.14f + 2 * fat, c);
  stroke(ren, cx - b * 0.95f, cy + b * 0.05f, cx - b * 0.05f, cy + b * 0.95f, s * 0.12f + 2 * fat, c);
}

// the fast forward card: in the corner, or left of the party cards when they are there. Its speed while it runs, x1
// for a second when the game goes back to its own speed, else no card (12-23, the user)
static void ff_card(SDL_Renderer *ren, int w, int h) {
  int now = ff_halves();
  if (!now && (!ff_off_at || now_ns() - ff_off_at >= 1000000000ull)) return;
  if (!ensure_font(ren)) return;
  float u = overlay_unit(h), m = 8 * u, s = 9 * u;
  char t[8];
  int v = now ? now : 2;
  snprintf(t, sizeof t, v & 1 ? "x%d.5" : "x%d", v / 2);
  float tw = strlen(t) * 9 * u, cw = tw + s * 1.5f + 17 * u, ch = 20 * u;
  SDL_FRect r = {w - m - cw - (cards_drawn ? 105 * u : 0), m, cw, ch};
  if (touch_ui && touch_has(T_FF)) r.x = fminf(fmaxf(tl.ff.x + tl.ff.w / 2 - cw / 2, tl.safe.x + m), tl.safe.x + tl.safe.w - m - cw), r.y = tl.ff.y + tl.ff.h + 1.5f * tl.k;
  win_note('F', r);
  dq_window(ren, r, u * 0.9f, 7 * u);
  SDL_FColor c = {TH.head[0] / 255.0f, TH.head[1] / 255.0f, TH.head[2] / 255.0f, 1};
  ff_heads(ren, r.x + (now ? 7 : 10) * u, r.y + (ch - s) / 2, s, 0, c, now ? 2 : 1);
  ink(font_tex, TH.ink);
  card_text(ren, t, r.x + cw - 7 * u, r.y + (ch - 9 * u) / 2, 9 * u, true);
  SDL_SetTextureColorMod(font_tex, 255, 255, 255);
}

// a battle's two switches: fast forward over auto battle, their buttons' names beside them; an outline while off,
// filled while on. A finger or the mouse on one does the same as its button (battle_switch_at).
static SDL_FRect switch_rect[2];
static int switch_act[2];
static int switches;
static bool in_battle_now(void) { return rom && rom_is_usa && gb.mem[0xc88a] == 2 && !gb.mem[W_LINK_ACTIVE]; }
static void battle_switches(SDL_Renderer *ren, int w, int h, const SDL_FRect *game) {
  switches = 0;
  if (!in_battle_now() || touch_ui) return;   // (touch controls have their own: touch_input.h)
  static const int acts[2] = {ACT_FF, ACT_AUTO};
  float u = overlay_unit(h), m = 8 * u, ph = 17 * u, s = 8 * u, g = 6 * u, wide = 0;
  char name[2][12];
  for (int i = 0; i < 2; i++) {
    snprintf(name[i], sizeof name[i], "%.11s", act_button(acts[i]));
    wide = fmaxf(wide, strlen(name[i]) * g);
  }
  float pw = s * 1.5f + 13 * u + (wide > 0 ? wide + 8 * u : 0), x = w - m - pw, y = h - m - 2 * ph - 4 * u;
  // over the Game Boy's own picture (a narrow window): above its message window
  if (!scene_drawn && x < game->x + game->w) y = fminf(y, game->y + game->h * 12 / 18 - 2 * ph - 6 * u);
  for (int i = 0; i < 2; i++, y += ph + 4 * u) {
    SDL_FRect r = {x, y, pw, ph};
    bool on = i ? auto_battle : ff_battle;
    SDL_FColor dark = {0.05f, 0.05f, 0.08f, on ? 1 : 0.7f}, light = {1, 1, 1, on ? 1 : 0.92f}, sym = on ? dark : light;
    float t = fmaxf(1, u * 0.8f);
    win_note('X', r);
    switch_rect[switches] = r, switch_act[switches++] = acts[i];
    if (on) round_rect(ren, r, 5 * u, (SDL_FColor){0.98f, 0.77f, 0.20f, 1}), round_ring(ren, r, 5 * u, t * 1.5f, dark);
    else round_ring(ren, grow(r, t), 5 * u + t, t * 3.4f, dark), round_ring(ren, r, 5 * u, t * 1.4f, light);
    float sx = r.x + r.w - 6 * u - s * 1.45f, sy = r.y + (ph - s) / 2;
    void (*draw)(SDL_Renderer *, float, float, float, float, SDL_FColor) = i ? auto_shape : ff_shape;
    if (!on) draw(ren, sx, sy, s, t, dark);
    draw(ren, sx, sy, s, 0, sym);
    if (!name[i][0]) continue;
    // the button, a small key of its own
    float nw = strlen(name[i]) * g;
    SDL_FRect k = {r.x + 4 * u, r.y + 3.5f * u, wide + 5 * u, ph - 7 * u};
    round_rect(ren, k, 2.5f * u, on ? dark : (SDL_FColor){0.05f, 0.05f, 0.08f, 0.55f});
    plain_text(ren, name[i], k.x + (k.w - nw) / 2 + g * 0.06f, r.y + (ph - g) / 2 + g * 0.06f, g, (uint8_t[]){255, 255, 255});
  }
}
static void battle_auto_flip(void) {
  if (!in_battle_now()) return;
  auto_battle = !auto_battle;
}
static bool battle_switch_at(float x, float y) {
  SDL_FPoint p = {x, y};
  for (int i = 0; i < switches; i++) {
    if (!SDL_PointInRectFloat(&p, &switch_rect[i])) continue;
    if (switch_act[i] == ACT_AUTO) battle_auto_flip();
    else run_command(CMD_FF_TOGGLE);
    return true;
  }
  return false;
}

static void overlays_draw(SDL_Renderer *ren, int w, int h) {
  minimap_draw(ren, w, h, &game_rect);
  battle_switches(ren, w, h, &game_rect);
  ff_card(ren, w, h);
}
