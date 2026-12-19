// Advance Menu - drawing with citro2d: pictures from RGBA pixels, text in the system font.
//
// Copyright (C) 2026 AlienGurke. GPL-3.0-or-later.

#include "ui.h"

#include <stdio.h>
#include <string.h>

static C3D_RenderTarget *g_top, *g_bot;
static C2D_TextBuf g_buf;

bool uiInit(void)
{
	if(!C3D_Init(C3D_DEFAULT_CMDBUF_SIZE)) return false;
	if(!C2D_Init(C2D_DEFAULT_MAX_OBJECTS * 2)) { C3D_Fini(); return false; }
	C2D_Prepare();
	g_top = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
	g_bot = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
	g_buf = C2D_TextBufNew(16384);
	return g_top && g_bot && g_buf;
}

void uiExit(void)
{
	if(g_buf) C2D_TextBufDelete(g_buf);
	g_buf = NULL;
	C2D_Fini();
	C3D_Fini();
}

void uiFrameBegin(void)
{
	C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
	C2D_TextBufClear(g_buf);
}

void uiFrameEnd(void) { C3D_FrameEnd(0); }

void uiBeginTop(u32 clear)
{
	C2D_TargetClear(g_top, clear);
	C2D_SceneBegin(g_top);
}

void uiBeginBottom(u32 clear)
{
	C2D_TargetClear(g_bot, clear);
	C2D_SceneBegin(g_bot);
}

static u32 pow2(int v)
{
	u32 p = 8;
	while(p < (u32)v) p <<= 1;
	return p;
}

unsigned uiTexBytes(int w, int h) { return pow2(w) * pow2(h) * 4; }

void uiSwizzle(u8 *d, const u8 *rgba, int w, int h)
{
	const u32 tw = pow2(w), th = pow2(h);
	memset(d, 0, tw * th * 4);
	for(int y = 0; y < h; y++)
		for(int x = 0; x < w; x++)
		{
			const u32 o = ((((y >> 3) * (tw >> 3) + (x >> 3)) << 6) +
			               ((x & 1) | ((y & 1) << 1) | ((x & 2) << 1) | ((y & 2) << 2) | ((x & 4) << 2) | ((y & 4) << 3))) * 4;
			const u8 *s = rgba + (y * w + x) * 4;
			d[o] = s[3]; d[o + 1] = s[2]; d[o + 2] = s[1]; d[o + 3] = s[0]; // ABGR
		}
}

static bool picInit(UiPic *p, int w, int h)
{
	uiPicFree(p);
	if(w <= 0 || h <= 0 || w > 512 || h > 512) return false;
	return C3D_TexInit(&p->tex, (u16)pow2(w), (u16)pow2(h), GPU_RGBA8);
}

static void picDone(UiPic *p, int w, int h)
{
	const u32 tw = pow2(w), th = pow2(h);
	C3D_TexFlush(&p->tex);
	C3D_TexSetFilter(&p->tex, GPU_LINEAR, GPU_LINEAR);
	C3D_TexSetWrap(&p->tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
	p->sub = (Tex3DS_SubTexture){ (u16)w, (u16)h, 0.0f, 1.0f, (float)w / tw, 1.0f - (float)h / th };
	p->img = (C2D_Image){ &p->tex, &p->sub };
	p->ok = true;
}

bool uiPicLoad(UiPic *p, const u8 *rgba, int w, int h)
{
	if(!picInit(p, w, h)) return false;
	uiSwizzle((u8 *)p->tex.data, rgba, w, h);
	picDone(p, w, h);
	return true;
}

bool uiPicLoadTiled(UiPic *p, const u8 *tiled, int w, int h)
{
	if(!picInit(p, w, h)) return false;
	memcpy(p->tex.data, tiled, uiTexBytes(w, h));
	picDone(p, w, h);
	return true;
}

void uiPicFree(UiPic *p)
{
	if(p->ok) C3D_TexDelete(&p->tex);
	p->ok = false;
}

void uiPicDraw(const UiPic *p, float x, float y, float scale)
{
	if(p->ok) C2D_DrawImageAt(p->img, x, y, 0.5f, NULL, scale, scale);
}

void uiRect(float x, float y, float w, float h, u32 colour)
{
	C2D_DrawRectSolid(x, y, 0.5f, w, h, colour);
}

void uiGradient(float x, float y, float w, float h, u32 top, u32 bottom)
{
	C2D_DrawRectangle(x, y, 0.5f, w, h, top, top, bottom, bottom);
}

void uiRound(float x, float y, float w, float h, float r, u32 colour)
{
	if(r * 2 > w) r = w / 2;
	if(r * 2 > h) r = h / 2;
	C2D_DrawRectSolid(x + r, y, 0.5f, w - 2 * r, h, colour);
	C2D_DrawRectSolid(x, y + r, 0.5f, r, h - 2 * r, colour);
	C2D_DrawRectSolid(x + w - r, y + r, 0.5f, r, h - 2 * r, colour);
	C2D_DrawCircleSolid(x + r, y + r, 0.5f, r, colour);
	C2D_DrawCircleSolid(x + w - r, y + r, 0.5f, r, colour);
	C2D_DrawCircleSolid(x + r, y + h - r, 0.5f, r, colour);
	C2D_DrawCircleSolid(x + w - r, y + h - r, 0.5f, r, colour);
}

static bool parse(C2D_Text *t, const char *s)
{
	C2D_TextParse(t, g_buf, s);
	return true;
}

float uiTextWidth(const char *s, float scale)
{
	C2D_Text t;
	if(!*s || !parse(&t, s)) return 0;
	float w = 0, h = 0;
	C2D_TextGetDimensions(&t, scale, scale, &w, &h);
	return w;
}

float uiText(const char *s, float x, float y, float scale, u32 colour, int align, float maxW)
{
	if(!s || !*s) return 0;
	char cut[256];
	snprintf(cut, sizeof(cut), "%s", s);
	if(maxW > 0 && uiTextWidth(cut, scale) > maxW)
	{
		size_t n = strlen(cut);
		while(n > 0)
		{
			// back one UTF-8 character
			do n--; while(n > 0 && ((u8)cut[n] & 0xC0) == 0x80);
			while(n > 0 && cut[n - 1] == ' ') n--;
			memcpy(cut + n, "\xE2\x80\xA6", 4); // …
			if(uiTextWidth(cut, scale) <= maxW) break;
		}
	}
	C2D_Text t;
	if(!parse(&t, cut)) return 0;
	C2D_TextOptimize(&t);
	float w = 0, h = 0;
	C2D_TextGetDimensions(&t, scale, scale, &w, &h);
	const float dx = align == UI_CENTRE ? x - w / 2 : align == UI_RIGHT ? x - w : x;
	C2D_DrawText(&t, C2D_WithColor, dx, y, 0.5f, scale, scale, colour);
	return w;
}
