// Touch controls, the other half (touch.h has the layout): what each finger does, and how the buttons are drawn. In
// controls_page.h, before the events. In the game a finger owns what it went down on until it is lifted: it slides
// round the cross, and from A to B; a button that goes away under it goes on until then. On the app's own pages (SETTINGS,
// the start screen) a tap chooses when the finger lifts, a drag moves the rows, BACK goes back.

enum { ON_NONE, ON_PAD, ON_A, ON_B, ON_MENU, ON_FF, ON_AUTO, ON_GEAR, ON_EXTRA, ON_PAGE, ON_DEAD };   // ON_DEAD: does nothing until lifted
static struct { bool there; SDL_FingerID id; int on; uint8_t way; float x, y, x0, y0, scroll0; bool drag, back; } fingers[4];
static Uint64 act_until[ACTS];                // a tap shorter than a game frame still counts: held this long at least
static Uint64 touch_at;                       // the last touch of a button, for the fade
enum { TAP_MS = 60 };

static void touch_buzz(int ms) {
#ifdef __ANDROID__
  if (settings.touch_buzz) activity_int("buzz", settings.touch_buzz == 2 ? (ms * 5 / 3) << 8 | 204 : ms << 8 | 102);
#else
  (void)ms;
#endif
}
static bool in_talk(void) { return rom && rom_is_usa && gb.mem[0xc88a] == 1 && (ram1(W_MODE_FLAGS) || ram1(W_TEXT_FLAGS)); }
static bool in_menu(void) { return rom && rom_is_usa && field_menu_up(&gb); }
// the game's own map on Select: on a floor and a few maps (open_area_map in the decomp's field_input.c)
static bool map_there(void) {
  int map = ram1(0xc968);
  return rom && rom_is_usa && gb.mem[0xc88a] == 1 && !in_talk() && (ram1(0xc969) || (map >= 0x50 && map < 0x5d) || (map >= 0x61 && map <= 0x64));
}
static bool button_shown(int on) {
  if ((on == ON_FF && !touch_has(T_FF)) || (on == ON_EXTRA && !touch_has(T_EXTRA))) return false;
  switch (on) {
  case ON_MENU: return !in_battle_now() && !in_talk();
  case ON_AUTO: return in_battle_now();
  case ON_GEAR: return !in_battle_now() && (!in_talk() || in_menu());
  case ON_EXTRA: return map_there() || (settings.item_list && rom_is_usa && item_list_up(&gb));
  default: return true;
  }
}
static bool touch_back_shown(void) {
  if (!touch_shown()) return false;
  return cpage.on || xpage.on || spage.on || (start.on && (start.phase == START_VISUAL || start.phase == START_RA || start.phase == START_WARN));
}

static float apart(float x, float y, SDL_FPoint p) { return SDL_sqrtf((x - p.x) * (x - p.x) + (y - p.y) * (y - p.y)); }
static bool near_rect(float x, float y, SDL_FRect r, float by) {
  float dy = fmaxf(by, (9 * tl.k - r.h) / 2);
  return x >= r.x - by && x < r.x + r.w + by && y >= r.y - dy && y < r.y + r.h + dy;
}
// the way from the cross's middle; it changes to the other axis only once that is clearly the longer
static uint8_t pad_way(float x, float y, uint8_t was) {
  float dx = x - tl.pad.x, dy = y - tl.pad.y, ax = fabsf(dx), ay = fabsf(dy);
  if (dx * dx + dy * dy < 12.25f * tl.kp * tl.kp) return 0;
  bool across = was & (JOY_LEFT | JOY_RIGHT) ? ay <= 1.25f * ax : was ? ax > 1.25f * ay : ax >= ay;
  return across ? (dx < 0 ? JOY_LEFT : JOY_RIGHT) : dy < 0 ? JOY_UP : JOY_DOWN;
}
static int touch_hit(float x, float y) {
  const struct { int on; SDL_FRect r; } small[] = {{ON_MENU, tl.menu}, {ON_FF, tl.ff}, {ON_AUTO, tl.fight}, {ON_GEAR, tl.gear}, {ON_EXTRA, tl.extra}};
  for (int i = 0; i < 5; i++) if (button_shown(small[i].on) && near_rect(x, y, small[i].r, (small[i].on == ON_EXTRA ? 1.5f : 1.4f) * tl.k)) return small[i].on;
  float a = apart(x, y, tl.a), b = apart(x, y, tl.b), p = apart(x, y, tl.pad);
  if (tl.own) {                               // the player's own layout: whichever is nearest, not far from its line
    float da = a - tl.rad, db = b - tl.rad_b, qx = fabsf(x - tl.pad.x) - tl.arm, qy = fabsf(y - tl.pad.y) - tl.arm, dp = fmaxf(qx, qy);
    float best = fminf(fminf(da, db), dp);
    if (best > (best == dp ? 9 : 3.5f) * tl.k) return ON_NONE;
    return best == da ? ON_A : best == db ? ON_B : ON_PAD;
  }
  if (fminf(a, b) < tl.ab_touch) return a <= b ? ON_A : ON_B;
  // a palm's edge at the display's very side is no press
  if (p > tl.arm && (x < 2 * tl.mm || x > tl.w - 2 * tl.mm || y > tl.h - 2 * tl.mm)) return ON_NONE;
  bool left = tl.pad.x < tl.w / 2.0f;
  if (p < tl.pad_touch || (y > tl.pad.y && (left ? x < tl.pad.x + tl.pad_touch * 0.7f : x > tl.pad.x - tl.pad_touch * 0.7f)) ||
      (fabsf(y - tl.pad.y) < tl.pad_touch * 0.7f && (left ? x < tl.pad.x : x > tl.pad.x))) return ON_PAD;
  // the rest of A's side is A (a large place to tap a message on), but just beside B it is B
  if (y > tl.h * 0.45f && (left ? x > tl.w * 0.7f : x < tl.w * 0.3f)) return b < a && b < 15 * tl.k ? ON_B : ON_A;
  return ON_NONE;
}

static void hold(int act) { act_until[act] = SDL_GetTicks() + TAP_MS; }
static void press_way(uint8_t way, uint8_t was) {
  for (int a = 0; a < 8; a++) {
    if (was >> a & 1) act_until[a] = 0;
    if (way >> a & 1) hold(a);
  }
  if (way && way != was) touch_buzz(8);
}
// everything let go; the fingers still down do nothing more
static void touch_release(void) {
  memset(act_until, 0, sizeof act_until);
  for (int i = 0; i < 4; i++) fingers[i].on = ON_DEAD, fingers[i].way = 0;
}

static bool mouse_point(float x, float y);
static void edit_down(SDL_FingerID id, float x, float y);    // touch_edit.h
static void edit_move(SDL_FingerID id, float x, float y);
static void edit_lift(SDL_FingerID id, float x, float y, bool cancel);
static void edit_draw(SDL_Renderer *ren);
static void finger_down(SDL_FingerID id, float x, float y) {
  int n = 0;
  while (n < 4 && fingers[n].there) n++;
  if (n == 4) return;
  typeof(fingers[0]) *f = &fingers[n];
  memset(f, 0, sizeof *f);
  bool was_shown = touch_shown();
  f->there = true, f->id = id, f->x = f->x0 = x, f->y = f->y0 = y, f->on = ON_DEAD;
  if (menus_up()) {
    used_last = USED_TOUCH;
    f->on = ON_PAGE, f->scroll0 = spage.scroll;
    f->back = was_shown && touch_back_shown() && near_rect(x, y, tl.back, 3 * tl.mm);
    if (edit_up()) { edit_down(id, x, y); return; }
    if (!f->back && !(spage.on && was_shown)) mouse_point(x, y);     // (lit at once; a row of SETTINGS when it is chosen: it may be a drag)
    return;
  }
  if (flag.on) return;
  if (!was_shown) {                           // a controller is in use: a battle's switches as before; else this touch only brings the buttons
    if (!battle_switch_at(x, y)) used_last = USED_TOUCH;
    return;
  }
  used_last = USED_TOUCH;
  f->on = touch_hit(x, y);
  if (f->on == ON_NONE) return;
  touch_at = SDL_GetTicks();
  switch (f->on) {
  case ON_PAD:
    for (int i = 0; i < 4; i++) if (i != n && fingers[i].there && fingers[i].on == ON_PAD) { f->on = ON_DEAD; return; }
    f->way = pad_way(x, y, 0), press_way(f->way, 0);
    return;
  case ON_A: hold(ACT_A); break;
  case ON_B: hold(ACT_B); break;
  case ON_MENU: hold(ACT_MENU), hold(ACT_START); break;
  case ON_EXTRA: hold(ACT_SELECT); break;
  case ON_FF: run_command(CMD_FF_TOGGLE); break;
  case ON_AUTO: battle_auto_flip(); break;
  case ON_GEAR: spage.on = true, spage.sel = 0; break;
  default: break;
  }
  touch_buzz(12);
}
static void finger_move(SDL_FingerID id, float x, float y) {
  for (int n = 0; n < 4; n++) {
    typeof(fingers[0]) *f = &fingers[n];
    if (!f->there || f->id != id) continue;
    f->x = x, f->y = y;
    if (f->on == ON_PAGE && edit_up()) edit_move(id, x, y);
    else if (f->on == ON_PAGE) {
      if (apart(x, y, (SDL_FPoint){f->x0, f->y0}) > 2.5f * tl.mm) f->drag = true;
      if (f->drag && spage.on && !cpage.on && !xpage.on) spage.follow = false, spage.scroll = f->scroll0 + f->y0 - y;
    } else if (f->on == ON_PAD) {
      uint8_t way = pad_way(x, y, f->way);
      if (way != f->way) press_way(way, f->way), f->way = way;
      touch_at = SDL_GetTicks();
    } else if (f->on == ON_A || f->on == ON_B) {
      float a = apart(x, y, tl.a), b = apart(x, y, tl.b);
      int to = f->on == ON_A && b < tl.ab_touch && b + tl.k < a ? ON_B : f->on == ON_B && a < tl.ab_touch && a + tl.k < b ? ON_A : f->on;
      if (to != f->on) act_until[f->on == ON_A ? ACT_A : ACT_B] = 0, f->on = to, hold(to == ON_A ? ACT_A : ACT_B), touch_buzz(12);
      touch_at = SDL_GetTicks();
    }
    return;
  }
}
static void finger_up(SDL_FingerID id, float x, float y, bool cancel) {
  for (int n = 0; n < 4; n++) {
    typeof(fingers[0]) *f = &fingers[n];
    if (!f->there || f->id != id) continue;
    f->there = false;
    if (f->on == ON_PAGE && edit_up()) { edit_lift(id, x, y, cancel); return; }
    if (f->on != ON_PAGE || f->drag || cancel || !menus_up()) return;
    if (cpage.on && cpage.wait) { cpage.wait = false, pads_rest = true; return; }
    if (f->back) { menu_keys |= JOY_B; return; }
    bool page = spage.on && !cpage.on && !xpage.on;
    if (mouse_point(f->x, f->y)) {
      // a choice on SETTINGS goes on by a tap on the right half of its row, back on the left
      if (page && page_at(spage.sel)->n > 1 && hit_count > 0) menu_keys |= f->x < hits[0].r.x + hits[0].r.w / 2 ? JOY_LEFT : JOY_RIGHT;
      else menu_keys |= JOY_A;
    } else if (start.on && start.phase == START_TITLE && !spage.on && !cpage.on && !xpage.on) menu_keys |= JOY_A;
    return;
  }
}

// each picture, before what is held is read
static void touch_frame(bool up) {
  static bool up_was;
  SDL_Gamepad *p[8];
  pads_count = pads_now(p);
  if (up != up_was) touch_release();          // the tap that closed a page is no step in the game
  up_was = up;
  if (used_last == USED_PAD || used_last == USED_KEY) {
    static int was;
    if (was != used_last) touch_release();     // (what the fingers held is let go)
    was = used_last;
  }
}
static void touch_held(Held *h) {
  if (!touch_mode()) return;
  Uint64 now = SDL_GetTicks();
  bool on[ACTS] = {0};
  for (int a = 0; a < ACTS; a++) on[a] = act_until[a] > now;
  for (int i = 0; i < 4; i++) {
    if (!fingers[i].there) continue;
    switch (fingers[i].on) {
    case ON_PAD: for (int a = 0; a < 8; a++) on[a] |= fingers[i].way >> a & 1; break;
    case ON_A: on[ACT_A] = true; break;
    case ON_B: on[ACT_B] = true; break;
    case ON_MENU: on[ACT_MENU] = on[ACT_START] = true; break;
    case ON_EXTRA: on[ACT_SELECT] = true; break;
    default: break;
    }
  }
  for (int a = 0; a < ACTS; a++) {
    if (!on[a]) continue;
    h->on[a] = true;
    if (a < 8) h->joy |= (uint8_t)(1 << a);
  }
}

// finger events, and the system's Back (a gesture on phones): true when they were for here
static bool touch_event(SDL_Event *ev) {
  if (ev->type == SDL_EVENT_WINDOW_RESIZED || ev->type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED || ev->type == SDL_EVENT_WINDOW_SAFE_AREA_CHANGED ||
      ev->type == SDL_EVENT_DISPLAY_ORIENTATION) cut_stale = true, touch_release();
  if (ev->type == SDL_EVENT_WINDOW_FOCUS_LOST || ev->type == SDL_EVENT_WILL_ENTER_BACKGROUND) touch_release();
  if (!touch_mode()) return false;
  switch (ev->type) {
  case SDL_EVENT_FINGER_DOWN: finger_down(ev->tfinger.fingerID, ev->tfinger.x * tl.w, ev->tfinger.y * tl.h); return true;
  case SDL_EVENT_FINGER_MOTION: finger_move(ev->tfinger.fingerID, ev->tfinger.x * tl.w, ev->tfinger.y * tl.h); return true;
  case SDL_EVENT_FINGER_UP: finger_up(ev->tfinger.fingerID, ev->tfinger.x * tl.w, ev->tfinger.y * tl.h, false); return true;
  case SDL_EVENT_FINGER_CANCELED: finger_up(ev->tfinger.fingerID, 0, 0, true); return true;
  // (SDL makes a mouse of the first finger too)
  case SDL_EVENT_MOUSE_MOTION: return ev->motion.which == SDL_TOUCH_MOUSEID;
  case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP: return ev->button.which == SDL_TOUCH_MOUSEID;
  case SDL_EVENT_KEY_DOWN:
    if (ev->key.key == SDLK_AC_BACK && touch_shown() && pads_count == 0) {
      if (menus_up()) menu_keys |= JOY_B; else hold(ACT_B);
      return true;
    }
    return false;
  default: return false;
  }
}

// --- drawn: outlines, a cream line in a black one (the game's window turned round), so they show on any map; gold while
// pressed, or while a switch is on --------------------------------------------------------------------------------------

static void cross_band(SDL_Renderer *ren, float out, float in, SDL_FColor c) {      // between the cross's line moved `out` and moved `in`
  static const int8_t at[12][4] = {{0, -1, -1, 0}, {0, 1, -1, 0}, {0, 1, 0, -1}, {1, 0, 0, -1}, {1, 0, 0, 1}, {0, 1, 0, 1},
                                   {0, 1, 1, 0}, {0, -1, 1, 0}, {0, -1, 0, 1}, {-1, 0, 0, 1}, {-1, 0, 0, -1}, {0, -1, 0, -1}};
  SDL_Vertex v[24];
  int idx[72], k = 0;
  for (int i = 0; i < 12; i++) {
    for (int s = 0; s < 2; s++) {
      float d = s ? in : out;
      v[2 * i + s] = (SDL_Vertex){{tl.pad.x + at[i][0] * (tl.arm + d) + at[i][1] * (tl.half + d), tl.pad.y + at[i][2] * (tl.arm + d) + at[i][3] * (tl.half + d)}, c, {0, 0}};
    }
    int a = 2 * i, b = 2 * ((i + 1) % 12);
    idx[k++] = a, idx[k++] = a + 1, idx[k++] = b, idx[k++] = a + 1, idx[k++] = b, idx[k++] = b + 1;
  }
  SDL_RenderGeometry(ren, NULL, v, 24, idx, 72);
}
static float touch_dim = 1;                  // 0.25 for a button that has nothing to do now or is over words
static void touch_text(SDL_Renderer *ren, const char *t, float cx, float cy, float size, bool on, float alpha) {
  float x = roundf(cx - strlen(t) * size / 2), y = roundf(cy - size / 2), d = fmaxf(1, size / 8);
  if (!on) {
    SDL_SetTextureColorMod(font_tex, 0, 0, 0);
    SDL_SetTextureAlphaMod(font_tex, (Uint8)(fmaxf(0.6f, alpha) * touch_dim * 255));
    for (int i = 0; i < 4; i++) card_text(ren, t, x + (i < 2 ? (i ? d : -d) : 0), y + (i < 2 ? 0 : i == 2 ? d : -d), size, false);
  }
  if (on) SDL_SetTextureColorMod(font_tex, 0, 0, 0); else SDL_SetTextureColorMod(font_tex, 255, 255, 214);
  SDL_SetTextureAlphaMod(font_tex, (Uint8)(fmaxf(0.75f, alpha) * (on ? 1 : touch_dim) * 255));
  card_text(ren, t, x, y, size, false);
  SDL_SetTextureAlphaMod(font_tex, 255), SDL_SetTextureColorMod(font_tex, 255, 255, 255);
}
static void touch_button(SDL_Renderer *ren, SDL_FRect r, float rad, bool on, float alpha) {
  float t = fmaxf(2, 0.5f * tl.mm), o = fmaxf(1, 0.5f * tl.mm);
  round_rect(ren, r, rad, on ? (SDL_FColor){0.741f, 0.580f, 0.192f, fmaxf(0.85f, alpha)} : (SDL_FColor){0, 0, 0, 0.12f * touch_dim});
  round_ring(ren, grow(r, o), rad + o, o, (SDL_FColor){0, 0, 0, fmaxf(0.6f, alpha) * touch_dim});
  round_ring(ren, r, rad, t, (SDL_FColor){1, 1, 0.84f, alpha * touch_dim});
}
static void touch_cross(SDL_Renderer *ren, uint8_t way, float al) {
  float k = tl.kp, t = fmaxf(2, 0.5f * tl.mm), o = fmaxf(1, 0.5f * tl.mm);
  SDL_FColor cream = {1, 1, 0.84f, al * touch_dim}, black = {0, 0, 0, fmaxf(0.6f, al) * touch_dim}, gold = {0.741f, 0.580f, 0.192f, 0.85f};
  SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
  SDL_SetRenderDrawColorFloat(ren, 0, 0, 0, 0.12f * touch_dim);
  SDL_RenderFillRects(ren, (SDL_FRect[]){{tl.pad.x - tl.half, tl.pad.y - tl.arm, 2 * tl.half, 2 * tl.arm}, {tl.pad.x - tl.arm, tl.pad.y - tl.half, tl.arm - tl.half, 2 * tl.half},
                                         {tl.pad.x + tl.half, tl.pad.y - tl.half, tl.arm - tl.half, 2 * tl.half}}, 3);
  static const struct { uint8_t joy; int x, y; } arm[4] = {{JOY_UP, 0, -1}, {JOY_DOWN, 0, 1}, {JOY_LEFT, -1, 0}, {JOY_RIGHT, 1, 0}};
  for (int i = 0; i < 4; i++) {
    float x = tl.pad.x + arm[i].x * 11.2f * k, y = tl.pad.y + arm[i].y * 11.2f * k, s = 1.7f * k;
    bool on = way & arm[i].joy;
    if (on) {
      float mx = tl.pad.x + arm[i].x * 10 * k, my = tl.pad.y + arm[i].y * 10 * k;
      SDL_SetRenderDrawColorFloat(ren, gold.r, gold.g, gold.b, gold.a);
      SDL_RenderFillRect(ren, &(SDL_FRect){mx - 5 * k, my - 5 * k, 10 * k, 10 * k});
    }
    for (int p = on; p < 2; p++) {
      float q = p ? s : s + 1.8f * o;
      shape(ren, (SDL_FPoint[]){{x + arm[i].x * q, y + arm[i].y * q}, {x - arm[i].x * q * 0.6f - arm[i].y * q, y - arm[i].y * q * 0.6f + arm[i].x * q},
                                {x - arm[i].x * q * 0.6f + arm[i].y * q, y - arm[i].y * q * 0.6f - arm[i].x * q}}, 3, on ? (SDL_FColor){0, 0, 0, 1} : p ? cream : black);
    }
  }
  cross_band(ren, o, 0, black);
  cross_band(ren, 0, -t, cream);
}
// one of the others, by its ON_ number
static void touch_one(SDL_Renderer *ren, int which, bool on, float al, const char *extra) {
  SDL_FRect r = which == ON_A ? tl.box[T_A] : which == ON_B ? tl.box[T_B] : which == ON_MENU ? tl.menu : which == ON_FF ? tl.ff : which == ON_AUTO ? tl.fight :
                which == ON_GEAR ? tl.gear : tl.extra;
  float cx = r.x + r.w / 2, cy = r.y + r.h / 2, o = fmaxf(1, 0.5f * tl.mm), high = which <= ON_B ? 13 : which == ON_GEAR ? 8 : which == ON_EXTRA ? 6 : 7.5f, k = r.h / high;
  SDL_FColor cream = {1, 1, 0.84f, fmaxf(0.75f, al) * touch_dim}, black = {0, 0, 0, fmaxf(0.6f, al) * touch_dim}, dark = {0, 0, 0, 1};
  touch_button(ren, r, which <= ON_B || which == ON_GEAR ? r.h / 2 : 2 * k, on, al);
  switch (which) {
  case ON_A: case ON_B: touch_text(ren, which == ON_A ? "A" : "B", cx, cy, 5 * k, on, on ? 1 : al); break;
  case ON_MENU: touch_text(ren, "MENU", cx, cy, 2.6f * k, on, on ? 1 : al); break;
  case ON_EXTRA: touch_text(ren, extra, cx, cy, 2.4f * k, on, on ? 1 : al); break;
  case ON_FF: case ON_AUTO: {
    void (*draw)(SDL_Renderer *, float, float, float, float, SDL_FColor) = which == ON_AUTO ? auto_shape : ff_shape;
    float s = 3.4f * k, x = cx - 0.72f * s, y = cy - s / 2;
    if (!on) draw(ren, x, y, s, o * 0.7f, black);
    draw(ren, x, y, s, 0, on ? dark : cream);
    break;
  }
  default:
    for (int p = 0; p < 2; p++) {
      SDL_FColor c = on ? dark : p ? cream : black;
      float f = p ? 0 : o * 0.7f, q = 1.35f * k;
      for (int i = 0; i < 4; i++) {
        float a = i * 0.7853982f, dx = cosf(a), dy = sinf(a);
        for (int e = -1; e < 2; e += 2) stroke(ren, cx + e * dx * q, cy + e * dy * q, cx + e * dx * (2.2f * k + f), cy + e * dy * (2.2f * k + f), 0.8f * k + 2 * f, c);
      }
      round_ring(ren, (SDL_FRect){cx - q - 0.2f * k - f, cy - q - 0.2f * k - f, 2 * (q + 0.2f * k + f), 2 * (q + 0.2f * k + f)}, q + 0.2f * k + f, 0.75f * k + 2 * f, c);
    }
  }
}
static bool finger_on(int on) {
  for (int i = 0; i < 4; i++) if (fingers[i].there && fingers[i].on == on) return true;
  return false;
}
// something in a battle waits for a button: a menu, a question or a message. Not while attacks and messages run on by
// themselves (nor for what auto battle answers): the cross, A and B are faint then, off the party (they still take touches)
static bool battle_waits(void) {
  if (!in_battle_now()) return true;
  int state = ram1(W_BATTLE_STATE);
  if (auto_battle && (auto_battle_menu(&gb) || auto_battle_message(&gb))) return false;
  return (gb.mem[W_TEXT_FLAGS] & 4) || state == 4 || ((state == 12 || state == 13) && !gb.mem[W_TEXT_FLAGS]);   // (12, 13: skills to forget, who joins)
}
static void touch_draw(SDL_Renderer *ren) {
  if (edit_up()) { if (ensure_font(ren)) edit_draw(ren); return; }
  if (!touch_shown() || !ensure_font(ren)) return;
  float k = tl.k;
  if (menus_up()) {
    if (!touch_back_shown()) return;
    bool on = false;
    for (int i = 0; i < 4; i++) on |= fingers[i].there && fingers[i].back;
    dq_window(ren, tl.back, fmaxf(1, 0.3f * tl.mm), 1.2f * k);
    if (on) round_rect(ren, grow(tl.back, -0.9f * k), 0.8f * k, TH.lit);
    ink(font_tex, TH.ink);
    float s = 2.4f * k;
    card_text(ren, "BACK", tl.back.x + (tl.back.w - 4 * s) / 2, tl.back.y + (tl.back.h - s) / 2, s, false);
    SDL_SetTextureColorMod(font_tex, 255, 255, 255);
    return;
  }
  if (!touch_ui) return;
  static bool told;
  if (touch_misfit && !told) note_on_screen("Touch layout reset", "Yours has no room on this screen.");
  told = touch_misfit;
  static const float solid[4] = {0.35f, 0.55f, 0.75f, 0.9f};
  // four seconds without a touch and they go fainter (the black line hardly: it is what shows on a bright map)
  static float faint = 1;
  bool rest = SDL_GetTicks() - touch_at > 4000;
  for (int i = 0; i < 4; i++) rest &= !fingers[i].there || fingers[i].on == ON_DEAD;
  faint = rest ? fmaxf(0.73f, faint - 0.03f) : 1;
  float al = solid[settings.touch_opacity] * faint;
  uint8_t way = 0;
  for (int i = 0; i < 4; i++) if (fingers[i].there && fingers[i].on == ON_PAD) way |= fingers[i].way;
  static float quiet = 1;                     // (to a quarter and back in a fifth of a second)
  static Uint64 then;
  Uint64 at = SDL_GetTicks();
  float step = fminf(1, (at - then) / 200.0f) * 0.75f;
  if (test_run) step = 0.0625f;
  then = at;
  quiet = battle_waits() ? fminf(1, quiet + step) : fmaxf(0.25f, quiet - step);
#define DIM(r) (talk_small.w > 0 && touch_meet(talk_small, r, 0) ? 0.25f : quiet)
  touch_dim = DIM(tl.box[T_PAD]);
  touch_cross(ren, way, al);
  static const int of[] = {ON_A, ON_B, ON_MENU, ON_FF, ON_AUTO, ON_GEAR, ON_EXTRA};
  for (int i = 0; i < 7; i++) {
    int on = of[i];
    if (!button_shown(on)) continue;
    bool lit = finger_on(on) || (on == ON_FF && ff_halves() != 0) || (on == ON_AUTO && auto_battle);
    touch_dim = on == ON_A ? DIM(tl.box[T_A]) : on == ON_B ? DIM(tl.box[T_B]) : 1;
    touch_one(ren, on, lit, al, map_there() ? "MAP" : "SORT");
  }
  touch_dim = 1;
#undef DIM
}

#include "app/touch_edit.h"

// tests: --finger FRAME:FINGER:X:Y[:HOLD[:X2:Y2]], in pixels: down at FRAME, sliding to X2, Y2 over HOLD frames, up then
static struct { long frame, hold; int id, stage; float x, y, x2, y2; } test_finger[32];
static int test_fingers;
static bool test_finger_arg(const char *v) {
  typeof(test_finger[0]) *f = &test_finger[test_fingers];
  if (test_fingers >= 32) return false;
  f->hold = 4;
  int n = sscanf(v, "%ld:%d:%f:%f:%ld:%f:%f", &f->frame, &f->id, &f->x, &f->y, &f->hold, &f->x2, &f->y2);
  if (n < 4 || n == 6) return false;
  if (n < 7) f->x2 = f->x, f->y2 = f->y;
  test_fingers++;
  return true;
}
static void test_fingers_run(void) {
  for (int i = 0; i < test_fingers; i++) {
    typeof(test_finger[0]) *f = &test_finger[i];
    if (f->stage == 2 || test_frames < f->frame || !tl.w) continue;
    SDL_Event e = {0};
    float t = f->hold > 1 ? fminf(1, (float)(test_frames - f->frame) / (float)(f->hold - 1)) : 1;
    e.tfinger.fingerID = (SDL_FingerID)(f->id + 1);
    e.type = !f->stage ? SDL_EVENT_FINGER_DOWN : test_frames >= f->frame + f->hold ? SDL_EVENT_FINGER_UP : SDL_EVENT_FINGER_MOTION;
    if (!f->stage) t = 0;
    e.tfinger.x = (f->x + (f->x2 - f->x) * t) / tl.w, e.tfinger.y = (f->y + (f->y2 - f->y) * t) / tl.h;
    if (e.type != SDL_EVENT_FINGER_MOTION) f->stage++;
    SDL_PushEvent(&e);
  }
}
