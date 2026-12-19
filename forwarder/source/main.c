// Advance Menu - forwarder: one HOME menu icon per GBA game. Every forwarder is the same program;
// it finds its game through its own title ID (sdmc:/3ds/advance_menu/forwarders/<tid>.txt, written
// by the Advance Menu app), writes the path for the Advance Menu FIRM and restarts the 3DS while X
// is held (Luma3DS then boots luma/payloads/x_advance_menu.firm, which starts the game).
//
// Copyright (C) 2026 AlienGurke. GPL-3.0-or-later.

#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "ui.h"
#include "lang.h"

bool g_en = false;

#define MAP_DIR       "sdmc:/3ds/advance_menu/forwarders"
#define ICON_DIR      "sdmc:/3ds/advance_menu/icons"
#define OAF_DIR       "sdmc:/3ds/open_agb_firm"
#define AUTOBOOT_PATH OAF_DIR "/autoboot.txt"

// the same colours as the Advance Menu app
#define C_BG_TOP C2D_Color32(0x24, 0x27, 0x3D, 0xFF)
#define C_BG_BOT C2D_Color32(0x11, 0x12, 0x1D, 0xFF)
#define C_TEXT   C2D_Color32(0xF2, 0xF3, 0xF8, 0xFF)
#define C_DIM    C2D_Color32(0x9A, 0x9E, 0xB8, 0xFF)
#define C_ACCENT C2D_Color32(0x8C, 0x7C, 0xF0, 0xFF)
#define C_RED    C2D_Color32(0xF0, 0x6E, 0x6E, 0xFF)
#define C_YELLOW C2D_Color32(0xF2, 0xC9, 0x4C, 0xFF)
#define C_PANEL  C2D_Color32(0x2B, 0x2E, 0x48, 0xFF)
#define C_FRAME  C2D_Color32(0xF2, 0xF3, 0xF8, 0xFF)

static char g_name[128];
static UiPic g_icon;
static bool g_ui = false;

// the name without the folder, ".gba" and the (Region) parts
static void cleanName(char *out, size_t size, const char *rom)
{
	const char *slash = strrchr(rom, '/');
	char base[256];
	snprintf(base, sizeof(base), "%s", slash ? slash + 1 : rom);
	char *dot = strrchr(base, '.');
	if(dot) *dot = 0;
	size_t o = 0;
	int depth = 0;
	for(const char *p = base; *p && o + 1 < size; p++)
	{
		if(*p == '(' || *p == '[') { depth++; continue; }
		if(*p == ')' || *p == ']') { if(depth) depth--; continue; }
		if(!depth) out[o++] = *p;
	}
	while(o && out[o - 1] == ' ') o--;
	out[o] = 0;
	if(!o) snprintf(out, size, "%s", base);
}

// the icon the app keeps of the box art: cache/<file name with &*/:`<>?\|" as _>.bin ("AMC1" +
// 48x48 RGBA icon + banner), or icons/<...>.rgba of an older version
static void loadIcon(const char *rom)
{
	const char *slash = strrchr(rom, '/');
	char base[256];
	snprintf(base, sizeof(base), "%s", slash ? slash + 1 : rom);
	char *dot = strrchr(base, '.');
	if(dot) *dot = 0;
	for(char *p = base; *p; p++)
		if(strchr("&*/:`<>?\\|\"", *p)) *p = '_';
	char path[320];
	u8 *px = malloc(48 * 48 * 4);
	if(!px) return;
	bool ok = false;
	u32 hash = 2166136261u; // the app's name for it (FNV-1a)
	for(const u8 *p = (const u8 *)base; *p; p++) hash = (hash ^ *p) * 16777619u;
	snprintf(path, sizeof(path), "sdmc:/3ds/advance_menu/cache/%08lX.BIN", (unsigned long)hash);
	FILE *f = fopen(path, "rb");
	if(f)
	{
		char magic[4];
		ok = fread(magic, 1, 4, f) == 4 && memcmp(magic, "AMC1", 4) == 0 && fread(px, 1, 48 * 48 * 4, f) == 48 * 48 * 4;
		fclose(f);
	}
	if(!ok)
	{
		snprintf(path, sizeof(path), ICON_DIR "/%s.rgba", base);
		f = fopen(path, "rb");
		if(f)
		{
			ok = fread(px, 1, 48 * 48 * 4, f) == 48 * 48 * 4;
			fclose(f);
		}
	}
	if(ok) uiPicLoad(&g_icon, px, 48, 48);
	free(px);
}

// one frame: the game on top, a panel with the text below
static void frame(const char *title, u32 colour, const char *text, const char *hint)
{
	if(!g_ui) return;
	uiFrameBegin();
	uiBeginTop(C_BG_BOT);
	uiGradient(0, 0, SCREEN_TOP_W, SCREEN_H, C_BG_TOP, C_BG_BOT);
	uiText("Advance Menu", 14, 8, 0.55f, C_TEXT, UI_LEFT, 0);
	uiRect(14, 30, SCREEN_TOP_W - 28, 1, C2D_Color32(0x8C, 0x7C, 0xF0, 0x60));
	if(g_icon.ok)
	{
		uiRound(SCREEN_TOP_W / 2 - 52, 46, 104, 104, 8, C_FRAME);
		uiPicDraw(&g_icon, SCREEN_TOP_W / 2 - 48, 50, 2.0f);
	}
	uiText(g_name, SCREEN_TOP_W / 2, 166, 0.68f, C_TEXT, UI_CENTRE, SCREEN_TOP_W - 24);
	uiText("Game Boy Advance", SCREEN_TOP_W / 2, 194, 0.45f, C_DIM, UI_CENTRE, 0);

	uiBeginBottom(C_BG_BOT);
	uiGradient(0, 0, SCREEN_BOT_W, SCREEN_H, C_BG_TOP, C_BG_BOT);
	uiRound(14, 34, SCREEN_BOT_W - 28, 168, 10, C_PANEL);
	uiText(title, SCREEN_BOT_W / 2, 46, 0.6f, colour, UI_CENTRE, SCREEN_BOT_W - 48);
	char buf[256];
	snprintf(buf, sizeof(buf), "%s", text);
	char *line = buf;
	for(float y = 80; line && y < 170; y += 20)
	{
		char *nl = strchr(line, '\n');
		if(nl) *nl = 0;
		uiText(line, SCREEN_BOT_W / 2, y, 0.48f, C_TEXT, UI_CENTRE, SCREEN_BOT_W - 44);
		line = nl ? nl + 1 : NULL;
	}
	if(hint) uiText(hint, SCREEN_BOT_W / 2, 176, 0.46f, C_DIM, UI_CENTRE, SCREEN_BOT_W - 44);
	uiFrameEnd();
}

static void showError(const char *title, const char *text)
{
	while(aptMainLoop())
	{
		hidScanInput();
		if(hidKeysDown() & (KEY_B | KEY_A | KEY_START)) break;
		frame(title, C_RED, text, L("\xEE\x80\x81 Zur\xC3\xBC" "ck zum HOME-Men\xC3\xBC", "\xEE\x80\x81 Back to the HOME Menu"));
	}
}

static void finish(void)
{
	uiPicFree(&g_icon);
	if(g_ui) uiExit();
	gfxExit();
}

int main(void)
{
	gfxInitDefault();
	// language: the app's setting, else the system's
	FILE *sf = fopen("sdmc:/3ds/advance_menu/settings.ini", "rb");
	if(sf)
	{
		char line[64];
		while(fgets(line, sizeof(line), sf))
			if(strncmp(line, "language=", 9) == 0) g_en = strncmp(line + 9, "en", 2) == 0;
		fclose(sf);
	}
	else if(R_SUCCEEDED(cfguInit()))
	{
		u8 lang = CFG_LANGUAGE_DE;
		CFGU_GetSystemLanguage(&lang);
		g_en = lang != CFG_LANGUAGE_DE;
		cfguExit();
	}
	g_ui = uiInit();
	if(!g_ui)
	{
		gfxExit();
		return 0;
	}

	u64 tid = 0;
	char rom[512] = {0};
	bool ok = false;
	if(R_SUCCEEDED(APT_GetProgramID(&tid)))
	{
		char map[96];
		snprintf(map, sizeof(map), MAP_DIR "/%016llX.txt", (unsigned long long)tid);
		FILE *f = fopen(map, "rb");
		if(f)
		{
			const size_t n = fread(rom, 1, sizeof(rom) - 1, f);
			fclose(f);
			rom[n] = 0;
			rom[strcspn(rom, "\r\n")] = 0;
			struct stat st;
			ok = rom[0] && stat(rom, &st) == 0;
		}
	}
	cleanName(g_name, sizeof(g_name), rom[0] ? rom : "Advance Menu");
	if(rom[0]) loadIcon(rom);

	if(!ok)
	{
		showError(L("Das Spiel fehlt", "The game is missing"), L("Liegt das ROM noch in /roms/gba/?\nSonst das Symbol im Advance Menu\nneu anlegen.",
		                                                          "Is the ROM still in /roms/gba/?\nElse make the icon again\nin Advance Menu."));
		finish();
		return 0;
	}

	mkdir("sdmc:/3ds", 0777);
	mkdir(OAF_DIR, 0777);
	FILE *f = fopen(AUTOBOOT_PATH, "wb");
	const size_t len = strlen(rom);
	if(!f || fwrite(rom, 1, len, f) != len || fclose(f) != 0)
	{
		showError(L("Fehler", "Error"), L("autoboot.txt konnte nicht\ngeschrieben werden.", "Could not write autoboot.txt."));
		finish();
		return 0;
	}

	// a held X already when this starts (pressed together with A) also counts
	while(aptMainLoop())
	{
		hidScanInput();
		if(hidKeysDown() & KEY_B) break;
		if(hidKeysHeld() & KEY_X)
		{
			for(int i = 0; i < 2; i++)
				frame(L("Neustart\xE2\x80\xA6", "Restarting\xE2\x80\xA6"), C_ACCENT, L("\xEE\x80\x82 weiter halten.", "Keep holding \xEE\x80\x82."), NULL);
			svcSleepThread(200000000LL);
			APT_HardwareResetAsync();
			for(;;) svcSleepThread(1000000000LL);
		}
		frame(L("\xEE\x80\x82 gedr\xC3\xBC" "ckt halten", "Hold \xEE\x80\x82"), C_YELLOW,
		      L("Der 3DS startet neu und das Spiel l\xC3\xA4uft.\n\nHalte \xEE\x80\x82, bis das Spiel erscheint.",
		        "The 3DS restarts into the game.\n\nKeep holding \xEE\x80\x82 until the game shows."),
		      L("\xEE\x80\x81 Abbrechen", "\xEE\x80\x81 Cancel"));
	}

	remove(AUTOBOOT_PATH); // cancelled: the FIRM list must not be skipped next time
	finish();
	return 0;
}
