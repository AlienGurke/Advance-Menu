// Advance Menu - the HOME menu app: shows the GBA games in sdmc:/roms/gba and starts one on the
// real GBA hardware (writes its path for the Advance Menu FIRM, then restarts the 3DS while X is
// held, so Luma3DS boots luma/payloads/x_advance_menu.firm).
//
// Copyright (C) 2026 AlienGurke. GPL-3.0-or-later.

#define _GNU_SOURCE // strcasestr
#include <3ds.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "boxart.h"
#include "forwarder.h"
#include "ui.h"
#include "lang.h"
#include "debuglog.h"

#define ROM_DIR       "sdmc:/roms/gba"
#define OAF_DIR       "sdmc:/3ds/open_agb_firm"
#define AUTOBOOT_PATH OAF_DIR "/autoboot.txt"
#define PLAYLOG_PATH  OAF_DIR "/playlog.txt"
#define PAYLOAD_DIR   "sdmc:/luma/payloads"

#define MAX_GAMES 512
#define ROW_STEP  58.0f // icon row: distance between icons
#define ICON_KEEP 7     // icons kept as pictures left and right of the selection

// colours
#define C_BG_TOP    C2D_Color32(0x24, 0x27, 0x3D, 0xFF)
#define C_BG_BOT    C2D_Color32(0x11, 0x12, 0x1D, 0xFF)
#define C_TEXT      C2D_Color32(0xF2, 0xF3, 0xF8, 0xFF)
#define C_DIM       C2D_Color32(0x9A, 0x9E, 0xB8, 0xFF)
#define C_ACCENT    C2D_Color32(0x8C, 0x7C, 0xF0, 0xFF)
#define C_GREEN     C2D_Color32(0x6F, 0xD0, 0x8C, 0xFF)
#define C_RED       C2D_Color32(0xF0, 0x6E, 0x6E, 0xFF)
#define C_YELLOW    C2D_Color32(0xF2, 0xC9, 0x4C, 0xFF)
#define C_BAR       C2D_Color32(0x0B, 0x0C, 0x14, 0xFF)
#define C_PANEL     C2D_Color32(0x2B, 0x2E, 0x48, 0xFF)
#define C_FRAME     C2D_Color32(0xF2, 0xF3, 0xF8, 0xFF)
#define C_SHADE     C2D_Color32(0x00, 0x00, 0x00, 0xA0)

enum { ART_UNKNOWN = 0, ART_CACHED = 1, ART_MISSING = 2, ART_LOADING = 3 };

typedef struct
{
	char file[256];  // file name in ROM_DIR
	char base[256];  // file name without .gba (the No-Intro name: box art)
	char name[128];  // shown: without the (Region) parts
	char code[5];    // game code (ROM header 0xAC), e.g. BPEG
	u64 fwd;         // title ID of its HOME menu icon (0: none)
	u32 playSecs;    // from playlog.txt
	u32 lastDay;     // last played: days since 1970-01-01 + 1 (0: never)
	volatile u8 art;          // ART_*
	volatile bool artChanged; // new box art: icon and banner again
	UiPic icon;
	volatile u8 iconState;    // ICON_*: made by the picture thread, put on the GPU by the main thread
	u8 *iconTiled;            // ICON_TILED: GPU data waiting for the main thread
	bool busy;                // a picture thread works on it
	bool prepared;            // icon and banner are on the SD (made from the box art)
	u8 *fresh;                // just downloaded: the pictures in memory until they are on the SD
	volatile bool toStore;    // fresh still to be written (by the chore thread)
	bool storeFailed;     // its pictures could not be written (SD full)
} Game;

enum { ICON_NONE = 0, ICON_WORKING, ICON_TILED, ICON_DONE };

static Game g_games[MAX_GAMES];
static int g_count = 0;

static UiPic g_defIcon, g_banner, g_defBanner;
static int g_bannerFor = -1;

// pictures in a thread of their own (reading and decoding never stops the menu): icons near the
// selection, the banners of the selection and its neighbours kept in memory as GPU data
#define BANNER_SLOTS 7
typedef struct
{
	int game;      // -1: free
	bool ready;
	u8 *tiled;     // NULL when ready: the plain cartridge (no box art)
} BannerSlot;

static BannerSlot g_slots[BANNER_SLOTS];
static LightLock g_picLock;
static LightEvent g_picEvent;
#define PIC_THREADS 2
static Thread g_picThreads[PIC_THREADS];
static volatile int g_prepTodo = 0, g_prepDone = 0;
static volatile bool g_artRestart = false; // the main loop starts the download thread again
static volatile bool g_picQuit = false;
static volatile int g_wantSel = 0;

// box art downloads in the background
#define ART_WORKERS 2 // two downloads at once: on the 3DS a download is mostly waiting
static Thread g_artThreads[ART_WORKERS];
static volatile int g_artWorkers = 0;   // download threads still at work
static volatile int g_storePending = 0; // downloaded pictures not yet on the SD
static volatile bool g_artQuit = false, g_artRunning = false, g_artOffline = false;
static volatile bool g_artFailed = false;
static Thread g_choreThread = NULL; // writes the downloaded pictures (see choreThread)
static volatile int g_artDone = 0, g_artTodo = 0;

typedef struct
{
	const char *title;
	char text[384]; // lines separated by \n
	const char *hint;
	u32 colour;     // of the title
} Overlay;

// ---------------------------------------------------------------------------------------------
// games

static void homeTitle(char *out, size_t outSize, const char *base)
{
	size_t o = 0;
	int depth = 0;
	for(const char *p = base; *p && o + 1 < outSize; p++)
	{
		if(*p == '(' || *p == '[') { depth++; continue; }
		if(*p == ')' || *p == ']') { if(depth) depth--; continue; }
		if(!depth) out[o++] = *p;
	}
	while(o && out[o - 1] == ' ') o--;
	out[o] = 0;
	if(!o) snprintf(out, outSize, "%s", base);
}

static int gameCmp(const void *a, const void *b)
{
	return strcasecmp(((const Game *)a)->name, ((const Game *)b)->name);
}

static void scanGames(void)
{
	g_count = 0;
	DIR *d = opendir(ROM_DIR);
	if(!d) return;
	struct dirent *e;
	while((e = readdir(d)) != NULL && g_count < MAX_GAMES)
	{
		const char *dot = strrchr(e->d_name, '.');
		if(!dot || strcasecmp(dot, ".gba") != 0 || e->d_name[0] == '.') continue;
		Game *g = &g_games[g_count];
		memset(g, 0, sizeof(*g));
		snprintf(g->file, sizeof(g->file), "%s", e->d_name);
		snprintf(g->base, sizeof(g->base), "%.*s", (int)(dot - e->d_name), e->d_name);
		homeTitle(g->name, sizeof(g->name), g->base);

		char path[300];
		snprintf(path, sizeof(path), ROM_DIR "/%s", g->file);
		FILE *f = fopen(path, "rb");
		if(f)
		{
			unsigned char h[0xB0];
			if(fread(h, 1, sizeof(h), f) == sizeof(h))
				for(int i = 0; i < 4; i++) g->code[i] = (h[0xAC + i] >= 0x20 && h[0xAC + i] < 0x7F) ? (char)h[0xAC + i] : '?';
			fclose(f);
		}
		fwdFind(path, &g->fwd);
		g_count++;
	}
	closedir(d);
	qsort(g_games, g_count, sizeof(Game), gameCmp);
}

// days since 1970-01-01 (and back)
static s32 dayNumber(int y, int m, int d)
{
	y -= m <= 2;
	const int era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
	const int doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
	const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}

static void dayToDate(s32 z, int *y, int *m, int *d)
{
	z += 719468;
	const s32 era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097;
	const s32 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	const s32 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	const s32 mp = (5 * doy + 2) / 153;
	*d = doy - (153 * mp + 2) / 5 + 1;
	*m = mp < 10 ? mp + 3 : mp - 9;
	*y = yoe + era * 400 + (*m <= 2);
}

// playlog.txt of the FIRM: "YYYY-MM-DD hh:mm:ss;YYYY-MM-DD hh:mm:ss;path" per session
typedef struct
{
	char *file;   // ROM file name (without the folder)
	u32 start;    // local time, seconds since 2000-01-01 (as the 3DS counts)
	u32 seconds;
	int game;     // index in g_games, -1: not in the list (any more)
} PlaySession;

static PlaySession *g_sessions = NULL;
static int g_sessionCount = 0;

static void readPlayLog(void)
{
	FILE *f = fopen(PLAYLOG_PATH, "rb");
	if(!f) return;
	char line[400];
	int cap = 0;
	while(fgets(line, sizeof(line), f))
	{
		int y0, mo0, d0, h0, mi0, s0, y1, mo1, d1, h1, mi1, s1, n = 0;
		if(sscanf(line, "%d-%d-%d %d:%d:%d;%d-%d-%d %d:%d:%d;%n", &y0, &mo0, &d0, &h0, &mi0, &s0, &y1, &mo1, &d1, &h1,
		          &mi1, &s1, &n) != 12 || !n)
			continue;
		char *path = line + n;
		path[strcspn(path, "\r\n")] = 0;
		const char *slash = strrchr(path, '/');
		const char *file = slash ? slash + 1 : path;
		if(!*file || y0 < 2000 || y1 < 2000) continue;
		const s32 day0 = dayNumber(y0, mo0, d0), day1 = dayNumber(y1, mo1, d1);
		const s64 t0 = (s64)(day0 - 10957) * 86400 + h0 * 3600 + mi0 * 60 + s0; // since 2000
		const s64 t1 = (s64)(day1 - 10957) * 86400 + h1 * 3600 + mi1 * 60 + s1;
		if(t1 <= t0 || t1 - t0 >= 24 * 3600) continue; // a wrong clock: not counted
		if(g_sessionCount == cap)
		{
			cap = cap ? cap * 2 : 64;
			PlaySession *ns = realloc(g_sessions, cap * sizeof(PlaySession));
			if(!ns) break;
			g_sessions = ns;
		}
		PlaySession *ps = &g_sessions[g_sessionCount];
		ps->file = strdup(file);
		if(!ps->file) break;
		ps->start = (u32)t0;
		ps->seconds = (u32)(t1 - t0);
		ps->game = -1;
		for(int i = 0; i < g_count; i++)
		{
			Game *g = &g_games[i];
			if(strcasecmp(g->file, file) != 0) continue;
			ps->game = i;
			g->playSecs += ps->seconds;
			if((u32)(day1 + 1) > g->lastDay) g->lastDay = (u32)(day1 + 1);
			break;
		}
		g_sessionCount++;
	}
	fclose(f);
}

// ---------------------------------------------------------------------------------------------
// play time for Dashboard-Link: sdmc:/3ds/3DS-Link/activity/3ds-<console id>/gba.bin (the same
// format as the emulators' azahar.bin / melonds.bin) and icons/<title id>.smdh (name and icon)

#define ACT_ROOT "sdmc:/3ds/3DS-Link/activity"

// a title ID of our own for a GBA game: "GBA\0" + the game code, or "GBA-" + crc32 of the file
// name when the ROM has no usable code
static u64 gbaTid(const char *file, const char *code)
{
	bool ok = code && strlen(code) == 4;
	for(int i = 0; ok && i < 4; i++)
		ok = (code[i] >= 'A' && code[i] <= 'Z') || (code[i] >= '0' && code[i] <= '9');
	if(ok) return (u64)0x47424100 << 32 | (u32)code[0] << 24 | (u32)code[1] << 16 | (u32)code[2] << 8 | (u32)code[3];
	char lower[256];
	size_t i = 0;
	for(; file[i] && i + 1 < sizeof(lower); i++) lower[i] = (file[i] >= 'A' && file[i] <= 'Z') ? file[i] + 32 : file[i];
	lower[i] = 0;
	return (u64)0x4742412D << 32 | fwdCrc32(lower);
}

// this console's folder, as 3DS Link names it
static bool activityDir(char *dir, size_t size)
{
	unsigned long long id = 0;
	FILE *f = fopen(ACT_ROOT "/console.txt", "r");
	if(f)
	{
		char line[96];
		while(fgets(line, sizeof(line), f))
			if(sscanf(line, "id=%llx", &id) == 1) break;
		fclose(f);
	}
	if(!id && R_SUCCEEDED(cfguInit()))
	{
		u64 hash = 0;
		if(R_SUCCEEDED(CFGU_GenHashConsoleUnique(0x3D5A, &hash))) id = hash;
		cfguExit();
	}
	if(!id) return false;
	mkdir("sdmc:/3ds", 0777);
	mkdir("sdmc:/3ds/3DS-Link", 0777);
	mkdir(ACT_ROOT, 0777);
	snprintf(dir, size, ACT_ROOT "/3ds-%016llX", id);
	mkdir(dir, 0777);
	return true;
}

static void wr32le(u8 *p, u32 v) { p[0] = (u8)v; p[1] = (u8)(v >> 8); p[2] = (u8)(v >> 16); p[3] = (u8)(v >> 24); }
static u32 rd32le(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }

static void writeSmdhFor(const char *dir, u64 tid, const char *file, const Game *g)
{
	char path[200];
	snprintf(path, sizeof(path), "%s/icons", dir);
	mkdir(path, 0777);
	snprintf(path, sizeof(path), "%s/icons/%016llX.smdh", dir, (unsigned long long)tid);
	u8 icon[48 * 48 * 4];
	char base[256], name[128];
	snprintf(base, sizeof(base), "%s", file);
	char *dot = strrchr(base, '.');
	if(dot) *dot = 0;
	const bool art = boxartIcon(base, icon);
	if(!art) boxartMakeIcon(icon, NULL, 0, 0);
	homeTitle(name, sizeof(name), g ? g->base : base);
	u8 *smdh = malloc(0x36C0), *old = malloc(0x36C0);
	if(!smdh || !old) { free(smdh); free(old); return; }
	fwdMakeSmdh(smdh, name, icon);
	FILE *f = fopen(path, "rb");
	bool same = false, exists = false;
	if(f)
	{
		exists = true;
		same = fread(old, 1, 0x36C0, f) == 0x36C0 && memcmp(old, smdh, 0x36C0) == 0;
		fclose(f);
	}
	// a plain icon does not replace one with box art (the box art may be gone from the cache)
	if(!same && (art || !exists)) boxartWriteWhole(path, smdh, 0x36C0);
	free(smdh);
	free(old);
}

static void syncPlayTime(void)
{
	if(!g_sessionCount) return;
	char dir[128], path[160];
	if(!activityDir(dir, sizeof(dir))) return;
	snprintf(path, sizeof(path), "%s/gba.bin", dir);

	// what it has already (title ID + start); a file that does not start with the header is
	// never touched
	u8 *have = NULL;
	u32 haveCount = 0;
	FILE *f = fopen(path, "rb");
	if(f)
	{
		u8 head[16];
		if(fread(head, 1, 16, f) != 16 || memcmp(head, "3DSLPCPL", 8) != 0 || rd32le(head + 12) != 32) { fclose(f); return; }
		fseek(f, 0, SEEK_END);
		const long size = ftell(f);
		haveCount = size > 16 ? (u32)((size - 16) / 32) : 0;
		have = haveCount ? malloc(haveCount * 32) : NULL;
		fseek(f, 16, SEEK_SET);
		if(haveCount && (!have || fread(have, 32, haveCount, f) != haveCount)) { fclose(f); free(have); return; }
		fclose(f);
	}

	u8 *add = malloc(g_sessionCount * 32);
	u32 addCount = 0;
	for(int i = 0; add && i < g_sessionCount; i++)
	{
		const PlaySession *ps = &g_sessions[i];
		const Game *g = ps->game >= 0 ? &g_games[ps->game] : NULL;
		const u64 tid = gbaTid(ps->file, g ? g->code : NULL);
		bool known = false;
		for(u32 k = 0; k < haveCount && !known; k++)
			// (by the time alone: the ID can be another one after the ROM was renamed or removed)
			known = rd32le(have + k * 32 + 8) == ps->start && rd32le(have + k * 32 + 12) == ps->seconds;
		for(u32 k = 0; k < addCount && !known; k++)
			known = rd32le(add + k * 32 + 8) == ps->start && rd32le(add + k * 32 + 12) == ps->seconds;
		if(known) continue;
		u8 *e = add + addCount * 32;
		memset(e, 0, 32);
		wr32le(e, (u32)tid);
		wr32le(e + 4, (u32)(tid >> 32));
		wr32le(e + 8, ps->start);
		wr32le(e + 12, ps->seconds);
		e[0x14] = 2; // ended normally
		addCount++;
	}
	if(addCount)
	{
		// the whole file anew in one go (temporary name, then renamed): an interrupted write
		// never leaves half an entry (an append would shift every later one)
		const u32 total = 16 + (haveCount + addCount) * 32;
		u8 *out = malloc(total);
		if(out)
		{
			memcpy(out, "3DSLPCPL", 8);
			wr32le(out + 8, 2);
			wr32le(out + 12, 32);
			if(haveCount) memcpy(out + 16, have, haveCount * 32);
			memcpy(out + 16 + haveCount * 32, add, addCount * 32);
			boxartWriteWhole(path, out, total);
			free(out);
		}
	}
	free(add);
	free(have);

	// names and icons, one per game
	for(int i = 0; i < g_sessionCount; i++)
	{
		const PlaySession *ps = &g_sessions[i];
		const Game *g = ps->game >= 0 ? &g_games[ps->game] : NULL;
		const u64 tid = gbaTid(ps->file, g ? g->code : NULL);
		bool done = false;
		for(int k = 0; k < i && !done; k++)
		{
			const Game *gk = g_sessions[k].game >= 0 ? &g_games[g_sessions[k].game] : NULL;
			done = gbaTid(g_sessions[k].file, gk ? gk->code : NULL) == tid;
		}
		if(!done) writeSmdhFor(dir, tid, ps->file, g);
	}
}

static void playText(char *out, size_t size, const Game *g)
{
	if(!g->lastDay && !g->playSecs) { snprintf(out, size, "%s", L("Noch nicht gespielt", "Not played yet")); return; }
	char t[48];
	const u32 min = (g->playSecs + 30) / 60;
	if(min < 60) snprintf(t, sizeof(t), L("%lu Min.", "%lu min"), (unsigned long)min);
	else snprintf(t, sizeof(t), L("%lu Std. %lu Min.", "%lu h %lu min"), (unsigned long)(min / 60), (unsigned long)(min % 60));
	int y, m, d;
	dayToDate((s32)g->lastDay - 1, &y, &m, &d);
	if(g_en) snprintf(out, size, "Played: %s  \xC2\xB7  Last: %04d-%02d-%02d", t, y, m, d);
	else snprintf(out, size, "Gespielt: %s  \xC2\xB7  Zuletzt: %02d.%02d.%04d", t, d, m, y);
}

// ---------------------------------------------------------------------------------------------
// box art in the background

static void artThread(void *arg)
{
	(void)arg;
	u8 *image = malloc(BOXART_IMAGE_BYTES);
	while(!g_artQuit && !g_artFailed && image)
	{
		// not too far ahead of the SD (every waiting picture is 144 KB of memory)
		if(g_storePending >= 8) { svcSleepThread(50000000LL); continue; }
		// the game nearest to the selection first (taken under the lock: never two at one game)
		const int sel = g_wantSel;
		int pick = -1;
		LightLock_Lock(&g_picLock);
		for(int d = 0; d < g_count && pick < 0; d++)
		{
			if(sel + d < g_count && g_games[sel + d].art == ART_UNKNOWN) pick = sel + d;
			else if(sel - d >= 0 && g_games[sel - d].art == ART_UNKNOWN) pick = sel - d;
		}
		if(pick >= 0) g_games[pick].art = ART_LOADING;
		LightLock_Unlock(&g_picLock);
		if(pick < 0) break;
		Game *g = &g_games[pick];
		dlog("box art: download game %d (%.30s)", pick, g->name);
		int r = boxartDownloadMem(g->base, image); // (not in the cache: checked at the start)
		if(r < 0 && !g_artQuit && !g_artFailed)
		{
			svcSleepThread(2000000000LL); // once more after a moment
			r = g_artQuit ? -1 : boxartDownloadMem(g->base, image);
		}
		if(r == 1)
		{
			// on the screen at once (the picture threads take it from memory); the chore thread
			// writes it to the SD (a download never waits for the SD)
			u8 *copy = g_choreThread ? malloc(BOXART_IMAGE_BYTES) : NULL;
			if(copy) memcpy(copy, image, BOXART_IMAGE_BYTES);
			else boxartStore(g->base, image); // (no memory or no chore thread: written here)
			LightLock_Lock(&g_picLock);
			g->fresh = copy;
			g->toStore = copy != NULL;
			if(copy) g_storePending++;
			g_prepTodo++;
			g->prepared = true;
			g_prepDone++;
			g->art = ART_CACHED;
			g->artChanged = true;
			g_artDone++;
			LightLock_Unlock(&g_picLock);
			LightEvent_Signal(&g_picEvent);
		}
		else if(r == 0) { g->art = ART_MISSING; LightLock_Lock(&g_picLock); g_artDone++; LightLock_Unlock(&g_picLock); }
		else
		{
			g->art = ART_UNKNOWN;
			if(!g_artQuit) g_artFailed = true; // twice: offline (all workers stop, tried again later)
		}
	}
	free(image);
	if(__atomic_sub_fetch(&g_artWorkers, 1, __ATOMIC_SEQ_CST) == 0)
	{
		if(g_artFailed) g_artOffline = true;
		g_artRunning = false;
	}
}

// downloaded pictures onto the SD (chore thread); true: one written
static bool storeOne(void)
{
	for(int i = 0; i < g_count; i++)
	{
		Game *g = &g_games[i];
		if(!g->toStore) continue;
		const bool stored = boxartStore(g->base, g->fresh); // (fresh is only freed here)
		LightLock_Lock(&g_picLock);
		g->storeFailed = !stored;
		g->toStore = false;
		free(g->fresh);
		g->fresh = NULL;
		g_storePending--;
		LightLock_Unlock(&g_picLock);
		return true;
	}
	return false;
}

// which games have box art in the cache - before the picture thread starts (it would else take
// them all for games without box art)
static void readArtStates(void)
{
	for(int i = 0; i < g_count; i++) g_games[i].art = boxartCached(g_games[i].base) ? ART_CACHED : ART_UNKNOWN;
}

// background chores with SD writes (never the menu): settings of a first start, play time for
// the dashboard (after the box art downloads, which come first), the debug log about once a second
static volatile bool g_choreQuit = false, g_playTimeDone = false, g_saveSettingsNow = false;
static void saveSettings(void);

static void choreThread(void *arg)
{
	(void)arg;
	bool played = false;
	// (the picture folder is made with the first picture: by then both connections are set up;
	// making it takes seconds and the SD answers nothing else meanwhile, not even the
	// certificates a new connection reads)
	while(!g_choreQuit)
	{
		if(g_saveSettingsNow) { g_saveSettingsNow = false; saveSettings(); }
		if(storeOne()) continue; // all pictures first, at once one after the other
		if(!played && !g_artRunning && !g_storePending)
		{
			const double t0 = dlogMs();
			syncPlayTime();
			dlog("play time for the dashboard: %.0f ms", dlogMs() - t0);
			played = true;
			g_playTimeDone = true;
		}
		dlogFlush();
		for(int i = 0; i < 10 && !g_choreQuit; i++) svcSleepThread(100000000LL);
	}
	if(g_saveSettingsNow) saveSettings();
	while(storeOne()) {} // (the download threads have ended: nothing new comes)
	g_playTimeDone = true;
}

static void startArtThread(void)
{
	for(int i = 0; i < ART_WORKERS; i++)
		if(g_artThreads[i]) return;
	g_artQuit = false;
	g_artOffline = false;
	g_artFailed = false;
	boxartResetAbort();
	int todo = 0;
	for(int i = 0; i < g_count; i++)
		if(g_games[i].art == ART_UNKNOWN) todo++;
	if(!todo) return;
	u32 wifi = 0;
	if(R_FAILED(ACU_GetWifiStatus(&wifi)) || !wifi)
	{
		static bool told = false;
		if(!told) dlog("box art: %d to load, no WiFi (tried again every few seconds)", todo);
		told = true;
		g_artOffline = true;
		return;
	}
	dlog("box art: %d to load", todo);
	g_artTodo = g_artDone + todo;
	g_artRunning = true;
	s32 prio = 0x30;
	svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
	// on another core (downloads and SD writes never hold up the menu): the third (New 3DS), else
	// the second, else this one
	bool n3ds = false;
	APT_CheckNew3DS(&n3ds);
	int started = 0;
	g_artWorkers = ART_WORKERS; // (each one counts itself out when it ends)
	for(int i = 0; i < ART_WORKERS; i++)
	{
		// one on each free core (setting up a connection is work for the CPU)
		Thread t = NULL;
		const int first = n3ds && i == 0 ? 2 : 1, second = first == 2 ? 1 : (n3ds ? 2 : 1);
		t = threadCreate(artThread, NULL, 64 * 1024, prio, first, false);
		if(!t) t = threadCreate(artThread, NULL, 64 * 1024, prio, second, false);
		if(!t) t = threadCreate(artThread, NULL, 64 * 1024, prio + 2, -2, false);
		g_artThreads[i] = t;
		if(t) started++;
		else if(__atomic_sub_fetch(&g_artWorkers, 1, __ATOMIC_SEQ_CST) == 0) g_artRunning = false;
	}
	dlog("box art threads: %d started", started);
}

static void stopArtThread(void)
{
	g_artQuit = true;
	boxartAbort();
	// (threadJoin gives a timeout as a success code: != 0 is "still running")
	for(int i = 0; i < ART_WORKERS; i++)
	{
		if(!g_artThreads[i]) continue;
		if(threadJoin(g_artThreads[i], 5000000000ULL) != 0) continue; // still in a download: left running
		threadFree(g_artThreads[i]);
		g_artThreads[i] = NULL;
	}
}

// the download threads have ended (all of them): freed, so they can be started again
static bool artThreadsGone(void)
{
	if(g_artRunning) return false;
	for(int i = 0; i < ART_WORKERS; i++)
		if(g_artThreads[i])
		{
			threadJoin(g_artThreads[i], U64_MAX); // (it has ended)
			threadFree(g_artThreads[i]);
			g_artThreads[i] = NULL;
		}
	return true;
}

// ---------------------------------------------------------------------------------------------
// pictures

static int slotFor(int game)
{
	for(int k = 0; k < BANNER_SLOTS; k++)
		if(g_slots[k].game == game) return k;
	return -1;
}

// one game at a time per thread: its icon and banner (read from the SD, or made once from the box
// art); false: nothing to do
static bool picWork(void)
{
	const int sel = g_wantSel;
	if(sel < 0 || sel >= g_count) return false;

	// what is needed most: the selection, its neighbours (banners up to 2 away), icons up to
	// ICON_KEEP away; when nothing is needed, games far away are made ready on the SD
	int pick = -1, slot = -1;
	bool wantIcon = false, wantBanner = false;
	LightLock_Lock(&g_picLock);
	for(int d = 0; d <= ICON_KEEP && pick < 0; d++)
		for(int side = -1; side <= 1 && pick < 0; side += 2)
		{
			const int i = sel + d * side;
			if(i < 0 || i >= g_count || g_games[i].busy) continue;
			const bool icon = g_games[i].iconState == ICON_NONE;
			const bool banner = d <= 2 && slotFor(i) < 0;
			if(icon || banner) { pick = i; wantIcon = icon; wantBanner = banner; }
			if(d == 0) break;
		}
	if(pick < 0)
		for(int i = 0; i < g_count && pick < 0; i++)
			if(!g_games[i].busy && !g_games[i].prepared && g_games[i].art == ART_CACHED) pick = i;
	if(pick >= 0)
	{
		Game *g = &g_games[pick];
		g->busy = true;
		if(wantIcon) g->iconState = ICON_WORKING;
		if(wantBanner)
		{
			// a free slot, else the ready one farthest from the selection
			int far = -1;
			for(int k = 0; k < BANNER_SLOTS; k++)
			{
				if(g_slots[k].game < 0) { slot = k; break; }
				const int dist = abs(g_slots[k].game - sel);
				if(g_slots[k].ready && dist > far) { far = dist; slot = k; }
			}
			if(slot >= 0)
			{
				free(g_slots[slot].tiled);
				g_slots[slot] = (BannerSlot){ pick, false, NULL };
			}
		}
	}
	LightLock_Unlock(&g_picLock);
	if(pick < 0) return false;

	Game *g = &g_games[pick];
	const double tJob = dlogMs();
	dlog("job: game %d (%.30s) icon %d banner %d%s, sel %d, art %d", pick, g->name, wantIcon, slot >= 0,
	     !wantIcon && slot < 0 ? " (ready on SD)" : "", sel, g->art);
	u8 *icon = wantIcon ? malloc(48 * 48 * 4) : NULL;
	u8 *banner = slot >= 0 ? malloc(256 * 128 * 4) : NULL;
	bool art = false;
	LightLock_Lock(&g_picLock);
	if(g->fresh)
	{
		// just downloaded: from memory (it may not be on the SD yet)
		if(icon) memcpy(icon, g->fresh + BOXART_ICON_OFF, 48 * 48 * 4);
		if(banner) memcpy(banner, g->fresh + BOXART_BANNER_OFF, 256 * 128 * 4);
		art = true;
	}
	LightLock_Unlock(&g_picLock);
	if(!art && g->art == ART_CACHED)
	{
		if(icon || banner) art = boxartPictures(g->base, icon, banner);
		else art = boxartPrepare(g->base);
		if(!art)
		{
			// its file was broken (and is removed): the box art is fetched again
			LightLock_Lock(&g_picLock);
			// (or it could not be written, SD full: not fetched again and again)
			g->art = g->storeFailed ? ART_MISSING : ART_UNKNOWN;
			if(!g->prepared) { g->prepared = true; g_prepDone++; }
			LightLock_Unlock(&g_picLock);
			if(!g->storeFailed) g_artRestart = true;
		}
	}
	u8 *iconTiled = NULL, *bannerTiled = NULL;
	if(art && icon && (iconTiled = malloc(uiTexBytes(48, 48)))) uiSwizzle(iconTiled, icon, 48, 48);
	if(art && banner && (bannerTiled = malloc(uiTexBytes(256, 128)))) uiSwizzle(bannerTiled, banner, 256, 128);
	free(icon);
	free(banner);

	LightLock_Lock(&g_picLock);
	if(wantIcon)
	{
		g->iconTiled = iconTiled;
		g->iconState = iconTiled ? ICON_TILED : ICON_DONE; // DONE without picture: the plain icon
	}
	if(slot >= 0 && g_slots[slot].game == pick && !g_slots[slot].ready)
	{
		g_slots[slot].tiled = bannerTiled;
		g_slots[slot].ready = true;
		bannerTiled = NULL;
	}
	free(bannerTiled);
	if(art && !g->prepared) { g->prepared = true; g_prepDone++; }
	g->busy = false;
	LightLock_Unlock(&g_picLock);
	dlog("job done: game %d, box art %d, %.0f ms", pick, art, dlogMs() - tJob);
	return true;
}

static void picThread(void *arg)
{
	(void)arg;
	while(!g_picQuit)
		if(!picWork())
		{
			LightEvent_Clear(&g_picEvent);
			if(!picWork() && !g_picQuit) LightEvent_Wait(&g_picEvent); // (a wish between the two)
		}
}

static void startPicThread(void)
{
	LightLock_Init(&g_picLock);
	LightEvent_Init(&g_picEvent, RESET_STICKY);
	for(int k = 0; k < BANNER_SLOTS; k++) g_slots[k] = (BannerSlot){ -1, false, NULL };
	// (whether the pictures are on the SD already, the threads find out themselves - checking
	// every game here would delay the start)
	for(int i = 0; i < g_count; i++)
		if(g_games[i].art == ART_CACHED) g_prepTodo++;
	s32 prio = 0x30;
	svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
	// two threads: one on the second core (where the system lets us), one on this core - it works
	// while the menu waits for the screen (lower priority: the menu always comes first)
	bool n3ds = false;
	APT_CheckNew3DS(&n3ds);
	const Result limit = APT_SetAppCpuTimeLimit(80);
	if(R_SUCCEEDED(limit)) g_picThreads[0] = threadCreate(picThread, NULL, 64 * 1024, prio + 1, 1, false);
	if(n3ds) g_picThreads[1] = threadCreate(picThread, NULL, 64 * 1024, prio + 1, 2, false);
	const bool core2 = g_picThreads[1] != NULL;
	if(!g_picThreads[1]) g_picThreads[1] = threadCreate(picThread, NULL, 64 * 1024, prio + 1, -2, false);
	if(!g_picThreads[0] && !g_picThreads[1]) g_picThreads[0] = threadCreate(picThread, NULL, 64 * 1024, prio + 1, -2, false);
	dlog("picture threads: main prio 0x%lX, New 3DS %d, core-1 limit %08lX, core 1 %d, core 2 %d, other %d, to prepare %d",
	     (unsigned long)prio, n3ds, (unsigned long)limit, g_picThreads[0] != NULL, core2, !core2 && g_picThreads[1] != NULL, g_prepTodo);
}

static void stopPicThread(void)
{
	g_picQuit = true;
	LightEvent_Signal(&g_picEvent);
	for(int t = 0; t < PIC_THREADS; t++)
		if(g_picThreads[t])
		{
			// signalled again until it ends (another thread may clear the event before it waits)
			while(threadJoin(g_picThreads[t], 20000000ULL) != 0) LightEvent_Signal(&g_picEvent);
			threadFree(g_picThreads[t]);
			g_picThreads[t] = NULL;
		}
	for(int k = 0; k < BANNER_SLOTS; k++) free(g_slots[k].tiled);
	for(int i = 0; i < g_count; i++) free(g_games[i].iconTiled);
}

// main thread, at the start of a frame (no texture in use): what the picture thread made goes to
// the GPU
static void updatePictures(int sel)
{
	bool wake = false;
	if(g_wantSel != sel) { g_wantSel = sel; wake = true; }
	LightLock_Lock(&g_picLock);
	for(int i = 0; i < g_count; i++)
	{
		Game *g = &g_games[i];
		const int dist = abs(i - sel);
		if(g->artChanged && !g->busy)
		{
			// new box art: icon and banner again
			g->artChanged = false;
			uiPicFree(&g->icon);
			free(g->iconTiled);
			g->iconTiled = NULL;
			g->iconState = ICON_NONE;
			const int k = slotFor(i);
			if(k >= 0) { free(g_slots[k].tiled); g_slots[k] = (BannerSlot){ -1, false, NULL }; }
			if(i == g_bannerFor) g_bannerFor = -1;
			wake = true;
		}
		if(g->iconState == ICON_TILED && dist <= ICON_KEEP + 2)
		{
			dlog("icon shown: game %d", i);
			uiPicLoadTiled(&g->icon, g->iconTiled, 48, 48);
			free(g->iconTiled);
			g->iconTiled = NULL;
			g->iconState = ICON_DONE;
		}
		else if(dist > ICON_KEEP + 2 && (g->iconState == ICON_DONE || g->iconState == ICON_TILED))
		{
			uiPicFree(&g->icon);
			free(g->iconTiled);
			g->iconTiled = NULL;
			g->iconState = ICON_NONE;
		}
	}
	if(g_count && g_bannerFor != sel)
	{
		const int k = slotFor(sel);
		if(k >= 0 && g_slots[k].ready)
		{
			dlog("banner shown: game %d%s", sel, g_slots[k].tiled ? "" : " (plain)");
			if(g_slots[k].tiled) uiPicLoadTiled(&g_banner, g_slots[k].tiled, 256, 128);
			else uiPicFree(&g_banner);
			g_bannerFor = sel;
		}
	}
	LightLock_Unlock(&g_picLock);
	if(wake) LightEvent_Signal(&g_picEvent);
}

// ---------------------------------------------------------------------------------------------
// drawing

static float g_scroll = 0;

static void drawTop(int sel)
{
	uiBeginTop(C_BG_BOT);
	uiGradient(0, 0, SCREEN_TOP_W, SCREEN_H, C_BG_TOP, C_BG_BOT);
	uiText("Advance Menu", 14, 8, 0.55f, C_TEXT, UI_LEFT, 0);
	char t[128];
	snprintf(t, sizeof(t), "%d %s", g_count, g_count == 1 ? L("Spiel", "game") : L("Spiele", "games"));
	uiText(t, SCREEN_TOP_W - 14, 10, 0.45f, C_DIM, UI_RIGHT, 0);
	uiRect(14, 30, SCREEN_TOP_W - 28, 1, C2D_Color32(0x8C, 0x7C, 0xF0, 0x60));

	if(g_count == 0)
	{
		uiText(L("Keine Spiele gefunden.", "No games found."), SCREEN_TOP_W / 2, 92, 0.65f, C_TEXT, UI_CENTRE, 0);
		uiText(L("Lege GBA-ROMs (.gba) in den Ordner", "Put GBA ROMs (.gba) in the folder"), SCREEN_TOP_W / 2, 126, 0.5f, C_DIM, UI_CENTRE, 0);
		uiText(L("/roms/gba/ auf der SD-Karte.", "/roms/gba/ on the SD card."), SCREEN_TOP_W / 2, 146, 0.5f, C_YELLOW, UI_CENTRE, 0);
		return;
	}
	const Game *g = &g_games[sel];
	// until the new banner is there (a frame or two) the last one stays
	const UiPic *b = g_banner.ok && g_bannerFor >= 0 ? &g_banner : &g_defBanner;
	uiPicDraw(b, (SCREEN_TOP_W - 256) / 2, 34, 1.0f);
	uiText(g->name, SCREEN_TOP_W / 2, 166, 0.68f, C_TEXT, UI_CENTRE, SCREEN_TOP_W - 24);
	playText(t, sizeof(t), g);
	uiText(t, SCREEN_TOP_W / 2, 192, 0.47f, C_DIM, UI_CENTRE, SCREEN_TOP_W - 24);
	if(g->fwd)
	{
		// opaque: uiRound's parts overlap (see-through colours would show darker circles)
		const float w = uiTextWidth(L("Auf dem HOME-Bildschirm", "On the HOME Menu"), 0.42f) + 36;
		uiRound((SCREEN_TOP_W - w) / 2, 212, w, 20, 10, C2D_Color32(0x24, 0x40, 0x36, 0xFF));
		uiText(L("Auf dem HOME-Bildschirm", "On the HOME Menu"), SCREEN_TOP_W / 2, 214, 0.42f, C_GREEN, UI_CENTRE, 0);
	}
	// "Pictures" only while they are really being made (checking existing ones is quick)
	static int preparing = 0;
	preparing = g_prepDone < g_prepTodo ? preparing + 1 : 0;
	if(g_artRunning || preparing > 90)
	{
		if(g_artRunning) snprintf(t, sizeof(t), "Boxart %d/%d", g_artDone, g_artTodo);
		else snprintf(t, sizeof(t), L("Bilder %d/%d", "Pictures %d/%d"), g_prepDone, g_prepTodo);
		uiText(t, SCREEN_TOP_W - 10, 224, 0.38f, C_DIM, UI_RIGHT, 0);
	}
}

static void drawOverlay(const Overlay *ov)
{
	uiRect(0, 0, SCREEN_BOT_W, SCREEN_H, C_SHADE);
	uiRound(14, 34, SCREEN_BOT_W - 28, 168, 10, C_PANEL);
	uiText(ov->title, SCREEN_BOT_W / 2, 46, 0.6f, ov->colour ? ov->colour : C_TEXT, UI_CENTRE, SCREEN_BOT_W - 48);
	char buf[384];
	snprintf(buf, sizeof(buf), "%s", ov->text);
	char *line = buf;
	while(*line == '\n') line++; // (an empty first line)
	for(float y = 80; line && y < 170; y += 20)
	{
		char *nl = strchr(line, '\n');
		if(nl) *nl = 0;
		uiText(line, SCREEN_BOT_W / 2, y, 0.48f, C_TEXT, UI_CENTRE, SCREEN_BOT_W - 44);
		line = nl ? nl + 1 : NULL;
	}
	if(ov->hint) uiText(ov->hint, SCREEN_BOT_W / 2, 176, 0.46f, C_DIM, UI_CENTRE, SCREEN_BOT_W - 44);
}

static void drawBottom(int sel, const Overlay *ov)
{
	uiBeginBottom(C_BG_BOT);
	uiGradient(0, 0, SCREEN_BOT_W, SCREEN_H, C_BG_TOP, C_BG_BOT);
	if(g_count > 0)
	{
		const float cy = 76;
		// neighbours first, the selection on top
		for(int pass = 0; pass < 2; pass++)
			for(int i = (int)g_scroll - 4; i <= (int)g_scroll + 5; i++)
			{
				if(i < 0 || i >= g_count || (pass == 0) == (i == sel)) continue;
				const float off = i - g_scroll;
				float grow = 1.0f - fabsf(off);
				if(grow < 0) grow = 0;
				const float size = 48 + 16 * grow;
				const float cx = SCREEN_BOT_W / 2 + off * ROW_STEP + (off > 0 ? 8 : off < 0 ? -8 : 0) * (1 - grow);
				if(cx < -40 || cx > SCREEN_BOT_W + 40) continue;
				if(i == sel) uiRound(cx - size / 2 - 4, cy - size / 2 - 4, size + 8, size + 8, 6, C_FRAME);
				const UiPic *p = g_games[i].icon.ok ? &g_games[i].icon : &g_defIcon;
				uiPicDraw(p, cx - size / 2, cy - size / 2, size / 48.0f);
			}
		uiText(g_games[sel].name, SCREEN_BOT_W / 2, 124, 0.55f, C_TEXT, UI_CENTRE, SCREEN_BOT_W - 24);
		char t[32];
		snprintf(t, sizeof(t), "%d / %d", sel + 1, g_count);
		uiText(t, SCREEN_BOT_W / 2, 150, 0.45f, C_DIM, UI_CENTRE, 0);
	}
	uiRect(0, 212, SCREEN_BOT_W, 28, C_BAR);
	uiText(g_count ? L("\xEE\x80\x80 Starten   \xEE\x80\x83 HOME-Symbol   SELECT Einstellungen", "\xEE\x80\x80 Start   \xEE\x80\x83 HOME icon   SELECT Settings")
	                : L("SELECT Einstellungen   START Beenden", "SELECT Settings   START Quit"),
	       SCREEN_BOT_W / 2, 219, 0.4f, C_DIM, UI_CENTRE, SCREEN_BOT_W - 12);
	if(ov) drawOverlay(ov);
}

static void frame(int sel, const Overlay *ov)
{
	uiFrameBegin();
	drawTop(sel);
	drawBottom(sel, ov);
	uiFrameEnd();
}

// shows the overlay until A or B; returns the key
static u32 dialog(int sel, const Overlay *ov)
{
	while(aptMainLoop())
	{
		hidScanInput();
		const u32 k = hidKeysDown();
		if(k & (KEY_A | KEY_B)) return k;
		frame(sel, ov);
	}
	return KEY_B;
}

// ---------------------------------------------------------------------------------------------
// starting a game

// the Advance Menu FIRM as an X payload (else Luma would boot something else with X)
static bool findPayload(char *name, size_t nameSize)
{
	bool found = false;
	DIR *d = opendir(PAYLOAD_DIR);
	if(!d) return false;
	struct dirent *e;
	while((e = readdir(d)) != NULL)
	{
		if(strncasecmp(e->d_name, "x_", 2) != 0) continue;
		const char *dot = strrchr(e->d_name, '.');
		if(!dot || strcasecmp(dot, ".firm") != 0) continue;
		// (another FIRM on X would not start the game chosen here)
		if(!strcasestr(e->d_name, "advance_menu")) continue;
		snprintf(name, nameSize, "%s", e->d_name);
		found = true;
		break;
	}
	closedir(d);
	return found;
}

static void removeAutoboot(void) { remove(AUTOBOOT_PATH); }

static bool writeAutoboot(const Game *g)
{
	mkdir("sdmc:/3ds", 0777);
	mkdir(OAF_DIR, 0777);
	FILE *f = fopen(AUTOBOOT_PATH, "wb");
	if(!f) return false;
	char path[300];
	const int n = snprintf(path, sizeof(path), ROM_DIR "/%s", g->file); // no line break
	const bool ok = n > 0 && fwrite(path, 1, (size_t)n, f) == (size_t)n;
	return fclose(f) == 0 && ok;
}

// all background threads ended (exit / restart): told to stop together, then waited for; the
// chore thread finishes what it writes (play time, settings, log)
static void frame(int sel, const Overlay *ov);
static void stopThreads(int sel, const Overlay *ov)
{
	g_choreQuit = true;
	g_artQuit = true;
	boxartAbort();
	g_picQuit = true;
	LightEvent_Signal(&g_picEvent);
	stopPicThread();
	stopArtThread();
	if(g_choreThread)
	{
		while(threadJoin(g_choreThread, 50000000ULL) != 0)
			if(ov) frame(sel, ov); // (the screen stays alive while it writes)
		threadFree(g_choreThread);
		g_choreThread = NULL;
	}
}

static void startGame(int sel)
{
	const Game *g = &g_games[sel];
	Overlay ov = { 0 };
	char payload[256];
	if(!findPayload(payload, sizeof(payload)))
	{
		ov.title = L("Advance Menu (FIRM) fehlt", "Advance Menu (FIRM) missing");
		ov.colour = C_RED;
		snprintf(ov.text, sizeof(ov.text), "%s", L("Lege x_advance_menu.firm in den Ordner\n/luma/payloads/ auf der SD-Karte.", "Put x_advance_menu.firm in the folder\n/luma/payloads/ on the SD card."));
		ov.hint = L("\xEE\x80\x81 Zur\xC3\xBC" "ck", "\xEE\x80\x81 Back");
		dialog(sel, &ov);
		return;
	}
	if(!writeAutoboot(g))
	{
		ov.title = L("Fehler", "Error");
		ov.colour = C_RED;
		snprintf(ov.text, sizeof(ov.text), "%s", L("autoboot.txt konnte nicht\ngeschrieben werden.", "Could not write autoboot.txt."));
		ov.hint = L("\xEE\x80\x81 Zur\xC3\xBC" "ck", "\xEE\x80\x81 Back");
		dialog(sel, &ov);
		return;
	}
	ov.title = g->name;
	ov.colour = C_YELLOW;
	snprintf(ov.text, sizeof(ov.text), "%s", L("\xEE\x80\x82 gedr\xC3\xBC" "ckt halten:\nDer 3DS startet neu und das Spiel l\xC3\xA4uft.\n\nHalte \xEE\x80\x82, bis das Spiel erscheint.",
	                                           "Hold \xEE\x80\x82:\nThe 3DS restarts into the game.\n\nKeep holding \xEE\x80\x82 until the game shows."));
	ov.hint = L("\xEE\x80\x81 Abbrechen", "\xEE\x80\x81 Cancel");
	while(aptMainLoop())
	{
		hidScanInput();
		if(hidKeysDown() & KEY_B) break;
		if(hidKeysHeld() & KEY_X)
		{
			ov.title = L("Neustart\xE2\x80\xA6", "Restarting\xE2\x80\xA6");
			ov.colour = C_ACCENT;
			snprintf(ov.text, sizeof(ov.text), "%s", L("\xEE\x80\x82 weiter halten.", "Keep holding \xEE\x80\x82."));
			ov.hint = NULL;
			frame(sel, &ov);
			frame(sel, &ov);
			stopThreads(sel, &ov); // (play time and settings written to the end)
			svcSleepThread(200000000LL); // the text is seen
			dlog("--- restart into the game");
			dlogFlush();
			APT_HardwareResetAsync();
			for(;;) svcSleepThread(1000000000LL);
		}
		frame(sel, &ov);
	}
	removeAutoboot();
}

// ---------------------------------------------------------------------------------------------
// HOME menu icon

// box art, icon and banner, then installs (or installs over) the HOME menu icon; the overlay
// shows each step below its text
static bool makeIcon(int idx, Overlay *ov, char *status, size_t statusSize, char *err, size_t errSize)
{
	Game *g = &g_games[idx];
	char first[sizeof(ov->text)];
	snprintf(first, sizeof(first), "%s", ov->text);
	snprintf(ov->text, sizeof(ov->text), "%s%s%s", first, *first ? "\n" : "", L("Boxart wird geladen\xE2\x80\xA6", "Loading box art\xE2\x80\xA6"));
	frame(idx, ov);
	frame(idx, ov);
	// the download thread is at it: it brings this game's box art (no second download)
	for(int t = 0; t < 60 * 60 && g_artRunning && (g->art == ART_UNKNOWN || g->art == ART_LOADING) && aptMainLoop(); t++)
		frame(idx, ov);
	const bool had = g->art == ART_CACHED;
	u8 icon[48 * 48 * 4];
	u8 *banner = malloc(256 * 128 * 4);
	bool art = false;
	if(banner)
	{
		LightLock_Lock(&g_picLock);
		if(g->fresh)
		{
			memcpy(icon, g->fresh + BOXART_ICON_OFF, sizeof(icon));
			memcpy(banner, g->fresh + BOXART_BANNER_OFF, 256 * 128 * 4);
			art = true;
		}
		LightLock_Unlock(&g_picLock);
		if(!art)
		{
			const int r = boxartFetch(g->base, icon, banner);
			art = r == 1;
			if(r < 0 && g->fwd)
			{
				// offline: the icon it has stays (it may have its picture)
				free(banner);
				snprintf(err, errSize, "%s", L("Keine Verbindung - Symbol bleibt, wie es ist.", "No connection - the icon stays as it is."));
				snprintf(ov->text, sizeof(ov->text), "%s", first);
				return false;
			}
		}
	}
	if(!art)
	{
		boxartMakeIcon(icon, NULL, 0, 0);
		free(banner);
		banner = NULL;
	}
	if(art && !had) { g->art = ART_CACHED; g->artChanged = true; }
	snprintf(status, statusSize, "%s", art ? "" : L("Keine Boxart gefunden - Symbol ohne Bild.", "No box art found - icon without picture."));

	snprintf(ov->text, sizeof(ov->text), "%s%s%s", first, *first ? "\n" : "", L("Symbol wird installiert\xE2\x80\xA6", "Installing the icon\xE2\x80\xA6"));
	frame(idx, ov);
	frame(idx, ov);
	char path[300];
	snprintf(path, sizeof(path), ROM_DIR "/%s", g->file);
	u64 tid = 0;
	const bool ok = fwdInstall(path, g->name, icon, banner, &tid, err, errSize);
	free(banner);
	if(ok) g->fwd = tid;
	snprintf(ov->text, sizeof(ov->text), "%s", first);
	return ok;
}

static void homeIcon(int sel)
{
	Game *g = &g_games[sel];
	Overlay ov = { 0 };
	char err[128] = "";
	ov.title = g->name;
	ov.colour = C_YELLOW;
	ov.text[0] = 0;
	if(g->fwd)
	{
		snprintf(ov.text, sizeof(ov.text), "%s", L("Symbol vom HOME-Bildschirm entfernen?\n\nROM und Spielstand bleiben.", "Remove the icon from the HOME Menu?\n\nROM and save stay."));
		ov.hint = L("\xEE\x80\x80 Entfernen    \xEE\x80\x81 Abbrechen", "\xEE\x80\x80 Remove    \xEE\x80\x81 Cancel");
		if(!(dialog(sel, &ov) & KEY_A)) return;
		if(fwdRemove(g->fwd, err, sizeof(err)))
		{
			g->fwd = 0;
			snprintf(ov.text, sizeof(ov.text), "%s", L("Entfernt.", "Removed."));
		}
		else snprintf(ov.text, sizeof(ov.text), "%s", err);
		ov.hint = L("\xEE\x80\x80 Weiter", "\xEE\x80\x80 OK");
		dialog(sel, &ov);
		return;
	}

	char status[96];
	const bool installed = makeIcon(sel, &ov, status, sizeof(status), err, sizeof(err));
	if(installed)
	{
		ov.title = L("Fertig", "Done");
		ov.colour = C_GREEN;
		snprintf(ov.text, sizeof(ov.text), "%s\n%s", status, L("Das Symbol liegt auf dem HOME-Bildschirm\n(als Geschenk, bis zum ersten Start).\n\nStarten: Symbol antippen, \xEE\x80\x82 halten.",
		                                                        "The icon is on the HOME Menu\n(as a gift until its first start).\n\nStart: tap the icon, hold \xEE\x80\x82."));
	}
	else
	{
		ov.title = L("Fehler", "Error");
		ov.colour = C_RED;
		snprintf(ov.text, sizeof(ov.text), "%s", err);
	}
	ov.hint = L("\xEE\x80\x80 Weiter", "\xEE\x80\x80 OK");
	dialog(sel, &ov);
}

// all HOME menu icons made again (picture and sound as they are now): installed over the old
// ones, which keep their places
static void updateAllIcons(int sel)
{
	Overlay ov = { 0 };
	int n = 0;
	for(int i = 0; i < g_count; i++) n += g_games[i].fwd != 0;
	ov.title = L("HOME-Symbole aktualisieren", "Update HOME Menu icons");
	ov.colour = C_YELLOW;
	if(!n)
	{
		snprintf(ov.text, sizeof(ov.text), "%s", L("Noch keine Spiele auf dem HOME-Bildschirm.\n\n\xEE\x80\x83 legt eins dorthin.", "No games on the HOME Menu yet.\n\n\xEE\x80\x83 puts one there."));
		ov.hint = L("\xEE\x80\x80 Weiter", "\xEE\x80\x80 OK");
		dialog(sel, &ov);
		return;
	}
	if(g_en) snprintf(ov.text, sizeof(ov.text), "Make %d %s again with the\ncurrent picture and sound?\n\nThey keep their places.", n, n == 1 ? "icon" : "icons");
	else snprintf(ov.text, sizeof(ov.text), "%d %s mit aktuellem Bild und Ton\nneu erstellen?\n\nSie bleiben an ihrem Platz.", n, n == 1 ? "Symbol" : "Symbole");
	ov.hint = L("\xEE\x80\x80 Aktualisieren    \xEE\x80\x81 Abbrechen", "\xEE\x80\x80 Update    \xEE\x80\x81 Cancel");
	if(!(dialog(sel, &ov) & KEY_A)) return;
	int done = 0, failed = 0;
	char err[128] = "", status[96];
	for(int i = 0; i < g_count && aptMainLoop(); i++)
	{
		if(!g_games[i].fwd) continue;
		ov.title = g_games[i].name;
		ov.colour = C_YELLOW;
		ov.hint = NULL;
		snprintf(ov.text, sizeof(ov.text), L("%d von %d", "%d of %d"), done + failed + 1, n);
		if(makeIcon(i, &ov, status, sizeof(status), err, sizeof(err))) done++;
		else failed++;
	}
	ov.title = failed ? L("Nicht alle aktualisiert", "Not all updated") : L("Fertig", "Done");
	ov.colour = failed ? C_RED : C_GREEN;
	if(failed) snprintf(ov.text, sizeof(ov.text), L("%d aktualisiert, %d fehlgeschlagen.\n\n%s", "%d updated, %d failed.\n\n%s"), done, failed, err);
	else if(g_en) snprintf(ov.text, sizeof(ov.text), "%d %s updated.", done, done == 1 ? "icon" : "icons");
	else snprintf(ov.text, sizeof(ov.text), "%d %s aktualisiert.", done, done == 1 ? "Symbol" : "Symbole");
	ov.hint = L("\xEE\x80\x80 Weiter", "\xEE\x80\x80 OK");
	dialog(sel, &ov);
}

// ---------------------------------------------------------------------------------------------
// settings: sdmc:/3ds/advance_menu/settings.ini - also read by the FIRM (language, Circle Pad)
// and the forwarders (language)

#define SETTINGS_PATH "sdmc:/3ds/advance_menu/settings.ini"

static bool g_circlePad = false;

static bool loadSettings(void)
{
	FILE *f = fopen(SETTINGS_PATH, "rb");
	if(!f) return false;
	char line[64];
	while(fgets(line, sizeof(line), f))
	{
		if(strncmp(line, "language=", 9) == 0) g_en = strncmp(line + 9, "en", 2) == 0;
		if(strncmp(line, "circlePad=", 10) == 0) g_circlePad = line[10] == '1';
		if(strncmp(line, "debugLog=", 9) == 0) g_debugLog = line[9] == '1';
	}
	fclose(f);
	return true;
}

static void saveSettings(void)
{
	mkdir("sdmc:/3ds", 0777);
	mkdir("sdmc:/3ds/advance_menu", 0777);
	char text[96];
	const int n = snprintf(text, sizeof(text), "language=%s\ncirclePad=%d\ndebugLog=%d\n", g_en ? "en" : "de",
	                       g_circlePad ? 1 : 0, g_debugLog ? 1 : 0);
	if(n > 0) boxartWriteWhole(SETTINGS_PATH, text, (u32)n);
}

// speed test: one game's pictures made on each core (to find what is slow)
typedef struct { const char *rom; double ms[4]; bool ok; } BenchJob;

static void benchThread(void *arg)
{
	BenchJob *j = arg;
	j->ok = boxartBench(j->rom, j->ms);
}

static void speedTest(int sel)
{
	Overlay ov = { 0 };
	ov.title = L("Test: Bilder", "Test: pictures");
	ov.colour = C_YELLOW;
	int game = -1;
	for(int d = 0; d < g_count && game < 0; d++)
	{
		if(sel + d < g_count && g_games[sel + d].art == ART_CACHED) game = sel + d;
		else if(sel - d >= 0 && g_games[sel - d].art == ART_CACHED) game = sel - d;
	}
	if(game < 0)
	{
		snprintf(ov.text, sizeof(ov.text), "%s", L("Kein Spiel mit Boxart.", "No game with box art."));
		ov.hint = L("\xEE\x80\x80 Weiter", "\xEE\x80\x80 OK");
		dialog(sel, &ov);
		return;
	}
	snprintf(ov.text, sizeof(ov.text), "%s", L("L\xC3\xA4uft\xE2\x80\xA6", "Running\xE2\x80\xA6"));
	frame(sel, &ov);
	frame(sel, &ov);
	bool n3ds = false;
	APT_CheckNew3DS(&n3ds);
	s32 prio = 0x30;
	svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
	char lines[3][80];
	for(int core = 0; core < 3; core++)
	{
		BenchJob j = { g_games[game].base, { -1, -1, -1, -1 }, false };
		bool ran = false;
		if(core == 0) { benchThread(&j); ran = true; }
		else if(core == 1 || n3ds)
		{
			Thread t = threadCreate(benchThread, &j, 64 * 1024, prio - 1, core, false);
			if(t) { threadJoin(t, U64_MAX); threadFree(t); ran = true; }
		}
		if(!ran) snprintf(lines[core], sizeof(lines[core]), L("Kern %d: nicht verf\xC3\xBCgbar", "Core %d: not available"), core);
		else snprintf(lines[core], sizeof(lines[core]), L("Kern %d: lesen %.0f, schreiben %.0f ms", "Core %d: read %.0f, write %.0f ms"), core, j.ms[0], j.ms[3]);
	}
	snprintf(ov.text, sizeof(ov.text), "%s\n%s\n%s\n%s\n%s", L("Bilder eines Spiels (147 KB)", "One game's pictures (147 KB)"),
	         lines[0], lines[1], lines[2], g_games[game].name);
	// also as a file (for a look on the PC)
	FILE *f = fopen("sdmc:/3ds/advance_menu/speedtest.txt", "a");
	if(f)
	{
		fprintf(f, "%s\n%s\n%s\n%s\n\n", g_games[game].name, lines[0], lines[1], lines[2]);
		fclose(f);
	}
	ov.hint = L("\xEE\x80\x80 Weiter", "\xEE\x80\x80 OK");
	dialog(sel, &ov);
}

static void settingsMenu(int sel)
{
	int item = 0;
	bool changed = false;
	enum { S_LANGUAGE, S_CIRCLEPAD, S_ICONS, S_TEST, S_DEBUG, S_COUNT };
	while(aptMainLoop())
	{
		hidScanInput();
		u32 down = hidKeysDown();
		const u32 rep = hidKeysDownRepeat();
		if(down & (KEY_B | KEY_SELECT)) break;
		if(rep & KEY_DOWN) item = (item + 1) % S_COUNT;
		if(rep & KEY_UP) item = (item + S_COUNT - 1) % S_COUNT;
		if(down & KEY_TOUCH)
		{
			touchPosition tp;
			hidTouchRead(&tp);
			for(int i = 0; i < S_COUNT; i++)
				if(tp.py >= 50 + i * 24 && tp.py < 74 + i * 24 && tp.px >= 22 && tp.px < SCREEN_BOT_W - 22)
				{
					if(item == i) down |= KEY_A; // a second tap changes it
					item = i;
				}
		}
		if(down & (KEY_A | KEY_LEFT | KEY_RIGHT))
		{
			if(item == S_LANGUAGE) { g_en = !g_en; changed = true; }
			else if(item == S_CIRCLEPAD) { g_circlePad = !g_circlePad; changed = true; }
			else if(item == S_TEST && (down & KEY_A)) speedTest(sel);
			else if(item == S_DEBUG) { g_debugLog = !g_debugLog; changed = true; }
			else if(item == S_ICONS && (down & KEY_A))
			{
				if(changed) { g_saveSettingsNow = true; changed = false; }
				updateAllIcons(sel);
			}
		}

		uiFrameBegin();
		drawTop(sel);
		uiBeginBottom(C_BG_BOT);
		uiGradient(0, 0, SCREEN_BOT_W, SCREEN_H, C_BG_TOP, C_BG_BOT);
		uiRound(14, 14, SCREEN_BOT_W - 28, 190, 10, C_PANEL);
		uiText(L("Einstellungen", "Settings"), SCREEN_BOT_W / 2, 24, 0.6f, C_YELLOW, UI_CENTRE, 0);
		const char *names[S_COUNT] = { L("Sprache", "Language"), L("Schiebepad im Spiel", "Circle Pad in games"),
		                               L("Alle HOME-Symbole aktualisieren", "Update all HOME Menu icons"),
		                               L("Test: Bilder-Geschwindigkeit", "Test: picture speed"), L("Debug-Log", "Debug log") };
		const char *values[S_COUNT] = { g_en ? "English" : "Deutsch", g_circlePad ? L("An", "On") : L("Aus", "Off"), "", "", g_debugLog ? L("An", "On") : L("Aus", "Off") };
		for(int i = 0; i < S_COUNT; i++)
		{
			const float y = 52 + i * 24;
			if(i == item) uiRound(22, y - 2, SCREEN_BOT_W - 44, 22, 6, C2D_Color32(0x45, 0x48, 0x72, 0xFF));
			uiText(names[i], 32, y + 2, 0.48f, C_TEXT, UI_LEFT, *values[i] ? 170 : SCREEN_BOT_W - 64);
			if(*values[i]) uiText(values[i], SCREEN_BOT_W - 32, y + 2, 0.48f, i == item ? C_YELLOW : C_DIM, UI_RIGHT, 0);
		}
		const char *info = item == S_LANGUAGE ? L("Gilt auch f\xC3\xBCr die Liste im Spiel und die Symbole.", "Also for the list in the FIRM and the icons.")
		                 : item == S_CIRCLEPAD ? (g_circlePad ? L("Bewegt wie das Steuerkreuz. Das Steuerkreuz\nkann dann bis zu 1 Bild sp\xC3\xA4ter reagieren.",
		                                                          "Moves like the D-pad. The D-pad may then\nreact up to 1 frame later.")
		                                                      : L("Nur das Steuerkreuz - ohne Verz\xC3\xB6gerung.", "Only the D-pad - no delay."))
		                 : item == S_DEBUG ? L("Schreibt /3ds/advance_menu/debug.log - zum Fehlersuchen.", "Writes /3ds/advance_menu/debug.log - to find problems.")
		                 : item == S_ICONS ? L("Mit aktuellem Bild und Ton neu erstellen.", "Made again with the current picture and sound.")
		                 : L("Misst, wie lange ein Bild auf jedem Kern dauert\n(auch in /3ds/advance_menu/speedtest.txt).", "Measures how long a picture takes on each core\n(also in /3ds/advance_menu/speedtest.txt).");
		char buf[160];
		snprintf(buf, sizeof(buf), "%s", info);
		char *nl = strchr(buf, '\n');
		if(nl) *nl = 0;
		uiText(buf, SCREEN_BOT_W / 2, 176, 0.4f, C_DIM, UI_CENTRE, SCREEN_BOT_W - 40);
		if(nl) uiText(nl + 1, SCREEN_BOT_W / 2, 191, 0.4f, C_DIM, UI_CENTRE, SCREEN_BOT_W - 40);
		uiRect(0, 212, SCREEN_BOT_W, 28, C_BAR);
		uiText(L("\xEE\x80\x80 \xC3\x84ndern    \xEE\x80\x81 Zur\xC3\xBC" "ck", "\xEE\x80\x80 Change    \xEE\x80\x81 Back"), SCREEN_BOT_W / 2, 218, 0.45f, C_DIM, UI_CENTRE, 0);
		uiFrameEnd();
	}
	if(changed) g_saveSettingsNow = true; // written by the chore thread (SD writes can take seconds)
}

// ---------------------------------------------------------------------------------------------

int main(void)
{
	osSetSpeedupEnable(true); // New 3DS: 804 MHz
	dlogInit();
	g_debugLog = false; // (switched on in the settings)
	gfxInitDefault();
	if(!uiInit())
	{
		gfxExit();
		return 0;
	}
	// a first frame at once (nothing before it touches the SD for writing)
	uiFrameBegin();
	uiBeginTop(C_BG_BOT);
	uiGradient(0, 0, SCREEN_TOP_W, SCREEN_H, C_BG_TOP, C_BG_BOT);
	uiText("Advance Menu", 14, 8, 0.55f, C_TEXT, UI_LEFT, 0);
	uiBeginBottom(C_BG_BOT);
	uiGradient(0, 0, SCREEN_BOT_W, SCREEN_H, C_BG_TOP, C_BG_BOT);
	uiFrameEnd();
	amInit();
	acInit();
	boxartInit();
	if(!loadSettings())
	{
		// first start: the system's language
		u8 lang = CFG_LANGUAGE_DE;
		if(R_SUCCEEDED(cfguInit()))
		{
			CFGU_GetSystemLanguage(&lang);
			cfguExit();
		}
		g_en = lang != CFG_LANGUAGE_DE;
		g_saveSettingsNow = true; // written by the chore thread
	}

	// the default pictures (no box art yet)
	u8 *px = malloc(256 * 128 * 4);
	if(px)
	{
		boxartMakeIcon(px, NULL, 0, 0);
		uiPicLoad(&g_defIcon, px, 48, 48);
		boxartMakeBanner(px, NULL, 0, 0);
		uiPicLoad(&g_defBanner, px, 256, 128);
		free(px);
	}

	// a start without X (restarted into the HOME menu) left it: else the FIRM list would be
	// skipped next time
	removeAutoboot();
	scanGames();
	readPlayLog();
	dlog("--- start: %d games", g_count);
	readArtStates();
	startPicThread();
	startArtThread();
	{
		bool n3ds = false;
		APT_CheckNew3DS(&n3ds);
		s32 prio = 0x30;
		svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
		if(n3ds) g_choreThread = threadCreate(choreThread, NULL, 32 * 1024, prio + 1, 2, false);
		if(!g_choreThread) g_choreThread = threadCreate(choreThread, NULL, 32 * 1024, prio + 1, 1, false);
		if(!g_choreThread) g_choreThread = threadCreate(choreThread, NULL, 32 * 1024, prio + 2, -2, false);
	}
	hidSetRepeatParameters(15, 4);

	int sel = 0;
	while(aptMainLoop())
	{
		hidScanInput();
		const u32 down = hidKeysDown();
		const u32 rep = hidKeysDownRepeat();
		if(down & KEY_START) break;
		if(!g_count && (down & KEY_SELECT)) settingsMenu(0);

		if(g_count > 0)
		{
			if(rep & (KEY_RIGHT | KEY_DOWN)) sel = sel + 1 < g_count ? sel + 1 : sel;
			if(rep & (KEY_LEFT | KEY_UP)) sel = sel > 0 ? sel - 1 : 0;
			if(rep & KEY_R) sel = sel + 5 < g_count ? sel + 5 : g_count - 1;
			if(rep & KEY_L) sel = sel > 5 ? sel - 5 : 0;
			if(down & KEY_TOUCH)
			{
				touchPosition tp;
				hidTouchRead(&tp);
				if(tp.py >= 36 && tp.py <= 116)
				{
					const int i = (int)floorf(g_scroll + (tp.px - SCREEN_BOT_W / 2.0f) / ROW_STEP + 0.5f);
					if(i == sel) startGame(sel);
					else if(i >= 0 && i < g_count) sel = i;
				}
			}
			if(down & KEY_A) startGame(sel);
			if(down & KEY_Y) homeIcon(sel);
			if(down & KEY_SELECT) settingsMenu(sel);
		}
		g_scroll += (sel - g_scroll) * 0.35f;
		if(fabsf(sel - g_scroll) < 0.01f) g_scroll = sel;
		static double lastFrame = 0;
		const double now = dlogMs();
		if(lastFrame && now - lastFrame > 50) dlog("slow frame: %.0f ms", now - lastFrame);
		lastFrame = now;
		// box art downloads again: a broken picture file, or the WiFi came later (every ~3 s)
		static int artCheck = 0;
		if(++artCheck >= (g_artOffline ? 1800 : 180) || g_artRestart) // offline: every ~30 s
		{
			artCheck = 0;
			if(artThreadsGone())
			{
				bool unknown = false;
				for(int i = 0; i < g_count && !unknown; i++) unknown = g_games[i].art == ART_UNKNOWN;
				if(unknown) { g_artRestart = false; startArtThread(); }
			}
		}
		// pictures are changed only here: the previous frame is finished (no texture in use)
		uiFrameBegin();
		updatePictures(sel);
		drawTop(sel);
		drawBottom(sel, NULL);
		uiFrameEnd();
	}

	dlog("--- exit");
	stopThreads(sel, NULL);
	dlogFlush();
	bool artLeft = false;
	for(int i = 0; i < ART_WORKERS; i++) artLeft |= g_artThreads[i] != NULL;
	if(!artLeft) boxartShutdown(); // (a download still running keeps it)
	for(int i = 0; i < g_count; i++) uiPicFree(&g_games[i].icon);
	uiPicFree(&g_banner);
	uiPicFree(&g_defBanner);
	uiPicFree(&g_defIcon);
	acExit();
	amExit();
	uiExit();
	gfxExit();
	return 0;
}
