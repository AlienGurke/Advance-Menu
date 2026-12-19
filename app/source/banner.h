#pragma once
#include <3ds.h>
#include <stdbool.h>

// rebuilds the banner (CBMD) in its ExeFS slot: a 256x128 RGBA picture (NULL: the template's) and
// optionally an own sound (interleaved stereo PCM16 at rate; NULL: the template's); false: left as it was
bool bannerRebuild(u8 *slot, u32 slotSize, const u8 *rgba, const s16 *pcm, u32 samples, u32 rate);
// an own banner sound from the SD (sdmc:/3ds/advance_menu/banner.wav): interleaved stereo PCM16
// at 32 kHz, at most 3 s (frames = sample pairs); free() it. NULL: none or not readable
s16 *bannerLoadSound(u32 *samples, u32 *rate);
