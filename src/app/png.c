// PNG files: writing screenshots and reading RetroAchievements badges.
// From the Oracles port (kirby-letsgo/oracles-decomp, GPL-3.0), unchanged.
#include "app/png.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t crc_table[256];

static void crc_init(void) {
  if (crc_table[1]) return;
  for (uint32_t n = 0; n < 256; n++) {
    uint32_t c = n;
    for (int k = 0; k < 8; k++) c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
    crc_table[n] = c;
  }
}

static uint32_t crc32_update(uint32_t c, const uint8_t *p, size_t n) {
  c = ~c;
  for (size_t i = 0; i < n; i++) c = crc_table[(c ^ p[i]) & 0xff] ^ (c >> 8);
  return ~c;
}

static void put32(FILE *f, uint32_t v) {
  uint8_t b[4] = {v >> 24, v >> 16, v >> 8, v};
  fwrite(b, 1, 4, f);
}

static void chunk(FILE *f, const char *type, const uint8_t *data, size_t len) {
  put32(f, (uint32_t)len);
  fwrite(type, 1, 4, f);
  if (len) fwrite(data, 1, len, f);
  uint32_t c = crc32_update(0, (const uint8_t *)type, 4);
  c = crc32_update(c, data, len);
  put32(f, c);
}

bool png_write_rgb(const char *path, const uint8_t *rgb, int w, int h) {
  crc_init();
  FILE *f = fopen(path, "wb");
  if (!f) return false;
  size_t rowlen = (size_t)w * 3 + 1, rawlen = rowlen * h;
  uint8_t *raw = malloc(rawlen);
  for (int y = 0; y < h; y++) {
    raw[y * rowlen] = 0;
    memcpy(raw + y * rowlen + 1, rgb + (size_t)y * w * 3, (size_t)w * 3);
  }
  size_t nblocks = (rawlen + 65534) / 65535;
  size_t zlen = 2 + rawlen + nblocks * 5 + 4;
  uint8_t *z = malloc(zlen);
  size_t zp = 0;
  z[zp++] = 0x78; z[zp++] = 0x01;
  uint32_t a = 1, b = 0;
  for (size_t i = 0; i < rawlen; i++) { a = (a + raw[i]) % 65521; b = (b + a) % 65521; }
  for (size_t off = 0; off < rawlen; off += 65535) {
    size_t len = rawlen - off < 65535 ? rawlen - off : 65535;
    z[zp++] = off + len == rawlen ? 1 : 0;
    z[zp++] = len & 0xff; z[zp++] = len >> 8;
    z[zp++] = ~len & 0xff; z[zp++] = (~len >> 8) & 0xff;
    memcpy(z + zp, raw + off, len);
    zp += len;
  }
  uint32_t adler = (b << 16) | a;
  z[zp++] = adler >> 24; z[zp++] = adler >> 16; z[zp++] = adler >> 8; z[zp++] = adler;
  static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
  fwrite(sig, 1, 8, f);
  uint8_t ihdr[13] = {w >> 24, w >> 16, w >> 8, w, h >> 24, h >> 16, h >> 8, h, 8, 2, 0, 0, 0};
  chunk(f, "IHDR", ihdr, 13);
  chunk(f, "IDAT", z, zp);
  chunk(f, "IEND", NULL, 0);
  fclose(f);
  free(raw);
  free(z);
  return true;
}

// --- reading ------------------------------------------------------------------------------------

#include "app/archive.h"

static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static int paeth(int a, int b, int c) {
  int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
  return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

uint8_t *png_read_rgb(const uint8_t *data, size_t size, const uint8_t bg[3], int *w_out, int *h_out) {
  static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
  if (size < 8 || memcmp(data, sig, 8)) return NULL;
  uint32_t w = 0, h = 0;
  int depth = 0, type = -1, interlace = 0;
  uint8_t pal[256][4];
  memset(pal, 255, sizeof pal);
  uint8_t *idat = NULL;
  size_t idat_n = 0, idat_cap = 0;
  bool ok = true;
  for (size_t p = 8; p + 12 <= size;) {
    uint32_t len = get32(data + p);
    const uint8_t *t = data + p + 4, *d = data + p + 8;
    if (len > size - p - 12) { ok = false; break; }
    if (!memcmp(t, "IHDR", 4) && len >= 13) {
      w = get32(d), h = get32(d + 4), depth = d[8], type = d[9], interlace = d[12];
    } else if (!memcmp(t, "PLTE", 4)) {
      for (uint32_t i = 0; i < len / 3 && i < 256; i++) pal[i][0] = d[i * 3], pal[i][1] = d[i * 3 + 1], pal[i][2] = d[i * 3 + 2];
    } else if (!memcmp(t, "tRNS", 4) && type == 3) {
      for (uint32_t i = 0; i < len && i < 256; i++) pal[i][3] = d[i];
    } else if (!memcmp(t, "IDAT", 4)) {
      if (idat_n + len > idat_cap) {
        idat_cap = (idat_n + len) * 2;
        uint8_t *n = realloc(idat, idat_cap);
        if (!n) { ok = false; break; }
        idat = n;
      }
      memcpy(idat + idat_n, d, len);
      idat_n += len;
    } else if (!memcmp(t, "IEND", 4)) break;
    p += 12 + (size_t)len;
  }
  int channels = type == 0 ? 1 : type == 2 ? 3 : type == 3 ? 1 : type == 4 ? 2 : type == 6 ? 4 : 0;
  bool depth_ok = depth == 8 || (type == 3 && (depth == 1 || depth == 2 || depth == 4));
  if (!ok || !idat || idat_n < 2 || !channels || !depth_ok || interlace || !w || !h || w > 1024 || h > 1024) { free(idat); return NULL; }
  size_t raw_n = 0;
  uint8_t *raw = archive_inflate(idat + 2, idat_n - 2, &raw_n);   // past the zlib header
  free(idat);
  size_t stride = ((size_t)w * channels * depth + 7) / 8, bpp = channels * depth >= 8 ? (size_t)channels * depth / 8 : 1;
  if (!raw || raw_n < (stride + 1) * h) { free(raw); return NULL; }
  uint8_t *rows = malloc(stride * h), *out = malloc((size_t)w * h * 3);
  if (!rows || !out) { free(raw); free(rows); free(out); return NULL; }
  for (uint32_t y = 0; y < h; y++) {
    const uint8_t *src = raw + y * (stride + 1) + 1;
    uint8_t *row = rows + y * stride, *up = y ? row - stride : NULL;
    int filter = src[-1];
    for (size_t x = 0; x < stride; x++) {
      int a = x >= bpp ? row[x - bpp] : 0, b = up ? up[x] : 0, c = up && x >= bpp ? up[x - bpp] : 0;
      int v = src[x];
      if (filter == 1) v += a;
      else if (filter == 2) v += b;
      else if (filter == 3) v += (a + b) / 2;
      else if (filter == 4) v += paeth(a, b, c);
      row[x] = (uint8_t)v;
    }
  }
  free(raw);
  for (uint32_t y = 0; y < h; y++)
    for (uint32_t x = 0; x < w; x++) {
      const uint8_t *row = rows + y * stride;
      int r, g, b, al = 255;
      if (type == 3) {
        int per = 8 / depth, idx = (row[x / per] >> ((per - 1 - x % per) * depth)) & ((1 << depth) - 1);
        r = pal[idx][0], g = pal[idx][1], b = pal[idx][2], al = pal[idx][3];
      } else {
        const uint8_t *px = row + x * channels;
        if (channels <= 2) r = g = b = px[0]; else r = px[0], g = px[1], b = px[2];
        if (channels == 2) al = px[1];
        if (channels == 4) al = px[3];
      }
      uint8_t *o = out + ((size_t)y * w + x) * 3;
      o[0] = (uint8_t)((r * al + bg[0] * (255 - al)) / 255);
      o[1] = (uint8_t)((g * al + bg[1] * (255 - al)) / 255);
      o[2] = (uint8_t)((b * al + bg[2] * (255 - al)) / 255);
    }
  free(rows);
  *w_out = (int)w, *h_out = (int)h;
  return out;
}
