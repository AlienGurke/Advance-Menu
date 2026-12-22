// Advance Menu - box art (libretro-thumbnails, by the No-Intro name = the ROM file name) and the
// cartridge icon made from it.
//
// Copyright (C) 2026 AlienGurke. GPL-3.0-or-later.

#include "boxart.h"
#include "debuglog.h"

#include <3ds.h>
#include <curl/curl.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#define BOXART_DIR "sdmc:/3ds/advance_menu/boxart"
#define BOXART_URL "https://raw.githubusercontent.com/libretro-thumbnails/Nintendo_-_Game_Boy_Advance/master/Named_Boxarts/"
#define MAX_PNG (2 * 1024 * 1024)

typedef struct
{
	u8 *data;
	size_t len, cap;
} Buf;

static size_t onData(void *p, size_t size, size_t n, void *user)
{
	Buf *b = user;
	const size_t add = size * n;
	if(b->len + add > MAX_PNG) return 0;
	if(b->len + add > b->cap)
	{
		// grows in large steps (not once per piece of the download)
		size_t cap = b->cap ? b->cap * 2 : 256 * 1024;
		while(cap < b->len + add) cap *= 2;
		u8 *d = realloc(b->data, cap);
		if(!d) return 0;
		b->data = d;
		b->cap = cap;
	}
	memcpy(b->data + b->len, p, add);
	b->len += add;
	return add;
}

// libretro: &*/:`<>?\|" become _ in file names
static void thumbName(char *out, size_t outSize, const char *name)
{
	size_t o = 0;
	for(const char *s = name; *s && o + 1 < outSize; s++) out[o++] = strchr("&*/:`<>?\\|\"", *s) ? '_' : *s;
	out[o] = 0;
}

static void urlEncode(char *out, size_t outSize, const char *in)
{
	size_t o = 0;
	for(const u8 *s = (const u8 *)in; *s && o + 4 < outSize; s++)
	{
		if((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || strchr("-_.~", *s))
			out[o++] = (char)*s;
		else o += (size_t)snprintf(out + o, outSize - o, "%%%02X", *s);
	}
	out[o] = 0;
}

static bool readFile(const char *path, Buf *b)
{
	FILE *f = fopen(path, "rb");
	if(!f) return false;
	fseek(f, 0, SEEK_END);
	const long len = ftell(f);
	fseek(f, 0, SEEK_SET);
	if(len <= 0 || len > MAX_PNG) { fclose(f); return false; }
	b->data = malloc((size_t)len);
	b->len = b->data ? fread(b->data, 1, (size_t)len, f) : 0;
	fclose(f);
	return b->len == (size_t)len;
}

// two connections (two downloads at once), each kept for all its downloads: the TLS handshake
// and the certificates only once per connection (on the 3DS that takes seconds)
#define NET_SLOTS 2
static LightLock g_netLock;              // setting up the network (once)
static LightLock g_slotLock[NET_SLOTS];  // one download per connection at a time
static void *g_curl[NET_SLOTS];
static bool socReady = false;
static u32 *socBuf = NULL;

void boxartShutdown(void)
{
	// an open soc:U session left behind can hang the HOME menu / Homebrew Launcher on exit
	if(!socReady) return;
	for(int i = 0; i < NET_SLOTS; i++)
	{
		if(g_curl[i]) curl_easy_cleanup(g_curl[i]);
		g_curl[i] = NULL;
	}
	curl_global_cleanup();
	socExit();
	free(socBuf);
	socBuf = NULL;
	socReady = false;
}
static volatile bool g_abort = false;
static bool g_lockReady = false;


static LightLock g_writeLock; // set up in boxartInit (before any thread)

void boxartInit(void)
{
	if(!g_lockReady)
	{
		LightLock_Init(&g_netLock);
		LightLock_Init(&g_writeLock);
		for(int i = 0; i < NET_SLOTS; i++) LightLock_Init(&g_slotLock[i]);
		g_lockReady = true;
	}
}

void boxartAbort(void) { g_abort = true; }
void boxartResetAbort(void) { g_abort = false; }

static int onProgress(void *p, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d)
{
	(void)p; (void)a; (void)b; (void)c; (void)d;
	return g_abort ? 1 : 0;
}

// -1: no connection or aborted, 0: not there (HTTP 404), 1: ok
static bool netUp(void)
{
	LightLock_Lock(&g_netLock);
	if(!socReady)
	{
		socBuf = memalign(0x1000, 0x100000);
		if(socBuf && R_SUCCEEDED(socInit(socBuf, 0x100000)))
		{
			curl_global_init(CURL_GLOBAL_ALL);
			socReady = true;
		}
		else { free(socBuf); socBuf = NULL; }
	}
	LightLock_Unlock(&g_netLock);
	return socReady;
}

static int downloadLocked(int slot, const char *url, Buf *b)
{
	if(!g_curl[slot])
	{
		CURL *n = curl_easy_init();
		if(!n) return -1;
		curl_easy_setopt(n, CURLOPT_FOLLOWLOCATION, 1L);
		curl_easy_setopt(n, CURLOPT_WRITEFUNCTION, onData);
		curl_easy_setopt(n, CURLOPT_USERAGENT, "AdvanceMenu/1.0");
		curl_easy_setopt(n, CURLOPT_CONNECTTIMEOUT, 10L);
		curl_easy_setopt(n, CURLOPT_TIMEOUT, 30L);
		curl_easy_setopt(n, CURLOPT_NOPROGRESS, 0L);
		curl_easy_setopt(n, CURLOPT_XFERINFOFUNCTION, onProgress);
		curl_easy_setopt(n, CURLOPT_BUFFERSIZE, 64L * 1024);
		curl_easy_setopt(n, CURLOPT_TCP_KEEPALIVE, 1L);
		struct stat st;
		if(stat("sdmc:/config/ssl/cacert.pem", &st) == 0) curl_easy_setopt(n, CURLOPT_CAINFO, "sdmc:/config/ssl/cacert.pem");
		else curl_easy_setopt(n, CURLOPT_SSL_VERIFYPEER, 0L); // only a picture; no certificates on the SD
		g_curl[slot] = n;
	}
	CURL *c = g_curl[slot];
	curl_easy_setopt(c, CURLOPT_URL, url);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, b);
	const double t0 = dlogMs();
	const CURLcode res = curl_easy_perform(c);
	long code = 0;
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
	double tDns = 0, tTcp = 0, tTls = 0, tFirst = 0;
	curl_easy_getinfo(c, CURLINFO_NAMELOOKUP_TIME, &tDns);
	curl_easy_getinfo(c, CURLINFO_CONNECT_TIME, &tTcp);
	curl_easy_getinfo(c, CURLINFO_APPCONNECT_TIME, &tTls);
	curl_easy_getinfo(c, CURLINFO_STARTTRANSFER_TIME, &tFirst);
	dlog("download %d: name %.0f, connect %.0f, TLS %.0f, first byte %.0f ms", slot, tDns * 1000, tTcp * 1000,
	     tTls * 1000, tFirst * 1000);
	if(res != CURLE_OK) { curl_easy_cleanup(c); g_curl[slot] = NULL; } // a broken connection: new next time
	dlog("download %d: curl %d, HTTP %ld, %u bytes, %.0f ms", slot, (int)res, code, (unsigned)b->len, dlogMs() - t0);
	if(res == CURLE_OK && code == 200 && b->len > 8) return 1;
	return res == CURLE_OK && code == 404 ? 0 : -1;
}

static int download(const char *url, Buf *b)
{
	if(g_abort) return -1;
	boxartInit();
	if(!netUp()) return -1;
	// a free connection (else wait for the first)
	int slot = -1;
	for(int i = 0; i < NET_SLOTS && slot < 0; i++)
		if(LightLock_TryLock(&g_slotLock[i]) == 0) slot = i;
	if(slot < 0) { slot = 0; LightLock_Lock(&g_slotLock[0]); }
	const int r = downloadLocked(slot, url, b);
	LightLock_Unlock(&g_slotLock[slot]);
	return r;
}

// ---------------------------------------------------------------------------------------------
// pictures on the SD: one file per game, sdmc:/3ds/advance_menu/cache/<hash>.BIN =
// "AMC1" + icon (48x48 RGBA) + banner (256x128 RGBA) + "END1". Made once from the box art
// (downloaded into memory - the PNG itself is not kept). Written in one go into a file created
// at its full size: the 3DS takes seconds to grow a file piece by piece on large SD cards.

#define CACHE_DIR   "sdmc:/3ds/advance_menu/cache"
#define CACHE_MAGIC "AMC1" // the design of icon and banner: a new design makes them again
#define CACHE_END   "END1"
#define ICON_BYTES   (48 * 48 * 4)
#define BANNER_BYTES (256 * 128 * 4)
#define CACHE_BYTES  (4 + ICON_BYTES + BANNER_BYTES + 4)

// a short 8.3 name (FNV-1a of the box art name): long names cost the 3DS file system extra
// directory entries on every change
static void cachePath(char *file, size_t size, const char *romName)
{
	char name[256];
	thumbName(name, sizeof(name), romName);
	u32 h = 2166136261u;
	for(const u8 *p = (const u8 *)name; *p; p++) h = (h ^ *p) * 16777619u;
	snprintf(file, size, CACHE_DIR "/%08lX.BIN", (unsigned long)h);
}

// box art PNG of older versions (sdmc:/3ds/advance_menu/boxart/<name>.png)
static void pngPath(char *file, size_t size, const char *romName)
{
	char name[256];
	thumbName(name, sizeof(name), romName);
	snprintf(file, size, BOXART_DIR "/%s.png", name);
}


static bool sdPath(u16 *w, size_t cap, const char *path, FS_Path *fp)
{
	if(strncmp(path, "sdmc:", 5) != 0) return false;
	const ssize_t n = utf8_to_utf16(w, (const u8 *)path + 5, cap - 1);
	if(n <= 0 || (size_t)n >= cap) return false;
	w[n] = 0;
	*fp = (FS_Path){ PATH_UTF16, (u32)(n + 1) * 2, w };
	return true;
}

// a whole file in one go: created at its full size under a temporary name (one allocation, one
// write), then renamed - an interrupted write never leaves a broken file under the real name
bool boxartWriteWhole(const char *path, const void *data, u32 size)
{
	char tmpName[320];
	snprintf(tmpName, sizeof(tmpName), "%s.TMP", path);
	u16 w1[320], w2[340];
	FS_Path fp, tp;
	if(!sdPath(w1, 320, path, &fp) || !sdPath(w2, 340, tmpName, &tp)) return false;
	LightLock_Lock(&g_writeLock);
	FS_Archive sd;
	bool ok = R_SUCCEEDED(FSUSER_OpenArchive(&sd, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, "")));
	if(ok)
	{
		FSUSER_DeleteFile(sd, tp);
		Handle h;
		ok = R_SUCCEEDED(FSUSER_CreateFile(sd, tp, 0, size)) && R_SUCCEEDED(FSUSER_OpenFile(&h, sd, tp, FS_OPEN_WRITE, 0));
		if(ok)
		{
			u32 written = 0;
			ok = R_SUCCEEDED(FSFILE_Write(h, &written, 0, data, size, FS_WRITE_FLUSH)) && written == size;
			FSFILE_Close(h);
		}
		if(ok)
		{
			FSUSER_DeleteFile(sd, fp);
			ok = R_SUCCEEDED(FSUSER_RenameFile(sd, tp, sd, fp));
		}
		if(!ok) FSUSER_DeleteFile(sd, tp);
		FSUSER_CloseArchive(sd);
	}
	LightLock_Unlock(&g_writeLock);
	return ok;
}

static bool readCache(const char *romName, u8 *icon, u8 *banner)
{
	char file[300];
	cachePath(file, sizeof(file), romName);
	FILE *f = fopen(file, "rb");
	if(!f) return false;
	setvbuf(f, NULL, _IONBF, 0); // (straight into our memory: buffered it goes in pieces of 1 KB)
	if(icon && !banner)
	{
		// only the icon: its part of the file (the file is only ever written whole)
		u8 magic[4];
		const bool good = fseek(f, 0, SEEK_END) == 0 && ftell(f) == CACHE_BYTES && fseek(f, 0, SEEK_SET) == 0 &&
		                  fread(magic, 1, 4, f) == 4 && memcmp(magic, CACHE_MAGIC, 4) == 0 &&
		                  fread(icon, 1, ICON_BYTES, f) == ICON_BYTES;
		if(good) { fclose(f); return true; }
		fseek(f, 0, SEEK_SET);
	}
	u8 *buf = malloc(CACHE_BYTES);
	if(!buf) { fclose(f); return false; }
	const bool ok = fread(buf, 1, CACHE_BYTES, f) == CACHE_BYTES && fgetc(f) == EOF && memcmp(buf, CACHE_MAGIC, 4) == 0 &&
	                memcmp(buf + CACHE_BYTES - 4, CACHE_END, 4) == 0;
	fclose(f);
	if(!ok)
	{
		// broken or of an older design: away with it (the game is fetched again)
		remove(file);
		dlog("pictures %.40s: file broken or old - removed", romName);
	}
	if(ok && icon) memcpy(icon, buf + 4, ICON_BYTES);
	if(ok && banner) memcpy(banner, buf + 4 + ICON_BYTES, BANNER_BYTES);
	free(buf);
	return ok;
}

// icon and banner from decoded box art into a cache image (CACHE_BYTES)
static void makeImage(u8 *buf, const u8 *art, int w, int h)
{
	memcpy(buf, CACHE_MAGIC, 4);
	boxartMakeIcon(buf + 4, art, w, h);
	boxartMakeBanner(buf + 4 + ICON_BYTES, art, w, h);
	memcpy(buf + CACHE_BYTES - 4, CACHE_END, 4);
}

void boxartMakeDirs(void)
{
	static bool dirs = false;
	if(dirs) return;
	const double t0 = dlogMs();
	mkdir("sdmc:/3ds", 0777);
	mkdir("sdmc:/3ds/advance_menu", 0777);
	mkdir(CACHE_DIR, 0777);
	dirs = true;
	dlog("picture folder ready in %.0f ms", dlogMs() - t0);
}

bool boxartStore(const char *romName, const u8 *image)
{
	boxartMakeDirs();
	char file[300];
	cachePath(file, sizeof(file), romName);
	const double t0 = dlogMs();
	const bool ok = boxartWriteWhole(file, image, CACHE_BYTES);
	dlog("pictures %.40s: written in %.0f ms%s", romName, dlogMs() - t0, ok ? "" : " - FAILED");
	return ok;
}

// icon and banner from decoded box art, onto the SD (and into icon / banner if not NULL)
static bool makeCache(const char *romName, const u8 *art, int w, int h, u8 *icon, u8 *banner)
{
	u8 *buf = malloc(CACHE_BYTES);
	if(!buf) return false;
	makeImage(buf, art, w, h);
	boxartStore(romName, buf);
	if(icon) memcpy(icon, buf + 4, ICON_BYTES);
	if(banner) memcpy(banner, buf + 4 + ICON_BYTES, BANNER_BYTES);
	free(buf);
	return true;
}

bool boxartCached(const char *romName)
{
	char file[300];
	struct stat st;
	cachePath(file, sizeof(file), romName);
	if(stat(file, &st) == 0 && st.st_size == CACHE_BYTES) return true;
	pngPath(file, sizeof(file), romName);
	return stat(file, &st) == 0;
}

u8 *boxartLoadCached(const char *romName, int *w, int *h)
{
	char file[300];
	pngPath(file, sizeof(file), romName);
	Buf b = {0};
	if(!readFile(file, &b)) { free(b.data); return NULL; }
	int n;
	u8 *px = stbi_load_from_memory(b.data, (int)b.len, w, h, &n, 4);
	free(b.data);
	return px;
}

void boxartFree(u8 *px) { stbi_image_free(px); }

bool boxartPictures(const char *romName, u8 *icon, u8 *banner)
{
	if(readCache(romName, icon, banner)) return true;
	// box art of an older version still there: made from it once
	const double t0 = dlogMs();
	int w, h;
	u8 *art = boxartLoadCached(romName, &w, &h);
	if(!art) return false;
	dlog("pictures %.40s: PNG read+decode %.0f ms", romName, dlogMs() - t0);
	const bool ok = makeCache(romName, art, w, h, icon, banner);
	boxartFree(art);
	return ok;
}

int boxartFetchMem(const char *romName, u8 *image)
{
	if(readCache(romName, image + 4, image + 4 + ICON_BYTES))
	{
		memcpy(image, CACHE_MAGIC, 4);
		memcpy(image + CACHE_BYTES - 4, CACHE_END, 4);
		return 1;
	}
	return boxartDownloadMem(romName, image);
}

int boxartDownloadMem(const char *romName, u8 *image)
{
	char name[256], enc[768], url[1024];
	thumbName(name, sizeof(name), romName);
	urlEncode(enc, sizeof(enc), name);
	snprintf(url, sizeof(url), BOXART_URL "%s.png", enc);
	Buf b = {0};
	int r = download(url, &b);
	// some games share another one's picture: the file then only holds that one's name (a link)
	if(r == 1 && b.len > 4 && b.len < sizeof(name) && memcmp(b.data + b.len - 4, ".png", 4) == 0 &&
	   !memchr(b.data, '/', b.len) && !memchr(b.data, 0, b.len))
	{
		memcpy(name, b.data, b.len - 4);
		name[b.len - 4] = 0;
		dlog("box art %.40s: link to %.60s", romName, name);
		urlEncode(enc, sizeof(enc), name);
		snprintf(url, sizeof(url), BOXART_URL "%s.png", enc);
		b.len = 0;
		r = download(url, &b);
	}
	if(r == 1)
	{
		const double t0 = dlogMs();
		int w, h, n;
		u8 *art = stbi_load_from_memory(b.data, (int)b.len, &w, &h, &n, 4);
		if(art)
		{
			makeImage(image, art, w, h);
			stbi_image_free(art);
			dlog("box art %.40s: decoded and made in %.0f ms (%dx%d)", romName, dlogMs() - t0, w, h);
		}
		else r = 0; // not a picture
	}
	free(b.data);
	return r;
}

int boxartFetch(const char *romName, u8 *icon, u8 *banner)
{
	if(boxartPictures(romName, icon, banner)) return 1;
	u8 *image = malloc(CACHE_BYTES);
	if(!image) return -1;
	const int r = boxartFetchMem(romName, image);
	if(r == 1)
	{
		boxartStore(romName, image);
		if(icon) memcpy(icon, image + 4, ICON_BYTES);
		if(banner) memcpy(banner, image + 4 + ICON_BYTES, BANNER_BYTES);
	}
	free(image);
	return r;
}

bool boxartPrepared(const char *romName)
{
	char file[300];
	cachePath(file, sizeof(file), romName);
	struct stat st;
	return stat(file, &st) == 0 && st.st_size == CACHE_BYTES;
}

bool boxartPrepare(const char *romName)
{
	if(boxartPrepared(romName)) return true;
	return boxartPictures(romName, NULL, NULL);
}

bool boxartIcon(const char *romName, u8 *icon)
{
	// only what is on the SD (never made here: callers must not wait for a decode)
	if(readCache(romName, icon, NULL)) return true;
	boxartMakeIcon(icon, NULL, 0, 0);
	return false;
}

static void put(u8 *img, int stride, int x, int y, u8 r, u8 g, u8 b, u8 a)
{
	u8 *p = img + (y * stride + x) * 4;
	p[0] = r; p[1] = g; p[2] = b; p[3] = a;
}

static void rect(u8 *img, int stride, int x0, int y0, int x1, int y1, u8 r, u8 g, u8 b)
{
	for(int y = y0; y <= y1; y++)
		for(int x = x0; x <= x1; x++) put(img, stride, x, y, r, g, b, 255);
}

// the art scaled to cover dw x dh at (dx, dy), centre crop, box filter
static void cover(u8 *img, int stride, int dx, int dy, int dw, int dh, const u8 *art, int w, int h)
{
	const float sx = (float)w / dw, sy = (float)h / dh;
	const float s = sx < sy ? sx : sy;
	const float ox = (w - dw * s) / 2, oy = (h - dh * s) / 2;
	for(int y = 0; y < dh; y++)
		for(int x = 0; x < dw; x++)
		{
			const int ax0 = (int)(ox + x * s), ay0 = (int)(oy + y * s);
			int ax1 = (int)(ox + (x + 1) * s), ay1 = (int)(oy + (y + 1) * s);
			if(ax1 <= ax0) ax1 = ax0 + 1;
			if(ay1 <= ay0) ay1 = ay0 + 1;
			u32 r = 0, g = 0, b = 0, cnt = 0;
			for(int yy = ay0; yy < ay1 && yy < h; yy++)
				for(int xx = ax0; xx < ax1 && xx < w; xx++)
				{
					const u8 *p = art + (yy * w + xx) * 4;
					r += p[0]; g += p[1]; b += p[2]; cnt++;
				}
			if(cnt) put(img, stride, dx + x, dy + y, (u8)(r / cnt), (u8)(g / cnt), (u8)(b / cnt), 255);
		}
}

void boxartMakeIcon(u8 *icon, const u8 *art, int w, int h)
{
	memset(icon, 0, 48 * 48 * 4);
	if(art)
	{
		cover(icon, 48, 0, 0, 48, 48, art, w, h); // the box art alone, as large as possible
		return;
	}
	// no box art: a small cartridge with a play mark
	rect(icon, 48, 6, 3, 41, 45, 38, 33, 92);
	rect(icon, 48, 7, 4, 40, 44, 83, 74, 183);
	rect(icon, 48, 13, 3, 34, 6, 60, 52, 137);
	rect(icon, 48, 10, 11, 37, 41, 238, 237, 254);
	for(int y = 0; y < 16; y++)
		for(int x = 0; x <= (y < 8 ? y : 15 - y) * 2; x++) put(icon, 48, 20 + x, 18 + y, 83, 74, 183, 255);
}

static u8 clamp8(int v) { return (u8)(v < 0 ? 0 : v > 255 ? 255 : v); }

// over: alpha blending onto what is already there (for the soft shadow)
static void blend(u8 *img, int stride, int x, int y, u8 r, u8 g, u8 b, u8 a)
{
	u8 *p = img + (y * stride + x) * 4;
	const int ia = 255 - a, oa = a + p[3] * ia / 255;
	if(!oa) return;
	p[0] = (u8)((r * a + p[0] * p[3] * ia / 255) / oa);
	p[1] = (u8)((g * a + p[1] * p[3] * ia / 255) / oa);
	p[2] = (u8)((b * a + p[2] * p[3] * ia / 255) / oa);
	p[3] = (u8)oa;
}

// the box art's main colour (without the white and black of logos and edges): the cartridge
// takes it, so every game gets its own colour (Emerald green, Ruby red, ...)
static void mainColour(const u8 *art, int w, int h, int *r, int *g, int *b)
{
	long sr = 0, sg = 0, sb = 0, n = 0;
	for(int y = 0; y < h; y += 2)
		for(int x = 0; x < w; x += 2)
		{
			const u8 *p = art + (y * w + x) * 4;
			const int mx = p[0] > p[1] ? (p[0] > p[2] ? p[0] : p[2]) : (p[1] > p[2] ? p[1] : p[2]);
			const int mn = p[0] < p[1] ? (p[0] < p[2] ? p[0] : p[2]) : (p[1] < p[2] ? p[1] : p[2]);
			if(mx < 40 || mn > 215 || mx - mn < 40) continue; // grey, black, white
			sr += p[0]; sg += p[1]; sb += p[2]; n++;
		}
	if(n < 50) { *r = 120; *g = 110; *b = 200; return; }
	*r = (int)(sr / n); *g = (int)(sg / n); *b = (int)(sb / n);
}

void boxartMakeBanner(u8 *banner, const u8 *art, int w, int h)
{
	// 256 x 128, transparent. A cartridge of our own design: rounded plastic body in the game's
	// colour, shaded top to bottom with light and dark edges, a slot at the top, grip ribs at the
	// bottom, the box art as an inset label, and a soft shadow below.
	memset(banner, 0, 256 * 128 * 4);
	int cr, cg, cb;
	if(art) mainColour(art, w, h, &cr, &cg, &cb);
	else { cr = 120; cg = 110; cb = 200; }
	// a little darker and calmer than the picture: plastic, not poster
	const int grey = (cr + cg + cb) / 3;
	cr = (cr * 3 + grey) / 4 * 85 / 100; cg = (cg * 3 + grey) / 4 * 85 / 100; cb = (cb * 3 + grey) / 4 * 85 / 100;

	const int x0 = 76, x1 = 179, y0 = 4, y1 = 119, rad = 6;
	// shadow: straight below, fading downwards and at both ends (no corner sticking out)
	for(int y = y1 + 1; y <= y1 + 6 && y < 128; y++)
		for(int x = x0 + 3; x <= x1 - 3; x++)
		{
			const int d = y - y1, end = x - (x0 + 3) < x1 - 3 - x ? x - (x0 + 3) : x1 - 3 - x;
			int a = (7 - d) * 9;
			if(end < 8) a = a * (end + 1) / 9;
			blend(banner, 256, x, y, 0, 0, 0, (u8)a);
		}
	// body
	for(int y = y0; y <= y1; y++)
		for(int x = x0; x <= x1; x++)
		{
			// rounded corners (top corners round, bottom corners round)
			int dx = 0, dy = 0;
			if(x < x0 + rad) dx = x0 + rad - x; else if(x > x1 - rad) dx = x - (x1 - rad);
			if(y < y0 + rad) dy = y0 + rad - y; else if(y > y1 - rad) dy = y - (y1 - rad);
			if(dx * dx + dy * dy > rad * rad) continue;
			const int t = (y - y0) * 40 / (y1 - y0); // shading: +20 at the top, -20 at the bottom
			int r = cr + 20 - t, g = cg + 20 - t, b = cb + 20 - t;
			if(x <= x0 + 2 || y <= y0 + 2) { r += 35; g += 35; b += 35; }          // light edge
			else if(x >= x1 - 2 || y >= y1 - 2) { r -= 45; g -= 45; b -= 45; }     // dark edge
			put(banner, 256, x, y, clamp8(r), clamp8(g), clamp8(b), 255);
		}
	// slot at the top
	for(int y = y0; y <= y0 + 7; y++)
		for(int x = x0 + 26; x <= x1 - 26; x++)
			put(banner, 256, x, y, clamp8(cr - 55), clamp8(cg - 55), clamp8(cb - 55), 255);
	// grip ribs at the bottom
	for(int k = 0; k < 3; k++)
		for(int x = x0 + 30; x <= x1 - 30; x++)
		{
			put(banner, 256, x, y1 - 12 + k * 3, clamp8(cr - 40), clamp8(cg - 40), clamp8(cb - 40), 255);
			put(banner, 256, x, y1 - 11 + k * 3, clamp8(cr + 30), clamp8(cg + 30), clamp8(cb + 30), 255);
		}
	// label: inset (dark line top/left, light bottom/right), white border, the box art
	const int lx0 = x0 + 9, lx1 = x1 - 9, ly0 = y0 + 13, ly1 = y1 - 18;
	rect(banner, 256, lx0 - 1, ly0 - 1, lx1 + 1, ly1 + 1, clamp8(cr + 40), clamp8(cg + 40), clamp8(cb + 40));
	rect(banner, 256, lx0 - 1, ly0 - 1, lx1, ly0 - 1, clamp8(cr - 60), clamp8(cg - 60), clamp8(cb - 60));
	rect(banner, 256, lx0 - 1, ly0 - 1, lx0 - 1, ly1, clamp8(cr - 60), clamp8(cg - 60), clamp8(cb - 60));
	rect(banner, 256, lx0, ly0, lx1, ly1, 245, 245, 245);
	if(art) cover(banner, 256, lx0 + 2, ly0 + 2, lx1 - lx0 - 3, ly1 - ly0 - 3, art, w, h);
	// a soft gloss over the upper left of the label
	for(int y = ly0; y <= ly1; y++)
		for(int x = lx0; x <= lx1; x++)
		{
			const int k = (x - lx0) + (y - ly0);
			const int span = (lx1 - lx0) * 2 / 3;
			if(k < span) blend(banner, 256, x, y, 255, 255, 255, (u8)(26 * (span - k) / span));
		}
}

// ---------------------------------------------------------------------------------------------
// speed test: the steps of making a game's pictures, in ms (read, decode, make, write)

static double msSince(u64 t) { return (double)(svcGetSystemTick() - t) / 268111.856; }

bool boxartBench(const char *romName, double *ms)
{
	for(int i = 0; i < 4; i++) ms[i] = -1;
	u64 t = svcGetSystemTick();
	u8 *buf = malloc(CACHE_BYTES);
	if(!buf) return false;
	const bool cached = readCache(romName, buf, buf + ICON_BYTES);
	ms[0] = msSince(t);
	if(cached)
	{
		t = svcGetSystemTick();
		boxartWriteWhole("sdmc:/3ds/advance_menu/bench.bin", buf, CACHE_BYTES);
		remove("sdmc:/3ds/advance_menu/bench.bin");
		ms[3] = msSince(t);
	}
	free(buf);
	return cached;
}
