// Advance Menu - HOME menu banner (top screen) for a forwarder: the template's banner (CBMD) is
// rebuilt with a new 256x128 picture and optionally an own sound; its CGFX header is kept.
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

static void wr16(u8 *p, u16 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); }

// a stereo PCM16 CWAV as bannertool writes it (header 0x40, INFO 0x60, DATA, one block per channel);
// pcm: interleaved stereo; cut to what fits in room. NULL if nothing fits
static u8 *cwavBuild(const s16 *pcm, u32 frames, u32 rate, u32 room, u32 *outSize)
{
	const u32 head = 0x40, info = 0x60, dataHead = 0x20;
	if(room < head + info + dataHead + 4 * 64) return NULL;
	if(head + info + dataHead + frames * 4 > room) frames = (room - head - info - dataHead) / 4;
	const u32 perChannel = frames * 2, dataSize = dataHead + perChannel * 2, total = head + info + dataSize;
	u8 *o = calloc(total, 1);
	if(!o) return NULL;
	memcpy(o, "CWAV", 4);
	wr16(o + 0x04, 0xFEFF);
	wr16(o + 0x06, (u16)head);
	wr32(o + 0x08, 0x02010000);
	wr32(o + 0x0C, total);
	wr16(o + 0x10, 2);
	wr16(o + 0x14, 0x7000); wr32(o + 0x18, head); wr32(o + 0x1C, info);
	wr16(o + 0x20, 0x7001); wr32(o + 0x24, head + info); wr32(o + 0x28, dataSize);
	u8 *in = o + head;
	memcpy(in, "INFO", 4);
	wr32(in + 0x04, info);
	in[0x08] = 1;                    // PCM16, no loop
	wr32(in + 0x0C, rate);
	wr32(in + 0x10, 0);
	wr32(in + 0x14, frames);         // loop end = length
	wr32(in + 0x1C, 2);              // channel info table
	for(u32 c = 0; c < 2; c++)
	{
		u8 *ref = in + 0x20 + c * 8, *ci = in + 0x30 + c * 0x14;
		wr16(ref, 0x7100);
		wr32(ref + 4, 4 + 2 * 8 + c * 0x14);
		wr16(ci, 0x1F00);
		wr32(ci + 4, dataHead - 8 + c * perChannel);
		wr32(ci + 12, 0xFFFFFFFF);
	}
	u8 *d = o + head + info;
	memcpy(d, "DATA", 4);
	wr32(d + 4, dataSize);
	for(u32 f = 0; f < frames; f++)
		for(u32 c = 0; c < 2; c++) wr16(d + dataHead + c * perChannel + f * 2, (u16)pcm[f * 2 + c]);
	*outSize = total;
	return o;
}

bool bannerRebuild(u8 *slot, u32 slotSize, const u8 *rgba, const s16 *pcm, u32 samples, u32 rate)
{
	if(slotSize < 0x88 || memcmp(slot, "CBMD", 4) != 0) return false;
	const u32 cgfxOff = rd32(slot + 8), cwavOff = rd32(slot + 0x84);
	if(cgfxOff < 0x88 || cgfxOff >= slotSize || cwavOff <= cgfxOff || cwavOff >= slotSize) return false;

	u32 cgfxSize = 0;
	u8 *cgfx = lz11Decompress(slot + cgfxOff, cwavOff - cgfxOff, &cgfxSize);
	if(!cgfx || cgfxSize != CGFX_SIZE) { free(cgfx); return false; }

	// the picture as RGBA4444 in 8x8 Morton tiles
	u16 *tex = (u16 *)(cgfx + CGFX_HEADER);
	for(u32 y = 0; rgba && y < 128; y++)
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

	// the sound: the template's CWAV, or an own one built from pcm (the HOME menu plays only
	// stereo banner sounds of at most 3 s; anything else gives its default beep)
	const u8 *cwav = slot + cwavOff;
	const u32 cwavSize = memcmp(cwav, "CWAV", 4) == 0 ? rd32(cwav + 0xC) : 0;
	const u32 newCwavOff = (0x88 + compSize + 0x1F) & ~0x1Fu;
	if(!cwavSize || cwavOff + cwavSize > slotSize || newCwavOff >= slotSize) { free(comp); return false; }
	u32 soundSize = 0;
	u8 *sound = NULL;
	if(pcm && samples) sound = cwavBuild(pcm, samples, rate, slotSize - newCwavOff, &soundSize);
	if(!sound)
	{
		if(newCwavOff + cwavSize > slotSize) { free(comp); return false; }
		sound = malloc(cwavSize);
		if(!sound) { free(comp); return false; }
		memcpy(sound, cwav, cwavSize);
		soundSize = cwavSize;
	}
	memset(slot + 0x88, 0, slotSize - 0x88);
	memcpy(slot + 0x88, comp, compSize);
	memcpy(slot + newCwavOff, sound, soundSize);
	for(int i = 0; i < 14; i++) wr32(slot + 8 + i * 4, i == 0 ? 0x88 : 0);
	wr32(slot + 0x84, newCwavOff);
	free(sound);
	free(comp);
	return true;
}

// ---------------------------------------------------------------------------------------------
// own sound: a WAV file (PCM, 8 or 16 bit, mono or stereo, 8-48 kHz) - stereo, 32 kHz, at most 3 s

#include <stdio.h>

#ifndef BANNER_WAV_PATH
#define BANNER_WAV_PATH "sdmc:/3ds/advance_menu/banner.wav"
#endif

#define SOUND_RATE 32000u

static s32 sampleAt(const u8 *raw, u32 frame, u32 c, u32 ch, u32 bits)
{
	const u8 *p = raw + (frame * ch + (ch == 2 ? c : 0)) * (bits / 8);
	return bits == 16 ? (s16)(p[0] | p[1] << 8) : ((s32)p[0] - 128) << 8;
}

s16 *bannerLoadSound(u32 *framesOut, u32 *rateOut)
{
	FILE *f = fopen(BANNER_WAV_PATH, "rb");
	if(!f) return NULL;
	u8 hdr[12];
	s16 *out = NULL;
	u16 fmt = 0, ch = 0, bits = 0;
	u32 rate = 0;
	if(fread(hdr, 1, 12, f) != 12 || memcmp(hdr, "RIFF", 4) || memcmp(hdr + 8, "WAVE", 4)) { fclose(f); return NULL; }
	u8 ck[8];
	while(fread(ck, 1, 8, f) == 8)
	{
		const u32 len = rd32(ck + 4);
		if(!memcmp(ck, "fmt ", 4) && len >= 16 && len < 256)
		{
			u8 b[256];
			if(fread(b, 1, len + (len & 1), f) != len + (len & 1)) break;
			fmt = (u16)(b[0] | b[1] << 8);
			if(fmt == 0xFFFE && len >= 26) fmt = (u16)(b[24] | b[25] << 8); // WAVE_FORMAT_EXTENSIBLE
			ch = (u16)(b[2] | b[3] << 8);
			rate = rd32(b + 4); bits = (u16)(b[14] | b[15] << 8);
		}
		else if(!memcmp(ck, "data", 4))
		{
			if(fmt != 1 || !ch || ch > 2 || (bits != 8 && bits != 16) || rate < 8000 || rate > 48000) break;
			const u32 frameBytes = ch * bits / 8;
			u32 inFrames = len / frameBytes;
			if(inFrames > rate * 3) inFrames = rate * 3;
			if(inFrames < 2) break;
			u8 *raw = malloc(inFrames * frameBytes);
			if(!raw) break;
			if(fread(raw, 1, inFrames * frameBytes, f) != inFrames * frameBytes) { free(raw); break; }
			// to 32 kHz (linear), at most 3 s
			u32 n = (u32)((u64)inFrames * SOUND_RATE / rate);
			if(n > SOUND_RATE * 3) n = SOUND_RATE * 3;
			out = malloc(n * 2 * sizeof(s16));
			if(!out) { free(raw); break; }
			for(u32 i = 0; i < n; i++)
			{
				const u64 pos = (u64)i * rate * 256 / SOUND_RATE; // 8 bit fraction
				u32 a = (u32)(pos >> 8), w = (u32)(pos & 0xFF);
				if(a >= inFrames - 1) { a = inFrames - 2; w = 256; }
				for(u32 c = 0; c < 2; c++)
				{
					const s32 v = (sampleAt(raw, a, c, ch, bits) * (s32)(256 - w) + sampleAt(raw, a + 1, c, ch, bits) * (s32)w) / 256;
					out[i * 2 + c] = (s16)v;
				}
			}
			// a short fade at the end (no click when it is cut)
			const u32 fade = SOUND_RATE / 20 < n ? SOUND_RATE / 20 : n;
			for(u32 i = 0; i < fade; i++)
				for(u32 c = 0; c < 2; c++)
					out[(n - 1 - i) * 2 + c] = (s16)(out[(n - 1 - i) * 2 + c] * (s32)i / (s32)fade);
			free(raw);
			*framesOut = n;
			*rateOut = SOUND_RATE;
			break;
		}
		else fseek(f, (long)(len + (len & 1)), SEEK_CUR);
	}
	fclose(f);
	return out;
}
