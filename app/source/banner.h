#pragma once
#include <3ds.h>
#include <stdbool.h>

// rebuilds the banner (CBMD) in its ExeFS slot with a 256x128 RGBA picture; false: left as it was
bool bannerRebuild(u8 *slot, u32 slotSize, const u8 *rgba);
