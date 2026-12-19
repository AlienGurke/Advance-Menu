#pragma once
// Advance Menu - debug log: sdmc:/3ds/advance_menu/debug.log (setting "Debug log"). Lines carry
// the time since the start (ms) and the core; collected in memory, written about once a second.
//
// Copyright (C) 2026 AlienGurke. GPL-3.0-or-later.

#include <3ds.h>
#include <stdbool.h>

extern bool g_debugLog;
void dlogInit(void);
void dlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
// to the file (the chore thread about once a second, and on exit - never the menu or the
// picture/download threads: SD writes can take seconds)
void dlogFlush(void);
double dlogMs(void);
