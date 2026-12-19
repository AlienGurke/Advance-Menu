#pragma once
#include <3ds.h>
#include <stdbool.h>

// box art for a ROM (its file name without .gba): from the cache on the SD, else downloaded.
// RGBA pixels (free with boxartFree) or NULL.
u8 *boxartLoad(const char *romName, int *w, int *h, bool *fromNet);
void boxartFree(u8 *px);
// the 48x48 RGBA HOME menu icon (the box art; without: a cartridge); art may be NULL
void boxartMakeIcon(u8 *icon, const u8 *art, int w, int h);
// the 256x128 RGBA banner: a large cartridge with the box art as its label
void boxartMakeBanner(u8 *banner, const u8 *art, int w, int h);
