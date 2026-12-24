// HD-2D's battle effects: every spell, breath, slash and status drawn anew as pixels in the 3D scene, in
// the look the later Dragon Quest games gave them, with light on the ground, a darker stage and the
// camera going in. battle_fx_update reads the battle's own tables (WRAM bank 1) after each game
// frame, starts what the action calls for, and leaves triangles, small pictures, lights and the
// camera's move in battle_fx; hd2d_gl.c draws them, hd2d_scene.c puts the battlers where
// battle_fx_pose says. Nothing here touches the game.
//
// The pictures are drawn into one atlas (px), made again every frame: canvas() takes a piece of it,
// px() sets a pixel (y up from the foot), card() stands it on the ground facing the camera, face()
// turns it to the camera about its middle, ground() lays it flat. Times are in seconds from the
// effect's start; T is its length. cl clamps, ss is a smooth step, h1 a fixed random number, fbm noise.
#include "hd2d/hd2d.h"
#include "core/gb.h"
#include "hd2d/battle_fx.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "hd2d/battle_ahead.h"
BattleFx battle_fx = {.zoom = 1, .dim = 1, .cards = 1, .names = 1};
#define PI 3.14159265f
// Plain attacks as this file draws them (the dash, the hit, criticals, dodges, the numbers): on. At 0 the
// scene's own small lunge and flash, as before.
#ifndef ATTACK_MOVES
#define ATTACK_MOVES 1
#endif

static const float UY = .7193f, UZ = -.6947f;
static float cl(float x, float a, float b) { return x < a ? a : x > b ? b : x; }
static float ss(float a, float b, float x) {
  x = cl((x - a) / (b - a), 0, 1);
  return x * x * (3 - 2 * x);
}
static uint32_t hs(uint32_t a) {
  a ^= a >> 16;
  a *= 0x7feb352d;
  a ^= a >> 15;
  a *= 0x846ca68b;
  return a ^ a >> 16;
}
static float h1(int a, int b) { return (hs(a * 7919u + b * 104729u + 17) & 0xffff) / 65535.f; }
static float NT[256][256];
static float vn(float x, float y, int s) {
  static bool made;
  if (!made) {
    made = 1;
    for (int j = 0; j < 256; j++)
      for (int i = 0; i < 256; i++) NT[j][i] = h1(i, j);
  }
  int ix = (int)(x + 4096) - 4096, iy = (int)(y + 4096) - 4096;
  float fx = x - ix, fy = y - iy;
  fx = fx * fx * (3 - 2 * fx);
  fy = fy * fy * (3 - 2 * fy);
  int i = (ix + s * 57) & 255, k = (i + 1) & 255;
  const float *p = NT[iy & 255], *q = NT[(iy + 1) & 255];
  float a = p[i] + (p[k] - p[i]) * fx, b = q[i] + (q[k] - q[i]) * fx;
  return a + (b - a) * fy;
}
static float fbm(float x, float y, int s) {
  return vn(x, y, s) * .55f + vn(x * 2.1f, y * 2.1f, s + 3) * .3f + vn(x * 4.3f, y * 4.3f, s + 5) * .15f;
}
typedef struct {
  int x, y, w, h;
} R;
static R canvas(int w, int h) {
  if (!battle_fx.cx) battle_fx.cx = battle_fx.cy = 1;
  if (battle_fx.cx + w + 1 > BATTLE_FX_W - 1) {
    battle_fx.cx = 1;
    battle_fx.cy += battle_fx.rowh + 1;
    battle_fx.rowh = 0;
  }
  R r = {battle_fx.cx, battle_fx.cy, w, h};
  if (r.y + h > BATTLE_FX_H) {
    r.w = r.h = 0;
    return r;
  }
  battle_fx.cx += w + 1;
  if (h > battle_fx.rowh) battle_fx.rowh = h;
  return r;
}
static void px(R r, int x, int y, uint32_t rgb, int a) {
  if (x < 0 || y < 0 || x >= r.w || y >= r.h || a <= 0) return;
  battle_fx.px[(r.y + y) * BATTLE_FX_W + r.x + x] = (rgb >> 16 & 255) | (rgb & 0xff00) | (rgb & 255) << 16 | (uint32_t)a << 24;
} // y up from the foot
static void vert(int k, float x, float y, float z, float u, float v, float r, float g, float b, float a) {
  if (battle_fx.n[k] >= BATTLE_FX_VERTS) return;
  battle_fx.v[k][battle_fx.n[k]++] = (BattleFxVertex){{x, y, z}, u, v, {r, g, b, a}};
}
static void quad(int k, const float p[4][3], float u0, float v0, float u1, float v1, uint32_t c, float a) {
  static const int o[6] = {0, 1, 2, 0, 2, 3};
  float uv[4][2] = {{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}};
  for (int i = 0; i < 6; i++)
    vert(k, p[o[i]][0], p[o[i]][1], p[o[i]][2], uv[o[i]][0], uv[o[i]][1], (c >> 16 & 255) / 255.f, (c >> 8 & 255) / 255.f,
         (c & 255) / 255.f, a);
}
static void card(R r, float x, float y, float z, float a, int k) {
  x = floorf(x - r.w / 2.f) + .0f;
  float p[4][3] = {{x, y, z}, {x + r.w, y, z}, {x + r.w, y + UY * r.h, z + UZ * r.h}, {x, y + UY * r.h, z + UZ * r.h}};
  quad(k, p, r.x / (float)BATTLE_FX_W, r.y / (float)BATTLE_FX_H, (r.x + r.w) / (float)BATTLE_FX_W,
       (r.y + r.h) / (float)BATTLE_FX_H, 0xffffff, a);
}
static void ground(R r, float x, float y, float z, float a, int k) {
  float w = r.w / 2.f, h = r.h / 2.f;
  float p[4][3] = {{x - w, y + .35f, z + h}, {x + w, y + .35f, z + h}, {x + w, y + .35f, z - h}, {x - w, y + .35f, z - h}};
  quad(k, p, r.x / (float)BATTLE_FX_W, r.y / (float)BATTLE_FX_H, (r.x + r.w) / (float)BATTLE_FX_W,
       (r.y + r.h) / (float)BATTLE_FX_H, 0xffffff, a);
}
// a square of s pixels facing the camera, its middle at height y over (x, z)
static void dot(float x, float y, float z, float s, uint32_t c, float a, int k) {
  s /= 2;
  float p[4][3] = {{x - s, y - UY * s, z - UZ * s},
                   {x + s, y - UY * s, z - UZ * s},
                   {x + s, y + UY * s, z + UZ * s},
                   {x - s, y + UY * s, z + UZ * s}};
  quad(k, p, -1, -1, -1, -1, c, a);
}
static void glow(float x, float y, float z, float r, uint32_t c, float a) {
  a *= .3f;
  float p[4][3] = {{x - r, y - UY * r, z - UZ * r},
                   {x + r, y - UY * r, z - UZ * r},
                   {x + r, y + UY * r, z + UZ * r},
                   {x - r, y + UY * r, z + UZ * r}};
  quad(1, p, 2, 0, 4, 2, c, a);
}
static void gglow(float x, float y, float z, float r, uint32_t c, float a) {
  a *= .2f;
  float p[4][3] = {{x - r, y + .3f, z + r}, {x + r, y + .3f, z + r}, {x + r, y + .3f, z - r}, {x - r, y + .3f, z - r}};
  quad(1, p, 2, 0, 4, 2, c, a);
}
static int nl;
static void light(float x, float y, float z, float r, uint32_t c, float a) {
  if (nl >= 4 || a <= 0) return;
  float *p = battle_fx.lp[nl], *q = battle_fx.lc[nl++];
  p[0] = x;
  p[1] = y;
  p[2] = z;
  p[3] = r;
  q[0] = (c >> 16 & 255) / 255.f * a;
  q[1] = (c >> 8 & 255) / 255.f * a;
  q[2] = (c & 255) / 255.f * a;
  q[3] = 1;
}
static const uint32_t FIRE0[5] = {0x8e1a0a, 0xd8380e, 0xf8801a, 0xffcc40, 0xfff4c0};
static const uint32_t SMOKE[4] = {0x2c2430, 0x463a44, 0x6a5a5c, 0x8e7c76};
static const uint32_t ICE0[5] = {0x2a5cae, 0x4f9be0, 0x8ed2f8, 0xcdf1ff, 0xffffff};
static const uint32_t BOLT0[4] = {0xe09010, 0xffc830, 0xfff29a, 0xffffff};
static const uint32_t WIND0[4] = {0x7462cc, 0xaea0f4, 0xdcd4ff, 0xffffff};
static const uint32_t GOLD[4] = {0x1c9a80, 0x58e0c0, 0xb8fff0, 0xffffff};

// palettes an effect can be drawn in other than its own
static const uint32_t PALE[5] = {0x3a62b0, 0x6fa8e8, 0xb4dcff, 0xe6f6ff, 0xffffff},
                      HELL[5] = {0x1c0a3a, 0x4a1a8c, 0x8a34d8, 0xd07cff, 0xf8dcff},
                      ARCANE[5] = {0x2a1a7a, 0x5a3ce0, 0x9a8cff, 0xe0d8ff, 0xffffff},
                      HOLY[5] = {0x9a5a10, 0xe89a20, 0xffd050, 0xfff2b0, 0xffffff},
                      SAND[4] = {0x8a6428, 0xc89a4c, 0xecd08c, 0xfff0c8}, SNOW[4] = {0x5a90d0, 0x9cd0f4, 0xdaf2ff, 0xffffff},
                      DARK[4] = {0x2a0e44, 0x5c2488, 0xa04cd0, 0xe4a8ff}, HB[4] = {0x3a1080, 0x8a34e8, 0xdca0ff, 0xffffff},
                      STEEL[4] = {0x6a7a90, 0xaebccc, 0xe8f0f8, 0xffffff};
static const uint32_t *FIRE = FIRE0, *BOLT = BOLT0, *WIND = WIND0, *ICE = ICE0;
static uint32_t FG = 0xff7a20, FG2 = 0xff6a18, WG = 0xb4a4ff, XG = 0xffb060;
static void sparks(float x, float y, float z, float t, int n, int seed, const uint32_t *pal, int np, float rad, float rise,
                   float life) {
  for (int i = 0; i < n; i++) {
    float b = h1(i, seed), t0 = h1(i, seed + 1) * life, tt = fmodf(t + life - t0, life) / life;
    if (t - t0 < 0) continue;
    float a = h1(i, seed + 2) * 2 * PI, r = rad * (.3f + .7f * b);
    float X = x + cosf(a) * r + sinf(t * 5 + i) * 1.6f, Z = z + sinf(a) * r * .6f, Y = y + tt * rise * (.6f + .7f * b);
    int c = np - 1 - (int)(tt * np);
    dot(roundf(X), Y, Z, b > .65f ? 2 : 1, pal[c < 0 ? 0 : c], 1, 0);
  }
}
static void burst(float x, float y, float z, float t, int n, int seed, const uint32_t *pal, int np, float sp, float up,
                  float life) {
  if (t < 0 || t > life) return;
  for (int i = 0; i < n; i++) {
    float a = h1(i, seed) * 2 * PI, s = sp * (.35f + .65f * h1(i, seed + 1)), u = up * (.3f + .7f * h1(i, seed + 2)),
          l = life * (.5f + .5f * h1(i, seed + 3));
    if (t > l) continue;
    float Y = y + u * t - 150 * t * t;
    if (Y < y) Y = y;
    float k = t / l;
    int c = np - 1 - (int)(k * np);
    dot(roundf(x + cosf(a) * s * t), Y + 1, z + sinf(a) * s * t * .7f, h1(i, seed + 4) > .6f ? 3 : 2, pal[c < 0 ? 0 : c], 1, 0);
  }
}
static void ring(float x, float y, float z, float r, float w, uint32_t c, float a, bool dither) {
  if (r < 2 || a <= 0) return;
  int n = (int)r + 3;
  R q = canvas(n * 2, n * 2);
  for (int j = 0; j < q.h; j++)
    for (int i = 0; i < q.w; i++) {
      float d = hypotf(i - n + .5f, j - n + .5f);
      float e = 1 - fabsf(d - r) / w;
      if (e > 0 && (!dither || e > .5f || ((i + j) & 1))) px(q, i, j, c, 255);
    }
  ground(q, x, y, z, a * .75f, 0);
}
// a column of flames: w across, h high, e 0..1 how strong; twist: the big one turns
static void flame(float x, float y, float z, int w, int h, float t, float e, int seed, float twist, float a) {
  if (e <= 0) return;
  R r = canvas(w + 10, h + 4);
  for (int j = 0; j < r.h; j++)
    for (int i = 0; i < r.w; i++) {
      float v = (float)j / h, cx = (i - r.w / 2.f + .5f) / (w / 2.f);
      cx += .16f * sinf(v * 7 - t * 9 + seed) * v + twist * .28f * sinf(v * 9 - t * 13);
      float env = twist > 0 ? (.80f - .20f * sinf(v * PI) + .35f * v * v)
                            : (.95f * (1 - v * .95f) * (.55f + .9f * ss(0, .25f, v)) + .18f);
      env *= .55f + .45f * e;
      float n = fbm(i * .17f + seed * 9 + twist * sinf(v * 5 - t * 8) * 1.5f, j * .10f - t * (twist > 0 ? 9 : 7), seed);
      float d = 1 - fabsf(cx) / env;
      float top = 1 - v / (e + .02f);
      float q = d * 1.15f + (n - .5f) * 1.9f + .08f;
      q = fminf(q, top * 3.2f + (n - .5f) * 1.6f);
      if (twist > 0) q -= .28f * (sinf(v * 16 - t * 20 + cx * 3) > .55f);
      if (q < .12f || j < cx * cx * w * .2f) continue;
      int c = q < .30f ? 0 : q < .58f ? 1 : q < .96f ? 2 : q < 1.38f ? 3 : 4;
      px(r, i, j, FIRE[c], 255);
    }
  card(r, x, y, z, a, 0);
}
static void scorch(float x, float y, float z, float r, float a, uint32_t c) {
  int n = r;
  R q = canvas(n * 2, n * 2);
  for (int j = 0; j < q.h; j++)
    for (int i = 0; i < q.w; i++) {
      float d = hypotf(i - n + .5f, (j - n + .5f)) / n;
      float e = 1 - d + (fbm(i * .2f, j * .2f, 4) - .5f) * .7f;
      if (e > .35f || (e > .2f && ((i + j) & 1))) px(q, i, j, c, 255);
    }
  ground(q, x, y, z, a, 0);
}
static float TW = 23;
static void fx_fire(float x, float y, float z, int tier, float t, float T) {
  float e = ss(0, .18f, t) * (1 - ss(T - .3f, T - .02f, t));
  static const int Wd[] = {18, 28, 34}, Hd[] = {30, 46, 70};
  int w = Wd[tier], h = Hd[tier];
  scorch(x, y, z, w * .75f, .55f * ss(.1f, .4f, t) * (1 - ss(T, T + .6f, t)), 0x24100c);
  float fl = .88f + .12f * sinf(t * 41) * sinf(t * 23);
  if (e > 0) {
    gglow(x, y, z, w * 1.9f, FG2, .62f * e * fl);
    if (tier == 2) {
      flame(x, y, z - 6, w + 10, h - 6, t + .4f, e, 3, 1, 1);
    } else if (tier)
      flame(x - 5, y, z - 4, w - 8, h - 10, t + .3f, e * .9f, 5, 0, 1);
    if (tier < 2)
      flame(x, y, z + 3, w, h, t, e, 1, 0, 1);
    else {
      flame(x, y, z + 3, w, h, t, e, 1, 1, .96f);
      for (int k = 0; k < 9; k++) {
        float a = k * 2 * PI / 9 + t * 1.6f;
        float X = x + cosf(a) * TW, Z = z + sinf(a) * TW * .65f;
        flame(X, y, Z + 1, 11, 17 + 4 * (k % 3), t * 1.1f + k, e, k + 11, 0, 1);
      }
    }
    glow(x, y + h * .33f, z + 4, h * .95f, FG, .36f * e * fl);
    light(x, y + h * .3f, z + 4, 60 + h * 1.1f, FG, (1.0f + .35f * tier) * e * fl);
  }
  if (t < T) sparks(x, y + 4, z + 5, t, 14 + tier * 16, 40, FIRE, 5, w * .75f, h * 1.25f, .75f);
}
static void fx_wall(float cx, float y, float z, float half, int tier, float t,
                    float T) { // Firebal line: rolls across the enemies
  float hh = 24 + 10 * tier;
  for (int k = 0; k < 2; k++)
    for (float X = -half; X <= half; X += 13) {
      float d = (X + half) / (2 * half + 1) * .38f, e = ss(d, d + .16f, t) * (1 - ss(T - .42f + d * .7f, T - .1f + d * .3f, t));
      flame(cx + X + k * 6, y, z + (k ? 5 : -6), 19, hh * (k ? .82f : 1.05f) * (.85f + .3f * h1(X, k)), t + X * .1f + k, e,
            (int)(X + 99) / 13 + k * 7, 0, 1);
    }
  float e = ss(.05f, .3f, t) * (1 - ss(T - .4f, T, t));
  for (int k = -1; k < 2; k++) {
    light(cx + k * half * .8f, y + 12, z + 6, 80, FG, .36f * e);
    gglow(cx + k * half * .8f, y, z, 44, FG2, .5f * e);
    glow(cx + k * half * .8f, y + 10, z + 7, 42, FG, .25f * e);
  }
  if (t < T) sparks(cx, y + 3, z + 6, t, 60, 61, FIRE, 5, half, hh * 1.7f, .8f);
}
static void fx_bang(float x, float y, float z, int tier, float t, float T) {
  float R0 = 17 + 9 * tier;
  float pre = 1 - ss(.16f, .2f, t);
  if (t < .2f) {
    float q = t / .2f, R1 = (8 + 5 * tier) * (1.15f - q * .85f);
    int n = R1 + 2;
    R r = canvas(n * 2, n * 2);
    for (int j = 0; j < n * 2; j++)
      for (int i = 0; i < n * 2; i++) {
        float d = hypotf(i - n + .5f, j - n + .5f) / R1;
        if (d < 1) px(r, i, j, d < .55f ? 0xffffff : d < .8f ? FIRE[4] : FIRE[3], d > .9f ? 200 : 255);
      }
    card(r, x, y + 13 - n * UY, z + 6, 1, 0); // light gathers into a ball and is pressed together
    for (int i = 0; i < 30; i++) {
      float a = h1(i, 5) * 2 * PI, r2 = R0 * 1.8f * (1 - q) * (.5f + h1(i, 6) * .5f);
      dot(roundf(x + cosf(a) * r2), y + 13 + sinf(a) * r2 * .7f, z + 4, 2, i & 1 ? FIRE[4] : 0xffffff, 1, 0);
    }
    glow(x, y + 13, z + 7, 22 + 6 * tier, FIRE[3], .8f * pre);
    light(x, y + 10, z, 60 + 8 * tier, FIRE[4], .7f);
    return;
  }
  float q = t - .2f, L = T - .2f;
  scorch(x, y, z, R0 * 1.25f, .6f * (1 - ss(T, T + .6f, t)), 0x1c1210);
  for (int b = 0; b < 1 + tier * 2; b++) {
    float tb = q - b * .09f;
    if (tb < 0) continue;
    float ox = b ? cosf(b * 2.4f) * R0 * .75f : 0, oy = b ? sinf(b * 2.4f) * R0 * .25f + 5 : 0, oz = b ? (b & 1 ? 3 : -5) : 0;
    float rr = fmaxf(1.5f, (b ? .68f : 1) * R0 * (1 - expf(-tb * 11)) * (1 + tb * .25f));
    int n = rr + 4;
    if (n > 70) n = 70;
    R r = canvas(n * 2, n * 2);
    float cool = tb / (L * .75f);
    static float G1[80][80], G2[80][80];
    int gw = r.w / 2 + 2, gh = r.h / 2 + 2; // the noise at half size, smoothed between
    for (int j = 0; j < gh && j < 80; j++)
      for (int i = 0; i < gw && i < 80; i++) {
        float dx = (2 * i - n + .5f) / rr, dy = (2 * j - n + .5f) / rr;
        if (dx * dx + dy * dy > 2) {
          G1[j][i] = G2[j][i] = 0;
          continue;
        }
        float nn = fbm(dx * 3 + 7 * b + 3, dy * 3 - tb * 2.2f + 9, b + 2);
        G1[j][i] = nn;
        G2[j][i] = (nn - .5f) * .55f + .05f * sinf(atan2f(dy, dx) * 7 + b);
      }
    for (int j = 0; j < r.h; j++)
      for (int i = 0; i < r.w; i++) {
        float dx = (i - n + .5f) / rr, dy = (j - n + .5f) / rr, d = dx * dx + dy * dy;
        if (d > 1.6f) continue;
        d = sqrtf(d);
        int I = i >> 1, J = j >> 1;
#define AT(G)                                                                                                                    \
  (i & 1   ? (j & 1 ? (G[J][I] + G[J][I + 1] + G[J + 1][I] + G[J + 1][I + 1]) * .25f : (G[J][I] + G[J][I + 1]) * .5f)            \
   : j & 1 ? (G[J][I] + G[J + 1][I]) * .5f                                                                                       \
           : G[J][I])
        float nn = AT(G1), edge = 1 - d + AT(G2);
        if (edge < .06f) continue;
        float heat = (edge * .55f + (nn - .38f) * 1.5f + .75f) - cool * 1.75f;
        if (cool > .55f && nn < (cool - .55f) * 1.35f) continue;
        uint32_t c = heat > 1.2f   ? FIRE[4]
                     : heat > .76f ? FIRE[3]
                     : heat > .5f  ? FIRE[2]
                     : heat > .28f ? FIRE[1]
                     : heat > .12f ? FIRE[0]
                                   : SMOKE[(int)cl(nn * 5 - .6f, 0, 3)];
        if (edge < .13f && heat < .76f) c = heat > .28f ? FIRE[0] : 0x1e1822;
        px(r, i, j, c, 255);
      }
    card(r, x + ox, y + 5 + oy - n * UY + R0 * .3f + tb * 6, z + 6 + oz + n * .0f, 1 - ss(L * .8f, L, q), 0);
  }
  float f = expf(-q * 7);
  glow(x, y + 14, z + 9, R0 * 3.4f, XG, .4f * f);
  light(x, y + 14, z + 4, 70 + R0 * 2.6f, XG, 1.0f * expf(-q * 3.4f));
  ring(x, y, z, R0 * .6f + q * 165, 4 - q * 3, FIRE[3], cl(1 - q * 2.1f, 0, 1), 1);
  burst(x, y + 5, z + 5, q, 26 + tier * 16, 70, FIRE, 5, 95 + tier * 20, 95, .85f);
}
static float WX = 0;
static int COL = 0;
static uint32_t DB = 0;
static void fx_wind(float x, float y, float z, int tier, float t, float T) {
  float e = ss(0, .25f, t) * (1 - ss(T - .3f, T, t));
  if (e <= 0) return;
  int H = COL ? 100 : 38 + 14 * tier;
  float Rm = 11 + 5 * tier + WX;
  for (int j = 0; j < H * e; j += 1) {
    float v = (float)j / H;
    float r = COL ? (Rm * (.85f + .35f * v * v)) : (3 + Rm * powf(v, .8f)) * (.75f + .25f * e);
    float ox = sinf(v * 5 - t * 7) * 3 * v;
    int n = 7 + r * .9f;
    float sq = WX > 0 ? .45f : .75f;
    for (int i = 0; i < n; i++) {
      float a = i * 2 * PI / n + t * (13 - 5 * v) + v * 9;
      float band = sinf(a * 1.0f - t * 3 + v * 22);
      if (band < -.15f) continue;
      float X = x + ox + cosf(a) * r, Z = z + sinf(a) * r * sq;
      float fr = sinf(a) * .5f + .5f;
      int c = band > .93f ? 3 : band > .6f ? 2 : band > .2f ? 1 : 0;
      dot(roundf(X), y + j * UY + 1, Z + j * UZ * .0f + (fr > .5f ? 2 : -3), band > .6f ? 3 : 2, WIND[c], .45f + .5f * fr, 0);
    }
  }
  for (int i = 0; i < 18 + tier * 8; i++) {
    float a = h1(i, 8) * 2 * PI + t * 9, v = fmodf(h1(i, 9) + t * .7f, 1), r = Rm * (.8f + v * .9f) + 4;
    dot(roundf(x + cosf(a) * r), y + v * H * .8f, z + sinf(a) * r * .75f, 2, DB ? DB : i % 4 ? 0xf0ecff : 0x9a7858, e, 0);
  }
  for (int k = 0; k < 3; k++) {
    float q = fmodf(t * 1.6f + k / 3.f, 1);
    ring(x, y, z, Rm * (.7f + q * 1.6f), 2.2f, WIND[2], (1 - q) * .6f * e, 1);
  }
  light(x, y + H * .3f, z, 75 + H * .5f, WG, .5f * e);
  glow(x, y + H * .35f, z + 5, H * .7f, WG, .14f * e);
}
static void crystal(float x, float y, float z, int w, int h, float lean, float grow, float a) {
  int hh = h * grow;
  if (hh < 2) return;
  int pad = fabsf(lean) * h + 3;
  R r = canvas(w + pad * 2, h + 2);
  for (int j = 0; j < hh; j++) {
    float v = (float)j / h;
    float tip = .72f;
    float hw = v < tip ? w / 2.f * (.78f + .22f * v / tip) : w / 2.f * (1 - v) / (1 - tip);
    float c0 = r.w / 2.f + lean * j;
    for (int i = 0; i < r.w; i++) {
      float d = i + .5f - c0;
      if (fabsf(d) > hw) continue;
      float s = d / (hw + .01f);
      int c = s < -.45f ? 3 : s < .05f ? 2 : s < .6f ? 1 : 0;
      if (v >= tip && s < 0) c = 4;
      if (fabsf(d) > hw - 1) c = s < 0 ? 4 : 0;
      if (fabsf(s + .2f) < .12f && (j % 9) < 4) c = 4;
      px(r, i, j, ICE[c], 235);
    }
  }
  card(r, x, y, z, a, 0);
}
static void fx_ice(float x, float y, float z, int tier, float t, float T) {
  static const float P[13][5] = {{0, 7, 14, 36, 0},     {-11, 4, 10, 25, -.22f}, {11, 4, 10, 27, .24f}, {-5, -8, 12, 33, -.1f},
                                 {7, -8, 11, 30, .13f}, {-19, 0, 8, 18, -.38f},  {19, 1, 8, 17, .4f},   {-14, 10, 7, 13, -.3f},
                                 {14, 11, 7, 14, .3f},  {-26, -5, 7, 14, -.45f}, {27, -5, 7, 15, .45f}, {0, -13, 12, 41, .03f},
                                 {4, 14, 7, 10, .1f}};
  int n = tier == 0 ? 5 : tier == 1 ? 9 : 13;
  float s = .72f + .2f * tier;
  float out = 1 - ss(T - .12f, T - .02f, t);
  float g = ss(.02f, .35f, t);
  {
    int q = 17 + 9 * tier;
    R r = canvas(q * 2, q * 2);
    for (int j = 0; j < r.h; j++)
      for (int i = 0; i < r.w; i++) {
        float d = hypotf(i - q + .5f, j - q + .5f) / q;
        float a = atan2f(j - q + .5f, i - q + .5f);
        float e = g * 1.02f - d + .14f * fabsf(sinf(a * 4)) * (1 - d) + (vn(i * .3f, j * .3f, 2) - .5f) * .35f;
        if (e > 0) px(r, i, j, e < .07f ? ICE[4] : vn(i * .5f, j * .5f, 7) > .62f ? ICE[3] : ICE[2], 210);
      }
    ground(r, x, y, z, .85f * (1 - ss(T, T + .6f, t)), 0);
  }
  if (t < T - .1f) {
    for (int pass = 0; pass < 2; pass++)
      for (int i = 0; i < n; i++) {
        if ((P[i][1] > 0) != pass) continue;
        float d = .06f + i * .028f;
        float gr = ss(d, d + .13f, t);
        gr *= 1 + .12f * sinf(cl((t - d - .13f) * 18, 0, PI));
        crystal(x + P[i][0] * s, y, z + P[i][1] * .8f, P[i][2] * s, P[i][3] * s, P[i][4], cl(gr, 0, 1), 1);
      }
  } else
    burst(x, y + 12, z + 6, t - (T - .1f), 50 + tier * 25, 90, ICE, 5, 85, 85, .7f);
  for (int i = 0; i < 16 + tier * 14; i++) {
    float v = fmodf(h1(i, 21) + t * .55f, 1);
    dot(roundf(x + (h1(i, 22) - .5f) * (50 + tier * 30) + sinf(t * 3 + i) * 4), y + (1 - v) * 46, z + (h1(i, 23) - .5f) * 30 + 6,
        h1(i, 24) > .75f ? 2 : 1, 0xffffff, .9f * out * ss(0, .2f, t), 0);
  }
  float tw = .85f + .15f * sinf(t * 17);
  light(x, y + 14, z + 6, 62 + 22 * tier, 0x80c8ff, .8f * g * out * tw);
  glow(x, y + 14 * s, z + 8, 26 + 16 * tier, 0x68b8ff, .26f * g * out);
}
static void bolt1(float x, float y, float z, float top, int seed, float w, float a) {
  for (int ps = 0; ps < 2; ps++) {
    float X = x, Y = y;
    int seg = 0;
    float tx = x + (h1(seed, 1) - .5f) * 26;
    while (Y < y + top) {
      float ny = Y + 5 + h1(seg, seed) * 7, k = (ny - y) / top,
            nx = x + (tx - x) * k + (h1(seg, seed + 1) - .5f) * 15 * (k < .05f ? .2f : 1);
      int n = ny - Y + fabsf(nx - X) * .7f + 1;
      for (int i = 0; i < n; i++) {
        float q = i / (float)n, px_ = X + (nx - X) * q, py = Y + (ny - Y) * q;
        if (!ps)
          dot(roundf(px_), py, z, w + 3, a > .6f ? BOLT[1] : BOLT[0], a * .9f, 0);
        else
          dot(roundf(px_), py, z + .3f, w, 0xffffff, a, 0);
      }
      if (h1(seg, seed + 2) > .62f && w > 1) {
        float bx = nx, by = ny, di = h1(seg, seed + 3) > .5f ? 1 : -1;
        for (int i = 0; i < 13; i++) {
          bx += di * (.6f + h1(i, seed + seg));
          by -= 1.3f;
          if (by < y) break;
          dot(roundf(bx), by, z, ps ? 1.5f : 3.5f, ps ? 0xffffff : BOLT[0], a * .9f, 0);
        }
      }
      X = nx;
      Y = ny;
      seg++;
    }
  }
}
static float BG = 1;
static float fx_bolt(float x, float y, float z, int tier, float t, float T) {
  int hits = 2 + tier;
  float fl = 0;
  for (int k = 0; k < hits; k++) {
    float t0 = .06f + k * (T - .5f) / hits, q = t - t0;
    if (q < 0 || q > .42f) continue;
    float a = q < .05f ? 1 : q < .09f ? .35f : q < .17f ? 1 : 1 - (q - .17f) / .25f;
    int sd = k * 31 + (q < .09f ? 0 : 7);
    float ox = k ? (h1(k, 77) - .5f) * (16 + 8 * tier) : 0;
    for (int m = 0; m <= (tier == 2); m++)
      bolt1(x + ox + (m ? (k & 1 ? 9 : -9) : 0), y, z + 3 - m * 6, 125, sd + m * 13, tier == 2 ? (m ? 1 : 2.5f) : tier + 1.f, a);
    fl = fmaxf(fl, a * expf(-q * 5));
    glow(x + ox, y + 4, z + 5, 20 + 12 * tier, BOLT[1], .35f * a * BG);
    ring(x + ox, y, z, 4 + q * 95, 2.5f, BOLT[2], cl(1 - q * 2.6f, 0, 1), 1);
    burst(x + ox, y + 2, z + 5, q, 14 + tier * 9, 100 + k, BOLT, 4, 85, 60, .4f);
    for (int i = 0; i < 5 + tier * 3; i++) {
      float an = h1(i, k + 50) * 2 * PI, l = (8 + tier * 7) * (.5f + h1(i, k + 51) * .6f);
      for (int j = 0; j < l; j++)
        dot(roundf(x + ox + cosf(an) * (j + 3) + (h1(j, i + (int)(t * 30)) - .5f) * 4), y + .5f, z + sinf(an) * (j + 3) * .8f,
            1.5f, BOLT[2], a, 0);
    }
  }
  light(x, y + 20, z, 95 + 25 * tier, BOLT[1], (1.0f * fl + .15f) * BG);
  return fl;
}
static void fx_heal(float x, float y, float z, int tier, float t, float T) {
  float e = ss(0, .2f, t) * (1 - ss(T - .35f, T, t));
  if (e <= 0) return;
  int w = 26, h = 46;
  {
    R r = canvas(w, h);
    for (int j = 0; j < h; j++)
      for (int i = 0; i < w; i++) {
        float c = fabsf(i - w / 2 + .5f) / (w / 2.f),
              q = (.55f + .45f * sinf(i * 1.7f + t * 4)) * (1 - c * c) * (1 - (float)j / h);
        int l = q * 5;
        px(r, i, j, l > 2 ? 0xc8fff0 : 0x48d8b4, l * 38);
      }
    card(r, x, y, z - 3, e * .8f, 0);
  }
  for (int k = 0; k < 3; k++) {
    float q = fmodf(t * .95f + k / 3.f, 1);
    int n = 17;
    R r = canvas(n * 2, n * 2);
    for (int j = 0; j < r.h; j++)
      for (int i = 0; i < r.w; i++) {
        float d = hypotf(i - n + .5f, j - n + .5f);
        if (fabsf(d - 13) < 1.1f) px(r, i, j, GOLD[2], 255);
      }
    float a = (1 - q) * e;
    ground(r, x, y + q * 30, z, a * .9f, 0);
  }
  for (int i = 0; i < 22; i++) {
    float v = fmodf(h1(i, 31) + t * .8f, 1), a = h1(i, 32) * 2 * PI + t * 1.4f, r = 9 + 6 * h1(i, 33);
    float X = roundf(x + cosf(a) * r), Y = y + v * 42, Z = z + sinf(a) * r * .8f + (sinf(a) > 0 ? 3 : -3);
    uint32_t c = GOLD[(int)(1 + 2.9f * h1(i, 34))];
    float al = e * (1 - v * v);
    if (i % 4 == 0) {
      dot(X, Y, Z, 2, 0xffffff, al, 0);
      dot(X - 2, Y, Z, 2, c, al, 0);
      dot(X + 2, Y, Z, 2, c, al, 0);
      dot(X, Y + 2 * UY, Z + 2 * UZ, 2, c, al, 0);
      dot(X, Y - 2 * UY, Z - 2 * UZ, 2, c, al, 0);
    } else
      dot(X, Y, Z, i % 3 ? 1 : 2, c, al, 0);
  }
  gglow(x, y, z, 30, 0x38e0b0, .3f * e);
  glow(x, y + 12, z + 3, 30, 0x70ffd8, .08f * e);
  light(x, y + 12, z + 4, 55, 0x70ffd8, .4f * e);
}
static void arrow(float x, float y, float z, bool up, uint32_t c0, uint32_t c1, float a) {
  R r = canvas(11, 9);
  for (int j = 0; j < 9; j++)
    for (int i = 0; i < 11; i++) {
      int yy = up ? j : 8 - j, d = abs(i - 5);
      if (yy <= 8 - d && yy >= 8 - d - 4 && yy >= 0 && 8 - d - 4 <= yy)
        px(r, i, j, yy == 8 - d || yy == 8 - d - 4 ? c0 : c1, 255);
    }
  card(r, x, y, z, a, 0);
}
static void fx_cloud(float x, float y, float z, bool sleep, float t, float T) {
  static const uint32_t SL[4] = {0x2c58a8, 0x5894e0, 0x9cccfa, 0xe6f6ff}, PO[4] = {0x4a0c5c, 0x8c1c90, 0xc840b8, 0xf09ce0};
  const uint32_t *C = sleep ? SL : PO;
  float e = ss(0, .25f, t) * (1 - ss(T - .3f, T, t));
  for (int k = 0; k < 9; k++) {
    float a = k * 2 * PI / 9 + t * .9f, rr = 15,
          s = (6 + 3 * h1(k, 3) + sinf(t * 3 + k)) * (sinf(a) > .2f ? .62f : 1) * (sleep ? .72f : 1);
    float X = x + cosf(a) * rr, Z = z + sinf(a) * rr * .7f;
    int n = s + 2;
    if (k > 8) break;
    R r = canvas(n * 2, n * 2);
    for (int j = 0; j < n * 2; j++)
      for (int i = 0; i < n * 2; i++) {
        float dx = (i - n + .5f) / s, dy = (j - n + .5f) / s,
              d = hypotf(dx, dy) + (vn(i * .4f + k, j * .4f + t * 2, k) - .5f) * .35f;
        if (d > 1) continue;
        float l = -dx * .5f + dy * .7f + .2f;
        px(r, i, j, C[l > .55f ? 3 : l > .15f ? 2 : l > -.3f ? 1 : 0], 225);
      }
    card(r, X, y + 2 + 3 * sinf(t * 2 + k) + (sinf(a) > .2f ? -3 : (k % 3) * 2 + (sleep ? -2 : 4)), Z + (sinf(a) > 0 ? 4 : -6), e,
         0);
  }
  if (sleep)
    for (int k = 0; k < 3; k++) {
      float q = fmodf(t * .7f + k / 3.f, 1);
      int s = 5 + q * 4;
      R r = canvas(s + 1, s + 1);
      for (int i = 0; i <= s; i++) {
        px(r, i, 0, 0xffffff, 255);
        px(r, i, s, 0xffffff, 255);
        px(r, i, i, 0xffffff, 255);
        if (s > 6) {
          px(r, i, 1, 0xbcb0f0, 255);
          px(r, i, s - 1, 0xbcb0f0, 255);
        }
      }
      card(r, x + 6 + q * 12 + sinf(q * 7) * 3, y + 16 + q * 20, z + 6, e * (1 - q * q), 0);
    }
  light(x, y + 8, z + 3, 50, C[2], .45f * e);
  gglow(x, y, z, 30, C[1], .35f * e);
}
static float SM = 1;
static void fx_slash(float x, float y, float z, int el, float t, float T) {
  const uint32_t *C = el == 0   ? FIRE + 1
                      : el == 1 ? BOLT
                      : el == 3 ? ICE + 1
                      : el == 4 ? STEEL
                      : el == 5 ? DARK
                      : el == 6 ? HOLY + 1
                      : el == 7 ? SNOW
                                : WIND;
  for (int s = 0; s < 2; s++) {
    float q = (t - .08f - s * .3f) / .42f;
    if (q < 0 || q > 1) continue;
    int n = 32 * SM;
    R r = canvas(n * 2, n * 2);
    float hd = ss(0, .35f, q), tl = ss(.25f, 1, q);
    for (int j = 0; j < n * 2; j++)
      for (int i = 0; i < n * 2; i++) {
        float dx = (i - n + .5f) / SM, dy = -(j - n + .5f) / SM;
        if (s) dx = -dx;
        float cx = dx - 9, cy = dy + 9, d = hypotf(cx, cy), a = (atan2f(cy, cx) / PI + .0f); /* arc upper left */
        float u = (a - .18f) / .85f;
        if (u < 0) continue;
        if (u < tl || u > hd) continue;
        float w = 6.5f * sinf(cl((u - tl) / (hd - tl + .01f), 0, 1) * PI * .5f) * sinf(u * PI * .9f + .25f);
        float e = 1 - fabsf(d - 24) / (w + .01f);
        if (e <= 0) continue;
        px(r, i, j, e > .6f ? 0xffffff : e > .35f ? C[2] : e > .15f ? C[1] : C[0], 255);
      }
    card(r, x, y + 12 - n * UY + 4, z + 8, 1, 0);
    glow(x, y + 10, z + 8, 34, C[1], .2f * (1 - q));
    light(x, y + 10, z + 5, 60, C[1], .62f * (1 - q));
  }
  if (t > .15f) burst(x, y + 9, z + 7, t - .15f, 24, 120, C, 3, 80, 60, .55f);
  if (t > .45f) burst(x, y + 9, z + 7, t - .45f, 24, 130, C, 3, 80, 60, .55f);
  if (el == 0 && t > .3f) fx_fire(x, y, z, 0, t - .3f, T - .3f);
  if (el == 3 && t > .35f) fx_ice(x, y, z, 0, t - .35f, T - .35f);
}
// the caster's sign while its spell is named
// ---- shapes the other Dragon Quest games draw
static const uint32_t GILT[5] = {0xa04c10, 0xe88c18, 0xffc233, 0xffe97c, 0xfffce4},
                      ROSE[4] = {0xb01c48, 0xf0486c, 0xffa0a8, 0xffe0d8},
                      AQUA[4] = {0x1480a8, 0x40c8e8, 0xa4f0fc, 0xffffff}, PINK[4] = {0x8a1470, 0xd428a0, 0xff6cc8, 0xffc4ec},
                      MIAS[4] = {0x4a0c5c, 0x8c1c90, 0xc840b8, 0xf09ce0};
// letters nobody can read, five by five
static const char *const RUNE[8] = {"#...#.#.#...#...#...#####", "###....#..#####.#....#...", "..#...###.#.#.#..#....###",
                                    "#.#.##.#.#.###...#..###..", "####...#..##.##....#.####", "...##..#..####..#...##...",
                                    "#....##...#.#..#..#.#####", ".#.#.#####.#.#..#...##..."};
static bool rune(int k, int i, int j) { return i >= 0 && j >= 0 && i < 5 && j < 5 && RUNE[k & 7][(4 - j) * 5 + i] == '#'; }
// a drawing flat to the camera with its middle at (x, y, z), brought forward so that the ground does not cut it
static void face(R r, float x, float y, float z, float a) {
  float n = r.h / 2.f, k = fmaxf(0, (n * UY - 11) / .6947f + 1);
  card(r, x, y - n * UY + .6947f * k, z - n * UZ + .7193f * k, a, 0);
}
// a ring facing the camera
static void vring(float x, float y, float z, float r, float w, uint32_t c, float a) {
  if (r < 1 || a <= 0) return;
  int n = r + w + 2;
  R q = canvas(n * 2, n * 2);
  for (int j = 0; j < n * 2; j++)
    for (int i = 0; i < n * 2; i++) {
      float d = fabsf(hypotf(i - n + .5f, j - n + .5f) - r);
      if (d < w * .5f)
        px(q, i, j, 0xffffff, 255);
      else if (d < w)
        px(q, i, j, c, 255);
    }
  face(q, x, y, z, a);
}
static void vdisc(float x, float y, float z, float r, uint32_t c0, uint32_t c1, float a) {
  if (r < 1 || a <= 0) return;
  int n = r + 1;
  R q = canvas(n * 2, n * 2);
  for (int j = 0; j < n * 2; j++)
    for (int i = 0; i < n * 2; i++) {
      float d = hypotf(i - n + .5f, j - n + .5f) / r;
      if (d < 1) px(q, i, j, d < .55f ? c0 : c1, 255);
    }
  face(q, x, y, z, a);
}
// rays from a point, all round
static void rays(float x, float y, float z, int R1, float t, uint32_t c, float a) {
  if (a <= 0) return;
  R q = canvas(R1 * 2, R1 * 2);
  for (int j = 0; j < R1 * 2; j++)
    for (int i = 0; i < R1 * 2; i++) {
      float dx = i - R1 + .5f, dy = j - R1 + .5f, d = sqrtf(dx * dx + dy * dy) / R1;
      if (d > 1) continue;
      float an = (atan2f(dy, dx) / PI + 1) * 11, fr = an - floorf(an);
      int k = (int)an;
      float len = .45f + .55f * h1(k, (int)(t * 18)), w = .42f * (1 - d / len);
      if (d > len || fabsf(fr - .5f) > w) continue;
      px(q, i, j, fabsf(fr - .5f) < w * .5f ? 0xffffff : c, d < len * .6f ? 255 : 170);
    }
  face(q, x, y, z, a);
}
static void glint(float x, float y, float z, int r, uint32_t c, float a) {
  if (r < 1 || a <= 0) return;
  R q = canvas(r * 2 + 1, r * 2 + 1);
  for (int j = -r; j <= r; j++)
    for (int i = -r; i <= r; i++) {
      float k = sqrtf(abs(i)) + sqrtf(abs(j)), m = sqrtf(r);
      if (k <= m) px(q, i + r, j + r, k < m * .72f ? 0xffffff : c, 255);
    }
  face(q, x, y, z, a);
}
// a column of light from above
static void shaft(float x, float y, float z, int w, int h, float t, const uint32_t *P, float a) {
  if (a <= 0) return;
  R q = canvas(w, h);
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++) {
      float u = fabsf(i - w / 2.f + .5f) / (w / 2.f), n = vn(i * .6f, t * 14, 3) * .5f;
      float e = 1 - u - n * .5f;
      if (e < .08f) continue;
      px(q, i, j, e > .74f ? 0xffffff : e > .42f ? P[3] : P[2], e > .74f ? 225 : e > .42f ? 185 : 125);
    }
  card(q, x, y, z, a, 0);
}
// fog that hides a whole monster, in clumps
static void haze(float x, float y, float z, int w, int h, const uint32_t *P, float t, float a) {
  if (a <= 0) return;
  R q = canvas(w, h);
  static float G[64][128];
  int gw = w / 2 + 2, gh = h / 2 + 2;
  for (int j = 0; j < gh && j < 64; j++)
    for (int i = 0; i < gw && i < 128; i++) {
      float u = (i * 2 - w / 2.f) / (w / 2.f), v = j * 2.f / h;
      G[j][i] =
          fbm(i * .13f + t * .9f, j * .16f - t * 1.3f, 6) * 1.5f - u * u * .75f - v * v * .65f - .08f - fmaxf(0, .2f - v) * 2.4f;
    }
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++) {
      float g = G[j / 2][i / 2] * .5f + G[(j + 1) / 2][(i + 1) / 2] * .5f;
      if (g < .16f || (g < .24f && ((i + j) & 1))) continue;
      px(q, i, j, P[g > .66f ? 3 : g > .5f ? 2 : g > .33f ? 1 : 0], g > .5f ? 215 : 170);
    }
  card(q, x, y - 3, z, a, 0);
}
// stat up: rose crown, gold light rising. stat down: the same in cold blue, falling
static void fx_mark(float x, float y, float z, bool up, float t, float T) {
  float e = ss(0, .12f, t) * (1 - ss(T - .3f, T, t));
  if (e <= 0) return;
  const uint32_t *P = up ? ROSE : AQUA;
  float g = ss(0, .22f, t) * (.9f + .1f * sinf(t * 15));
  int w = 60, h = 30;
  R r = canvas(w, h);
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++) {
      float dx = (i - w / 2 + .5f) / (w / 2.f), dy = j / (float)h, d = hypotf(dx, dy), an = atan2f(dy, dx) / PI * 9,
            fr = fabsf(an - floorf(an) - .5f) * 2;
      float len = (.62f + .38f * h1((int)an, 5)) * g * (.7f + .3f * fabsf(dx) / (d + .01f));
      if (d > len || an < .25f || an > 8.75f) continue;
      float k = 1 - d / len;
      if (fr > .35f + k * .75f) continue;
      px(r, i, j, k < .12f || fr > .25f + k * .6f ? P[3] : k > .6f ? P[2] : P[1], k > .5f ? 170 : 215);
    }
  card(r, x, y, z + 7, e * .9f, 0);
  for (int k = 0; k < 9; k++) {
    float v = fmodf(t * 1.25f + h1(k, 15), 1);
    if (!up) v = 1 - v;
    float X = roundf(x + (h1(k, 16) - .5f) * 34), a = e * sinf(v * PI);
    int l = 20 + 18 * h1(k, 17);
    R q = canvas(3, l);
    for (int j = 0; j < l; j++) {
      float f = up ? j / (float)l : 1 - j / (float)l;
      px(q, 1, j, f > .7f ? 0xffffff : up ? 0xffd860 : P[2], 80 + 170 * f);
      if (k % 3 == 0) {
        px(q, 0, j, up ? 0xffb030 : P[1], 90 * f);
        px(q, 2, j, up ? 0xffb030 : P[1], 90 * f);
      }
    }
    card(q, X, y + v * 24, z + (k & 1 ? 6 : -5), a, 0);
  }
  for (int k = 0; k < 2; k++) {
    float q = fmodf(t * .95f + k * .5f, 1), v = up ? q : 1 - q;
    arrow(x + (k ? 17 : -17), y + v * 22 + 3, z + 8, up, P[0], P[3], cl(e * sinf(q * PI) * 1.6f, 0, 1));
  }
  ring(x, y, z, 20 + 2 * sinf(t * 9), 2, P[2], e * .8f, 0);
  light(x, y + 8, z + 4, 54, up ? 0xff8060 : P[1], .6f * e);
  gglow(x, y, z, 30, P[1], .35f * e);
}
// StopSpell: four white orbs close on the target and shut it in a blue seal
static void fx_stop(float x, float y, float z, float t, float T) {
  float e = ss(0, .12f, t) * (1 - ss(T - .22f, T, t));
  if (e <= 0) return;
  float c = ss(.45f, .7f, t), r = 20 - 3 * c;
  float p = .5f + .5f * sinf(t * 14);
  if (c > 0) {
    int n = 19;
    R q = canvas(n * 2, n * 2);
    for (int j = 0; j < n * 2; j++)
      for (int i = 0; i < n * 2; i++) {
        float dx = i - n + .5f, dy = j - n + .5f, d = hypotf(dx, dy);
        if (d > 18) continue;
        bool b = d > 16.8f || (d > 8 && d < 10.2f && fabsf(d - 9.2f) < .7f) || (d > 9.5f && fabsf(fabsf(dx) - fabsf(dy)) < 1.1f);
        float an = (atan2f(dy, dx) / PI + 1) * 8 + t * .8f;
        bool u = d > 10.5f && d < 15.5f && rune((int)an, (int)((an - floorf(an)) * 7 - 1), (int)(d - 10.5f));
        px(q, i, j, b ? 0xf0fcff : u ? 0xa8f0ff : 0x2060b0, b ? 225 : u ? 220 : d < 9 ? 45 : 105);
      }
    face(q, x, y + 11, z + 9, e * c);
  }
  for (int k = 0; k < 4; k++) {
    float X = x + (k & 1 ? r : -r), Y = y + 11 + (k & 2 ? r * .72f : -r * .72f);
    float g = ss(k * .07f, k * .07f + .15f, t);
    vdisc(X, Y, z + 10, (3.4f + .6f * p) * g, 0xffffff, 0xa8f0ff, e);
    if (c < 1)
      for (int m = 0; m < 2; m++) vring(X, Y, z + 10, (5 + m * 3.2f) * g, 1, 0x9cecff, e * (1 - c) * (m ? .6f : .9f));
    glow(X, Y, z + 11, 11, 0x90e8ff, .6f * e * g);
  }
  light(x, y + 10, z + 6, 54, 0x80d8ff, .7f * e);
  gglow(x, y, z, 28, 0x60c0ff, .3f * e);
}
// Barrier: a robe of light like silk. MagicWall: a dome with letters round it
static void fx_robe(float x, float y, float z, float half, float t, float T) {
  float e = ss(0, .3f, t) * (1 - ss(T - .3f, T, t));
  if (e <= 0) return;
  int w = 44 + half * 2, h = 40;
  R r = canvas(w, h);
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++) {
      float u = (i + .5f) / w * 2 - 1, v = j / (float)h, W = .78f + .22f * (1 - v), au = fabsf(u) / W;
      if (au > 1) continue;
      float top = 1 - .35f * au * au;
      if (v > top * e) continue;
      float s = vn(u * W * 26 + sinf(v * 3 + t * 2) * .8f, v * 1.2f - t * 1.6f, 4);
      float b = s * (1 - .35f * v);
      uint32_t c = au > .62f ? (b > .62f  ? 0xffffff
                                : b > .4f ? 0xffdce8
                                          : 0xe8b4d4)
                             : (b > .62f  ? 0xffffff
                                : b > .4f ? 0xa8fff4
                                          : 0x48d8e0);
      px(r, i, j, c, (b > .62f ? 205 : b > .4f ? 135 : 70) * (au > .9f ? .6f : 1));
    }
  card(r, x, y, z + 10, 1, 0);
  for (int i = 0; i < 16 + (int)half / 2; i++) {
    float q = fmodf(h1(i, 31) + t * .7f, 1);
    glint(x + (h1(i, 32) - .5f) * w, y + q * 34, z + 11, 1 + 2 * h1(i, 33), 0xa8fff4, e * (1 - q));
  }
  light(x, y + 12, z + 8, 58 + half, 0x90f0f0, .7f * e);
  gglow(x, y, z, 34 + half, 0x60e0e0, .3f * e);
}
static void fx_dome(float x, float y, float z, float t, float T) {
  float e = ss(0, .15f, t) * (1 - ss(T - .25f, T, t));
  if (e <= 0) return;
  float g = ss(0, .35f, t) * .8f;
  int n = 30;
  R r = canvas(n * 2, n + 6);
  for (int j = 0; j < n + 6; j++)
    for (int i = 0; i < n * 2; i++) {
      float dx = i - n + .5f, dy = j - 4, d = hypotf(dx, dy < 0 ? dy * 2 : dy) / g;
      if (d > 29) continue;
      float an = (atan2f(dy, dx) / PI) * 12 + t * 1.6f;
      bool rim = d > 27.2f || fabsf(d - 19) < .8f,
           u = d > 20.5f && d < 26 && rune((int)(an + 40), (int)((an + 40 - floorf(an + 40)) * 7 - 1), (int)(d - 20.7f));
      px(r, i, j,
         rim      ? 0xeaffff
         : u      ? 0xffffff
         : d > 19 ? 0x30b8d8
                  : 0x50d8f0,
         rim      ? 240
         : u      ? 245
         : d > 19 ? 120
                  : 60 + 30 * (d > 15));
    }
  card(r, x, y - 2, z + 11, e, 0);
  for (int i = 0; i < 18; i++) {
    float a = h1(i, 3) * PI, q = fmodf(h1(i, 4) + t * .8f, 1);
    glint(x + cosf(a) * (24 + q * 6), y + sinf(a) * (24 + q * 6) * .9f, z + 12, 1 + 2 * h1(i, 5), 0x90f4ff, e * (1 - q));
  }
  light(x, y + 12, z + 8, 60, 0x70e8ff, .75f * e);
  gglow(x, y, z, 36, 0x50d8f0, .4f * e);
}
// ice drops from above before the spikes rise
static void hail(float cx, float y, float z, float half, int n, float t) {
  for (int k = 0; k < n; k++) {
    float q = (t - k * .24f / n) / .17f;
    if (q < 0 || q > 1.4f) continue;
    float X = roundf(cx + (h1(k, 1) * 2 - 1) * half), Z = z + (h1(k, 2) - .5f) * 20;
    if (q < 1) {
      int w = 5 + 4 * h1(k, 3), h = w * 3;
      R r = canvas(w, h + 34);
      for (int j = 0; j < h; j++) {
        float v = j / (float)h, hw = v < .55f ? w / 2.f * v / .55f : w / 2.f * (1 - (v - .55f) / .45f * .8f);
        for (int i = 0; i < w; i++) {
          float d = i - w / 2.f + .5f;
          if (fabsf(d) <= hw + .2f) px(r, i, j, d < -hw * .2f ? ICE[4] : d < hw * .4f ? ICE[3] : ICE[1], 245);
        }
      }
      for (int j = 0; j < 34; j++) px(r, w / 2, h + j, ICE[3], 150 * (1 - j / 34.f));
      card(r, X, y + 105 * (1 - q), Z + 4, 1, 0);
    } else
      burst(X, y + 1, Z + 5, (q - 1) * .17f, 8, k * 3 + 70, ICE + 1, 4, 60, 50, .12f);
  }
}
// GigaSlash: a gold blade across the whole side, then its lightning
static void blade(float x, float y, float z, float t) {
  float q = t / .55f;
  if (q < 0 || q > 1) return;
  int w = 250, h = q < .35f ? 3 + q * 17 : 9 * (1 - q) + 3;
  float hd = ss(0, .22f, q);
  R r = canvas(w, h * 2);
  for (int j = 0; j < h * 2; j++)
    for (int i = 0; i < w * hd; i++) {
      float d = fabsf(j - h + .5f) / h + (vn(i * .12f - t * 30, j * .4f, 2) - .5f) * .5f;
      if (d < 1) px(r, i, j, d < .3f ? 0xffffff : d < .5f ? GILT[4] : d < .75f ? GILT[3] : GILT[2], 255);
    }
  face(r, x, y + 11, z + 9, 1 - ss(.7f, 1, q));
  for (int k = -1; k < 2; k++) glow(x + k * 50, y + 11, z + 10, 40, 0xffb030, .35f * (1 - q));
  light(x, y + 12, z + 6, 110, 0xffc860, .7f * (1 - q));
}
// the caster: a pool of blue light at its feet, and yellow letters in two crossed bands (all the Monsters games since Joker)
static void fx_sign(float x, float y, float z, float t, float len) {
  float e = ss(0, .12f, t) * (1 - ss(len, len + .2f, t));
  if (e <= 0) return;
  for (int k = 0; k < 3; k++) {
    float q = fmodf(t * 1.1f + k / 3.f, 1);
    ring(x, y, z, 8 + q * 13, 1.6f, k & 1 ? 0xb8f4ff : 0x48b8f8, e * (1 - q * .8f), 0);
  }
  {
    int w = 26, h = 34;
    R r = canvas(w, h);
    for (int i = 0; i < w; i++) {
      float u = fabsf(i - w / 2.f + .5f) / (w / 2.f), l = h * (.45f + .55f * h1(i, (int)(t * 9))) * (1 - .4f * u);
      for (int j = 0; j < l; j++) {
        int a = (1 - j / l) * (h1(i, 9) > .55f ? 170 : 75);
        px(r, i, j, h1(i, 9) > .55f ? 0xc8f4ff : 0x58b8f8, a);
      }
    }
    card(r, x, y, z - 3, e, 0);
  }
  float g = ss(.05f, .3f, t) * 33;
  int n = 34;
  R r = canvas(n * 2, n * 2);
  for (int pass = 0; pass < 2; pass++)
    for (int b = 0; b < 4; b++) {
      float an = (b & 1 ? -.66f : .66f) + (b & 2 ? PI : 0) + .22f * sinf(t * 3) * (b & 1 ? 1 : -1);
      for (int k = 0; k < 5; k++) {
        float u = 9 + fmodf(k * 7.f + t * 20, 35);
        if (u > g) continue;
        int X = n + roundf(cosf(an) * u) - 2, Y = n + roundf(sinf(an) * u) - 2;
        for (int q = -1; q < 6; q++)
          for (int p = -1; p < 6; p++) {
            bool on = rune(k * 3 + b, p, q);
            if (pass) {
              if (on) px(r, X + p, Y + q, 0xfff6b8, 255);
            } else if (on || rune(k * 3 + b, p - 1, q) || rune(k * 3 + b, p + 1, q) || rune(k * 3 + b, p, q - 1) ||
                       rune(k * 3 + b, p, q + 1))
              px(r, X + p, Y + q, 0xa86408, 255);
          }
      }
    }
  face(r, x, y + 11, z + 4, e);
  gglow(x, y, z, 28, 0x40b0ff, .45f * e);
  light(x, y + 6, z, 42, 0x60c0ff, .5f * e);
}
// StopSpell, RobMagic, the odd dances: a sign closes on the target, motes are drawn out of it towards the caster
static void fx_seal(float x, float y, float z, float ax, float az, bool rob, float t, float T) {
  float e = ss(0, .15f, t) * (1 - ss(T - .25f, T, t));
  if (e <= 0) return;
  uint32_t c = 0xc070ff;
  for (int k = 0; k < 3; k++) {
    float q = cl((t - k * .16f) / .5f, 0, 1), r = 34 - 20 * ss(0, 1, q);
    if (q > 0) ring(x, y + 2 + k * 9 * ss(0, 1, q), z, r, 1.6f, k & 1 ? 0xe8b8ff : c, e * (.35f + .65f * q), 0);
  }
  for (int k = 0; k < 6; k++) {
    float a = k * PI / 3 + t * 2.2f, r = 18;
    float s = ss(.35f, .6f, t);
    R q = canvas(5, 9);
    for (int j = 0; j < 9; j++)
      for (int i = 0; i < 5; i++)
        if (hs(k * 77 + i + j * 5) & 1 || i == 2) px(q, i, j, j & 1 ? 0xf0d0ff : c, 255);
    card(q, x + cosf(a) * r, y + 6 + 3 * sinf(t * 4 + k), z + sinf(a) * r * .75f + (sinf(a) > 0 ? 3 : -4), e * s, 0);
  }
  if (rob)
    for (int i = 0; i < 30; i++) {
      float v = (t - .12f - h1(i, 61) * .85f) / .5f;
      if (v < 0 || v > 1) continue;
      float w = (1 - v) * .8f + .2f;
      int s = 1 + 2.4f * h1(i, 63);
      R q = canvas(s * 2 + 1, s * 2 + 1);
      for (int j = 0; j <= s * 2; j++)
        for (int k = 0; k <= s * 2; k++) {
          float d = hypotf(k - s, j - s);
          if (d < s + .3f) px(q, k, j, d < s * .45f ? 0xffffff : d < s * .8f ? 0xa8dcff : 0x3c8cf0, 255);
        }
      card(q, x + (ax - x) * v + (h1(i, 62) - .5f) * 26 * w, y + 8 + sinf(v * PI) * 20 + (h1(i, 64) - .5f) * 14 * w,
           z + (az - z) * v + 4, e, 0);
    }
  light(x, y + 8, z + 4, 50, c, .55f * e);
  gglow(x, y, z, 30, c, .3f * e);
}
// Panic, curses: stars turn round the head; a curse has dark flames under them
static void fx_daze(float x, float y, float z, bool curse, float t, float T) {
  float e = ss(0, .18f, t) * (1 - ss(T - .25f, T, t));
  if (e <= 0) return;
  if (curse) {
    FIRE = HELL;
    FG = 0x9a40e0;
    FG2 = 0x7a30c0;
    for (int k = 0; k < 5; k++) {
      float a = PI + k * PI / 4;
      flame(x + cosf(a) * 17, y, z + sinf(a) * 9 - 4, 12, 26 + 3 * (k & 1), t * .8f + k, e, k + 31, 0, .95f);
    }
    FIRE = FIRE0;
    FG = 0xff7a20;
    FG2 = 0xff6a18;
    static const char *K[12] = {"..#######..", ".#########.", "###########", "##..###..##", "#...###...#", "#...###...#",
                                "###.#.#.###", ".####.####.", "..#######..", "..#.#.#.#..", "..#######..", "...#.#.#..."};
    R s = canvas(13, 14);
    for (int j = 0; j < 12; j++)
      for (int i = 0; i < 11; i++) {
        char c = K[j][i];
        if (c == '#')
          px(s, i + 1, 12 - j, j < 3 ? 0xffffff : 0xe4d0ff, 255);
        else if (j > 2 && j < 10 && i > 1 && i < 9)
          px(s, i + 1, 12 - j, 0x2a0a48, 255);
      }
    card(s, x, y + 17 + 2 * sinf(t * 4), z + 3, e * (.55f + .45f * sinf(t * 9) * sinf(t * 9)), 0);
  } else
    for (int k = 0; k < 5; k++) {
      float a = k * 2 * PI / 5 + t * 5.5f, X = x + cosf(a) * 15, Z = z + sinf(a) * 9;
      uint32_t c = curse ? 0xd07cff : k & 1 ? 0xffe04a : 0xff8ad0;
      R r = canvas(7, 7);
      static const char *S = "...#......#...#######.#####...###...##.##..#...#.";
      for (int i = 0; i < 49; i++)
        if (S[i] == '#') px(r, i % 7, 6 - i / 7, (i / 7 > 1 && i / 7 < 4 && i % 7 > 1 && i % 7 < 5) ? 0xffffff : c, 255);
      card(r, X, y + 20 + 2 * sinf(t * 6 + k), Z + (sinf(a) > 0 ? 5 : -5), e, 0);
      for (int j = 1; j < 5; j++) {
        float b = a - j * .17f;
        dot(roundf(x + cosf(b) * 15), y + 22, z + sinf(b) * 9, 2, c, e * (.7f - j * .15f), 0);
      }
    }
  light(x, y + 14, z + 4, 46, curse ? 0x9a40e0 : 0xffb0e0, .5f * e);
}
// a wall of glass cells in front of the target: Barrier, MagicWall, MagicBack, Bounce
static void fx_shield(float x, float y, float z, float half, float t, float T) {
  float e = ss(0, .2f, t) * (1 - ss(T - .3f, T, t));
  if (e <= 0) return;
  if (half < 1) {
    int w = 30, h = 36;
    R r = canvas(w + 8, h);
    for (int j = 0; j < h; j++)
      for (int i = 0; i < w + 8; i++) {
        int k = i - j * 8 / h;
        if (k < 0 || k >= w || j > h * e) continue;
        bool rim = k < 2 || k >= w - 2 || j < 2 || j >= h - 2;
        bool in = k == 3 || k == w - 4 || j == 3 || j == h - 4;
        float d = k + j * .7f - (t * 85 - 14), d2 = d + 11;
        uint32_t c = rim                                ? 0xf4fdff
                     : in                               ? 0x3c8ce0
                     : fabsf(d) < 4 || fabsf(d2) < 1.5f ? 0xffffff
                     : j > h / 2                        ? 0x9ad8ff
                                                        : 0x6cb4f0;
        px(r, i, j, c, rim ? 255 : in ? 230 : fabsf(d) < 4 || fabsf(d2) < 1.5f ? 215 : 105);
      }
    card(r, x, y, z + 10, 1, 0);
    float q = t - .5f;
    if (q > 0) burst(x + 4, y + 14, z + 12, q, 26, 161, PALE + 1, 4, 70, 60, .5f);
    if (q > 0 && q < .35f)
      for (int k = 0; k < 4; k++) {
        float a = k * PI / 2;
        for (int l = 0; l < 14 * (1 - q / .35f); l++)
          dot(roundf(x + 7 + cosf(a) * l), y + 22 + sinf(a) * l * .8f, z + 12, l < 4 ? 3 : 2, 0xffffff, 1, 0);
      }
  } else {
    int w = 40 + half * 2, h = 34;
    R r = canvas(w, h);
    for (int j = 0; j < h; j++)
      for (int i = 0; i < w; i++) {
        float u = (i + .5f) / w * 2 - 1, top = h * (1 - .45f * u * u) * e;
        if (j > top) continue;
        float s = sinf(i * .33f + sinf(j * .12f + t * 3) * 1.6f + t * 2.2f) * .5f + .5f;
        bool rim = j > top - 2;
        float f = 1 - j / (float)h;
        uint32_t c = rim ? 0xffffff : s > .86f ? 0xe8fcff : s > .5f ? 0x9ae4ff : 0x68b0f8;
        px(r, i, j, c, rim ? 235 : (int)((s > .86f ? 200 : s > .5f ? 130 : 85) * (.55f + .45f * f)));
      }
    card(r, x, y, z + 10, 1, 0);
  }
  sparks(x, y + 4, z + 8, t, 16 + (int)half, 81, PALE + 1, 4, 20 + half, 34, .7f);
  light(x, y + 12, z + 8, 58 + half, 0x80d0ff, .7f * e);
  gglow(x, y, z, 34 + half, 0x60c0ff, .3f * e);
}
// Transform, dragon forms: smoke swallows it and light comes out
static void fx_change(float x, float y, float z, float t, float T) {
  static const uint32_t P[4] = {0x6a5c8c, 0x9488b4, 0xb8b0d0, 0xdcd6ea};
  float e = ss(0, .12f, t);
  for (int k = 0; k < 14; k++) {
    float a = k * 2.4f, g = ss(0, .3f, t), rr = (8 + 9 * h1(k, 3)) * (.5f + g * .8f + t * .3f), s = (7 + 4 * h1(k, 4)) * g;
    int n = s + 2;
    float kf = 1 - ss(T - .6f + h1(k, 6) * .3f, T - .1f, t);
    if (s < 1.5f || kf <= 0) continue;
    R r = canvas(n * 2, n * 2);
    for (int j = 0; j < n * 2; j++)
      for (int i = 0; i < n * 2; i++) {
        float dx = (i - n + .5f) / s, dy = (j - n + .5f) / s,
              d = hypotf(dx, dy) + (vn(i * .4f + k, j * .4f + t * 2, k) - .5f) * .35f;
        if (d > kf) continue;
        float l = -dx * .5f + dy * .7f + .2f;
        px(r, i, j, P[l > .55f ? 3 : l > .15f ? 2 : l > -.3f ? 1 : 0], 240);
      }
    card(r, x + cosf(a) * rr, y - 4 + h1(k, 5) * 15 + t * 5, z + sinf(a) * rr * .6f + 6, 1, 0);
  }
  for (int k = 0; k < 8; k++) {
    float a = k * PI / 4 + t * .7f;
    float l = (20 + 30 * ss(.3f, .8f, t)) * (1 - ss(T - .3f, T, t));
    for (int i = 6; i < l; i += 2)
      dot(roundf(x + cosf(a) * i), y + 13 + sinf(a) * i * .8f, z + 11, 3, k & 1 ? 0xffe88a : 0xffffff, .7f * ss(.25f, .5f, t), 0);
  }
  burst(x, y + 10, z + 10, t - .3f, 34, 140, HOLY, 5, 80, 90, .8f);
  light(x, y + 14, z + 6, 75, 0xfff0c0, .8f * e * (1 - ss(T - .4f, T, t)));
}
static void fx_rocks(float cx, float y, float z, float half, float t, float T) {
  static const uint32_t K[4] = {0x3a2c28, 0x6e5648, 0xa08470, 0xd4bca0};
  for (int k = 0; k < 11; k++) {
    float t0 = k * .075f, q = t - t0;
    if (q < 0) continue;
    float X = cx + (h1(k, 1) * 2 - 1) * half, Z = z + (h1(k, 2) - .5f) * 18;
    int s = 5 + 6 * h1(k, 3);
    float fall = .22f, Y;
    if (q < fall)
      Y = 110 * (1 - q / fall);
    else {
      float b = q - fall;
      Y = fmaxf(0, 46 * b - 190 * b * b);
      X += b * 22 * (k & 1 ? 1 : -1) * (b < .25f ? 1 : .25f / b);
    }
    float a = 1 - ss(T - .35f, T - .05f, t);
    int n = s + 1;
    R r = canvas(n * 2, n * 2);
    float an = q * 5 + k;
    for (int j = 0; j < n * 2; j++)
      for (int i = 0; i < n * 2; i++) {
        float dx = i - n + .5f, dy = j - n + .5f, d = hypotf(dx, dy), th = atan2f(dy, dx) + an;
        float R1 = s * (.82f + .12f * cosf(th * 3) + .08f * cosf(th * 5 + k));
        if (d > R1) continue;
        float l = (-dx * .5f + dy * .8f) / s + (vn(i * .5f + k * 9, j * .5f, k) - .5f) * .7f;
        px(r, i, j, d > R1 - 1.1f ? 0x1c1412 : K[l > .45f ? 3 : l > .05f ? 2 : l > -.4f ? 1 : 0], 255);
      }
    card(r, X, y + Y, Z + 5, a, 0);
    if (q > fall && q < fall + .5f) {
      burst(X, y + 1, Z + 6, q - fall, 9, k * 5 + 200, K + 1, 3, 50, 40, .45f);
      ring(X, y, Z, 4 + (q - fall) * 60, 2, 0xd4bca0, .6f * (1 - (q - fall) * 2), 1);
    }
  }
  light(cx, y + 14, z + 8, 70, 0xffe0b8, .25f * (1 - ss(T - .3f, T, t)));
}
static void fx_food(float x, float y, float z, float t, float T) {
  static const char *M[10] = {"...####...", "..######..", ".########.", ".##oo####.", "##oooo###.",
                              "##oooo####", ".##oo###w.", "..#####ww.", "...###.www", "........ww"};
  float d = ss(0, .3f, t), b = t > .3f ? fabsf(sinf((t - .3f) * 9)) * 8 * expf(-(t - .3f) * 3) : 0, a = 1 - ss(T - .25f, T, t);
  R r = canvas(10, 10);
  for (int j = 0; j < 10; j++)
    for (int i = 0; i < 10; i++) {
      char c = M[j][i];
      if (c != '.') px(r, i, 9 - j, c == 'o' ? 0xf4a08a : c == 'w' ? 0xfff4e0 : (i + j < 7 ? 0xd0603a : 0x9a3a20), 255);
    }
  card(r, x + 13, y + 1 + (1 - d) * 46 + b, z + 4, a, 0);
  for (int k = 0; k < 6; k++) {
    float q = fmodf(t * .8f + k / 6.f, 1);
    R h = canvas(7, 6);
    static const char *H = ".#...#.##############.#####...###.....#...";
    for (int i = 0; i < 42; i++)
      if (H[i] == '#') px(h, i % 7, 5 - i / 7, i < 9 ? 0xffb8c8 : 0xf04a78, 255);
    if (t > .35f) card(h, x + (k - 2.5f) * 7 + 2 * sinf(q * 8 + k), y + 14 + q * 26, z + 9, a * (1 - q), 0);
  }
  light(x, y + 10, z + 8, 46, 0xffc0a0, .4f * a);
}
static void fx_demagic(float cx, float y, float z, float half, float t, float T) {
  for (int k = 0; k < 5; k++) {
    float q = (t - k * .17f) / .75f;
    if (q < 0 || q > 1) continue;
    ring(cx, y + 2, z, 8 + q * (half + 34), 3.2f * (1 - q * .5f), k & 1 ? 0xffffff : 0x90e8ff, 1 - q, 0);
  }
  R r = canvas(120, 70);
  float e = ss(0, .3f, t) * (1 - ss(T - .35f, T, t));
  for (int j = 0; j < 70; j++)
    for (int i = 0; i < 120; i++) {
      float w = sinf(j * .35f - t * 16 + sinf(i * .12f) * 1.5f);
      if (w > .62f && fbm(i * .12f, j * .1f - t, 3) > .4f)
        px(r, i, j, w > .88f ? 0xffffff : 0xa0e8ff, 190 * (1 - j / 70.f) * (1 - abs(i - 60) / 60.f));
    }
  card(r, cx, y, z + 8, e, 0);
  sparks(cx, y + 3, z + 8, t, 40, 310, PALE + 1, 4, half + 14, 44, .8f);
  light(cx, y + 14, z + 6, 100, 0x90e0ff, .8f * e);
}
static void fx_orb(float x, float y, float z, float half, float t, float T) { // MegaMagic: all the magic gathers, then goes
  float c = .45f;
  if (t < c) {
    int n = 4 + 16 * t / c;
    R r = canvas(n * 2 + 2, n * 2 + 2);
    for (int j = 0; j < r.h; j++)
      for (int i = 0; i < r.w; i++) {
        float d = hypotf(i - n - .5f, j - n - .5f) / n;
        if (d < 1) px(r, i, j, d < .45f ? 0xffffff : d < .7f ? 0xe0d8ff : d < .88f ? 0x9a8cff : 0x5a3ce0, 255);
      }
    card(r, x, y + 20 - n * UY, z + 9, 1, 0);
    for (int i = 0; i < 46; i++) {
      float a = h1(i, 5) * 2 * PI, v = fmodf(h1(i, 6) + t * 2, 1), q = 60 * (1 - v);
      dot(roundf(x + cosf(a) * q), y + 20 + sinf(a) * q * .6f, z + 8, v > .5f ? 2 : 3, i & 1 ? 0xd0c4ff : 0xffffff, v, 0);
    }
    light(x, y + 18, z + 6, 90, 0x9a8cff, 1.1f * t / c);
    glow(x, y + 20, z + 10, 40, 0x8070ff, .6f * t / c);
  } else {
    FIRE = ARCANE;
    XG = 0x6050c0;
    fx_bang(x, y, z, 3, t - c + .2f, T - c + .2f);
    FIRE = FIRE0;
    XG = 0xffb060;
  }
}

// a ball of fire, R across half, and the flames it trails (dx, dz: the way it flies)
static void ball(float x, float y, float z, float R1, float t, float dx, float dz) {
  int n = R1 * 1.35f + 2;
  R r = canvas(n * 2, n * 2);
  for (int j = 0; j < n * 2; j++)
    for (int i = 0; i < n * 2; i++) {
      float X = (i - n + .5f) / R1, Y = (j - n + .5f) / R1, d = sqrtf(X * X + Y * Y);
      if (d > 1.35f) continue;
      float nn = fbm(X * 2.4f + t * 3, Y * 2.4f - t * 9, 8), e = 1.05f - d + (nn - .5f) * .6f;
      if (e < .05f) continue;
      float h = e * 1.05f + (nn - .5f) * .8f;
      px(r, i, j, h > .95f ? FIRE[4] : h > .66f ? FIRE[3] : h > .36f ? FIRE[2] : h > .16f ? FIRE[1] : FIRE[0], 255);
    }
  card(r, x, y - n * UY, z + 3, 1, 0);
  glow(x, y, z + 5, R1 * 3, FG, .5f);
  light(x, y, z, 45 + R1 * 2.4f, FG, 1.0f);
  gglow(x, y - 12, z, R1 * 2.2f, FG2, .5f);
  for (int i = 0; i < 18 + R1; i++) {
    float v = h1(i, (int)(t * 20)), w = (h1(i, 97) - .5f) * R1 * 1.5f * (1 - v * .6f);
    dot(roundf(x - dx * v * (20 + R1) + w), y + (h1(i, 98) - .5f) * R1 * (1 - v), z - dz * v * (20 + R1) - 2, 2 + 2 * (1 - v),
        FIRE[(int)(3.9f * (1 - v))], 1, 0);
  }
}
// the Blaze line: a fireball leaves the caster (the strongest first swells over it), and bursts into flames on the target
static void fx_blaze(float x, float y, float z, float ax, float az, int tier, float t, float T) {
  float w = tier == 2 ? .24f : 0, hit = w + .26f, dx = x - ax, dz = z - az, l = sqrtf(dx * dx + dz * dz) + .01f,
        R1 = tier == 0   ? 6
             : tier == 1 ? 8
                         : 20;
  if (t < hit) {
    float q = cl((t - w) / .26f, 0, 1), k = q * q;
    if (tier == 2) {
      float g = ss(0, w, t);
      ball(ax + dx * k, y + (az > z ? 34 : 20) - (az > z ? 22 : 8) * k, az + dz * k, R1 * (.25f + .75f * g), t, dx / l * q,
           dz / l * q);
    } else
      for (int b = 0; b <= tier; b++) {
        float s = tier ? sinf(q * 9 + b * PI) * 8 : 0;
        ball(ax + dx * k + s, y + 13 + (tier ? cosf(q * 9 + b * PI) * 5 : 0), az + dz * k, R1, t + b, dx / l, dz / l);
      }
    return;
  }
  float u = t - hit;
  fx_fire(x, y, z, tier, u + .1f, T - hit + .1f);
  ring(x, y, z, 8 + u * (90 + 40 * tier), 3, FIRE[3], 1 - u * 2.4f, 1);
  burst(x, y + 8, z + 6, u, 16 + tier * 16, 410, FIRE, 5, 80 + tier * 20, 85, .7f);
  glow(x, y + 12, z + 8, 30 + tier * 22, FG, .9f * expf(-u * 8));
}
// ---- which effect an action has, by its number: the original's two tables put together
#define N 0xff
static const uint8_t FXID[0xe0] = {
    // the drawing, $00-$2c as in the original; $30 up are this renderer's own
    0,    1,    2,    3,    4,    5,    6,    7,    8,    9,    10,   11,   12,   13,   14,   15,   16,   17,   N,    N,    N,
    0x15, 0x15, 0x30, 0x35, 0x16, 0x31, 0x13, 0x12, 0x12, 0x13, 0x13, 0x12, 0x12, 0x13, 0x13, 0x19, 0x13, 0x19, 0x19, 0x19, 0x18,
    N,    0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, N,    N,    N,    N,    0x1d, N,    N,    N,
    0x1d, 0x1d, N,    N,    N,    0x1e, 0x1f, 0x20, 0x21, 0x25, 0x1d, 0x1d, 0x23, 0x24, 0x24, 0x25, 0x27, N,    N,    N,    N,
    N,    0x1d, N,    0x1d, 9,    11,   15,   0x1b, 3,    4,    5,    0x1c, 12,   13,   14,   0x1a, 0x28, 0x29, 0x2a, 0x33, 0x33,
    0x33, 0x15, 0x33, 0x32, 0x32, 0x16, 0x34, 0x34, N,    0x17, N,    N,    0x31, 0x31, N,    0x16, 0x33, 0x33, N,    N,    N,
    N,    N,    0x2b, N,    N,    N,    N,    N,    N,    N,    N,    N,    N,    N,    N,    N,    N,    N,    N,    0x30, 0x30,
    0x14, 0x14, N,    0x14, N,    N,    N,    N,    N,    N,    N,    N,    N,    N,    N,    N,    0x14, N,    N,    N,    0x15,
    0x12, N,    0x18, N,    N,    N,    0x14, N,    0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, N,    N,
    N,    N,    N,    N,    N,    0x2c, 0x2c, 0x2c, 0x15, 0x2c, 15,   9,    0x12, 4,    14,   N,    N,    N,    N,    N,    N,
    N,    N,    2,    0x18, 0x22, 0x22, 0x1d, 0x26, N,    N,    N,    N,    N,    N};
static const uint8_t GROUP[] = {
    0x24, 0x26, 3,    4,    5,    8,    10,   11,   12,   14,   17,   0x4f, 0x59,
    0x5c, 0x5d, 0x5e, 0x5f, 0x60, 0x62, 0x63, 0x64, 0x65, 0x66, 0x80, 0xca, 0xcb}; // one drawing for the whole side
static bool grp(int s) {
  for (int i = 0; i < (int)sizeof GROUP; i++)
    if (GROUP[i] == s) return 1;
  return 0;
}
static bool magic(int id) { return !(id >= 0x1b && id <= 0x27 && id != 0x1c) && id != 0x2c; }
static bool big(int id) { return id < 18 ? id % 3 == 2 : id >= 0x26 && id <= 0x2a; }
// ---- plain attacks: the one attacking draws back, dashes in and strikes; the one hit is knocked back
BattleFxPose battle_fx_pose[8];
float battle_fx_home[8][2];
static struct {
  int on, act, tgt, sk, crit, miss, kind, own, said; // own: it goes with an effect of its own, before its number
  long f0, fs;
} A;
static struct {
  int on, s, val, kind, up; // up: how high over the ground, by how tall the battler is
  long f;
} NUM[6]; // a number that jumps off a battler: 0 damage, 1 a critical hit's, 2 healed, 3 a miss
static struct {
  int on;
  long f;
  float x, y, z;
} FALL[4];
static int hp_[8], sp_[8], st_[8];
static long told[8];   // when a blow on it was shown here, until its HP has dropped for it (0: none)
static int landed = -1; // whose slash has landed with its effect, the game still to say what it did
static bool hp_ok;
enum { HIT_AT = 5 };
static bool struck(int s) {
  if (s >= 0x3a && s <= 0x5b)
    return s != 0x41 && s != 0x43 && s != 0x52 && s != 0x53 && s != 0x54 && s != 0x56 && s != 0x57 && s < 0x58;
  return (s >= 0x67 && s <= 0x69) || s == 0x7b || s == 0x7c || (s >= 0x99 && s <= 0x9b) || (s >= 0xd6 && s <= 0xd8);
}
// how a family strikes: claws (dragons, beasts, birds, devils), a sting (bugs), else its whole weight
static int kind_of(int sp) {
  static const uint8_t F[10] = {0, 20, 45, 70, 90, 110, 130, 155, 175, 200};
  int k = 0;
  while (k < 9 && sp >= F[k + 1]) k++;
  return k == 1 || k == 2 || k == 3 || k == 6 ? 1 : k == 5 ? 2 : 0;
}
static void star(float x, float y, float z, float r, int n, float turn, const uint32_t *P, float in, float a) {
  if (r < 2 || a <= 0) return;
  int m = r + 2;
  R q = canvas(m * 2, m * 2);
  for (int j = 0; j < m * 2; j++)
    for (int i = 0; i < m * 2; i++) {
      float dx = i - m + .5f, dy = j - m + .5f, d = sqrtf(dx * dx + dy * dy);
      if (d > r) continue;
      float an = (atan2f(dy, dx) + turn) / PI * .5f * n + n * 2, fr = fabsf(an - floorf(an) - .5f) * 2,
            l = (.72f + .28f * h1((int)an % n, n));
      float e = r * l * (.34f + .66f * powf(1 - fr, 1.6f)) * 1.0f;
      if (d > e || d < in * r * .6f) continue;
      float k = 1 - d / e;
      px(q, i, j, k > (n > 10 ? .8f : .68f) ? 0xffffff : k > .42f ? P[4] : k > .18f ? P[3] : P[2], 255);
    }
  face(q, x, y, z, a);
}
// claw marks: three curved cuts, one after the other
static void claws(float x, float y, float z, float t, int dir, const uint32_t *P, float sc) {
  for (int k = 0; k < 3; k++) {
    float q = (t - k * .022f) / .26f;
    if (q < 0 || q > 1) continue;
    int n = 21 * sc;
    R r = canvas(n * 2, n * 2);
    float hd = ss(0, .3f, q), tl = ss(.35f, 1, q);
    for (int j = 0; j < n * 2; j++)
      for (int i = 0; i < n * 2; i++) {
        float X = (i - n + .5f) / sc * dir, Y = (j - n + .5f) / sc, u = (X - Y) * .7071f, v = (X + Y) * .7071f - (k - 1) * 7.5f;
        float p = (u + 19) / 38;
        if (p < tl || p > hd) continue;
        v += u * u * .012f - 2;
        float w = 3.3f * sinf(cl((p - tl) / (hd - tl + .01f), 0, 1) * PI * .75f + .25f), e = 1 - fabsf(v) / (w + .01f);
        if (e <= 0) continue;
        px(r, i, j, e > .42f ? 0xffffff : e > .2f ? P[3] : P[1], 255);
      }
    face(r, x, y, z + .3f * k, 1);
  }
}
static void sting(float x, float y, float z, float t, int dir, const uint32_t *P) {
  float q = t / .2f;
  if (q > 1) return;
  int w = 30, h = 6;
  R r = canvas(w * 2, h * 2);
  for (int j = 0; j < h * 2; j++)
    for (int i = 0; i < w * 2; i++) {
      float u = (i - w + .5f) / w, v = fabsf(j - h + .5f) / h;
      float e = (1 - fabsf(u)) * (1 - q) * 1.1f - v;
      if (e > 0) px(r, i, j, e > .3f ? 0xffffff : e > .12f ? P[3] : P[1], 255);
    }
  face(r, x, y, z, 1);
  vring(x, y, z + .5f, 3 + q * 17, 2.2f, P[3], 1 - q);
}
static void puff(float x, float y, float z, float t, int n, int seed, float sp) {
  static const uint32_t D[3] = {0xb8a884, 0xd8ccac, 0xf0e8d0};
  if (t < 0 || t > .45f) return;
  for (int k = 0; k < n; k++) {
    float a = h1(k, seed) * 2 * PI, s = (2 + 3.2f * h1(k, seed + 1)) * (1 - ss(.15f, .45f, t)) + .6f,
          d = sp * (.4f + .6f * h1(k, seed + 2)) * (1 - expf(-t * 7));
    int m = s + 1;
    R r = canvas(m * 2, m * 2);
    for (int j = 0; j < m * 2; j++)
      for (int i = 0; i < m * 2; i++) {
        float dx = i - m + .5f, dy = j - m + .5f;
        if (dx * dx + dy * dy < s * s) px(r, i, j, D[dy - dx * .5f > s * .35f ? 2 : dy - dx * .5f > -s * .3f ? 1 : 0], 215);
      }
    card(r, x + cosf(a) * d, y + t * 7, z + sinf(a) * d * .6f + 1, 1, 0);
  }
}
// a battler's picture again, in one colour or its own (left behind as it moves)
static void ghost(const Hd2dScene *v, int s, float x, float y, float z, uint32_t tint, float a) {
  int k = v->card_sprite[s];
  if (k < 0 || a <= 0) return;
  const Hd2dSprite *o = &v->sprite[k];
  int u = o->u0 * HD2D_ATLAS_W + .5f, w0 = o->v0 * HD2D_ATLAS_H + .5f;
  R r = canvas(24, 24);
  for (int j = 0; j < 24; j++)
    for (int i = 0; i < 24; i++) {
      const uint8_t *p = (const uint8_t *)&v->atlas[(w0 + 23 - j) * HD2D_ATLAS_W + u + i];
      if (p[3] > 127) px(r, i, j, tint ? tint : (uint32_t)(p[0] << 16 | p[1] << 8 | p[2]), 255);
    }
  card(r, x, y + o->lift, z, a, 0);
}
// how tall battler s is drawn, in pixels
static int tall(const Hd2dScene *v, int s) {
  int k = v->card_sprite[s];
  if (k < 0) return 16;
  const Hd2dSprite *o = &v->sprite[k];
  int u = o->u0 * HD2D_ATLAS_W + .5f, w0 = o->v0 * HD2D_ATLAS_H + .5f, top = 24, foot = -1;
  for (int j = 0; j < 24; j++)
    for (int i = 0; i < 24; i++)
      if (((const uint8_t *)&v->atlas[(w0 + j) * HD2D_ATLAS_W + u + i])[3] > 127) {
        if (j < top) top = j;
        foot = j;
      }
  return foot < 0 ? 16 : foot - top + 1;
}
static const char *const DIG[12] = {".###.#...##...##...##...##...#.###.",
                                    "..#...##....#....#....#....#...###.",
                                    ".###.#...#....#...#...#...#...#####",
                                    ".###.#...#....#..##.....##...#.###.",
                                    "...#...##..#.#.#..#.#####...#....#.",
                                    "######....####.....#....##...#.###.",
                                    ".###.#....#....####.#...##...#.###.",
                                    "#####....#...#...#...#....#....#...",
                                    ".###.#...##...#.###.#...##...#.###.",
                                    ".###.#...##...#.####....#....#.###.",
                                    "",
                                    ""};
static void number(float x, float y, float z, int val, int kind, float t, float jump) {
  char b[8];
  int n = 0;
  if (kind == 3)
    n = 4;
  else {
    sprintf(b, "%d", val);
    n = strlen(b);
  }
  int S = kind == 1 ? 3 : 2;
  uint32_t hi = kind == 1   ? 0xfff6a0
                : kind == 2 ? 0xd0fff0
                : kind == 3 ? 0xe4e8f0
                            : 0xffffff,
           lo = kind == 1   ? 0xff9a20
                : kind == 2 ? 0x48e0b4
                : kind == 3 ? 0xa8b0c0
                            : 0xffd8d0,
           ed = kind == 1   ? 0x7a1408
                : kind == 2 ? 0x08503c
                            : 0x28182c;
  static const char *const M[4] = {"#...###.###.#.##...##...##...##...#", ".###...#....#....#....#....#...###.",
                                   ".#####....#.....###.....#....#####.", ".#####....#.....###.....#....#####."};
  for (int k = 0; k < n; k++) {
    float q = t - k * .04f;
    float h = q < 0 ? 0 : q < .34f  ? 26 * q / .17f * (1 - q / .34f * .5f) * .5f * 2 * (1 - q / .34f)
              : q < .5f ? 4 * sinf((q - .34f) / .16f * PI)
                        : 0;
    const char *G = kind == 3 ? M[k] : DIG[b[k] - '0'];
    R r = canvas(5 * S + 2, 7 * S + 2);
    for (int j = 0; j < 7 * S + 2; j++)
      for (int i = 0; i < 5 * S + 2; i++) {
#define ON(a, c) ((a) >= 0 && (c) >= 0 && (a) < 5 * S && (c) < 7 * S && G[(6 - (c) / S) * 5 + (a) / S] == '#')
        int a = i - 1, c = j - 1;
        if (ON(a, c))
          px(r, i, j, c / S >= 3 ? hi : lo, 255);
        else if (ON(a - 1, c) || ON(a + 1, c) || ON(a, c - 1) || ON(a, c + 1) || ON(a - 1, c - 1) || ON(a + 1, c + 1) ||
                 ON(a - 1, c + 1) || ON(a + 1, c - 1))
          px(r, i, j, ed, 255);
      }
    float Y = y + h * jump, SC = kind == 1 ? .36f : .42f, wd = (5 * S + 2) * SC;
    float X = x + (k - (n - 1) * .5f) * wd;
    float W = r.w * SC, HH = r.h * SC;
    float p[4][3] = {
        {X - W / 2, Y, z}, {X + W / 2, Y, z}, {X + W / 2, Y + UY * HH, z + UZ * HH}, {X - W / 2, Y + UY * HH, z + UZ * HH}};
    quad(0, p, r.x / (float)BATTLE_FX_W, r.y / (float)BATTLE_FX_H, (r.x + r.w) / (float)BATTLE_FX_W,
         (r.y + r.h) / (float)BATTLE_FX_H, 0xffffff, 1 - ss(.6f, .8f, t));
  }
}
#ifdef FXLOG
#define LOG(...) printf(__VA_ARGS__)
#else
#define LOG(...) (void)0
#endif
static long popped[8];  // when damage last jumped off it
static void pop(int s, int val, int kind, long f) {
  if (kind < 2 && s >= 0 && s < 8) popped[s] = f;
  LOG("%ld pop s%d val %d kind %d\n", f, s, val, kind);
  int k = 0;
  for (int i = 0; i < 6; i++)
    if (NUM[i].s == s) NUM[i].on = 0; // one number at a time over a battler
  for (int i = 0; i < 6; i++) {
    if (!NUM[i].on) {
      k = i;
      break;
    }
    if (NUM[i].f < NUM[k].f) k = i;
  }
  NUM[k].on = 1;
  NUM[k].s = s;
  NUM[k].val = val;
  NUM[k].kind = kind;
  NUM[k].f = f;
  NUM[k].up = 0;
}
// A blow or a cure from an effect: at f the one hit flashes white and is pushed back, then its number
// jumps off, as the effect clears (the later games: every target at once, at the moment it is hit).
static struct { int on, kind, val, said; long f; float dx, dz; } HIT[8];
static long slash;      // when an effect of a slash's own started
static int psub, pstep, pS;
static int drop[8];     // the HP it was shown to lose or gain
static bool shown[8];   // its number has been seen: the game has still to say it
enum { NUMBER_AFTER = 7 };
// ---- the party's fallen: 1 falling, 2 getting up, from frame f; early: battle_ahead.c saw it, the game has yet to do it
static struct { int st, act; long f; bool early; } GONE[4];
static long last_f;     // the last frame drawn
enum { FALL_OUT = 7, FALL_LAND = 15, FALL_END = 30, RISE_OUT = 10, RISE_END = 30, FALL_AFTER = 20 };
#define M(a) w1[(a) - 0xd000]
// down, as far as the picture goes: with the fight over (state 10 on) the game may stand the party up again
static bool lies(const uint8_t *w1, int s) {
  return M(0xdd1b + s) == 1 || (M(0xd9ec) > 9 && hp_ok && st_[s] == 1 && sp_[s] == M(0xdc3c + s) && M(0xdd1b + s) != 0xff);
}
static bool fights(const uint8_t *w1) { return M(0xd9ec) >= 7 && M(0xd9ec) <= 9; }
BattleFxFallen battle_fx_fallen(const GB *gb, int s) {
  const uint8_t *w1 = gb_wram_bank((GB *)gb, 1);
  long f = (long)gb->frame_count;
  BattleFxFallen r = {lies(w1, s), 0, 0, 1, 1, 0};
  if (s > 3 || battle_fx_moved || !hp_ok || f < last_f || f - last_f > 30) return r;   // (another moment: as it is there)
  int t = (int)(f - GONE[s].f);
  if (GONE[s].st == 1) {
    r.coffin = t >= FALL_OUT;
    if (t < 0 || t >= FALL_END) return r;
    if (!r.coffin) {            // it goes down in a puff
      float u = ss(0, FALL_OUT, t);
      r.sh = 1 - .7f * u, r.sw = 1 + .25f * u, r.flash = .8f * u;
    } else if (t < FALL_LAND) { // the coffin drops, lands, and hops once
      float u = (t - FALL_OUT) / (float)(FALL_LAND - FALL_OUT);
      r.lift = 11 * (1 - u * u), r.flash = .5f * (1 - u);
    } else {
      float u = (t - FALL_LAND) / (float)(FALL_END - FALL_LAND);
      r.lift = u > .2f ? 2.5f * sinf((u - .2f) / .8f * PI) : 0;
      if (u < .2f) r.sh = .84f, r.sw = 1.12f;
    }
  } else if (GONE[s].st == 2) {
    r.coffin = t < RISE_OUT;
    if (t < 0 || t >= RISE_END) return r;
    if (r.coffin) r.dx = t & 2 ? 1 : -1, r.flash = t / (float)RISE_OUT;
    else {
      float u = (t - RISE_OUT) / (float)(RISE_END - RISE_OUT);
      r.lift = 7 * sinf(cl(u * 1.4f, 0, 1) * PI), r.flash = 1 - ss(0, .8f, u);
      r.sh = 1 + .3f * expf(-u * 5) * cosf(u * 11) - .5f * (1 - ss(0, .15f, u)), r.sw = 2 - r.sh > 1.3f ? 1.3f : 2 - r.sh;
    }
  } else if (fights(w1) && (M(0xdd1b + s) == 1) != (st_[s] == 1)) r.coffin = st_[s] == 1;   // (this very frame: atk_frame says when)
  return r;
}
#undef M
// whether it is out of the fight: nothing on it moves, flashes or is healed
static bool fallen(int s, long f) {
  if (s < 0 || s > 3) return false;
  if (GONE[s].st == 1) return f >= GONE[s].f;
  if (GONE[s].st == 2) return f < GONE[s].f + RISE_END;
  return st_[s] == 1;
}
static void hit(int s, int val, int kind, long f, float ax, float az) {
  if (s < 0 || s > 7 || (kind > 1 && fallen(s, f))) return;
  float dx = battle_fx_home[s][0] - ax, dz = battle_fx_home[s][1] - az, l = sqrtf(dx * dx + dz * dz);
  HIT[s].on = 1, HIT[s].said = 0, HIT[s].val = val, HIT[s].kind = kind, HIT[s].f = f;
  HIT[s].dx = l > 1 ? dx / l : 0, HIT[s].dz = l > 1 ? dz / l : 0;
}
static void hit_frame(const Hd2dScene *v, long f) {
  for (int s = 0; s < 8; s++) {
    if (!HIT[s].on || f < HIT[s].f) continue;
    int n = f - HIT[s].f, kind = HIT[s].kind;
    if (!HIT[s].said && n >= (kind == 2 ? 0 : NUMBER_AFTER)) HIT[s].said = 1, pop(s, HIT[s].val, kind, f);
    if (n > 48) { HIT[s].on = 0; continue; }
    BattleFxPose *q = &battle_fx_pose[s];
    float t = n / 60.f, e = expf(-t * 7), amp = kind == 1 ? 11 : 6;
    if (!q->on) q->on = 1, q->sw = q->sh = 1;
    if (kind == 2) { q->flash = fmaxf(q->flash, .45f * (1 - n / 48.f)); continue; }
    if (kind == 3) {   // it gets out of the way
      float u = sinf(cl(n / 26.f, 0, 1) * PI);
      q->x += 9 * u, q->lift += 2 * u;
      continue;
    }
    q->hit = 1;
    q->x += HIT[s].dx * amp * e * (1 - expf(-t * 60)) + sinf(t * 95) * 2.2f * e;
    q->z += HIT[s].dz * amp * e * (1 - expf(-t * 60));
    q->sw *= 1 - .16f * e, q->sh *= 1 + .11f * e * cosf(t * 30);
    // three blinks, white whatever the light (sprite_fs)
    float b = n % 11 < 5 && n < 30 ? 1 - n / 60.f : 0;
    q->flash = fmaxf(q->flash, b);
    if (b > 0 && v->card_sprite[s] >= 0) {   // over the flames as well, a step nearer the camera on its line of sight
      const Hd2dSprite *o = &v->sprite[v->card_sprite[s]];
      ghost(v, s, o->x + o->w / 2, v->battle_y - UZ * 14, o->z + UY * 14, 0xffffff, b * .6f);
    }
  }
}
static void atk_reset(void) {
  memset(HIT, 0, sizeof HIT);
  slash = psub = pstep = pS = 0;
  memset(shown, 0, sizeof shown);
  memset(drop, 0, sizeof drop);
  memset(&A, 0, sizeof A);
  memset(NUM, 0, sizeof NUM);
  memset(FALL, 0, sizeof FALL);
  memset(battle_fx_pose, 0, sizeof battle_fx_pose);
  memset(told, 0, sizeof told);
  memset(popped, 0, sizeof popped);
  memset(GONE, 0, sizeof GONE);
  landed = -1;
  hp_ok = 0;
}
bool battle_fx_told(int s, long f) { return ATTACK_MOVES && s >= 0 && s < 8 && told[s] && f - told[s] >= 0 && f - told[s] < 600; }
// Whether this blow is a critical: the game's own mark ($db04 bit 7) is set and taken back within one
// frame, but "A critical hit!" (message $79) or "A pitiful attack!" ($7a) prints until the blow lands:
// the printer's place at the message's start ($c831) is in the list of bank $4c's messages.
static bool crit_said;
bool battle_fx_crit(const GB *gb) {
  const uint8_t *w1 = gb_wram_bank((GB *)gb, 1);
  int step = w1[0x9ee];
  if (w1[0x9ec] != 7 || w1[0x9ed] != 1 || step < 11 || step > 14 || gb->mem[0xc824] != 0x4c || gb->rom_size < 0x4d * 0x4000) return false;
  const uint8_t *b = gb->rom + 0x4b * 0x4000;    // $4000 is b[0x4000]
  int at = gb->mem[0xc831] | gb->mem[0xc832] << 8, list = b[0x4009] | b[0x400a] << 8;
  if (list < 0x4000 || list > 0x7e00) return false;
  for (int m = 0x79; m <= 0x7a; m++)
    if (at == (b[list + 2 * m] | b[list + 2 * m + 1] << 8)) return true;
  return false;
}
static long strikes_at(int s, long f);
static void atk_frame(const Hd2dScene *v, const uint8_t *w1, long f, float *want, float *zoom, float *pan, float *cx,
                      float *cz) {
#define M(a) w1[(a) - 0xd000]
  int S = M(0xd9ec), sub = M(0xd9ed), step = M(0xd9ee), act = M(0xdb88), tgt = M(0xdb89), sk = M(0xdb8a);
  bool strike = S == 7 && sub == 1 && step >= 14 && !(pS == 7 && psub == 1 && pstep >= 14),
       miss = S == 7 && sub == 5 && psub != 5, cross = act < 8 && tgt < 8 && (act < 4) != (tgt < 4);
  if (landed >= 0 && (S != 7 || act != landed)) landed = -1;
  // a slash with an effect of its own has landed with it, long before the game rolls what it did: only
  // the number (or MISS) is left to come
  if (landed >= 0 && (strike || miss) && tgt < 8) {
    int val = miss ? 0 : M(0xdb56) | M(0xdb57) << 8;
    if (!shown[tgt]) {
      hit(tgt, val, !val ? 3 : crit_said, f, battle_fx_home[act][0], battle_fx_home[act][1]);
      shown[tgt] = true;
      if (val) told[tgt] = f;
    }
    if (!grp(sk)) landed = -1;   // (one slash through the whole side: the others are still to be said)
    strike = miss = false;
  }
  if (landed < 0 && S == 7 && sub == 1 && step >= 3 && step < 14 && cross && struck(sk) && (!A.on || A.fs || A.act != act) && !strike) {
    memset(&A, 0, sizeof A);
    A.on = 1;
    A.act = act;
    A.tgt = tgt;
    A.sk = sk;
    A.f0 = f;
  }
  if ((strike || miss) && cross && struck(sk) && (!A.on || (A.fs && f - A.fs > 8))) {
    memset(&A, 0, sizeof A);
    A.on = 1;
    A.act = act;
    A.tgt = tgt;
    A.sk = sk;
    A.f0 = f - 6;
  }
  if (A.on && !A.fs) {
    A.tgt = cross ? tgt : A.tgt;
    if (S == 7 && A.act < 8 && (crit_said || M(0xdb04 + 8 * A.act) & 0x80)) A.crit = 1;
    if (slash && f - slash < 3 && !strike)
{
      A.fs = f, A.own = 1, A.crit = 0, landed = A.act;
      for (int i = 0; labs(battle_ahead.f0 - slash) < 4 && i < battle_ahead.n; i++)
        if (battle_ahead.ev[i].s == A.tgt) A.crit = battle_ahead.ev[i].kind == 1, A.miss = battle_ahead.ev[i].kind == 3;
    }
    else if (strike) {
      int val = M(0xdb56) | M(0xdb57) << 8;
      A.fs = f;
      if (val && tgt < 4 && FXID[sk] != N) {   // (on the party its effect starts only now)
        long at_ = strikes_at(tgt, f);
        A.own = 1;
        hit(tgt, val, A.crit, at_ > f + HIT_AT ? at_ : f + HIT_AT, battle_fx_home[act][0], battle_fx_home[act][1]);
        told[tgt] = f, shown[tgt] = true;
        if (grp(sk)) landed = A.act;
      }
    }
    else if (miss)
      A.fs = f, A.miss = 1;
    if (A.fs && !A.own && !(M(0xdb56) | M(0xdb57))) A.miss = 1, A.crit = 0;
    if (A.fs) A.kind = kind_of(M(0xdc3c + A.act));
  }
  pS = S;
  psub = sub;
  pstep = step;
  // the numbers, from the battle's own tables
  for (int s = 0; s < 8; s++) {
    int h = M(0xdba3 + 2 * s) | M(0xdba4 + 2 * s) << 8, sp = M(0xdc3c + s);
    if (hp_ok && sp == sp_[s] && sp != 0xff && hp_[s] && S >= 7 && S <= 9) {
      // (one that falls has any numbers for its HP for a few frames: what it lost is what the game says)
      bool down = M(0xdd1b + s) == 1, fell = down && st_[s] != 1, blow = S != 7 || struck(sk) || battle_fx_hurts(sk);
      int d = fell ? (blow ? M(0xdb56) | M(0xdb57) << 8 : 0) : down ? 0 : hp_[s] - h;
      if (d) {
        LOG("%ld hp s%d %d told %d\n", f, s, -d, battle_fx_told(s, f));
        if (!battle_fx_told(s, f)) {
          long at_ = strikes_at(s, f);     // (its effect may still be on the way)
          hit(s, abs(d), d < 0 ? 2 : 0, at_ > f ? at_ : f, d > 0 && act < 8 ? battle_fx_home[act][0] : 0,
              d > 0 && act < 8 ? battle_fx_home[act][1] : 0);
        } else if (drop[s] && drop[s] != d)
          pop(s, abs(d), d < 0 ? 2 : 0, f);   // (seen wrong: the right one)
        told[s] = drop[s] = 0;
      }
    }
    {
      int st = M(0xdd1b + s);
      if (hp_ok && st == 1 && st_[s] != 1 && s > 3 && sp != 0xff)
        for (int i = 0; i < 4; i++)
          if (!FALL[i].on) {
            FALL[i].on = 1;
            FALL[i].f = f;
            FALL[i].x = battle_fx_home[s][0];
            FALL[i].y = v->battle_y;
            FALL[i].z = battle_fx_home[s][1];
            break;
          }
      if (s < 4) {
        bool d = lies(w1, s), was = st_[s] == 1;
        if (hp_ok && sp == sp_[s] && fights(w1) && d != was) {
          if (d && !(GONE[s].st == 1 && GONE[s].early)) {
            // its number first (it may still be on the way), then the coffin
            long n = popped[s] && f - popped[s] < 150 ? popped[s] : 0, at_ = strikes_at(s, f);
            if (HIT[s].on && !HIT[s].said && HIT[s].kind < 2) n = HIT[s].f + NUMBER_AFTER;
            if (A.on && A.fs && !A.own && !A.miss && !A.said && A.tgt == s) n = A.fs + HIT_AT + 2;
            n = n ? n + FALL_AFTER : (at_ > f ? at_ : f) + 4;
            if (A.on && A.fs && A.act == s && n < A.fs + HIT_AT + 35) n = A.fs + HIT_AT + 35;   // (back in its place)
            GONE[s].st = 1, GONE[s].f = n > f ? n : f;
          } else if (!d) {
            long at_ = strikes_at(s, f);
            GONE[s].st = GONE[s].st == 1 && f < GONE[s].f ? 0 : 2, GONE[s].f = at_ > f ? at_ : f;
          }
          GONE[s].early = false;
          LOG("%ld %s s%d at %ld\n", f, d ? "falls" : "rises", s, GONE[s].f);
        } else if (d != was || (GONE[s].early && !d && (S != 7 || act != GONE[s].act))) memset(&GONE[s], 0, sizeof GONE[s]);
        else if (!GONE[s].early && GONE[s].st && f - GONE[s].f >= (GONE[s].st == 1 ? FALL_END : RISE_END)) GONE[s].st = 0;
        st = d ? 1 : st;
      }
      st_[s] = st;
    }
    hp_[s] = h;
    sp_[s] = sp;
  }
  // the game's own collapse has begun (RunBattlerCollapse, action state $1a: nobody gets up from it), a
  // second before its status says so: the coffin comes as soon as the number has been seen
  if (hp_ok && S == 7 && sub == 0x1a && tgt < 4 && st_[tgt] != 1 && !GONE[tgt].st && popped[tgt] && f - popped[tgt] < 40) {
    GONE[tgt].st = 1, GONE[tgt].early = true, GONE[tgt].act = act;
    GONE[tgt].f = popped[tgt] + FALL_AFTER > f ? popped[tgt] + FALL_AFTER : f;
    LOG("%ld collapses s%d at %ld\n", f, tgt, GONE[tgt].f);
  }
  hp_ok = 1;
  if (S != 7) memset(told, 0, sizeof told), memset(drop, 0, sizeof drop), memset(shown, 0, sizeof shown);
  memset(battle_fx_pose, 0, sizeof battle_fx_pose);
  float y = v->battle_y;
  if (A.on) {
    float ax = battle_fx_home[A.act][0], az = battle_fx_home[A.act][1], x = battle_fx_home[A.tgt][0],
          z = battle_fx_home[A.tgt][1], dx = x - ax, dz = z - az, l = sqrtf(dx * dx + dz * dz) + .01f;
    dx /= l;
    dz /= l;
    BattleFxPose *p = &battle_fx_pose[A.act], *q = &battle_fx_pose[A.tgt];
    p->on = 1;
    p->sw = p->sh = q->sw = q->sh = 1;
    float back = 6 * ss(0, 14, f - A.f0), reach = l - 15;
    if (!A.fs) {
      float b = ss(0, 14, f - A.f0), br = A.crit ? .8f * sinf(f * 2.4f) : .35f * sinf(f * .35f);
      p->x = -dx * back + br * (A.crit ? 1 : .0f);
      p->z = -dz * back;
      p->sh = 1 - .16f * b + .02f * sinf(f * .35f);
      p->sw = 1 + .13f * b;
      if (f - A.f0 > 150) A.on = 0;
      if (b > 0) {
        *zoom = fminf(*zoom, A.crit ? .78f : .93f);
        *pan = A.crit ? .5f : .22f;
        *cx = (x + ax) / 2;
        *cz = (z + az) / 2 - 12;
        if (A.crit) *want = fminf(*want, .45f);
      }
      if (A.crit)
        for (int k = 0; k < 14; k++) {
          float v_ = fmodf(h1(k, 5) + f * .03f, 1), a = h1(k, 6) * 2 * PI;
          dot(roundf(ax + cosf(a) * 17 * (1 - v_ * .6f)), y + v_ * 24, az + sinf(a) * 12 * (1 - v_ * .6f), 2,
              k & 1 ? 0xffe060 : 0xffffff, 1 - v_, 0);
        }
    } else {
      int n = f - A.fs, hold = A.crit ? 13 : 5;
      float k;
      float up = 0;
      p->dash = 1;
      if (n < HIT_AT) {
        float u = n / (float)HIT_AT;
        k = -back / l + (reach / l + back / l) * u * u * (1.6f - .6f * u);
        p->sw = 1 + .18f * u;
        p->sh = 1 - .06f * u;
        up = 3 * sinf(u * PI);
      } else if (n < HIT_AT + hold) {
        k = reach / l;
        p->sw = 1.12f;
        p->sh = .94f;
      } else {
        float u = cl((n - HIT_AT - hold) / 20.f, 0, 1);
        k = reach / l * (1 - ss(0, 1, u));
        up = 13 * sinf(u * PI);
        p->sh = 1 + .08f * sinf(u * PI);
        if (u >= 1) {
          if (n > HIT_AT + hold + 34) A.on = 0;
          k = 0;
          p->sh = 1 - .10f * fmaxf(0, 1 - (n - HIT_AT - hold - 20) / 7.f);
        }
        if (n - HIT_AT - hold == 0) A.f0 = f;
      }
      p->x = dx * l * k;
      p->z = dz * l * k;
      p->lift = up;
      p->k = k;
      // what it leaves behind as it dashes
      if (n >= 1 && n < HIT_AT + 4)
        for (int g = 1; g < 4; g++) {
          float u = cl((n - g * 1.2f) / HIT_AT, 0, 1);
          float kk = -back / l + (reach / l + back / l) * u * u;
          ghost(v, A.act, ax + dx * l * kk, y + 1, az + dz * l * kk - 1,
                g == 1      ? 0
                : A.act < 4 ? 0x9ad4ff
                            : 0xff9a8a,
                .5f - .12f * g);
        }
      puff(ax, y, az, n / 60.f, 7, 11, 15);
      if (n > HIT_AT + hold + 19) puff(ax, y, az, (n - HIT_AT - hold - 19) / 60.f, 5, 21, 11);
      float t = (n - HIT_AT) / 60.f;
      int dir = A.act < 4 ? 1 : -1;
      const uint32_t *P = A.act < 4 ? GILT : FIRE;
      float px_ = x, py = y + 11, pz = z + 7;
      if (A.miss) {
        float u = cl(n / 9.f, 0, 1), b = 1 - ss(20, 34, n);
        float s = ss(0, 1, u) * b;
        q->on = 1;
        q->x = (x < ax ? -1 : 1) * 17 * s;
        q->z = 4 * s;
        q->lift = 5 * sinf(cl(n / 14.f, 0, 1) * PI);
        q->sw = 1 - .1f * sinf(s * PI);
        if (n < 16)
          for (int g = 1; g < 4; g++) ghost(v, A.tgt, x + q->x * (1 - g * .27f), y + 1, z - 1, 0xbfd0ff, .42f - .1f * g);
        if (t >= 0 && t < .24f) claws(px_, py, pz, t, dir, STEEL, .85f);
        if (n >= HIT_AT + 3 && !A.said) A.said = 1, pop(A.tgt, 0, 3, f), shown[A.tgt] = true;
      } else if (t >= 0) {
        bool own = FXID[A.sk] != N;
        if (!A.own) {
        float e = expf(-t * (A.crit ? 5 : 8)), amp = A.crit ? 15 : 8;
        q->on = q->hit = 1;
        q->x = dx * amp * e * (1 - expf(-t * 60)) + sinf(t * 95) * 2.2f * e;
        q->z = dz * amp * e * (1 - expf(-t * 60));
        q->sw = 1 - .2f * e;
        q->sh = 1 + .14f * e * cosf(t * 30);
        q->flash = t < .07f ? 1 : t < .13f ? 0 : t < .18f ? .8f : 0;
        }   // (else what it does shows with its effect: land())
        if (n >= HIT_AT + 2 && !A.own && !A.said) {
          A.said = 1;
          told[A.tgt] = f;
          pop(A.tgt, M(0xdb56) | M(0xdb57) << 8, A.crit, f);
        }
        float sc = A.crit ? 1.35f : 1;
        if (!own || A.crit) {
          if (t < .05f * sc) vdisc(px_, py, pz + 1, (9 + t * 60) * sc, 0xffffff, P[4], 1);
          if (A.kind == 1)
            claws(px_, py, pz + 2, t, dir, P, A.crit ? 1.5f : 1);
          else if (A.kind == 2)
            sting(px_, py, pz + 2, t, dir, P);
          if (A.kind != 1 || A.crit) {
            float u = t / (.2f * sc);
            if (u < 1) star(px_, py, pz + 1, (12 + 15 * ss(0, .4f, u)) * sc, A.crit ? 13 : 9, u * .5f, P, ss(.35f, 1, u), 1);
          }
          burst(px_, py - 3, pz + 1, t, A.crit ? 42 : 16, 410, P, 5, A.crit ? 120 : 78, A.crit ? 95 : 62, .5f);
          ring(x, y, z, 8 + t * (A.crit ? 170 : 95), 2.6f, P[4], 1 - t * 3.2f, 1);
          puff(x, y, z, t, A.crit ? 10 : 4, 31, A.crit ? 28 : 16);
          glow(px_, py, pz + 2, 26 * sc, P[3], .45f * expf(-t * 12) * (A.crit ? .4f : 1));
          light(px_, py, pz, 58 * sc, P[3], .8f * expf(-t * 8));
        }
        if (A.crit && t < .3f) rays(px_, py, pz - 1, 66, t, P[3], (1 - t / .3f) * .6f);
        float s = A.crit ? 6 * expf(-t * 7) : 2.2f * expf(-t * 11);
        battle_fx.sx += dx * s * cosf(t * 85) + sinf(t * 97) * s * .4f;
        battle_fx.sy += sinf(t * 78) * s * .8f;
      }
      if (n < HIT_AT + hold + 8) {
        *zoom = fminf(*zoom, A.crit ? .62f : .80f);
        *pan = A.crit ? .75f : .5f;
        *cx = x;
        *cz = z - (A.tgt > 3 ? 14 : 0);
        *want = fminf(*want, A.crit ? .30f : .78f);
      }
    }
  }
  for (int i = 0; i < 4; i++)
    if (FALL[i].on) {
      float t = (f - FALL[i].f) / 60.f;
      if (t > 1.1f) {
        FALL[i].on = 0;
        continue;
      }
      float x = FALL[i].x, Y = FALL[i].y, z = FALL[i].z;
      static const uint32_t E[4] = {0x5a1c80, 0xc03a78, 0xff7a90, 0xffe0d8}; // beaten: it goes up in embers
      for (int k = 0; k < 44; k++) {
        float q = (t - h1(k, 1) * .45f) / .6f;
        if (q < 0 || q > 1) continue;
        dot(roundf(x + (h1(k, 2) - .5f) * 24 + sinf(q * 6 + k) * 3), Y + h1(k, 3) * 18 + q * 26, z + (h1(k, 4) - .5f) * 8 + 3,
            1 + 2.4f * (1 - q), E[(int)(3.9f * (1 - q))], 1, 0);
      }
      puff(x, Y, z, t - .1f, 10, 51, 17);
      light(x, Y + 10, z + 4, 50, 0xff6a80, .8f * (1 - ss(0, .8f, t)));
      gglow(x, Y, z, 28, 0xff5a80, .5f * (1 - ss(0, .8f, t)));
    }
  hit_frame(v, f);
  for (int s = 0; s < 4; s++) {
    if (fallen(s, f)) memset(&battle_fx_pose[s], 0, sizeof battle_fx_pose[s]);
    int n = (int)(f - GONE[s].f);
    if (!GONE[s].st || n < 0) continue;
    float x = battle_fx_home[s][0], z = battle_fx_home[s][1];
    if (GONE[s].st == 1 && n < 48) {
      puff(x, y + 5, z + 3, (n - 3) / 60.f, 9, 61, 13);
      puff(x, y, z + 1, (n - FALL_LAND) / 60.f, 8, 71, 19);
      if (n >= FALL_LAND) battle_fx.sy += 1.1f * expf(-(n - FALL_LAND) * .22f) * cosf((n - FALL_LAND) * 1.3f);
    }
    if (GONE[s].st == 2 && n >= RISE_OUT && n < 60) {
      float t = (n - RISE_OUT) / 60.f;
      ring(x, y, z, 8 + t * 80, 2.4f, GOLD[2], 1 - t * 2.6f, 1);
      burst(x, y + 8, z + 3, t, 18, 510, GOLD, 4, 48, 62, .5f);
      light(x, y + 10, z + 5, 46, GOLD[2], .7f * expf(-t * 5));
    }
  }
  for (int i = 0; i < 6; i++)
    if (NUM[i].on) {
      float t = (f - NUM[i].f) / 60.f;
      if (t > .85f) {
        NUM[i].on = 0;
        continue;
      }
      int s = NUM[i].s;
      if (!NUM[i].up) {
        // just over its head (it stands in front, so lower in the picture): under the enemy opposite one of
        // the party, and under the picture's top edge over a tall enemy
        NUM[i].up = tall(v, s) + 15;
        if (s > 3 && NUM[i].up > 30) NUM[i].up = 30;
      }
      number(battle_fx_home[s][0],
             v->battle_y + NUM[i].up,
             battle_fx_home[s][1] + 14, NUM[i].val, NUM[i].kind, t, .45f);
    }
}
bool battle_fx_strikes(int skill) { return ATTACK_MOVES && struck(skill); }
typedef struct {
  int on;
  long f0;
  int id, skill, tgt, n;
  float x, y, z, gx[4], gz[4], half, ax, az;
} Play;
static bool fxs;
static Play PL[4];
static long fx_f0;
static int act_, cast_id;
static long c0;
static bool done_, casting;
static bool at(const Hd2dScene *v, int s, float *x, float *y, float *z) {
  int k = s >= 0 && s < 8 ? v->card_sprite[s] : -1;
  if (k < 0) return 0;
  const Hd2dSprite *o = &v->sprite[k];
  *x = o->x + 12;
  *y = v->battle_y;
  *z = o->z;
  return 1;
}
// when, in seconds after it starts, a drawing hits (from the times in draw())
static float impact(const Play *p) {
  int id = p->id, tier = id % 3;
  if (id < 18) switch (id / 3) {
    case 0: return p->skill < 3 || p->skill == 0xd4 ? (tier == 2 ? .50f : .26f) : .15f;
    case 1: return .32f;
    case 2: return tier == 2 ? .55f : tier ? .36f : .26f;   // (as the ball of light bursts and thins)
    case 3: return tier == 2 ? .55f : .40f;
    case 4: return tier ? .45f : .25f;
    default: return .10f;
    }
  switch (id) {
  case 0x14: return .35f;
  case 0x1a: return .50f;
  case 0x1b: return .40f;
  case 0x1c: return .32f;
  case 0x26: return .55f;
  case 0x22: return .24f;
  case 0x1e: return .30f;
  case 0x1f: return .42f;
  case 0x21: return .38f;
  case 0x28: return .35f;
  case 0x29: return .65f;
  case 0x2a: return .45f;
  }
  return id >= 0x1d && id <= 0x27 ? .18f : .10f;
}
// the frame the effect playing on battler s hits it (0: none plays)
static long strikes_at(int s, long f) {
  for (int i = 0; i < 4; i++)
    if (PL[i].on && f - PL[i].f0 < 90 && (PL[i].tgt == s || (grp(PL[i].skill) && (PL[i].tgt > 3) == (s > 3))))
      return PL[i].f0 + lroundf(impact(&PL[i]) * 60);
  return 0;
}
// what battle_ahead.c saw the effect do, shown as it hits
static void land(long f, int act) {
  if (!battle_ahead_hold()) return;
  for (int i = 0; i < 4; i++) {
    Play *p = &PL[i];
    if (!p->on || p->skill != battle_ahead.skill || p->f0 < battle_ahead.f0 - 3) continue;
    long at_ = p->f0 + lroundf(impact(p) * 60);
    if (f < at_ || (grp(p->skill) && !battle_ahead.ready && f < at_ + 24)) continue;   // (not known yet: all of them a little later)
    for (int k = 0; k < battle_ahead.n; k++) {
      int s = battle_ahead.ev[k].s, kind = battle_ahead.ev[k].kind;
      if (battle_ahead.ev[k].seen || shown[s] || (!grp(p->skill) && s != p->tgt)) continue;
      shown[s] = true;
      if (A.on && A.fs && A.tgt == s && (A.miss || !A.own)) continue;   // (a dodge, a blow as it falls: atk_frame's)
      hit(s, battle_ahead.ev[k].val, kind, f, p->ax, p->az);
      if (s < 4 && battle_ahead.ev[k].fell && st_[s] != 1 && !GONE[s].st) {
        GONE[s].st = 1, GONE[s].early = true, GONE[s].act = act, GONE[s].f = f + NUMBER_AFTER + FALL_AFTER;
        LOG("%ld falls early s%d at %ld\n", f, s, GONE[s].f);
      }
      if (kind != 3) told[s] = f, drop[s] = kind == 2 ? -battle_ahead.ev[k].drop : battle_ahead.ev[k].drop;
    }
  }
}
static void begin(const Hd2dScene *v, int skill, int id, int tgt, int act, long f) {
  Play *p = &PL[0];
  for (int i = 0; i < 4; i++) {
    if (!PL[i].on) {
      p = &PL[i];
      break;
    }
    if (PL[i].f0 < p->f0) p = &PL[i];
  }
  for (int i = 0; i < 4; i++)
    if (PL[i].on && PL[i].id == id && PL[i].tgt == tgt) PL[i].on = 0;
  memset(p, 0, sizeof *p);
  if (id == 0x18) tgt = act;
  if (!at(v, tgt, &p->x, &p->y, &p->z)) return;
  LOG("%ld fx %02x skill %02x act %d tgt %d\n", f, id, skill, act, tgt);
  p->on = 1;
  p->f0 = f;
  fx_f0 = f;
  p->id = id;
  p->skill = skill;
  p->tgt = tgt;
  p->ax = p->x;
  p->az = p->z;
  float yy;
  at(v, act, &p->ax, &yy, &p->az);
  if (grp(skill)) {
    int b = tgt < 4 ? 0 : 4;
    float lo = 1e9f, hi = -1e9f, z = 0;
    for (int s = b; s < b + 3; s++) {
      float X, Y, Z;
      if (at(v, s, &X, &Y, &Z) && !(fallen(s, f) && (fallen(0, f) + fallen(1, f) + fallen(2, f) < 3))) {   // (the fallen are left out)
        p->gx[p->n] = X;
        p->gz[p->n++] = Z;
        if (X < lo) lo = X;
        if (X > hi) hi = X;
        z += Z;
      }
    }
    if (p->n) {
      p->x = (lo + hi) / 2;
      p->z = z / p->n;
      p->half = (hi - lo) / 2;
    }
  }
  if (!p->n) {
    p->n = 1;
    p->gx[0] = p->x;
    p->gz[0] = p->z;
  }
}
#define EACH(stag)                                                                                                               \
  for (int g = 0; g < p->n; g++)                                                                                                 \
    for (float X = p->gx[g], Z = p->gz[g], t = t_ - g * (stag), *o = &X; o && t >= 0; o = 0)
static float draw(Play *p, float t_, float T, float *sx, float *sy) {
  float x = p->x, y = p->y, z = p->z, t = t_, H = p->half + 17;
  int id = p->id, tier = id % 3, m = p->n / 2;
  float q = 0;
  if (id < 18) switch (id / 3) {
    case 0:
      TW = p->tgt < 4 ? 15 : 23;
      if (p->skill < 3 || p->skill == 0xd4)
        fx_blaze(x, y, z, p->ax, p->az, tier, t, T);
      else
        fx_fire(x, y, z, tier, t, T);
      TW = 23;
      if (tier == 2 && t > .5f) {
        float q = expf(-(t - .5f) * 6) * 3.5f + .5f;
        *sx = sinf(t * 80) * q;
        *sy = cosf(t * 66) * q * .6f;
      }
      return 0;
    case 1: {
      float d = .3f;
      if (t < d + .15f) {
        for (int k = 0; k < 9; k++) {
          float v = t / d - k * .09f;
          if (v < 0 || v > 1) continue;
          float sp = (H * .9f) * v;
          for (int m = -1 - tier; m <= 1 + tier; m++) {
            float X = p->ax + (x - p->ax) * v + m * sp / (1 + tier), Z = p->az + (z - p->az) * v;
            flame(X, y, Z + 2, 13 + 3 * tier, (16 + 7 * tier) * (1 - k * .07f), t + k + m, 1 - k * .08f, k * 3 + m + 40, 0, 1);
          }
        }
        float v = cl(t / d, 0, 1);
        light(p->ax + (x - p->ax) * v, y + 10, p->az + (z - p->az) * v, 70, FG, .8f);
      }
      if (t > d - .08f) fx_wall(x, y, z, H, tier, t - d + .08f, T - d + .08f);
      return 0;
    }
    case 2:
      FIRE = GILT;
      XG = 0xffd060;
      if (tier && t < .42f) rays(x, y + 13, z + 9, tier == 2 ? 58 : 40, t, GILT[3], ss(0, .1f, t) * (1 - ss(.24f, .42f, t)));
      if (t > .2f && t < .75f)
        for (int k = 0; k < 5 + tier * 2; k++) {
          float q = (t - .2f - k * .045f) / .22f;
          if (q > 0 && q < 1)
            glint(x + (h1(k, 41) - .5f) * 2 * (H + 14), y + 4 + h1(k, 42) * 30, z + 10, (7 + 4 * h1(k, 43)) * sinf(q * PI),
                  GILT[3], 1);
        }
      EACH(.1f) fx_bang(X, y - (p->tgt < 4 ? 7 : 0), Z + (p->tgt < 4 ? 3 : 0), p->n > 1 ? (g == m ? 2 : 1) : tier, t, T);
      FIRE = FIRE0;
      XG = 0xffb060;
      if (t > .2f && t < .8f) {
        q = expf(-(t - .2f) * 7) * (1 + tier) * 1.5f;
        *sx = sinf(t * 95) * q;
        *sy = cosf(t * 77) * q;
      }
      return 0;
    case 3:
      WX = p->n > 1 ? p->half * .75f : 0;
      if (tier == 2) {
        float q = t / .4f;
        WX = 0;
        if (q < 1)
          for (int s = -1; s < 2; s += 2) fx_wind(x + s * (H + 22) * (1 - q * q), y, z, 0, t + .12f, T);
        WX = p->n > 1 ? p->half * .22f : 0;
        COL = 1;
        if (t > .3f) {
          float e = ss(.3f, .55f, t) * (1 - ss(T - .3f, T, t));
          fx_wind(x, y, z, 2, t - .3f, T - .3f);
          static const uint32_t W[4] = {0x9080e0, 0xb8acf8, 0xe4dcff, 0xffffff};
          shaft(x, y, z, 20 + WX, 96, t, W, e * .6f);
        }
        COL = 0;
      } else {
        WX = 0;
        float v = p->n > 1 ? ss(.08f, T - .15f, t) * 2 - 1 : 0;
        fx_wind(x + v * (H + 8), y, z, tier, t, T);
      }
      WX = 0;
      {
        float e = ss(0, .25f, t) * (1 - ss(T - .3f, T, t));
        static const uint32_t MIST[4] = {0x6a5cb8, 0x9488dc, 0xc4baf8, 0xf4f0ff};
        haze(x, y, z + 9, 60 + 20 * tier + (int)p->half * 2, 20 + 4 * tier, MIST, t * 1.6f, e * .75f);
      }
      return 0;
    case 4:
      if (tier == 0) {
        EACH(.05f) {
        float x = X, z = Z, g = ss(.03f, .22f, t), o = T - .4f;
        if (t < o) {
          if (g > .1f) crystal(x, y, z + 9, 28 * g, 38 * g, 0, 1, .78f);
          float g2 = ss(.14f, .3f, t);
          if (g2 > .2f) {
            crystal(x - 13, y, z + 10, 8 * g2, 15 * g2, -.3f, 1, 1);
            crystal(x + 13, y, z + 10, 8 * g2, 13 * g2, .32f, 1, 1);
          }
        } else
          burst(x, y + 12, z + 8, t - o, 60, 90, ICE, 5, 80, 85, .5f);
        if (t > .25f && t < o) glint(x - 6, y + 24, z + 11, 6 * fabsf(sinf(t * 6)), 0xcdf1ff, 1);
        light(x, y + 14, z + 6, 60, 0x80c8ff, .8f * g * (1 - ss(o, T, t)));
        gglow(x, y, z, 30, 0x60b0ff, .4f * g * (1 - ss(o, T, t)));
        }
        return 0;
      }
      hail(x, y, z, H + 4, 8 + tier * 5, t);
      t -= .2f;
      t_ -= .2f;
      T -= .1f;
      if (t < 0) {
        light(x, y + 14, z + 6, 70, 0x80c8ff, .4f);
        return 0;
      }
      if (p->n > 1) {
        EACH(.05f) fx_ice(X, y, Z - (g == m ? 4 : 0), g == m ? tier : tier ? tier - 1 : 0, t, T);
      } else
        fx_ice(x, y, z, tier, t, T);
      return 0;
    case 5:
      BG = p->n > 1 ? .45f : 1;
      EACH(.08f) {
        float l = fx_bolt(X, y, Z, p->n > 1 && g != m ? 1 : tier, t, T - .1f);
        if (l > q) q = l;
      }
      BG = 1;
      if (tier == 2)
        for (int k = 0; k < 7; k++) {
          float v = (t - .03f - k * .06f) / .34f;
          if (v > 0 && v < 1)
            shaft(x + (h1(k, 61) - .5f) * 2 * (H + 8), y, z + (k & 1 ? -9 : 4), 8 + 12 * h1(k, 62), 130, t + k, GILT,
                  sinf(v * PI) * .8f);
        }
      *sx = sinf(t * 90) * q * (tier == 2 ? 2 : .8f);
      return q;
    }
  switch (id) {
  case 0x12: fx_mark(x, y, z, 0, t, T); break;
  case 0x13: fx_mark(x, y, z, 1, t, T); break;
  case 0x14:
    fx_heal(x, y, z, 1, t, T);
    if (p->skill >= 0x2c && p->skill <= 0x31 && t > .25f && t < 1) {
      float v = (t - .25f) / .75f;
      vdisc(x, y + 12, z + 8, 7 * sinf(v * PI), 0xffffff, 0xb8fff0, .8f);
      vring(x, y + 12, z + 8, 8 + v * 20, 3, 0x40d8b0, 1 - v);
      vring(x, y + 12, z + 8, 4 + v * 14, 1.5f, 0xb8fff0, 1 - v);
      glow(x, y + 12, z + 9, 26, 0x90ffe0, .35f * (1 - v));
    }
    break;
  case 0x15:
    fx_cloud(x, y, z, 1, t, T);
    for (int k = 0; k < 3; k++) {
      float v = fmodf(t * .9f + k / 3.f, 1);
      vring(x, y + 11, z + 9, 23 - 13 * v, 1.5f, 0x58c0ff, .85f * sinf(v * PI) * (1 - ss(T - .3f, T, t)));
    }
    break;
  case 0x35:
    haze(x, y, z + 9, 86, 54, PINK, t * 2, ss(0, .2f, t) * (1 - ss(T - .4f, T, t)));
    haze(x + 9, y, z - 8, 70, 46, PINK, t * 2 + 4, ss(0, .2f, t) * (1 - ss(T - .4f, T, t)) * .8f);
    light(x, y + 12, z + 6, 60, 0xff50c0, .6f * (1 - ss(T - .4f, T, t)));
    gglow(x, y, z, 36, 0xff40b0, .3f * (1 - ss(T - .4f, T, t)));
    break;
  case 0x32:
    haze(x, y, z + 7, 72, 38, MIAS, t * 1.7f, ss(0, .2f, t) * (1 - ss(T - .35f, T, t)));
    haze(x - 7, y, z - 8, 64, 44, MIAS, t * 1.7f + 3, ss(0, .2f, t) * (1 - ss(T - .35f, T, t)) * .8f);
    light(x, y + 8, z + 4, 50, 0xc840b8, .45f * (1 - ss(T - .3f, T, t)));
    for (int k = 0; k < 8; k++) {
      float v = fmodf(h1(k, 51) + t * 1.1f, 1);
      int s = 1 + 2.4f * h1(k, 52);
      R r = canvas(s * 2 + 1, s * 2 + 1);
      for (int j = 0; j <= s * 2; j++)
        for (int i = 0; i <= s * 2; i++) {
          float d = hypotf(i - s, j - s);
          if (d < s + .3f) px(r, i, j, d > s - .9f ? 0xffa0f0 : (i < s && j > s) ? 0xffe8ff : 0xb030a0, d > s - .9f ? 255 : 190);
        }
      card(r, x + (h1(k, 53) - .5f) * 36 + 2 * sinf(v * 9 + k), y + v * 32, z + 8,
           (v < .85f) * ss(0, .15f, t) * (1 - ss(T - .25f, T, t)), 0);
    }
    break;
  case 0x33:
    if (t < T - .1f)
      for (int k = 0; k < 4; k++) {
        int s = (int)(t * 14) + k * 3, sd = s / 3 + k * 50;
        float bx = x + (h1(sd, 1) - .5f) * 26, by = y + 3 + h1(sd, 2) * 18;
        R q = canvas(13, 13);
        int X = 2 + h1(sd, 3) * 3, Y = 11, dir = h1(sd, 4) > .5f ? 1 : -1;
        for (int n = 0; n < 4; n++) {
          for (int l = 0; l < 3; l++) {
            int xx = dir > 0 ? X : 12 - X;
            for (int o = -1; o < 2; o++)
              for (int w = -1; w < 2; w++)
                if (!(o && w)) {
                  int c = (o || w);
                  int px_ = xx + o, py = Y + w;
                  if (px_ >= 0 && px_ < 13 && py >= 0 && py < 13 && (!c || !battle_fx.px[(q.y + py) * BATTLE_FX_W + q.x + px_]))
                    px(q, px_, py, c ? 0xf0b800 : 0xffffff, 255);
                }
            X += n & 1 ? -1 : 2;
            Y -= n & 1 ? 1 : 1;
          }
        }
        card(q, bx, by - 5, z + 7, s % 3 == 2 ? .5f : 1, 0);
      }
    light(x, y + 8, z + 6, 46, 0xffe860, .6f * (1 - ss(T - .3f, T, t)) * (.6f + .4f * sinf(t * 50)));
    gglow(x, y, z, 26, 0xe8d020, .3f * (1 - ss(T - .3f, T, t)));
    break;
  case 0x16: fx_daze(x, y, z, 0, t, T); break;
  case 0x34: fx_daze(x, y, z, 1, t, T); break;
  case 0x17:
    WIND = SAND;
    WG = 0xffd890;
    DB = 0xc89a4c;
    fx_wind(x, y, z, 1, t, T);
    WIND = WIND0;
    WG = 0xb4a4ff;
    DB = 0;
    break;
  case 0x18: fx_change(x, y, z, t, T); break;
  case 0x19:
    if (p->skill == 0x24)
      fx_robe(x, y, z, p->half, t, T);
    else if (p->skill == 0x26)
      EACH(.12f) fx_dome(X, y, Z, t, T);
    else
      fx_shield(x, y, z, p->half, t, T);
    break;
  case 0x1a:
    WIND = SNOW;
    WG = 0x90c8ff;
    DB = 0xf4fbff;
    WX = p->n > 1 ? p->half * .45f : 0;
    COL = 1;
    fx_wind(x, y, z, 2, t, T);
    COL = 0;
    WX = 0;
    DB = 0;
    WIND = WIND0;
    WG = 0xb4a4ff;
    break;
  case 0x1c:
    for (int i = 0; i < 60; i++) {
      float v = (t - h1(i, 91) * .7f) / .3f;
      if (v < 0 || v > 1) continue;
      dot(roundf(p->ax + (x + (h1(i, 92) - .5f) * 2 * H - p->ax) * v), y + 10 + 6 * sinf(v * PI), p->az + (z - p->az) * v + 4,
          2 + 3 * v, PALE[1 + i % 4], 1, 0);
    }
    FIRE = PALE;
    FG = 0x70b0ff;
    FG2 = 0x5090f0;
    fx_wall(x, y, z, H, 2, t, T);
    FIRE = FIRE0;
    FG = 0xff7a20;
    FG2 = 0xff6a18;
    break;
  case 0x28:
    FIRE = HELL;
    FG = 0x9a40f0;
    FG2 = 0x7a28d0;
    fx_wall(x, y, z - 5, H + 4, 0, t, T);
    FIRE = FIRE0;
    FG = 0xff7a20;
    FG2 = 0xff6a18;
    BOLT = HB;
    BG = .4f;
    EACH(.09f) {
      float l = fx_bolt(X, y, Z, g == m ? 2 : 1, t, T - .1f);
      if (l > q) q = l;
    }
    BG = 1;
    BOLT = BOLT0;
    *sx = sinf(t * 80) * q * 2;
    break;
  case 0x1b:
    fx_rocks(x, y, z, p->half + 12, t, T);
    if (t > .2f && t < 1.1f) *sy = sinf(t * 80) * .9f;
    break;
  case 0x1d: fx_slash(x, y, z, 4, t, T); break;
  case 0x22:
    SM = 1.25f;
    fx_slash(x, y, z, 6, t, T);
    SM = 1;
    if (t > .22f && t < .8f) {
      float q = (t - .22f) / .58f;
      int n = 26;
      R r = canvas(n * 2, n * 2);
      for (int j = 0; j < n * 2; j++)
        for (int i = 0; i < n * 2; i++) {
          float dx = i - n + .5f, dy = j - n + .5f, d = hypotf(dx, dy), a = atan2f(dy, dx);
          float R1 = (9 + 15 * fabsf(cosf(a * 4 + .3f)) * (.6f + .4f * cosf(a * 3))) * ss(0, .15f, q) * (1 - q * .4f),
                in = q < .4f ? -1 : R1 * (q - .4f) * 1.8f;
          if (d < R1 && d > in) px(r, i, j, d > R1 - 2 ? 0xe88a10 : d > R1 - 5 ? 0xffd040 : 0xfffbe0, 255);
        }
      card(r, x, y + 10 - n * UY, z + 9, 1, 0);
      *sx = sinf(t * 90) * 2 * (1 - q);
    }
    break;
  case 0x23:
    SM = .8f;
    for (int k = 0; k < 2; k++) fx_slash(x + (k ? 7 : -7), y + (k ? 4 : 0), z, 2, t - k * .18f, T);
    SM = 1;
    for (int k = 0; k < 12; k++) {
      float q = t - .12f - k * .03f;
      if (q < 0) continue;
      float X = x + (h1(k, 71) - .5f) * 50 + sinf(q * 5 + k) * 5, Y = y + 34 - q * 24 * (.7f + .6f * h1(k, 72));
      if (Y < y) continue;
      R r = canvas(5, 10);
      static const char *F = "..#...##..###..####.####.###..###..##...#...#....";
      for (int i = 0; i < 49; i++)
        if (F[i] == '#') px(r, i % 5, 9 - i / 5, i % 5 == 2 ? 0x5a4a78 : k & 1 ? 0xffffff : 0xc8d8f0, 255);
      card(r, X, Y, z + (h1(k, 73) - .3f) * 16, 1 - ss(T - .3f, T, t), 0);
    }
    break;
  case 0x24:
    SM = 1.2f;
    fx_slash(x, y, z, 5, t, T);
    SM = 1;
    break;
  case 0x25:
    SM = 1.15f;
    fx_slash(x, y, z, 3 + 4, t, T);
    SM = 1;
    ring(x, y, z, 6 + t * 50, 2, 0xe6f6ff, 1 - t * 1.3f, 0);
    break;
  case 0x26:
    SM = 1.5f;
    if (t < .37f) fx_slash(x, y, z, 6, t, T);
    SM = 1;
    blade(x, y, z, t - .28f);
    if (t > .5f) {
      BG = .5f;
      q = fx_bolt(x, y, z, 2, t - .5f, T - .5f);
      BG = 1;
    }
    *sx = sinf(t * 90) * q * 2;
    break;
  case 0x27:
    for (int g = 0; g < p->n; g++)
      for (int k = 0; k < 2; k++) fx_slash(p->gx[g] + (k ? 5 : -5), y + k * 4, p->gz[g], 4, t - g * .12f - k * .34f, T);
    break;
  case 0x1e:
  case 0x1f:
  case 0x20:
  case 0x21:
    fx_slash(x, y, z, id - 0x1e, t, T);
    if (id == 0x1f && t > .4f) q = fx_bolt(x, y, z, 0, t - .4f, T - .4f);
    break;
  case 0x29:
    if (t < .6f) rays(x, y + 15, z + 9, 75, t, GILT[3], ss(.05f, .2f, t) * (1 - ss(.35f, .6f, t)));
    glow(x, y + 20, z + 12, 170, 0xffffff, 2.4f * ss(.14f, .22f, t) * expf(-fmaxf(0, t - .22f) * 6));
    FIRE = HOLY;
    XG = 0xc89840;
    if (t > .3f)
      for (int k = 0; k < 3; k++)
        ring(x, y + 16, z + 2, 10 + (t - .3f - k * .1f) * 190, 5, k & 1 ? 0xffd050 : 0xffffff, 1 - (t - .3f) * 1.1f, 0);
    fx_bang(x, y, z, 3, t, T);
    for (int g = 0; g < p->n; g++)
      if (p->n > 1 && t > .15f + g * .08f) fx_bang(p->gx[g], y, p->gz[g] + 6, 1, t - .15f - g * .08f + .2f * 0, T);
    FIRE = FIRE0;
    XG = 0xffb060;
    if (t > .2f) {
      q = expf(-(t - .2f) * 4) * 5;
      *sx = sinf(t * 95) * q;
      *sy = cosf(t * 77) * q;
      q = 0;
    }
    break;
  case 0x2a:
    fx_orb(x, y, z, p->half, t, T);
    if (t > .42f && t < .85f) {
      float v = (t - .42f) / .43f, a = 1 - v;
      vring(x, y + 20, z + 10, 8 + v * 44, 3, 0xb890ff, a);
      int l = 30 + 80 * ss(0, .3f, v);
      R r = canvas(l * 2, 7);
      for (int j = 0; j < 7; j++)
        for (int i = 0; i < l * 2; i++) {
          float w = 3.5f * (1 - abs(i - l) / (float)l);
          if (abs(j - 3) < w) px(r, i, j, abs(j - 3) < w * .5f ? 0xffffff : 0xc8a0ff, 255);
        }
      face(r, x, y + 20, z + 11, a);
      R s = canvas(7, l * 2);
      for (int j = 0; j < l * 2; j++)
        for (int i = 0; i < 7; i++) {
          float w = 3.5f * (1 - abs(j - l) / (float)l);
          if (abs(i - 3) < w) px(s, i, j, abs(i - 3) < w * .5f ? 0xffffff : 0xc8a0ff, 255);
        }
      face(s, x, y + 20, z + 11, a);
    }
    if (t > .45f) {
      q = expf(-(t - .45f) * 5) * 4;
      *sx = sinf(t * 95) * q;
      *sy = cosf(t * 77) * q;
      q = 0;
    }
    break;
  case 0x2b: fx_demagic(x, y, z, p->half, t, T); break;
  case 0x2c: fx_food(x, y, z, t, T); break;
  case 0x30: fx_stop(x, y, z, t, T); break;
  case 0x31: fx_seal(x, y, z, p->ax, p->az, 1, t, T); break;
  }
  return q;
}
bool battle_fx_moved;
void battle_fx_update(Hd2dScene *v, GB *gb) {
  long f = gb->frame_count;
  bool battle = gb->mem[0xc88a] == 2 && v->battle > 0;
  if (battle && f == last_f && !battle_fx_moved) return; // a display faster than the game: the same picture again
  bool jumped = f < last_f || f - last_f > 30 || battle_fx_moved;
  battle_fx_moved = false;
  last_f = f; // (another moment: a state loaded, a rewind)

  static int used = BATTLE_FX_H;
  if (battle_fx.cy + battle_fx.rowh + 1 < BATTLE_FX_H)
    used = battle_fx.cy + battle_fx.rowh + 1;
  else
    used = BATTLE_FX_H;
  battle_fx.n[0] = battle_fx.n[1] = 0;
  battle_fx.cx = battle_fx.cy = battle_fx.rowh = 0;
  memset(battle_fx.lp, 0, sizeof battle_fx.lp);
  nl = 0;
  battle_fx.sx = battle_fx.sy = 0;
  static float dim = 1, z_ = 1, p_ = 0, tx, tz, cards = 1;
  static int was, pst;
  if (!battle || jumped) {
    battle_fx.zoom = battle_fx.dim = dim = z_ = 1;
    battle_fx.pan = p_ = 0;
    memset(PL, 0, sizeof PL);
    casting = 0;
    was = pst = 0;
    atk_reset();
    battle_fx.cards = cards = battle_fx.names = 1;
    return;
  }
  memset(battle_fx.px, 0, (size_t)used * BATTLE_FX_W * 4);
  uint8_t *w1 = gb_wram_bank(gb, 1);
#undef M
#define M(a) w1[(a) - 0xd000]
  int e = M(0xda80), sk = M(0xdb8a), act = M(0xdb88), tgt = M(0xdb89), S = M(0xd9ec), sub = M(0xd9ed), step = M(0xd9ee);
  if (tgt == 255) tgt = act; /* an action on oneself has no target */
  int id = sk < 0xe0 ? FXID[sk] : N;
  if (S != 7 || sub == 0) {
    done_ = 0;
    casting = 0;
  }
  if (S == 7 && sub == 1 && step >= 1 && step < 14 && !casting && !done_ && id != N) {
    casting = 1;
    c0 = f;
    cast_id = id;
    act_ = act;
  } // named: the caster gets ready
  bool plays = false;                     // (an enemy healing itself: the original's effect comes after the blow, ours with it)
  for (int i = 0; i < 4; i++) plays |= PL[i].on && PL[i].id == id && PL[i].tgt == tgt && f - PL[i].f0 < 45 && id == 0x14;
  if (e == 2 && was != 2 && id != N && !plays) {
    begin(v, sk, id, tgt, act, f);
    done_ = 1;
  }
  bool now = S == 7 && ((sub == 1 && step >= 14) || (sk == 0x26 && casting && f - c0 > 22) ||
                        (sub == 4 && step >= 2 &&
                            id == 0x14)); // MagicWall says nothing more once it is named; Farewell heals in a state of its own
  if (sk == 0x26) tgt = act;
  if (now && !pst && id != N && tgt < 8 && !(done_ && (tgt > 3 || grp(sk)))) {
    begin(v, sk, id, tgt, act, f);
    if (grp(sk) || tgt > 3) done_ = 1;
  }
  was = e;
  pst = now;
  float x, y, z;
  if (casting && magic(cast_id) && at(v, act_, &x, &y, &z)) fx_sign(x, y, z, (f - c0) / 60.f, .95f);
  float want = 1, zoom = 1, pan = 0;
  Play *last = 0;
  if (casting && f - c0 < 100) {
    want = magic(cast_id) ? .62f : .85f;
  }
  for (int i = 0; i < 4; i++) {
    Play *p = &PL[i];
    if (!p->on) continue;
    float t = (f - p->f0) / 60.f, T = 1.45f;
    if (t > T + .6f) {
      p->on = 0;
      continue;
    }
    float sx = 0, sy = 0;
    draw(p, t, T, &sx, &sy);
    battle_fx.sx += sx;
    battle_fx.sy += sy;
    if (t < T && (!last || p->f0 > last->f0)) last = p;
  }
  if (last) {
    bool foe = last->tgt > 3, mg = magic(last->id), b = big(last->id);
    want = !mg ? .42f : b ? .28f : .36f;
    zoom = !mg ? .72f : b ? .74f : .68f;
    if (last->half > 20) zoom = fmaxf(zoom, .82f);
    pan = .72f;
    tx = last->x;
    tz = last->z - (foe ? b ? 20 : 16 : -2);
    if (!foe) pan = .5f;
  }
  if (ATTACK_MOVES) {
    if (e == 2 && id != N && struck(sk) && fx_f0 == f) slash = f;
    float w2 = want, z2 = zoom, p2 = pan, x2 = tx, zz = tz;
    crit_said = battle_fx_crit(gb);
    land(f, act);
    atk_frame(v, w1, f, &w2, &z2, &p2, &x2, &zz);
    want = w2;
    if (!last) {
      zoom = z2;
      pan = p2;
      tx = x2;
      tz = zz;
    }
  }
  fxs = A.on && A.fs && f - A.fs < 14;
  if (S == 7 && id != N) v->fx_any = false; // the original's own small effect, drawn anew here
  cards += ((last && last->tgt > 3 ? 0 : 1) - cards) * .2f;
  battle_fx.cards = cards;
  // the enemies' names: away for an effect on them, a blow to or from one, and while a number stands where they are
  // (done_: a spell has played and the game still says what it did, one enemy after another)
  bool busy = (last && last->tgt > 3) || (done_ && tgt > 3 && tgt < 8) || (A.on && A.fs && f - A.fs < 50);
  for (int i = 0; i < 6; i++) busy |= NUM[i].on && NUM[i].s > 3;
  battle_fx.names += ((busy ? 0 : 1) - battle_fx.names) * (busy ? .35f : .15f);
  dim += (want - dim) * (fxs ? .34f : .16f);
  z_ += (zoom - z_) * (fxs ? .22f : .09f);
  p_ += (pan - p_) * (fxs ? .22f : .09f);
  battle_fx.dim = dim;
  battle_fx.zoom = z_;
  battle_fx.pan = p_;
  battle_fx.tx = tx;
  battle_fx.tz = tz;
}
bool battle_fx_has(int skill) { return skill >= 0 && skill < 0xe0 && FXID[skill] != N; }
bool battle_fx_whole(int skill) { return grp(skill); }
bool battle_fx_hurts(int skill) {
  int id = skill >= 0 && skill < 0xe0 ? FXID[skill] : N;
#ifdef AHEAD_ALL
  return id != N;
#endif
  return id < 0x12 || id == 0x14 || (id >= 0x1a && id <= 0x2a);
}
int battle_fx_tall(const Hd2dScene *v, int s) { return tall(v, s); }
