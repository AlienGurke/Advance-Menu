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

static LightLock g_netLock;
static void *g_curl = NULL; // one connection for all downloads: the TLS handshake and the
                            // certificates only once (on the 3DS that takes seconds)
static bool socReady = false;
static u32 *socBuf = NULL;

void boxartShutdown(void)
{
	// an open soc:U session left behind can hang the HOME menu / Homebrew Launcher on exit
	if(!socReady) return;
	if(g_curl) curl_easy_cleanup(g_curl);
	g_curl = NULL;
	curl_global_cleanup();
	socExit();
	free(socBuf);
	socBuf = NULL;
	socReady = false;
}
static volatile bool g_abort = false;
static bool g_lockReady = false;

static LightLock g_fileLock; // making pictures: one thread at a time (the same .part files)

void boxartInit(void)
{
	if(!g_lockReady) { LightLock_Init(&g_netLock); LightLock_Init(&g_fileLock); g_lockReady = true; }
}

void boxartAbort(void) { g_abort = true; }

static int onProgress(void *p, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d)
{
	(void)p; (void)a; (void)b; (void)c; (void)d;
	return g_abort ? 1 : 0;
}

// -1: no connection or aborted, 0: not there (HTTP 404), 1: ok
static int downloadLocked(const char *url, Buf *b)
{
	if(!socReady)
	{
		socBuf = memalign(0x1000, 0x100000);
		if(!socBuf || R_FAILED(socInit(socBuf, 0x100000))) { free(socBuf); socBuf = NULL; return -1; }
		curl_global_init(CURL_GLOBAL_ALL);
		socReady = true;
	}
	if(!g_curl)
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
		g_curl = n;
	}
	CURL *c = g_curl;
	curl_easy_setopt(c, CURLOPT_URL, url);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, b);
	const double t0 = dlogMs();
	const CURLcode res = curl_easy_perform(c);
	long code = 0;
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
	if(res != CURLE_OK) { curl_easy_cleanup(c); g_curl = NULL; } // a broken connection: new next time
	dlog("download: curl %d, HTTP %ld, %u bytes, %.0f ms", (int)res, code, (unsigned)b->len, dlogMs() - t0);
	if(res == CURLE_OK && code == 200 && b->len > 8) return 1;
	return res == CURLE_OK && code == 404 ? 0 : -1;
}

static int download(const char *url, Buf *b)
{
	if(g_abort) return -1;
	boxartInit();
	LightLock_Lock(&g_netLock);
	const int r = downloadLocked(url, b);
	LightLock_Unlock(&g_netLock);
	return r;
}

static void cachePath(char *file, size_t size, const char *romName)
{
	char name[256];
	thumbName(name, sizeof(name), romName);
	snprintf(file, size, BOXART_DIR "/%s.png", name);
}

bool boxartCached(const char *romName)
{
	char file[300];
	cachePath(file, sizeof(file), romName);
	struct stat st;
	return stat(file, &st) == 0;
}

int boxartFetch(const char *romName)
{
	char name[256], file[300], enc[768], url[1024];
	cachePath(file, sizeof(file), romName);
	struct stat st;
	if(stat(file, &st) == 0) return 1;
	thumbName(name, sizeof(name), romName);
	urlEncode(enc, sizeof(enc), name);
	snprintf(url, sizeof(url), BOXART_URL "%s.png", enc);
	Buf b = {0};
	const int r = download(url, &b);
	if(r == 1)
	{
		mkdir("sdmc:/3ds", 0777);
		mkdir("sdmc:/3ds/advance_menu", 0777);
		mkdir(BOXART_DIR, 0777);
		// written under another name first: a half-written file is never taken for a picture
		char tmp[310];
		snprintf(tmp, sizeof(tmp), "%s.part", file);
		FILE *f = fopen(tmp, "wb");
		bool ok = f && fwrite(b.data, 1, b.len, f) == b.len;
		if(f) ok = fclose(f) == 0 && ok;
		if(ok) ok = rename(tmp, file) == 0;
		if(!ok) remove(tmp);
	}
	free(b.data);
	return r;
}

u8 *boxartLoadCached(const char *romName, int *w, int *h)
{
	char file[300];
	cachePath(file, sizeof(file), romName);
	Buf b = {0};
	if(!readFile(file, &b)) { free(b.data); return NULL; }
	int n;
	u8 *px = stbi_load_from_memory(b.data, (int)b.len, w, h, &n, 4);
	free(b.data);
	return px;
}

u8 *boxartLoad(const char *romName, int *w, int *h, bool *fromNet)
{
	*fromNet = false;
	u8 *px = boxartLoadCached(romName, w, h);
	if(px) return px;
	if(boxartFetch(romName) != 1) return NULL;
	*fromNet = true;
	return boxartLoadCached(romName, w, h);
}

void boxartFree(u8 *px) { stbi_image_free(px); }

#define ICON_DIR "sdmc:/3ds/advance_menu/icons"

#define BANNER_DIR "sdmc:/3ds/advance_menu/banners"
#define BANNER_MAGIC "AMB2" // the banner design: a new design makes them again

static bool readExact(const char *file, u8 *buf, size_t n, const char *magic)
{
	FILE *f = fopen(file, "rb");
	if(!f) return false;
	char head[4] = {0};
	bool ok = !magic || (fread(head, 1, 4, f) == 4 && memcmp(head, magic, 4) == 0);
	ok = ok && fread(buf, 1, n, f) == n;
	fclose(f);
	return ok;
}

static void writeExact(const char *file, const u8 *buf, size_t n, const char *magic)
{
	char tmp[360];
	u32 id = 0;
	svcGetThreadId(&id, CUR_THREAD_HANDLE);
	snprintf(tmp, sizeof(tmp), "%s.%lu.part", file, (unsigned long)id); // own name per thread
	FILE *f = fopen(tmp, "wb");
	if(!f) return;
	bool ok = (!magic || fwrite(magic, 1, 4, f) == 4) && fwrite(buf, 1, n, f) == n;
	ok = fclose(f) == 0 && ok;
	if(ok) { remove(file); ok = rename(tmp, file) == 0; }
	if(!ok) remove(tmp);
}

static bool picturesLocked(const char *romName, u8 *icon, u8 *banner);

bool boxartPictures(const char *romName, u8 *icon, u8 *banner)
{
	return picturesLocked(romName, icon, banner);
}

static void pictureFiles(const char *romName, char *iconFile, char *bannerFile, size_t size)
{
	char name[256];
	thumbName(name, sizeof(name), romName);
	snprintf(iconFile, size, ICON_DIR "/%s.rgba", name);
	snprintf(bannerFile, size, BANNER_DIR "/%s.rgba", name);
}

bool boxartPrepared(const char *romName)
{
	char iconFile[320], bannerFile[320];
	pictureFiles(romName, iconFile, bannerFile, sizeof(iconFile));
	struct stat st;
	if(stat(iconFile, &st) != 0 || stat(bannerFile, &st) != 0) return false;
	FILE *f = fopen(bannerFile, "rb");
	char head[4] = {0};
	const bool ok = f && fread(head, 1, 4, f) == 4 && memcmp(head, BANNER_MAGIC, 4) == 0;
	if(f) fclose(f);
	return ok;
}

bool boxartPrepare(const char *romName)
{
	if(boxartPrepared(romName)) return true;
	u8 *icon = malloc(48 * 48 * 4), *banner = malloc(256 * 128 * 4);
	const bool ok = icon && banner && picturesLocked(romName, icon, banner);
	free(icon);
	free(banner);
	return ok;
}

static bool picturesLocked(const char *romName, u8 *icon, u8 *banner)
{
	char name[256], iconFile[320], bannerFile[320];
	thumbName(name, sizeof(name), romName);
	snprintf(iconFile, sizeof(iconFile), ICON_DIR "/%s.rgba", name);
	snprintf(bannerFile, sizeof(bannerFile), BANNER_DIR "/%s.rgba", name);
	const bool iconOk = !icon || readExact(iconFile, icon, 48 * 48 * 4, NULL);
	const bool bannerOk = !banner || readExact(bannerFile, banner, 256 * 128 * 4, BANNER_MAGIC);
	if(iconOk && bannerOk) return true;

	// made once from the box art (decoding it takes long), then kept small on the SD
	const double t0 = dlogMs();
	int w, h;
	u8 *art = boxartLoadCached(romName, &w, &h);
	const double t1 = dlogMs();
	if(!art) { dlog("pictures %.40s: no box art (%.0f ms)", romName, t1 - t0); return false; }
	u8 *ic = malloc(48 * 48 * 4), *bn = malloc(256 * 128 * 4);
	if(ic && bn)
	{
		boxartMakeIcon(ic, art, w, h);
		boxartMakeBanner(bn, art, w, h);
		const double t2 = dlogMs();
		mkdir(ICON_DIR, 0777);
		mkdir(BANNER_DIR, 0777);
		writeExact(iconFile, ic, 48 * 48 * 4, NULL);
		writeExact(bannerFile, bn, 256 * 128 * 4, BANNER_MAGIC);
		dlog("pictures %.40s: read+decode %.0f, make %.0f, write %.0f ms (%dx%d)", romName, t1 - t0, t2 - t1, dlogMs() - t2, w, h);
		if(icon) memcpy(icon, ic, 48 * 48 * 4);
		if(banner) memcpy(banner, bn, 256 * 128 * 4);
	}
	boxartFree(art);
	const bool ok = ic && bn;
	free(ic);
	free(bn);
	return ok;
}

bool boxartIcon(const char *romName, u8 *icon)
{
	if(boxartPictures(romName, icon, NULL)) return true;
	boxartMakeIcon(icon, NULL, 0, 0);
	return false;
}

// ---------------------------------------------------------------------------------------------
// pictures made from the box art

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
	char file[300];
	cachePath(file, sizeof(file), romName);
	for(int i = 0; i < 4; i++) ms[i] = -1;
	u64 t = svcGetSystemTick();
	Buf b = {0};
	if(!readFile(file, &b)) { free(b.data); return false; }
	ms[0] = msSince(t);
	t = svcGetSystemTick();
	int w, h, n;
	u8 *art = stbi_load_from_memory(b.data, (int)b.len, &w, &h, &n, 4);
	free(b.data);
	ms[1] = msSince(t);
	if(!art) return false;
	u8 *icon = malloc(48 * 48 * 4), *banner = malloc(256 * 128 * 4);
	if(!icon || !banner) { free(icon); free(banner); stbi_image_free(art); return false; }
	t = svcGetSystemTick();
	boxartMakeIcon(icon, art, w, h);
	boxartMakeBanner(banner, art, w, h);
	ms[2] = msSince(t);
	stbi_image_free(art);
	t = svcGetSystemTick();
	writeExact("sdmc:/3ds/advance_menu/bench.rgba", banner, 256 * 128 * 4, NULL);
	remove("sdmc:/3ds/advance_menu/bench.rgba");
	ms[3] = msSince(t);
	free(icon);
	free(banner);
	return true;
}
