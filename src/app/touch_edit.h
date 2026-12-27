// The touch controls' layout editor (SETTINGS, Touch controls, Edit layout; the player's own request, a designer's spec):
// the game held still behind a dark veil, every button there at once. A finger drags one to where it should be; - and +
// change the picked one's size; two can be hidden. The changes are the layout itself (touch_own), a copy brings it back.
// Included by touch_input.h.

enum { BAR_LESS, BAR_MORE, BAR_HIDE, BAR_RESET, BAR_CANCEL, BAR_DONE, BAR_YES, BAR_NO, BAR_N };
static struct {
  bool on, ask, usual, changed, moved, dragging, bad, no_room;
  int sel, bar, bar_down;                     // the picked one or -1; the bar's place (edit_bar); its button under the finger or -1
  SDL_FingerID finger;
  bool down;
  float x, y, dx, dy, gx, gy;                 // the finger, how far it took hold from the middle; gold guide lines or -1
  TouchPlace safe;                            // where it was before this drag
  SDL_FRect at, btn[BAR_N];
  uint8_t was[sizeof touch_own];
} edit;
static bool edit_up(void) { return edit.on; }

// where a thing is now (tl.box), as it is kept: from the nearest corner, right-handed
static void edit_keep(int i, SDL_FRect r) {
  TouchPlace *p = &touch_own.at[i];
  r = touch_flip(r);
  float x = r.x + r.w / 2 - tl.safe.x, y = r.y + r.h / 2 - tl.safe.y;
  p->corner = (x > tl.safe.w / 2) | (y > tl.safe.h / 2) << 1;
  p->x = (p->corner & 1 ? tl.safe.w - x : x) / tl.mm, p->y = (p->corner & 2 ? tl.safe.h - y : y) / tl.mm;
}
static void edit_all(void) {
  for (int i = 0; i < T_N; i++) {
    touch_own.at[i].size = tl.size[i];
    touch_own.at[i].shown = touch_has(i);
    edit_keep(i, tl.box[i]);
  }
  touch_own.own = 1;
}
static void edit_open(void) {
  memset(&edit, 0, sizeof edit);
  memcpy(edit.was, &touch_own, sizeof touch_own);
  edit.on = true, edit.sel = edit.bar_down = -1, edit.gx = edit.gy = -1;
  touch_layout(tl.w, tl.h);
  edit_all();                                 // (as it is on this display)
  tl.held = true;
}
static void edit_close(bool keep) {
  if (!keep || !edit.changed) memcpy(&touch_own, edit.was, sizeof touch_own);
  else {
    if (edit.usual) touch_own.own = 0;        // (the usual layout goes on following the size setting)
    save_settings();
  }
  edit.on = false, tl.held = false;
}
static void edit_leave(void) { if (edit.changed) edit.ask = true; else edit_close(false); }

static bool edit_fits(int i, SDL_FRect r) {
  float gap = 1.9f * fminf(tl.mm, tl.k);
  for (int j = 0; j < T_N; j++) if (j != i && touch_has(j) && touch_clash(i, j, r, tl.box[j], gap)) return false;
  SDL_FRect in = touch_keep_in(r);
  return fabsf(in.x - r.x) < 1 && fabsf(in.y - r.y) < 1;
}
static void edit_size(int d) {
  if (edit.sel < 0) return;
  TouchPlace *p = &touch_own.at[edit.sel];
  bool big = edit.sel <= T_B;
  float z = roundf(p->size * 10 + d) / 10;
  if (z < (big ? 0.7f : 0.8f) - 0.01f || z > (big ? 1.5f : 1.3f) + 0.01f) return;
  SDL_FPoint half = touch_half(edit.sel, z);
  SDL_FRect q = tl.box[edit.sel], r = {q.x + q.w / 2 - half.x, q.y + q.h / 2 - half.y, 2 * half.x, 2 * half.y};
  r = touch_keep_in(r);                       // (at the edge it grows inwards)
  if (d > 0 && !edit_fits(edit.sel, r)) { edit.no_room = true; return; }
  p->size = z, edit_keep(edit.sel, r), edit.changed = true, edit.usual = edit.no_room = false;
}
static void edit_press(int b) {
  edit.no_room = false;
  switch (b) {
  case BAR_LESS: edit_size(-1); break;
  case BAR_MORE: edit_size(1); break;
  case BAR_HIDE:
    if (edit.sel >= 0 && touch_can_hide(edit.sel)) {
      TouchPlace *p = &touch_own.at[edit.sel];
      if (!p->shown && !edit_fits(edit.sel, tl.box[edit.sel])) { edit.no_room = true; break; }
      p->shown = !p->shown, edit.changed = true, edit.usual = false;
    }
    break;
  case BAR_RESET:
    touch_own.own = 0;
    touch_layout(tl.w, tl.h);
    edit_all();
    edit.changed = edit.usual = true, edit.sel = -1;
    break;
  case BAR_CANCEL: edit_leave(); break;
  case BAR_DONE: case BAR_YES: edit_close(true); break;
  case BAR_NO: edit_close(false); break;
  default: break;
  }
}

static int edit_button_at(float x, float y) {
  for (int b = 0; b < BAR_N; b++) if (edit.btn[b].w > 0 && x >= edit.btn[b].x && y >= edit.btn[b].y && x < edit.btn[b].x + edit.btn[b].w && y < edit.btn[b].y + edit.btn[b].h) return b;
  return -1;
}
static void edit_down(SDL_FingerID id, float x, float y) {
  if (edit.down) return;                      // one finger at a time
  edit.down = true, edit.finger = id, edit.x = x, edit.y = y, edit.dragging = false;
  edit.bar_down = edit_button_at(x, y);
  if (edit.bar_down >= 0 || edit.ask || (x >= edit.at.x && y >= edit.at.y && x < edit.at.x + edit.at.w && y < edit.at.y + edit.at.h)) {
    if (edit.bar_down < 0) edit.bar_down = BAR_N;       // (the bar itself)
    return;
  }
  // the nearest thing within 3 mm of the finger
  int best = -1;
  float near = 3 * tl.mm;
  for (int i = 0; i < T_N; i++) {
    SDL_FRect r = tl.box[i];
    float dx = fmaxf(fmaxf(r.x - x, x - r.x - r.w), 0), dy = fmaxf(fmaxf(r.y - y, y - r.y - r.h), 0), d = fmaxf(dx, dy);
    if (d < near || (d == near && best < 0)) near = d, best = i;
  }
  if (best != edit.sel) touch_buzz(8);
  edit.sel = best, edit.no_room = false;
  if (best < 0) return;
  edit.dx = tl.box[best].x + tl.box[best].w / 2 - x, edit.dy = tl.box[best].y + tl.box[best].h / 2 - y;
  edit.safe = touch_own.at[best];
}
static float edit_snap(float v, bool across, int i, float half, float *guide) {
  float mm = tl.mm, best = 1.5f * mm, o = across ? tl.safe.x : tl.safe.y, size = across ? tl.safe.w : tl.safe.h, m = 4 * fminf(mm, tl.k), to = v;
  *guide = -1;
  for (int j = 0; j < T_N; j++) {
    if (j == i || !touch_has(j)) continue;
    float c = across ? tl.box[j].x + tl.box[j].w / 2 : tl.box[j].y + tl.box[j].h / 2;
    if (fabsf(c - v) < best) best = fabsf(c - v), to = c, *guide = c;
  }
  for (int e = 0; e < 2; e++) {
    float c = e ? o + size - m - half : o + m + half;
    if (fabsf(c - v) < best) best = fabsf(c - v), to = c, *guide = -1;
  }
  return best < 1.5f * mm ? to : o + roundf((v - o) / mm) * mm;
}
static void edit_move(SDL_FingerID id, float x, float y) {
  if (!edit.down || id != edit.finger || edit.bar_down >= 0 || edit.sel < 0) return;
  if (!edit.dragging && apart(x, y, (SDL_FPoint){edit.x, edit.y}) < 1.5f * tl.mm) return;
  edit.dragging = edit.moved = true, edit.x = x, edit.y = y;
  SDL_FRect r = tl.box[edit.sel];
  r.x = edit_snap(x + edit.dx, true, edit.sel, r.w / 2, &edit.gx) - r.w / 2, r.y = edit_snap(y + edit.dy, false, edit.sel, r.h / 2, &edit.gy) - r.h / 2;
  r = touch_keep_in(r);
  if (fabsf(r.x + r.w / 2 - edit.gx) > 1) edit.gx = -1;
  if (fabsf(r.y + r.h / 2 - edit.gy) > 1) edit.gy = -1;
  edit_keep(edit.sel, r);
  tl.box[edit.sel] = r;
  edit.bad = touch_has(edit.sel) && !edit_fits(edit.sel, r);
}
static void edit_lift(SDL_FingerID id, float x, float y, bool cancel) {
  if (!edit.down || id != edit.finger) return;
  edit.down = false, edit.gx = edit.gy = -1;
  if (edit.bar_down >= 0) {
    int b = edit.bar_down;
    edit.bar_down = -1;
    if (!cancel && b < BAR_N && edit_button_at(x, y) == b) touch_buzz(12), edit_press(b);
    return;
  }
  if (!edit.dragging) return;
  edit.dragging = false;
  if (edit.bad || cancel) touch_own.at[edit.sel] = edit.safe, edit.no_room = edit.bad;
  else edit.changed = true, edit.usual = edit.no_room = false;
  edit.bad = false;
}
// a controller or the system's Back: B leaves, A is Done
static bool edit_input(uint8_t pressed) {
  if (edit.ask) {
    if (pressed & JOY_A) edit_press(BAR_YES);
    else if (pressed & JOY_B) edit_press(BAR_NO);
  } else if (pressed & JOY_B) edit_leave();
  else if (pressed & (JOY_A | JOY_START)) edit_press(BAR_DONE);
  return true;
}

// The bar's place: the widest free stretch in the middle, at the top or at the bottom; it stays where it is while
// nothing comes under it. Nowhere free: off the picked one, over as little of the others as can be
static void edit_bar(float bw, float bh) {
  float e = 3 * tl.k, x0 = tl.safe.x + e, x1 = tl.safe.x + tl.safe.w - e;
  float ys[3] = {tl.safe.y + (tl.safe.h - bh) / 2, tl.safe.y + e, tl.safe.y + tl.safe.h - e - bh};
  for (int n = 0; n < 4; n++) {
      int c = n ? n - 1 : edit.bar;
      float l, r;
      touch_free(ys[c], ys[c] + bh, x0, x1, (1 << T_N) - 1, &l, &r);
      if (r - l < bw) continue;
      float x = fminf(fmaxf(tl.safe.x + (tl.safe.w - bw) / 2, l), r - bw);
      if (edit.dragging && edit.x > x - e && edit.x < x + bw + e && edit.y > ys[c] - e && edit.y < ys[c] + bh + e) continue;
      edit.bar = c, edit.at = (SDL_FRect){roundf(x), roundf(ys[c]), roundf(bw), roundf(bh)};
      return;
    }
  float best = 1e12f;
  edit.at = (SDL_FRect){roundf(tl.safe.x + (tl.safe.w - bw) / 2), roundf(ys[0]), roundf(bw), roundf(bh)};
  for (int n = 0; n < 9; n++) {
    SDL_FRect q = {roundf(n % 3 == 0 ? tl.safe.x + (tl.safe.w - bw) / 2 : n % 3 == 1 ? x0 : x1 - bw), roundf(ys[n / 3]), roundf(bw), roundf(bh)}, o;
    float over = n;                           // (the middle first)
    for (int i = 0; i < T_N; i++) if (touch_has(i) && SDL_GetRectIntersectionFloat(&q, &tl.box[i], &o)) over += o.w * o.h * (i == edit.sel ? 1000 : 1);
    if (edit.dragging && edit.x > q.x - e && edit.x < q.x + bw + e && edit.y > q.y - e && edit.y < q.y + bh + e) over += 1e9f;
    if (over < best) best = over, edit.at = q, edit.bar = n / 3;
  }
}
static void edit_label(SDL_Renderer *ren, const char *t, float cx, float cy, float size, const uint8_t *c) {
  ink(font_tex, c);
  card_text(ren, t, roundf(cx - strlen(t) * size / 2), roundf(cy - size / 2), size, false);
  SDL_SetTextureColorMod(font_tex, 255, 255, 255);
}
static void edit_ring(SDL_Renderer *ren, SDL_FRect r, bool dashed, SDL_FColor c) {
  float t = fmaxf(2, 0.6f * tl.mm);
  if (!dashed) { round_ring(ren, grow(r, 1.2f * tl.mm), 1.5f * tl.mm, t, c); return; }
  SDL_SetRenderDrawColorFloat(ren, c.r, c.g, c.b, c.a);
  float d = 1.2f * tl.mm;
  for (float x = r.x; x < r.x + r.w; x += 2 * d)
    for (int e = 0; e < 2; e++) SDL_RenderFillRect(ren, &(SDL_FRect){x, e ? r.y + r.h - t : r.y, fminf(d, r.x + r.w - x), t});
  for (float y = r.y; y < r.y + r.h; y += 2 * d)
    for (int e = 0; e < 2; e++) SDL_RenderFillRect(ren, &(SDL_FRect){e ? r.x + r.w - t : r.x, y, t, fminf(d, r.y + r.h - y)});
}
static void edit_draw(SDL_Renderer *ren) {
  static const int which[T_N] = {ON_PAD, ON_A, ON_B, ON_FF, ON_MENU, ON_GEAR, ON_EXTRA};
  static const char *const name[T_N] = {"Direction pad", "A button", "B button", "Fast forward", "Menu / Auto battle", "Settings", "Sort / Map"};
  float u = fminf(tl.mm, tl.k);
  SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
  SDL_SetRenderDrawColorFloat(ren, 0, 0, 0, 0.5f);
  SDL_RenderFillRect(ren, NULL);
  SDL_FColor gold = {0.95f, 0.75f, 0.25f, 1}, red = {0.95f, 0.2f, 0.15f, 1};
  for (int i = 0; i < T_N; i++) {
    if (!touch_has(i)) edit_ring(ren, tl.box[i], true, (SDL_FColor){1, 1, 0.84f, 0.4f}), touch_text(ren, i == T_FF ? "FF" : "SORT", tl.box[i].x + tl.box[i].w / 2, tl.box[i].y + tl.box[i].h / 2, 2 * u, false, 0.4f);
    else if (i == T_PAD) touch_cross(ren, 0, 0.85f);
    else touch_one(ren, which[i], false, 0.85f, "SORT");
    if (i == edit.sel) edit_ring(ren, tl.box[i], false, edit.bad ? red : gold);
    const char *tag = i == T_MENU ? "AUTO in battle" : i == T_EXTRA ? "in the bag" : NULL;
    if (tag) {
      float s = 1.4f * u, cx = tl.box[i].x + tl.box[i].w / 2, half = strlen(tag) * s / 2;
      cx = fminf(fmaxf(cx, tl.safe.x + u + half), tl.safe.x + tl.safe.w - u - half);
      touch_text(ren, tag, cx, tl.box[i].y + tl.box[i].h + (i == edit.sel ? 3 : 1.6f) * u, s, false, 1);
    }
  }
  SDL_SetRenderDrawColorFloat(ren, gold.r, gold.g, gold.b, 0.8f);
  if (edit.dragging && edit.gx >= 0) SDL_RenderFillRect(ren, &(SDL_FRect){edit.gx - 1, tl.safe.y, 2, tl.safe.h});
  if (edit.dragging && edit.gy >= 0) SDL_RenderFillRect(ren, &(SDL_FRect){tl.safe.x, edit.gy - 1, tl.safe.w, 2});

  edit_bar(43 * u, 27.5f * u);
  SDL_FRect p = edit.at;
  dq_window(ren, p, fmaxf(1, 0.3f * tl.mm), 1.2f * u);
  memset(edit.btn, 0, sizeof edit.btn);
  float ty = p.y + 3 * u, cx = p.x + p.w / 2, s = 1.5f * u;
  if (edit.ask) edit_label(ren, "Keep changes?", cx, p.y + 7 * u, 2.2f * u, TH.ink);
  else if (edit.no_room) edit_label(ren, "No room there.", cx, ty + 1.6f * u, 2 * u, TH.head);
  else if (edit.sel >= 0 && edit.moved) edit_label(ren, name[edit.sel], cx, ty + 1.6f * u, 2 * u, TH.head);
  else edit_label(ren, "Drag a button to move it.", cx, ty + 0.4f * u, s, TH.head), edit_label(ren, "Tap one, then - + to size.", cx, ty + 3 * u, s, TH.head);
  for (int b = 0; b < BAR_N; b++) {
    static const char *const label[BAR_N] = {"-", "+", "Hide", "Reset", "Cancel", "Done", "Yes", "No"};
    if (edit.ask != (b >= BAR_YES)) continue;
    float g = u, w3 = (p.w - 4 * u - 2 * g) / 3, y1 = p.y + 7.2f * u, y2 = p.y + 16.7f * u, bh = 8.5f * u, x = p.x + 2 * u;
    SDL_FRect r = b == BAR_LESS ? (SDL_FRect){x, y1, 8.5f * u, bh} : b == BAR_MORE ? (SDL_FRect){x + 15.5f * u, y1, 8.5f * u, bh} : b == BAR_HIDE ? (SDL_FRect){x + 2 * (w3 + g), y1, w3, bh} :
                  b <= BAR_DONE ? (SDL_FRect){x + (b - BAR_RESET) * (w3 + g), y2, w3, bh} : (SDL_FRect){x + (b - BAR_YES) * (p.w / 2 - 1.5f * u), y2 - 3 * u, p.w / 2 - 2.5f * u, bh};
    bool can = b == BAR_HIDE ? edit.sel >= 0 && touch_can_hide(edit.sel) : b > BAR_MORE || edit.sel >= 0;
    edit.btn[b] = r;
    if (edit.bar_down == b && can) round_rect(ren, r, u, TH.lit);
    SDL_FColor c = {TH.ink[0] / 255.0f, TH.ink[1] / 255.0f, TH.ink[2] / 255.0f, can ? 1 : 0.3f};
    round_ring(ren, r, u, fmaxf(1, 0.25f * tl.mm), c);
    const char *t = b == BAR_HIDE && edit.sel >= 0 && !touch_has(edit.sel) ? "Show" : label[b];
    if (can) edit_label(ren, t, r.x + r.w / 2, r.y + r.h / 2, b <= BAR_MORE ? 3 * u : 1.75f * u, TH.ink);
    else SDL_SetTextureAlphaMod(font_tex, 80), edit_label(ren, t, r.x + r.w / 2, r.y + r.h / 2, b <= BAR_MORE ? 3 * u : 1.75f * u, TH.ink), SDL_SetTextureAlphaMod(font_tex, 255);
  }
  if (!edit.ask) {
    char t[12] = "Size";
    if (edit.sel >= 0) snprintf(t, sizeof t, "%d", (int)roundf(touch_own.at[edit.sel].size * 100));
    edit_label(ren, t, p.x + 14 * u, p.y + 11.4f * u, 1.6f * u, edit.sel >= 0 ? TH.ink : TH.quiet);
  }
}
