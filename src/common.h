// GoWC mod loader: code shared by the loader exe and the hook DLL.
// PSARC TOC reading, MD5 member names and DLL injection.
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;

#include "port.h"

static u32 rd32(const u8* p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
static u64 rd40(const u8* p) { return (u64)p[0] << 32 | rd32(p + 1); }
static void wr32(u8* p, u32 v) { p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v; }
static void wr40(u8* p, u64 v) { p[0] = (u8)(v >> 32); wr32(p + 1, (u32)v); }

static void md5(const void* data, u32 n, u8 out[16]) {
    BCryptHash(BCRYPT_MD5_ALG_HANDLE, NULL, 0, (PUCHAR)data, n, out, 16);
}

// positional read; FALSE on an I/O error, *got short at the end of the file
static BOOL pread_at(HANDLE h, u64 off, void* buf, DWORD n, DWORD* got) {
    OVERLAPPED ov = {0};
    ov.Offset = (DWORD)off;
    ov.OffsetHigh = (DWORD)(off >> 32);
    *got = 0;
    if (ReadFile(h, buf, n, got, &ov)) return TRUE;
    return GetLastError() == ERROR_HANDLE_EOF;
}

// PSARC header and TOC (big-endian): header 0x20 {'PSAR', u16 major, u16 minor, compression, TOC length,
// entry size, entry count, block size, flags}, entries {md5[16], u32 first block, u40 size, u40 offset},
// then one compressed size per block (u16 for 64 KB blocks, 0 = a full block).
typedef struct {
    u8 hdr[32];
    u8* toc;              // toc_len - 32 bytes: the entries, then the block table
    u32 toc_len, esz, count, bs, width, nblocks;
} Toc;

static BOOL toc_read(HANDLE h, Toc* t) {
    DWORD got;
    memset(t, 0, sizeof *t);
    if (!pread_at(h, 0, t->hdr, 32, &got) || got != 32 || memcmp(t->hdr, "PSAR", 4)) return FALSE;
    t->toc_len = rd32(t->hdr + 12);
    t->esz = rd32(t->hdr + 16);
    t->count = rd32(t->hdr + 20);
    t->bs = rd32(t->hdr + 24);
    if (t->toc_len < 32 || t->esz < 30 || !t->bs || (u64)t->esz * t->count > t->toc_len - 32) return FALSE;
    t->width = t->bs <= 0x10000 ? 2 : t->bs <= 0x1000000 ? 3 : 4;
    t->nblocks = (t->toc_len - 32 - t->esz * t->count) / t->width;
    t->toc = (u8*)malloc(t->toc_len - 32);
    if (!t->toc) return FALSE;
    if (!pread_at(h, 32, t->toc, t->toc_len - 32, &got) || got != t->toc_len - 32) {
        free(t->toc);
        t->toc = NULL;
        return FALSE;
    }
    return TRUE;
}

// entry index of a member name ("/wad/r_perm.wad_ps3"), or 0 if the archive has no such member
// (entry 0 is the manifest)
static u32 toc_find(const Toc* t, const char* name) {
    u8 h[16];
    md5(name, (u32)strlen(name), h);
    for (u32 i = 1; i < t->count; i++) {
        if (!memcmp(t->toc + (u64)i * t->esz, h, 16)) return i;
    }
    return 0;
}

static u64 toc_size(const Toc* t, u32 i) { return rd40(t->toc + (u64)i * t->esz + 20); }

// Loads dll into a process created suspended, before its own code runs: an APC on the main thread
// calls LoadLibraryW while the process starts (kernel32 is at the same address in every process).
static BOOL inject_dll(HANDLE proc, HANDLE thread, const wchar_t* dll) {
    SIZE_T n = (wcslen(dll) + 1) * sizeof(wchar_t);
    void* mem = VirtualAllocEx(proc, NULL, n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!mem || !WriteProcessMemory(proc, mem, dll, n, NULL)) return FALSE;
    PAPCFUNC load = (PAPCFUNC)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW");
    return load && QueueUserAPC(load, thread, (ULONG_PTR)mem);
}
