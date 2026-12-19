// Advance Menu - forwarder: one HOME menu icon per GBA game. Every forwarder is the same program;
// it finds its game through its own title ID (sdmc:/3ds/advance_menu/forwarders/<tid>.txt, written
// by the Advance Menu app), writes the path for the Advance Menu FIRM and restarts the 3DS while X
// is held (Luma3DS then boots luma/payloads/x_advance_menu.firm, which starts the game).
//
// Copyright (C) 2026 AlienGurke. GPL-3.0-or-later.

#include <3ds.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define MAP_DIR       "sdmc:/3ds/advance_menu/forwarders"
#define OAF_DIR       "sdmc:/3ds/open_agb_firm"
#define AUTOBOOT_PATH OAF_DIR "/autoboot.txt"

static void waitForB(void)
{
	printf("\n\n \x1b[90mB Zur\x81ck zum HOME-Men\x81\x1b[0m");
	while(aptMainLoop())
	{
		hidScanInput();
		if(hidKeysDown() & (KEY_B | KEY_A | KEY_START)) break;
		gspWaitForVBlank();
	}
}

int main(void)
{
	gfxInitDefault();
	PrintConsole top, bot;
	consoleInit(GFX_TOP, &top);
	consoleInit(GFX_BOTTOM, &bot);
	consoleSelect(&bot);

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

	if(!ok)
	{
		printf("\x1b[2;1H \x1b[31mDas Spiel zu diesem Symbol fehlt.\x1b[0m\n\n");
		if(rom[0]) printf(" %.38s\n\n", rom);
		printf(" Liegt das ROM noch in /roms/gba/?\n Sonst das Symbol im Advance Menu\n neu anlegen.");
		waitForB();
		gfxExit();
		return 0;
	}

	mkdir("sdmc:/3ds", 0777);
	mkdir(OAF_DIR, 0777);
	FILE *f = fopen(AUTOBOOT_PATH, "wb");
	const size_t len = strlen(rom);
	if(!f || fwrite(rom, 1, len, f) != len || fclose(f) != 0)
	{
		printf("\x1b[2;1H \x1b[31mKonnte autoboot.txt nicht schreiben.\x1b[0m");
		waitForB();
		gfxExit();
		return 0;
	}

	const char *name = strrchr(rom, '/');
	name = name ? name + 1 : rom;
	printf("\x1b[3;1H \x1b[33m%.38s\x1b[0m\n\n", name);
	printf(" \x1b[36mX gedr\x81ckt halten\x1b[0m - der 3DS startet neu\n");
	printf(" und das Spiel l\x84uft.\n\n");
	printf(" Halte X, bis das Spiel erscheint.\n\n");
	printf(" \x1b[90mB Abbrechen\x1b[0m");

	// a held X already when this starts (pressed together with A) also counts
	while(aptMainLoop())
	{
		hidScanInput();
		if(hidKeysDown() & KEY_B) break;
		if(hidKeysHeld() & KEY_X)
		{
			consoleClear();
			printf("\x1b[3;1H \x1b[36mNeustart... X weiter halten.\x1b[0m");
			gspWaitForVBlank();
			svcSleepThread(200000000LL);
			APT_HardwareResetAsync();
			for(;;) svcSleepThread(1000000000LL);
		}
		gspWaitForVBlank();
	}

	remove(AUTOBOOT_PATH); // cancelled: the FIRM list must not be skipped next time
	gfxExit();
	return 0;
}
