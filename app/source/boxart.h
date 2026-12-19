#pragma once
#include <3ds.h>
#include <stdbool.h>

// box art for a ROM (its file name without .gba): from the cache on the SD, else downloaded.
// RGBA pixels (free with boxartFree) or NULL.
u8 *boxartLoad(const char *romName, int *w, int *h, bool *fromNet);
void boxartFree(u8 *px);
// the 48x48 RGBA cartridge icon; art may be NULL
void boxartMakeIcon(u8 *icon, const u8 *art, int w, int h);
