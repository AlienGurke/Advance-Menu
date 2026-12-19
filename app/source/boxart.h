#pragma once
#include <3ds.h>
#include <stdbool.h>

// box art for a ROM (its file name without .gba): from the cache on the SD, else downloaded.
// RGBA pixels (free with boxartFree) or NULL.
u8 *boxartLoad(const char *romName, int *w, int *h, bool *fromNet);
void boxartFree(u8 *px);
// only from the cache (no network)
u8 *boxartLoadCached(const char *romName, int *w, int *h);
bool boxartCached(const char *romName);
// downloads it into the cache: 1 there, 0 not found, -1 no connection (or aborted)
int boxartFetch(const char *romName);
void boxartInit(void);
// stops a running download (on exit)
void boxartAbort(void);
// closes the network (on exit; after the download thread ended)
void boxartShutdown(void);
// the 48x48 RGBA HOME menu icon (the box art; without: a cartridge); art may be NULL
void boxartMakeIcon(u8 *icon, const u8 *art, int w, int h);
// the 256x128 RGBA banner: a large cartridge with the box art as its label
void boxartMakeBanner(u8 *banner, const u8 *art, int w, int h);
// the 48x48 icon and the 256x128 banner of a game (either may be NULL): from the SD
// (icons/, banners/) or made once from the box art in the cache; false: no box art
bool boxartPictures(const char *romName, u8 *icon, u8 *banner);
// icon and banner already on the SD
bool boxartPrepared(const char *romName);
// puts them on the SD if they are not there (made from the box art); false: no box art
bool boxartPrepare(const char *romName);
// the 48x48 icon from the box art in the cache (kept small on the SD for the next time);
// false: no box art yet - the plain cartridge icon
bool boxartIcon(const char *romName, u8 *icon);
// speed test of one game's pictures: ms[4] = read, decode, make, write (-1: not done)
bool boxartBench(const char *romName, double *ms);
