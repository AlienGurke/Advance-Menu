#pragma once
// Advance Menu - drawing with citro2d: pictures from RGBA pixels, text in the system font.
//
// Copyright (C) 2026 AlienGurke. GPL-3.0-or-later.

#include <3ds.h>
#include <citro2d.h>
#include <stdbool.h>

#define SCREEN_TOP_W 400
#define SCREEN_BOT_W 320
#define SCREEN_H     240

typedef struct
{
	C3D_Tex tex;
	Tex3DS_SubTexture sub;
	C2D_Image img;
	bool ok;
} UiPic;

bool uiInit(void);
void uiExit(void);

void uiBeginTop(u32 clear);
void uiBeginBottom(u32 clear);
void uiFrameBegin(void);
void uiFrameEnd(void);

// w x h RGBA pixels (w, h <= 512) into a picture; false: no memory
bool uiPicLoad(UiPic *p, const u8 *rgba, int w, int h);
void uiPicFree(UiPic *p);
// the GPU layout of a picture (any thread): w x h RGBA into tiles of the next power of two;
// out: uiTexBytes(w, h) bytes
unsigned uiTexBytes(int w, int h);
void uiSwizzle(u8 *out, const u8 *rgba, int w, int h);
// a picture from uiSwizzle data (main thread)
bool uiPicLoadTiled(UiPic *p, const u8 *tiled, int w, int h);
void uiPicDraw(const UiPic *p, float x, float y, float scale);

void uiRect(float x, float y, float w, float h, u32 colour);
void uiGradient(float x, float y, float w, float h, u32 top, u32 bottom);
// a rectangle with rounded corners (radius r); opaque colours only - its parts overlap
void uiRound(float x, float y, float w, float h, float r, u32 colour);

enum { UI_LEFT = 0, UI_CENTRE = 1, UI_RIGHT = 2 };
// text in the system font; maxW > 0: cut with "…" to fit. Returns its width
float uiText(const char *s, float x, float y, float scale, u32 colour, int align, float maxW);
float uiTextWidth(const char *s, float scale);
