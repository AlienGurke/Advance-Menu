// Advance Menu - the HOME menu app: lists the GBA games in sdmc:/roms/gba and starts one on the
// real GBA hardware (writes its path for the Advance Menu FIRM, then restarts the 3DS while X is
// held, so Luma3DS boots luma/payloads/x_advance_menu.firm).
//
// Copyright (C) 2026 AlienGurke. GPL-3.0-or-later.

#define _GNU_SOURCE // strcasestr
#include <3ds.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "boxart.h"
#include "forwarder.h"

#define ROM_DIR       "sdmc:/roms/gba"
#define OAF_DIR       "sdmc:/3ds/open_agb_firm"
#define AUTOBOOT_PATH OAF_DIR "/autoboot.txt"
#define PAYLOAD_DIR   "sdmc:/luma/payloads"

#define MAX_GAMES 512
#define LIST_ROWS 26 // bottom screen: 30 rows, minus header and footer

typedef struct
{
	char file[256];  // file name in ROM_DIR
	char shown[64];  // file name without extension, code page 437
	char title[13];  // from the ROM header (0xA0)
	char code[5];    // game code (0xAC), e.g. BPED
	u64 fwd;         // title ID of its HOME menu icon (0: none)
} Game;

static Game g_games[MAX_GAMES];
static int g_count = 0;

static PrintConsole g_top, g_bot;

// UTF-8 to code page 437 (the console font): umlauts and a few accents, the rest as '?'
static void utf8ToCp437(char *out, size_t outSize, const char *in)
{
	size_t o = 0;
	const unsigned char *s = (const unsigned char *)in;
	while(*s && o + 1 < outSize)
	{
		unsigned c = *s;
		if(c < 0x80) { out[o++] = (char)c; s++; continue; }
		unsigned cp = 0;
		int len = 0;
		if((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 1; }
		else if((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 2; }
		else if((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 3; }
		s++;
		for(int i = 0; i < len && (*s & 0xC0) == 0x80; i++, s++) cp = (cp << 6) | (*s & 0x3F);
		char m = '?';
		switch(cp)
		{
			case 0xE4: m = (char)0x84; break; // ä
			case 0xF6: m = (char)0x94; break; // ö
			case 0xFC: m = (char)0x81; break; // ü
			case 0xC4: m = (char)0x8E; break; // Ä
			case 0xD6: m = (char)0x99; break; // Ö
			case 0xDC: m = (char)0x9A; break; // Ü
			case 0xDF: m = (char)0xE1; break; // ß
			case 0xE9: m = (char)0x82; break; // é
			case 0xE8: m = (char)0x8A; break; // è
			case 0xE1: m = (char)0xA0; break; // á
			case 0xF3: m = (char)0xA2; break; // ó
		}
		out[o++] = m;
	}
	out[o] = 0;
}

static int gameCmp(const void *a, const void *b)
{
	return strcasecmp(((const Game *)a)->shown, ((const Game *)b)->shown);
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
		char base[256];
		snprintf(base, sizeof(base), "%.*s", (int)(dot - e->d_name), e->d_name);
		utf8ToCp437(g->shown, sizeof(g->shown), base);

		char path[300];
		snprintf(path, sizeof(path), ROM_DIR "/%s", g->file);
		FILE *f = fopen(path, "rb");
		if(f)
		{
			unsigned char h[0xB0];
			if(fread(h, 1, sizeof(h), f) == sizeof(h))
			{
				for(int i = 0; i < 12; i++) g->title[i] = (h[0xA0 + i] >= 0x20 && h[0xA0 + i] < 0x7F) ? (char)h[0xA0 + i] : ' ';
				for(int i = 0; i < 4; i++) g->code[i] = (h[0xAC + i] >= 0x20 && h[0xAC + i] < 0x7F) ? (char)h[0xAC + i] : '?';
			}
			fclose(f);
		}
		fwdFind(path, &g->fwd);
		g_count++;
	}
	closedir(d);
	qsort(g_games, g_count, sizeof(Game), gameCmp);
}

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
		snprintf(name, nameSize, "%s", e->d_name);
		found = true;
		if(strcasestr(e->d_name, "advance_menu")) break; // ours wins
	}
	closedir(d);
	return found;
}

static void removeAutoboot(void)
{
	remove(AUTOBOOT_PATH);
}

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

static void drawTop(int sel)
{
	consoleSelect(&g_top);
	consoleClear();
	printf("\x1b[1;2H\x1b[36mAdvance Menu\x1b[0m");
	printf("\x1b[2;2H\x1b[90mGBA-Spiele auf der echten GBA-Hardware\x1b[0m");
	if(g_count == 0)
	{
		printf("\x1b[6;2HKeine Spiele gefunden.");
		printf("\x1b[8;2HLege GBA-ROMs (.gba) in den Ordner");
		printf("\x1b[9;2H\x1b[33m/roms/gba/\x1b[0m auf der SD-Karte.");
		return;
	}
	const Game *g = &g_games[sel];
	printf("\x1b[6;2H\x1b[33m%.46s\x1b[0m", g->shown);
	printf("\x1b[8;2HTitel im ROM:  %s", g->title);
	printf("\x1b[9;2HSpielcode:     %s", g->code);
	printf("\x1b[11;2H\x1b[90m/roms/gba/%.36s\x1b[0m", g->file);
	printf("\x1b[13;2HAuf dem HOME-Bildschirm: %s", g->fwd ? "\x1b[32mja\x1b[0m" : "nein");
	printf("\x1b[28;2H%d %s", g_count, g_count == 1 ? "Spiel" : "Spiele");
}

static void drawList(int sel, int top)
{
	consoleSelect(&g_bot);
	consoleClear();
	for(int r = 0; r < LIST_ROWS && top + r < g_count; r++)
	{
		const int i = top + r;
		if(i == sel) printf("\x1b[%d;1H\x1b[47;30m %-38.38s \x1b[0m", r + 2, g_games[i].shown);
		else         printf("\x1b[%d;1H  %-38.38s", r + 2, g_games[i].shown);
	}
	printf("\x1b[30;1H\x1b[90m A Starten  Y HOME-Symbol  START Beenden\x1b[0m");
}

// returns true when the console restarts (never returns then); false: back to the list
static bool startGame(const Game *g)
{
	char payload[256];
	consoleSelect(&g_bot);
	consoleClear();
	if(!findPayload(payload, sizeof(payload)))
	{
		printf("\x1b[2;1H \x1b[31mAdvance Menu (FIRM) fehlt.\x1b[0m\n\n");
		printf(" Lege x_advance_menu.firm in den Ordner\n /luma/payloads/ auf der SD-Karte.\n\n");
		printf(" \x1b[90mB Zur\x81ck\x1b[0m");
		while(aptMainLoop())
		{
			hidScanInput();
			if(hidKeysDown() & (KEY_B | KEY_A)) return false;
			gspWaitForVBlank();
		}
		return false;
	}
	if(!writeAutoboot(g))
	{
		printf("\x1b[2;1H \x1b[31mKonnte autoboot.txt nicht schreiben.\x1b[0m\n\n \x1b[90mB Zur\x81ck\x1b[0m");
		while(aptMainLoop())
		{
			hidScanInput();
			if(hidKeysDown() & (KEY_B | KEY_A)) return false;
			gspWaitForVBlank();
		}
		return false;
	}

	printf("\x1b[3;1H \x1b[33m%.38s\x1b[0m\n\n", g->shown);
	printf(" \x1b[36mX gedr\x81ckt halten\x1b[0m - der 3DS startet neu\n");
	printf(" und das Spiel l\x84uft.\n\n");
	printf(" Halte X, bis das Spiel erscheint.\n\n");
	printf(" \x1b[90mB Abbrechen\x1b[0m");
	while(aptMainLoop())
	{
		hidScanInput();
		const u32 down = hidKeysDown();
		if(down & KEY_B)
		{
			removeAutoboot();
			return false;
		}
		if(hidKeysHeld() & KEY_X)
		{
			consoleClear();
			printf("\x1b[3;1H \x1b[36mNeustart... X weiter halten.\x1b[0m");
			gspWaitForVBlank();
			svcSleepThread(200000000LL); // the text is seen
			APT_HardwareResetAsync();
			for(;;) svcSleepThread(1000000000LL);
		}
		gspWaitForVBlank();
	}
	removeAutoboot();
	return false;
}

static void waitAB(void)
{
	while(aptMainLoop())
	{
		hidScanInput();
		if(hidKeysDown() & (KEY_A | KEY_B)) return;
		gspWaitForVBlank();
	}
}

// the name on the HOME menu: the file name without the (Region) parts
static void homeTitle(char *out, size_t outSize, const char *file)
{
	char tmp[256];
	snprintf(tmp, sizeof(tmp), "%s", file);
	char *dot = strrchr(tmp, '.');
	if(dot) *dot = 0;
	size_t o = 0;
	int depth = 0;
	for(const char *p = tmp; *p && o + 1 < outSize; p++)
	{
		if(*p == '(' || *p == '[') { depth++; continue; }
		if(*p == ')' || *p == ']') { if(depth) depth--; continue; }
		if(!depth) out[o++] = *p;
	}
	while(o && out[o - 1] == ' ') o--;
	out[o] = 0;
}

static void homeIcon(Game *g)
{
	consoleSelect(&g_bot);
	consoleClear();
	char err[128] = "";
	if(g->fwd)
	{
		printf("\x1b[2;1H \x1b[33m%.38s\x1b[0m\n\n", g->shown);
		printf(" Symbol vom HOME-Bildschirm entfernen?\n (ROM und Spielstand bleiben.)\n\n");
		printf(" \x1b[90mA Entfernen   B Abbrechen\x1b[0m");
		while(aptMainLoop())
		{
			hidScanInput();
			const u32 k = hidKeysDown();
			if(k & KEY_B) return;
			if(k & KEY_A) break;
			gspWaitForVBlank();
		}
		consoleClear();
		if(fwdRemove(g->fwd, err, sizeof(err)))
		{
			g->fwd = 0;
			printf("\x1b[2;1H \x1b[32mEntfernt.\x1b[0m");
		}
		else printf("\x1b[2;1H \x1b[31m%s\x1b[0m", err);
		printf("\n\n \x1b[90mA weiter\x1b[0m");
		waitAB();
		return;
	}

	printf("\x1b[2;1H \x1b[33m%.38s\x1b[0m\n\n", g->shown);
	printf(" Boxart wird geladen...\n");
	gspWaitForVBlank();
	char base[256];
	snprintf(base, sizeof(base), "%s", g->file);
	char *dot = strrchr(base, '.');
	if(dot) *dot = 0;
	int w = 0, h = 0;
	bool fromNet = false;
	u8 *art = boxartLoad(base, &w, &h, &fromNet);
	printf(art ? " Boxart: %s\n" : " Keine Boxart gefunden - Symbol ohne Bild.\n",
	       fromNet ? "heruntergeladen" : "vorhanden");
	u8 icon[48 * 48 * 4];
	boxartMakeIcon(icon, art, w, h);
	u8 *banner = art ? malloc(256 * 128 * 4) : NULL;
	if(banner) boxartMakeBanner(banner, art, w, h);
	if(art) boxartFree(art);

	printf(" Symbol wird installiert...\n");
	gspWaitForVBlank();
	char title[64], path[300];
	homeTitle(title, sizeof(title), g->file);
	snprintf(path, sizeof(path), ROM_DIR "/%s", g->file);
	u64 tid = 0;
	const bool installed = fwdInstall(path, title, icon, banner, &tid, err, sizeof(err));
	free(banner);
	if(installed)
	{
		g->fwd = tid;
		printf("\n \x1b[32mFertig.\x1b[0m Das Symbol liegt auf dem\n HOME-Bildschirm (als Geschenk, bis\n zum ersten Start).\n\n");
		printf(" Starten: Symbol antippen, X halten.");
	}
	else printf("\n \x1b[31m%s\x1b[0m", err);
	printf("\n\n \x1b[90mA weiter\x1b[0m");
	waitAB();
}

int main(void)
{
	gfxInitDefault();
	consoleInit(GFX_TOP, &g_top);
	consoleInit(GFX_BOTTOM, &g_bot);
	amInit();

	// a start without X (restarted into the HOME menu) left it: else the FIRM list would be
	// skipped next time
	removeAutoboot();
	scanGames();
	hidSetRepeatParameters(15, 4);

	int sel = 0, top = 0;
	bool redraw = true;
	while(aptMainLoop())
	{
		hidScanInput();
		const u32 down = hidKeysDown();
		const u32 rep = hidKeysDownRepeat();
		if(down & KEY_START) break;

		if(g_count > 0)
		{
			const int old = sel;
			if(rep & KEY_DOWN) sel = (sel + 1) % g_count;
			if(rep & KEY_UP) sel = (sel + g_count - 1) % g_count;
			if(rep & KEY_RIGHT) sel = sel + LIST_ROWS < g_count ? sel + LIST_ROWS : g_count - 1;
			if(rep & KEY_LEFT) sel = sel - LIST_ROWS > 0 ? sel - LIST_ROWS : 0;
			if(sel != old) redraw = true;
			if(down & KEY_A)
			{
				startGame(&g_games[sel]);
				redraw = true;
			}
			if(down & KEY_Y)
			{
				homeIcon(&g_games[sel]);
				redraw = true;
			}
		}
		if(sel < top) top = sel;
		if(sel >= top + LIST_ROWS) top = sel - LIST_ROWS + 1;

		if(redraw)
		{
			drawTop(sel);
			drawList(sel, top);
			redraw = false;
		}
		gspWaitForVBlank();
	}

	amExit();
	gfxExit();
	return 0;
}
