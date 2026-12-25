// The game's data as the port keeps it: big-endian numbers and 32-bit addresses. Plus names and hooks for gow1.exe.
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
#include <tlhelp32.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <unordered_map>
#include <vector>
#include "../../engine/reloc.h"
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;

inline u16 r16(const void* p) { u16 v; memcpy(&v, p, 2); return _byteswap_ushort(v); }
inline u32 r32(const void* p) { u32 v; memcpy(&v, p, 4); return _byteswap_ulong(v); }
inline u64 r64(const void* p) { u64 v; memcpy(&v, p, 8); return _byteswap_uint64(v); }
inline float rf(const void* p) { u32 v = r32(p); float f; memcpy(&f, &v, 4); return f; }
inline void w16(void* p, u16 v) { v = _byteswap_ushort(v); memcpy(p, &v, 2); }
inline void w32(void* p, u32 v) { v = _byteswap_ulong(v); memcpy(p, &v, 4); }
inline void w64(void* p, u64 v) { v = _byteswap_uint64(v); memcpy(p, &v, 8); }
inline void wf(void* p, float f) { u32 v; memcpy(&v, &f, 4); w32(p, v); }
inline u8* rp(const void* p) { return (u8*)(u64)r32(p); }          // a 32-bit address in the data
inline u32 a32(const void* p) { return (u32)(u64)p; }

void clog(const char* fmt, ...);
extern u8* g_base;
void* sym(const char* mangled);                 // by name; NULL (and noted in the log) when this gow1.exe has none
void* hook(const char* mangled, void* mine);    // `mine` runs in its place; gives the original
bool names_load();
bool names_ok();                                // none was missing
