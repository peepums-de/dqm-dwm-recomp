#ifndef PNG_H
#define PNG_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
bool png_write_rgb(const char *path, const uint8_t *rgb, int w, int h);
// A PNG file's picture as RGB24 (malloc'd), transparent parts laid over bg (RGB), or NULL when it
// is not an 8-bit-per-channel PNG this reads: grey, RGB, palette (1-8 bit), grey+alpha, RGBA; no
// interlacing. Small pictures only (RetroAchievements' badges): up to 1024x1024.
uint8_t *png_read_rgb(const uint8_t *data, size_t size, const uint8_t bg[3], int *w, int *h);
#endif
