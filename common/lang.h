#pragma once
// Advance Menu - texts in German or English (settings: sdmc:/3ds/advance_menu/settings.ini).
//
// Copyright (C) 2026 AlienGurke. GPL-3.0-or-later.

#include <stdbool.h>

extern bool g_en;
#define L(de, en) (g_en ? (en) : (de))
