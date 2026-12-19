// Advance Menu - debug log (see debuglog.h).
//
// Copyright (C) 2026 AlienGurke. GPL-3.0-or-later.

#include "debuglog.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define LOG_PATH "sdmc:/3ds/advance_menu/debug.log"
#define LOG_BUF  (64 * 1024)

bool g_debugLog = false;
static char g_buf[LOG_BUF];
static size_t g_len = 0;
static LightLock g_lock, g_writing;
static u64 g_start = 0;
static bool g_ready = false;

double dlogMs(void) { return (double)(svcGetSystemTick() - g_start) / 268111.856; }

void dlogInit(void)
{
	if(g_ready) return;
	LightLock_Init(&g_lock);
	LightLock_Init(&g_writing);
	g_start = svcGetSystemTick();
	g_ready = true;
}

void dlog(const char *fmt, ...)
{
	if(!g_debugLog || !g_ready) return;
	char line[256];
	const int head = snprintf(line, sizeof(line), "%9.1f c%d ", dlogMs(), (int)svcGetProcessorID());
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line + head, sizeof(line) - head - 1, fmt, ap);
	va_end(ap);
	size_t n = strlen(line);
	line[n++] = '\n';
	LightLock_Lock(&g_lock);
	if(g_len + n <= LOG_BUF) { memcpy(g_buf + g_len, line, n); g_len += n; }
	const bool full = g_len > LOG_BUF / 2;
	LightLock_Unlock(&g_lock);
	// written by the background threads (the menu never waits for the SD); see dlogFlush
	if(full && svcGetProcessorID() != 0) dlogFlush();
}

void dlogFlush(void)
{
	if(!g_ready || !g_len) return;
	static char out[LOG_BUF];
	LightLock_Lock(&g_writing);
	LightLock_Lock(&g_lock);
	const size_t n = g_len;
	memcpy(out, g_buf, n);
	g_len = 0;
	LightLock_Unlock(&g_lock);
	FILE *f = fopen(LOG_PATH, "ab");
	if(f)
	{
		fwrite(out, 1, n, f);
		fclose(f);
	}
	LightLock_Unlock(&g_writing);
}
