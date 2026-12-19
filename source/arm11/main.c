/*
 *   This file is part of open_agb_firm
 *   Copyright (C) 2021 derrek, profi200
 *
 *   This program is free software: you can redistribute it and/or modify
 *   it under the terms of the GNU General Public License as published by
 *   the Free Software Foundation, either version 3 of the License, or
 *   (at your option) any later version.
 *
 *   This program is distributed in the hope that it will be useful,
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *   GNU General Public License for more details.
 *
 *   You should have received a copy of the GNU General Public License
 *   along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "oaf_error_codes.h"
#include "fs.h"
#include "arm11/open_agb_firm.h"
#include "drivers/gfx.h"
#include "arm11/drivers/mcu.h"
#include "arm11/console.h"
#include "arm11/drivers/codec.h"
#include "arm11/drivers/hid.h"
#include "arm11/power.h"



int main(void)
{
	bool reboot = false; // Advance Menu: HOME = save and restart (hold X: back in the menu)
	Result res = oafParseConfigEarly();
	GFX_init(GFX_BGR8, GFX_BGR565, GFX_TOP_2D);
	changeBacklight(0); // Apply backlight config.
	consoleInit(GFX_LCD_BOT, NULL);
	//CODEC_init();

	if(res == RES_OK && (res = oafInitAndRun()) == RES_OK)
	{
		u32 frames = 0, lowCount = 0;
		while(1)
		{
			hidScanInput();
			const u32 extra = hidGetExtraKeys(0);
			if(extra & (KEY_POWER_HELD | KEY_POWER)) break;
			if(extra & KEY_HOME)
			{
				reboot = true;
				break;
			}
			// Advance Menu: an empty battery - save and power off before the console cuts the
			// power (the save is only written on exit). Checked about every 5 s; twice in a row
			// at 2 % or less, not while charging.
			if(++frames >= 300)
			{
				frames = 0;
				if(!(extra & KEY_BAT_CHARGING) && MCU_getBatteryLevel() <= 2) lowCount++;
				else lowCount = 0;
				if(lowCount >= 2) break;
			}

			oafUpdate();
		}

		oafFinish();
	}
	else printErrorWaitInput(res, 0);

	CODEC_deinit();
	GFX_deinit();
	fUnmount(FS_DRIVE_SDMC); // TODO: Move elsewhere. __systemDeinit() already calls it.

	if(reboot) power_reboot();
	power_off();

	return 0;
}