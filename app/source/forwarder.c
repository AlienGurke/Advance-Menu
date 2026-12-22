// Advance Menu - builds and installs a forwarder CIA for one game, on the 3DS.
// The template CIA (built in CI with makerom, no encryption) is copied and patched: title ID in
// ticket, TMD, NCCH and ExHeader, the icon (SMDH) with the game's name and picture, then all
// hashes (ExHeader, ExeFS, content, TMD records). Signatures stay as they are (fake-signed
// homebrew; Luma3DS accepts it like any homebrew CIA).
//
// Copyright (C) 2026 AlienGurke. GPL-3.0-or-later.

#include "forwarder.h"
#include "lang.h"

bool g_en = false;
#include "banner.h"
#include "sha256.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "forwarder_template_bin.h"

#define MAP_DIR "sdmc:/3ds/advance_menu/forwarders"
#define TID_HIGH 0x0004000000000000ULL
#define UID_BASE 0xFA000u // homebrew unique IDs 0xFA001..0xFAFFF (0xFA000: the template)

static u32 al64(u32 x) { return (x + 63) & ~63u; }
static u32 rd32le(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static u64 rd64le(const u8 *p) { return rd32le(p) | (u64)rd32le(p + 4) << 32; }
static u32 rd32be(const u8 *p) { return (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static u16 rd16be(const u8 *p) { return (u16)(p[0] << 8 | p[1]); }
static void wr64le(u8 *p, u64 v) { for(int i = 0; i < 8; i++) p[i] = (u8)(v >> (8 * i)); }
static void wr64be(u8 *p, u64 v) { for(int i = 0; i < 8; i++) p[i] = (u8)(v >> (56 - 8 * i)); }

static u32 sigHeaderSize(u32 type)
{
	switch(type)
	{
		case 0x10000: case 0x10003: return 0x240;
		case 0x10001: case 0x10004: return 0x140;
		case 0x10002: case 0x10005: return 0x80;
	}
	return 0;
}

static u32 crc32(const char *s)
{
	u32 c = 0xFFFFFFFFu;
	for(; *s; s++)
	{
		c ^= (u8)*s;
		for(int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
	}
	return ~c;
}

// ---------------------------------------------------------------------------------------------
// which games have a forwarder: MAP_DIR/<tid>.txt holds the ROM path

static bool titleInstalled(u64 tid)
{
	u32 count = 0;
	if(R_FAILED(AM_GetTitleCount(MEDIATYPE_SD, &count)) || count == 0) return false;
	u64 *ids = malloc(count * sizeof(u64));
	if(!ids) return false;
	u32 read = 0;
	bool found = false;
	if(R_SUCCEEDED(AM_GetTitleList(&read, MEDIATYPE_SD, count, ids)))
		for(u32 i = 0; i < read && !found; i++) found = ids[i] == tid;
	free(ids);
	return found;
}

static bool readMap(u64 tid, char *rom, size_t romSize)
{
	char path[96];
	snprintf(path, sizeof(path), MAP_DIR "/%016llX.txt", (unsigned long long)tid);
	FILE *f = fopen(path, "rb");
	if(!f) return false;
	const size_t n = fread(rom, 1, romSize - 1, f);
	fclose(f);
	rom[n] = 0;
	rom[strcspn(rom, "\r\n")] = 0;
	return true;
}

// all maps of installed titles, read once (reading them for every game took games x icons files)
typedef struct { u64 tid; char *rom; } FwdMap;
static FwdMap *g_maps = NULL;
static int g_mapCount = 0;
static bool g_mapsRead = false;

static void dropMaps(void)
{
	for(int i = 0; i < g_mapCount; i++) free(g_maps[i].rom);
	free(g_maps);
	g_maps = NULL;
	g_mapCount = 0;
	g_mapsRead = false;
}

static void readMaps(void)
{
	g_mapsRead = true;
	DIR *d = opendir(MAP_DIR);
	if(!d) return;
	int cap = 0;
	struct dirent *e;
	while((e = readdir(d)) != NULL)
	{
		if(strlen(e->d_name) != 20) continue; // 16 hex digits + ".txt"
		const u64 tid = strtoull(e->d_name, NULL, 16);
		char rom[512];
		if(!readMap(tid, rom, sizeof(rom)) || !titleInstalled(tid)) continue;
		if(g_mapCount == cap)
		{
			cap = cap ? cap * 2 : 32;
			FwdMap *m = realloc(g_maps, cap * sizeof(FwdMap));
			if(!m) break;
			g_maps = m;
		}
		g_maps[g_mapCount].tid = tid;
		g_maps[g_mapCount].rom = strdup(rom);
		if(!g_maps[g_mapCount].rom) break;
		g_mapCount++;
	}
	closedir(d);
}

bool fwdFind(const char *romPath, u64 *tidOut)
{
	if(!g_mapsRead) readMaps();
	for(int i = 0; i < g_mapCount; i++)
		if(strcmp(g_maps[i].rom, romPath) == 0) { *tidOut = g_maps[i].tid; return true; }
	return false;
}

static u64 pickTid(const char *romPath)
{
	// the icon it has already (it may sit behind an ID that is free again by now)
	u64 own = 0;
	if(fwdFind(romPath, &own)) return own;
	const u32 h = crc32(romPath);
	for(u32 i = 0; i < 0xFFF; i++)
	{
		const u32 uid = UID_BASE + 1 + ((h + i) % 0xFFF);
		const u64 tid = TID_HIGH | ((u64)uid << 8);
		char rom[512];
		const bool mapped = readMap(tid, rom, sizeof(rom));
		if(mapped && strcmp(rom, romPath) == 0) return tid; // this game's own ID again
		if(!mapped && !titleInstalled(tid)) return tid;
	}
	return 0;
}

// ---------------------------------------------------------------------------------------------
// SMDH

// 3DS icons: 8x8 tiles, rows of tiles, Morton order inside a tile; RGB565
static void writeIcon(u8 *dst, const u8 *rgba, int size)
{
	u16 *out = (u16 *)dst;
	int i = 0;
	for(int ty = 0; ty < size; ty += 8)
		for(int tx = 0; tx < size; tx += 8)
			for(int k = 0; k < 64; k++)
			{
				const int x = tx + ((k & 1) | ((k >> 1) & 2) | ((k >> 2) & 4));
				const int y = ty + (((k >> 1) & 1) | ((k >> 2) & 2) | ((k >> 3) & 4));
				const u8 *p = rgba + (y * size + x) * 4;
				// transparent pixels: white (the HOME menu shows the icon on a light tile)
				const u8 a = p[3];
				const u8 r = (u8)((p[0] * a + 255 * (255 - a)) / 255);
				const u8 g = (u8)((p[1] * a + 255 * (255 - a)) / 255);
				const u8 b = (u8)((p[2] * a + 255 * (255 - a)) / 255);
				out[i++] = (u16)((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
			}
}

static void utf8ToUtf16(u16 *out, size_t maxChars, const char *in)
{
	size_t o = 0;
	const u8 *s = (const u8 *)in;
	while(*s && o < maxChars - 1)
	{
		u32 cp = *s++;
		if(cp >= 0xC0 && cp < 0xE0 && (*s & 0xC0) == 0x80) cp = ((cp & 0x1F) << 6) | (*s++ & 0x3F);
		else if(cp >= 0xE0 && cp < 0xF0 && (s[0] & 0xC0) == 0x80 && (s[1] & 0xC0) == 0x80)
		{
			cp = ((cp & 0x0F) << 12) | ((s[0] & 0x3F) << 6) | (s[1] & 0x3F);
			s += 2;
		}
		else if(cp >= 0x80) cp = '?';
		out[o++] = (u16)cp;
	}
	while(o < maxChars) out[o++] = 0;
}

static void patchSmdh(u8 *smdh, const char *title, const u8 *icon48)
{
	for(int lang = 0; lang < 16; lang++)
	{
		u8 *t = smdh + 8 + lang * 0x200;
		utf8ToUtf16((u16 *)t, 0x40, title);
		utf8ToUtf16((u16 *)(t + 0x80), 0x80, title);
		utf8ToUtf16((u16 *)(t + 0x180), 0x40, "Game Boy Advance");
	}
	u8 icon24[24 * 24 * 4];
	for(int y = 0; y < 24; y++)
		for(int x = 0; x < 24; x++)
			for(int c = 0; c < 4; c++)
			{
				const int s = icon48[((y * 2) * 48 + x * 2) * 4 + c] + icon48[((y * 2) * 48 + x * 2 + 1) * 4 + c] +
				              icon48[((y * 2 + 1) * 48 + x * 2) * 4 + c] + icon48[((y * 2 + 1) * 48 + x * 2 + 1) * 4 + c];
				icon24[(y * 24 + x) * 4 + c] = (u8)(s / 4);
			}
	writeIcon(smdh + 0x2040, icon24, 24);
	writeIcon(smdh + 0x24C0, icon48, 48);
}

void fwdMakeSmdh(u8 *smdh, const char *title, const u8 *icon48)
{
	memset(smdh, 0, 0x36C0);
	memcpy(smdh, "SMDH", 4);
	patchSmdh(smdh, title, icon48);
}

u32 fwdCrc32(const char *s) { return crc32(s); }

// ---------------------------------------------------------------------------------------------

bool fwdInstall(const char *romPath, const char *title, const u8 *icon48, const u8 *banner, u64 *tidOut, char *err,
                size_t errSize)
{
	const u32 size = forwarder_template_bin_size;
	u8 *cia = malloc(size);
	if(!cia) { snprintf(err, errSize, L("Kein Speicher frei.", "Out of memory.")); return false; }
	memcpy(cia, forwarder_template_bin, size);

	bool ok = false;
	do
	{
		const u32 hdr = rd32le(cia), certSz = rd32le(cia + 8), tikSz = rd32le(cia + 0xC), tmdSz = rd32le(cia + 0x10),
		          metaSz = rd32le(cia + 0x14);
		const u64 contSz = rd64le(cia + 0x18);
		const u32 tik = al64(hdr) + al64(certSz), tmd = tik + al64(tikSz), cont = tmd + al64(tmdSz),
		          meta = cont + al64((u32)contSz);
		const u32 tikSig = sigHeaderSize(rd32be(cia + tik)), tmdSig = sigHeaderSize(rd32be(cia + tmd));
		if(!tikSig || !tmdSig || cont + contSz > size || memcmp(cia + cont + 0x100, "NCCH", 4) != 0)
		{
			snprintf(err, errSize, L("Vorlage ist besch\xC3\xA4" "digt.", "The template is damaged."));
			break;
		}

		const u64 tid = pickTid(romPath);
		if(!tid) { snprintf(err, errSize, L("Keine freie Title-ID mehr.", "No free title ID left.")); break; }

		// title ID
		wr64be(cia + tik + tikSig + 0x9C, tid);
		u8 *d = cia + tmd + tmdSig;
		wr64be(d + 0x4C, tid);
		// already installed: installed over it with the next version - the HOME menu keeps its
		// place and reads the icon again (it does that only for a new version)
		bool update = false;
		if(titleInstalled(tid))
		{
			AM_TitleEntry te;
			if(R_SUCCEEDED(AM_GetTitleInfo(MEDIATYPE_SD, 1, (u64 *)&tid, &te)) && te.version < 0xFFF0)
			{
				const u16 v = (u16)(te.version + 1);
				d[0x9C] = (u8)(v >> 8); d[0x9D] = (u8)v;                                  // TMD
				cia[tik + tikSig + 0xA6] = (u8)(v >> 8); cia[tik + tikSig + 0xA7] = (u8)v; // ticket
				update = true;
			}
		}
		u8 *ncch = cia + cont;
		wr64le(ncch + 0x108, tid);
		wr64le(ncch + 0x118, tid);
		u8 *exh = ncch + 0x200;
		wr64le(exh + 0x1C8, tid); // jump ID
		wr64le(exh + 0x200, tid); // ARM11 local capabilities: program ID
		wr64le(exh + 0x600, tid); // the same in the access descriptor
		sha256(exh, 0x400, ncch + 0x160);

		// icon
		u8 *exefs = ncch + rd32le(ncch + 0x1A0) * 0x200;
		bool iconDone = false;
		for(int i = 0; i < 10; i++)
		{
			u8 *e = exefs + i * 16;
			if(memcmp(e, "icon", 5) != 0) continue;
			const u32 off = rd32le(e + 8), len = rd32le(e + 12);
			if(len < 0x36C0) break;
			u8 *smdh = exefs + 0x200 + off;
			patchSmdh(smdh, title, icon48);
			sha256(smdh, len, exefs + 0x200 - (i + 1) * 0x20);
			if(metaSz >= 0x400 + 0x36C0) memcpy(cia + meta + 0x400, smdh, 0x36C0);
			iconDone = true;
		}
		if(!iconDone) { snprintf(err, errSize, L("Vorlage ohne Symbol.", "The template has no icon.")); break; }
		// banner (top screen): the game's picture; if it does not fit, the template's stays
		for(int i = 0; i < 10; i++)
		{
			u8 *e = exefs + i * 16;
			if(memcmp(e, "banner", 7) != 0) continue;
			const u32 off = rd32le(e + 8), len = rd32le(e + 12);
			u8 *slot = exefs + 0x200 + off;
			u32 samples = 0, rate = 0;
			s16 *pcm = bannerLoadSound(&samples, &rate);
			if(bannerRebuild(slot, len, banner, pcm, samples, rate)) sha256(slot, len, exefs + 0x200 - (i + 1) * 0x20);
			free(pcm);
		}
		sha256(exefs, rd32le(ncch + 0x1A8) * 0x200, ncch + 0x1C0);

		// content and TMD records
		const u16 count = rd16be(d + 0x9E);
		u8 *info = d + 0xC4, *chunks = d + 0xC4 + 0x900;
		sha256(ncch, (size_t)contSz, chunks + 0x10);
		sha256(chunks, count * 0x30, info + 4);
		sha256(info, 0x900, d + 0xA4);

		// install (an older one of the same game first goes)
		mkdir("sdmc:/3ds", 0777);
		mkdir("sdmc:/3ds/advance_menu", 0777);
		mkdir(MAP_DIR, 0777);
		char map[96];
		snprintf(map, sizeof(map), MAP_DIR "/%016llX.txt", (unsigned long long)tid);
		FILE *f = fopen(map, "wb");
		if(!f || fwrite(romPath, 1, strlen(romPath), f) != strlen(romPath) || fclose(f) != 0)
		{
			snprintf(err, errSize, L("Konnte %s nicht schreiben.", "Could not write %s."), map);
			break;
		}
		if(titleInstalled(tid) && !update) AM_DeleteTitle(MEDIATYPE_SD, tid);

		Result r = 0;
		for(int attempt = 0; attempt < 2; attempt++)
		{
			if(attempt == 1)
			{
				// installing over it did not work: the old one goes, then the new one as version 0
				if(!update) break;
				AM_DeleteTitle(MEDIATYPE_SD, tid);
				d[0x9C] = d[0x9D] = 0;
				cia[tik + tikSig + 0xA6] = cia[tik + tikSig + 0xA7] = 0;
			}
			Handle h;
			r = AM_StartCiaInstall(MEDIATYPE_SD, &h);
			if(R_FAILED(r)) continue;
			u32 written = 0;
			r = FSFILE_Write(h, &written, 0, cia, size, FS_WRITE_FLUSH);
			if(R_FAILED(r) || written != size)
			{
				AM_CancelCIAInstall(h);
				if(R_SUCCEEDED(r)) r = -1;
				continue;
			}
			r = AM_FinishCiaInstall(h);
			if(R_SUCCEEDED(r)) break;
		}
		if(R_FAILED(r)) { snprintf(err, errSize, L("Installieren fehlgeschlagen (%08lX).", "Install failed (%08lX)."), (unsigned long)r); break; }
		*tidOut = tid;
		ok = true;
	} while(0);

	dropMaps(); // (read again when asked next)
	free(cia);
	return ok;
}

bool fwdRemove(u64 tid, char *err, size_t errSize)
{
	dropMaps();
	const Result r = AM_DeleteTitle(MEDIATYPE_SD, tid);
	if(R_FAILED(r) && titleInstalled(tid))
	{
		snprintf(err, errSize, L("Entfernen fehlgeschlagen (%08lX).", "Removing failed (%08lX)."), (unsigned long)r);
		return false;
	}
	char map[96];
	snprintf(map, sizeof(map), MAP_DIR "/%016llX.txt", (unsigned long long)tid);
	remove(map);
	return true;
}
