// Advance Menu - box art (libretro-thumbnails, by the No-Intro name = the ROM file name) and the
// cartridge icon made from it.
//
// Copyright (C) 2026 AlienGurke. GPL-3.0-or-later.

#include "boxart.h"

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
	size_t len;
} Buf;

static size_t onData(void *p, size_t size, size_t n, void *user)
{
	Buf *b = user;
	const size_t add = size * n;
	if(b->len + add > MAX_PNG) return 0;
	u8 *d = realloc(b->data, b->len + add);
	if(!d) return 0;
	memcpy(d + b->len, p, add);
	b->data = d;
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

static bool download(const char *url, Buf *b)
{
	static bool socReady = false;
	static u32 *socBuf = NULL;
	if(!socReady)
	{
		socBuf = memalign(0x1000, 0x100000);
		if(!socBuf || R_FAILED(socInit(socBuf, 0x100000))) return false;
		curl_global_init(CURL_GLOBAL_ALL);
		socReady = true;
	}
	CURL *c = curl_easy_init();
	if(!c) return false;
	curl_easy_setopt(c, CURLOPT_URL, url);
	curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, onData);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, b);
	curl_easy_setopt(c, CURLOPT_USERAGENT, "AdvanceMenu/1.0");
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 10L);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, 30L);
	struct stat st;
	if(stat("sdmc:/config/ssl/cacert.pem", &st) == 0) curl_easy_setopt(c, CURLOPT_CAINFO, "sdmc:/config/ssl/cacert.pem");
	else curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L); // only a picture; no certificates on the SD
	const CURLcode res = curl_easy_perform(c);
	long code = 0;
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
	curl_easy_cleanup(c);
	return res == CURLE_OK && code == 200 && b->len > 8;
}

u8 *boxartLoad(const char *romName, int *w, int *h, bool *fromNet)
{
	char name[256], file[300];
	thumbName(name, sizeof(name), romName);
	snprintf(file, sizeof(file), BOXART_DIR "/%s.png", name);
	*fromNet = false;

	Buf b = {0};
	if(!readFile(file, &b))
	{
		free(b.data);
		b = (Buf){0};
		char enc[768], url[1024];
		urlEncode(enc, sizeof(enc), name);
		snprintf(url, sizeof(url), BOXART_URL "%s.png", enc);
		if(!download(url, &b)) { free(b.data); return NULL; }
		*fromNet = true;
		mkdir("sdmc:/3ds", 0777);
		mkdir("sdmc:/3ds/advance_menu", 0777);
		mkdir(BOXART_DIR, 0777);
		FILE *f = fopen(file, "wb");
		if(f) { fwrite(b.data, 1, b.len, f); fclose(f); }
	}
	int n;
	u8 *px = stbi_load_from_memory(b.data, (int)b.len, w, h, &n, 4);
	free(b.data);
	return px;
}

void boxartFree(u8 *px) { stbi_image_free(px); }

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

void boxartMakeBanner(u8 *banner, const u8 *art, int w, int h)
{
	// 256 x 128, transparent; a large cartridge (own design) with the box art as its label
	memset(banner, 0, 256 * 128 * 4);
	const int x0 = 70, x1 = 185, y0 = 2, y1 = 125;
	rect(banner, 256, x0, y0, x1, y1, 38, 33, 92);                  // outline
	rect(banner, 256, x0 + 2, y0 + 2, x1 - 2, y1 - 2, 83, 74, 183); // body
	for(int k = 0; k < 4; k++)                                       // rounded corners
		for(int j = 0; j < 4 - k; j++)
		{
			put(banner, 256, x0 + j, y0 + k, 0, 0, 0, 0); put(banner, 256, x1 - j, y0 + k, 0, 0, 0, 0);
			put(banner, 256, x0 + j, y1 - k, 0, 0, 0, 0); put(banner, 256, x1 - j, y1 - k, 0, 0, 0, 0);
		}
	rect(banner, 256, x0 + 22, y0, x1 - 22, y0 + 8, 60, 52, 137);   // notch
	rect(banner, 256, x0 + 8, y0 + 16, x1 - 8, y1 - 10, 238, 237, 254);
	if(art) cover(banner, 256, x0 + 11, y0 + 19, (x1 - 11) - (x0 + 11) + 1, (y1 - 13) - (y0 + 19) + 1, art, w, h);
}
