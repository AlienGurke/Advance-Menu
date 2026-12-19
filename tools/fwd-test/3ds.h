// host stand-in for libctru (forwarder test only)
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64; typedef int16_t s16; typedef int32_t s32; typedef int32_t Result; typedef u32 Handle;
#define R_FAILED(r) ((r) < 0)
#define R_SUCCEEDED(r) ((r) >= 0)
#define MEDIATYPE_SD 1
#define FS_WRITE_FLUSH 1
static inline Result AM_GetTitleCount(int m, u32 *c) { (void)m; *c = 0; return 0; }
static inline Result AM_GetTitleList(u32 *r, int m, u32 c, u64 *i) { (void)m; (void)c; (void)i; *r = 0; return 0; }
static inline Result AM_DeleteTitle(int m, u64 t) { (void)m; (void)t; return 0; }
typedef struct { u64 titleID; u64 size; u16 version; u8 unk[6]; } AM_TitleEntry;
static inline Result AM_GetTitleInfo(int m, u32 n, u64 *t, AM_TitleEntry *e) { (void)m; (void)n; (void)t; e->version = 0; return 0; }
static inline Result AM_StartCiaInstall(int m, Handle *h) { (void)m; *h = 1; return 0; }
static inline Result FSFILE_Write(Handle h, u32 *w, u64 o, const void *b, u32 s, u32 f)
{ (void)h; (void)o; (void)f; FILE *x = fopen("out.cia", "wb"); fwrite(b, 1, s, x); fclose(x); *w = s; return 0; }
static inline Result AM_CancelCIAInstall(Handle h) { (void)h; return 0; }
static inline Result AM_FinishCiaInstall(Handle h) { (void)h; return 0; }
