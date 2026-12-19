// Advance Menu - HOME menu banner (top screen) for a forwarder: the template's banner (CBMD) is
// rebuilt with a new 256x128 picture; its CGFX header and sound are kept.
//
// Copyright (C) 2026 AlienGurke. GPL-3.0-or-later.

#include "banner.h"

#include <stdlib.h>
#include <string.h>

#define CGFX_HEADER 0x1580 // the banner model before its 256x128 RGBA4444 texture
#define CGFX_SIZE   (CGFX_HEADER + 256 * 128 * 2)

static u32 rd32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static void wr32(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }

// LZ11 (as in the HOME menu banners)
static u8 *lz11Decompress(const u8 *in, u32 inSize, u32 *outSize)
{
	if(inSize < 4 || in[0] != 0x11) return NULL;
	const u32 size = in[1] | in[2] << 8 | in[3] << 16;
	u8 *out = malloc(size);
	if(!out) return NULL;
	u32 i = 4, o = 0;
	while(o < size && i < inSize)
	{
		const u8 flags = in[i++];
		for(int b = 7; b >= 0 && o < size && i < inSize; b--)
		{
			if(!(flags & (1 << b))) { out[o++] = in[i++]; continue; }
			if(i + 1 >= inSize) break;
			u32 len, disp;
			const u8 b0 = in[i];
			if((b0 >> 4) == 0)
			{
				if(i + 2 >= inSize) break;
				len = (((b0 & 0xF) << 4) | (in[i + 1] >> 4)) + 0x11;
				disp = (((in[i + 1] & 0xF) << 8) | in[i + 2]) + 1;
				i += 3;
			}
			else if((b0 >> 4) == 1)
			{
				if(i + 3 >= inSize) break;
				len = (((b0 & 0xF) << 12) | (in[i + 1] << 4) | (in[i + 2] >> 4)) + 0x111;
				disp = (((in[i + 2] & 0xF) << 8) | in[i + 3]) + 1;
				i += 4;
			}
			else
			{
				len = (b0 >> 4) + 1;
				disp = (((b0 & 0xF) << 8) | in[i + 1]) + 1;
				i += 2;
			}
			if(disp > o) { free(out); return NULL; }
			for(u32 k = 0; k < len && o < size; k++, o++) out[o] = out[o - disp];
		}
	}
	if(o != size) { free(out); return NULL; }
	*outSize = size;
	return out;
}

// greedy LZ11 with a hash chain over the last 4 KB
static u8 *lz11Compress(const u8 *in, u32 size, u32 *outSize)
{
	u8 *out = malloc(4 + size + size / 8 + 16);
	s32 *head = malloc(4096 * sizeof(s32)), *prev = malloc(size * sizeof(s32));
	if(!out || !head || !prev) { free(out); free(head); free(prev); return NULL; }
	for(int k = 0; k < 4096; k++) head[k] = -1;
	out[0] = 0x11; out[1] = (u8)size; out[2] = (u8)(size >> 8); out[3] = (u8)(size >> 16);
	u32 o = 4, i = 0;
	while(i < size)
	{
		const u32 flagPos = o++;
		u8 flags = 0;
		for(int b = 7; b >= 0 && i < size; b--)
		{
			u32 bestLen = 0, bestDisp = 0;
			if(i + 2 < size)
			{
				const u32 h = ((in[i] << 4) ^ (in[i + 1] << 2) ^ in[i + 2]) & 0xFFF;
				int tries = 64;
				for(s32 p = head[h]; p >= 0 && i - (u32)p <= 0x1000 && tries--; p = prev[p])
				{
					u32 len = 0;
					const u32 maxLen = size - i < 0x10110 ? size - i : 0x10110;
					while(len < maxLen && in[p + len] == in[i + len]) len++;
					if(len > bestLen) { bestLen = len; bestDisp = i - (u32)p; if(len == maxLen) break; }
				}
			}
			const u32 step = bestLen >= 3 ? bestLen : 1;
			for(u32 k = 0; k < step; k++, i++)
				if(i + 2 < size)
				{
					const u32 h = ((in[i] << 4) ^ (in[i + 1] << 2) ^ in[i + 2]) & 0xFFF;
					prev[i] = head[h];
					head[h] = (s32)i;
				}
			if(bestLen < 3) { out[o++] = in[i - 1]; continue; }
			flags |= (u8)(1 << b);
			const u32 d = bestDisp - 1;
			if(bestLen <= 0x10)
			{
				out[o++] = (u8)(((bestLen - 1) << 4) | (d >> 8));
				out[o++] = (u8)d;
			}
			else if(bestLen <= 0x110)
			{
				const u32 l = bestLen - 0x11;
				out[o++] = (u8)(l >> 4);
				out[o++] = (u8)(((l & 0xF) << 4) | (d >> 8));
				out[o++] = (u8)d;
			}
			else
			{
				const u32 l = bestLen - 0x111;
				out[o++] = (u8)(0x10 | (l >> 12));
				out[o++] = (u8)(l >> 4);
				out[o++] = (u8)(((l & 0xF) << 4) | (d >> 8));
				out[o++] = (u8)d;
			}
		}
		out[flagPos] = flags;
	}
	while(o % 4) out[o++] = 0;
	free(head);
	free(prev);
	*outSize = o;
	return out;
}

bool bannerRebuild(u8 *slot, u32 slotSize, const u8 *rgba)
{
	if(slotSize < 0x88 || memcmp(slot, "CBMD", 4) != 0) return false;
	const u32 cgfxOff = rd32(slot + 8), cwavOff = rd32(slot + 0x84);
	if(cgfxOff < 0x88 || cgfxOff >= slotSize || cwavOff <= cgfxOff || cwavOff >= slotSize) return false;

	u32 cgfxSize = 0;
	u8 *cgfx = lz11Decompress(slot + cgfxOff, cwavOff - cgfxOff, &cgfxSize);
	if(!cgfx || cgfxSize != CGFX_SIZE) { free(cgfx); return false; }

	// the picture as RGBA4444 in 8x8 Morton tiles
	u16 *tex = (u16 *)(cgfx + CGFX_HEADER);
	for(u32 y = 0; y < 128; y++)
		for(u32 x = 0; x < 256; x++)
		{
			const u32 idx = (((y >> 3) * 32 + (x >> 3)) << 6) +
			                ((x & 1) | ((y & 1) << 1) | ((x & 2) << 1) | ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3));
			const u8 *p = rgba + (y * 256 + x) * 4;
			tex[idx] = (u16)(((p[0] & 0xF0) << 8) | ((p[1] & 0xF0) << 4) | (p[2] & 0xF0) | (p[3] >> 4));
		}

	u32 compSize = 0;
	u8 *comp = lz11Compress(cgfx, cgfxSize, &compSize);
	free(cgfx);
	if(!comp) return false;

	// the sound: from the old CWAV offset to its own size field (CWAV header: size at 0x0C)
	const u8 *cwav = slot + cwavOff;
	const u32 cwavSize = memcmp(cwav, "CWAV", 4) == 0 ? rd32(cwav + 0xC) : 0;
	const u32 newCwavOff = (0x88 + compSize + 0xF) & ~0xFu;
	if(!cwavSize || cwavOff + cwavSize > slotSize || newCwavOff + cwavSize > slotSize) { free(comp); return false; }

	u8 *sound = malloc(cwavSize);
	if(!sound) { free(comp); return false; }
	memcpy(sound, cwav, cwavSize);
	memset(slot + 0x88, 0, slotSize - 0x88);
	memcpy(slot + 0x88, comp, compSize);
	memcpy(slot + newCwavOff, sound, cwavSize);
	for(int i = 0; i < 14; i++) wr32(slot + 8 + i * 4, i == 0 ? 0x88 : 0);
	wr32(slot + 0x84, newCwavOff);
	free(sound);
	free(comp);
	return true;
}
