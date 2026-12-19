#pragma once
#include <3ds.h>
#include <stdbool.h>

// box art of a ROM (its file name without .gba) of an older version (PNG on the SD); free with
// boxartFree
u8 *boxartLoadCached(const char *romName, int *w, int *h);
void boxartFree(u8 *px);
// the game's pictures are on the SD (or its box art PNG of an older version)
bool boxartCached(const char *romName);
// pictures from the SD, else box art downloaded and icon and banner made from it (icon / banner
// may be NULL): 1 there, 0 no box art for this game, -1 no connection (or aborted)
int boxartFetch(const char *romName, u8 *icon, u8 *banner);
// the same without the SD write: the pictures as one image (BOXART_IMAGE_BYTES: "AMC1", icon at
// BOXART_ICON_OFF, banner at BOXART_BANNER_OFF, "END1") - shown at once, stored afterwards with
// boxartStore
#define BOXART_IMAGE_BYTES (4 + 48 * 48 * 4 + 256 * 128 * 4 + 4)
#define BOXART_ICON_OFF    4
#define BOXART_BANNER_OFF  (4 + 48 * 48 * 4)
int boxartFetchMem(const char *romName, u8 *image);
// only the download (no look at the SD: a long SD write elsewhere never holds it up)
int boxartDownloadMem(const char *romName, u8 *image);
void boxartMakeDirs(void);
bool boxartStore(const char *romName, const u8 *image);
// a whole file onto the SD in one go (temporary name, then renamed)
bool boxartWriteWhole(const char *path, const void *data, u32 size);
void boxartInit(void);
// stops a running download (on exit)
void boxartAbort(void);
void boxartResetAbort(void);
// closes the network (on exit; after the download thread ended)
void boxartShutdown(void);
// the 48x48 RGBA HOME menu icon (the box art; without: a cartridge); art may be NULL
void boxartMakeIcon(u8 *icon, const u8 *art, int w, int h);
// the 256x128 RGBA banner: a large cartridge with the box art as its label
void boxartMakeBanner(u8 *banner, const u8 *art, int w, int h);
// the 48x48 icon and the 256x128 banner of a game (either may be NULL): from the SD
// (cache/<name>.bin) or made once from a box art PNG of an older version; false: none
bool boxartPictures(const char *romName, u8 *icon, u8 *banner);
// icon and banner already on the SD
bool boxartPrepared(const char *romName);
// puts them on the SD if they are not there (made from the box art); false: no box art
bool boxartPrepare(const char *romName);
// the 48x48 icon from the SD only (never made here); false: the plain cartridge icon
bool boxartIcon(const char *romName, u8 *icon);
// speed test of one game's pictures: ms[0] read, ms[3] write (-1: not done)
bool boxartBench(const char *romName, double *ms);
