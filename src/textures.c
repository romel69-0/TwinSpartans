// Remade textures: the port's decode_texture (PS3 texture -> D3D12) is asked for every texture the game draws. When
// textures\<key>.dds exists, its picture is handed over instead. Key: hash of the texture's stored top level (textures/extract.py).
// The files are DXT5 with all mips; their size may only depend on the original's size, as the port reuses a texture's
// memory for the next one of the same size and format.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long long u64;

void mlog(const char* fmt, ...);                        // modhook.c
u8* near_page(u8* exe);                                 // combat.c
void call_to(u8* site, u8* stub, void* fn);             // combat.c

#include "port.h"
// gow1.exe, gow2.exe: the decode_texture call in D3D12Backend::draw, decode_texture, operator new (gow2's by symbol, same code)
static const u32 AT_DECODES[2] = {0x425025, 0x4a1635}, F_DECODES[2] = {0x46ebb0, 0x4eb210}, F_NEWS[2] = {0x354410, 0x3d0550};
static u32 AT_DECODE, F_DECODE, F_NEW;

typedef struct { u32 addr, format; u8 linear, unnorm, cube, pad; u32 dim, w, h, d, pitch, mips; } TexDesc;
typedef struct { u8 *begin, *end, *cap; } Vec;          // libstdc++ std::vector
typedef struct { u32 fmt, map, w, h, d, mips, layers, pad; Vec sub, row_pitch, rows; } DecodedTex;
typedef char check_size[sizeof(TexDesc) == 36 && sizeof(DecodedTex) == 104 ? 1 : -1];

static u8* g_exe;
static wchar_t g_tex[1024];
static u64* g_keys;
static int g_n;
static int g_used;
static ULONGLONG g_said;

static int cmp(const void* a, const void* b) {
    u64 x = *(const u64*)a, y = *(const u64*)b;
    return x < y ? -1 : x > y;
}

static u64 key_of(const u8* p, size_t bytes) {
    const u64 P = 0x100000001b3ull;
    u64 h = 0xcbf29ce484222325ull, L[4] = {h, h ^ 1, h ^ 2, h ^ 3};
    const u64* v = (const u64*)p;
    for (size_t i = 0; i < bytes / 32; i++, v += 4)
        for (int k = 0; k < 4; k++) { L[k] = (L[k] ^ v[k]) * P; L[k] ^= L[k] >> 29; }
    for (int k = 0; k < 4; k++) { h = (h ^ L[k]) * P; h ^= h >> 32; }
    return h;
}

static u8* vec(Vec* v, size_t bytes) {                  // the exe's own allocator: the exe frees it
    v->begin = ((u8* (*)(size_t))(g_exe + F_NEW))(bytes);
    v->end = v->cap = v->begin + bytes;
    return v->begin;
}

static u32 size_for(u32 a, u32 biggest) { return biggest >= 512 ? a * 2 : a * 4; }

static int load(u64 key, const TexDesc* t, DecodedTex* out) {
    wchar_t path[1100];
    _snwprintf_s(path, 1100, _TRUNCATE, L"%s\\%016llx.dds", g_tex, key);
    FILE* f = _wfopen(path, L"rb");
    if (!f) return 0;
    u32 hd[32], big = t->w > t->h ? t->w : t->h, w = size_for(t->w, big), h = size_for(t->h, big), n = 1, total = 0;
    while ((big = (w > h ? w : h)) >> n) n++;
    for (u32 i = 0; i < n; i++) total += ((max(w >> i, 1) + 3) / 4) * ((max(h >> i, 1) + 3) / 4) * 16;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    rewind(f);
    if (size != (long)(128 + total) || fread(hd, 1, 128, f) != 128 || hd[0] != 0x20534444 || hd[21] != 0x35545844 || hd[3] != h || hd[4] != w) {
        mlog("textures: %016llx.dds is not a %ux%u DXT5 file with all mips\n", key, w, h);
        fclose(f);
        return 0;
    }
    out->fmt = 77;                                      // DXGI_FORMAT_BC3_UNORM
    out->map = 0x1688;
    out->w = w; out->h = h; out->d = 1; out->mips = n; out->layers = 1;
    Vec* sub = (Vec*)vec(&out->sub, n * sizeof(Vec));
    u32* pitch = (u32*)vec(&out->row_pitch, n * 4);
    u32* rows = (u32*)vec(&out->rows, n * 4);
    for (u32 i = 0; i < n; i++) {
        pitch[i] = (max(w >> i, 1) + 3) / 4 * 16;
        rows[i] = (max(h >> i, 1) + 3) / 4;
        fread(vec(&sub[i], (size_t)pitch[i] * rows[i]), 1, (size_t)pitch[i] * rows[i], f);
    }
    fclose(f);
    return 1;
}

static u8 decode(const TexDesc* t, DecodedTex* out) {
    if ((t->format == 0x85 || t->format == 0x9e) && !t->linear && !t->cube && t->dim == 2 && t->w * t->h >= 8) {
        u64 key = key_of((u8*)(size_t)t->addr, (size_t)t->w * t->h * 4);
        if (bsearch(&key, g_keys, g_n, 8, cmp) && load(key, t, out)) {
            ULONGLONG now = GetTickCount64();
            if (!g_used++ || now - g_said >= 5000) { g_said = now; mlog("textures: %d textures replaced so far\n", g_used); }
            return 1;
        }
    }
    return ((u8 (*)(const TexDesc*, DecodedTex*))(g_exe + F_DECODE))(t, out);
}

void textures_start(const wchar_t* dir, int two) {
    u8* b = (u8*)GetModuleHandleW(NULL);
    if (!port_version()) { mlog("textures: not made for this version of the port, left alone\n"); return; }
    AT_DECODE = port_at(AT_DECODES[two]); F_DECODE = port_at(F_DECODES[two]); F_NEW = port_at(F_NEWS[two]);
    if (b[AT_DECODE] != 0xe8 || *(int*)(b + AT_DECODE + 1) != (int)(F_DECODE - (AT_DECODE + 5))) {
        mlog("textures: unexpected code, left alone\n");
        return;
    }
    wchar_t find[1100];
    _snwprintf_s(g_tex, 1024, _TRUNCATE, L"%s\\textures", dir);
    _snwprintf_s(find, 1100, _TRUNCATE, L"%s\\*.dds", g_tex);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(find, &fd);
    if (h == INVALID_HANDLE_VALUE) { mlog("textures: no files in the textures folder\n"); return; }
    int cap = 4096;
    g_keys = malloc(cap * sizeof(u64));
    do {
        if (g_n == cap) g_keys = realloc(g_keys, (cap *= 2) * sizeof(u64));
        g_keys[g_n++] = _wcstoui64(fd.cFileName, NULL, 16);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    qsort(g_keys, g_n, 8, cmp);
    u8* stub = near_page(b);
    if (!stub) { mlog("textures: no memory near the exe\n"); return; }
    g_exe = b;
    call_to(b + AT_DECODE, stub, decode);
    mlog("textures: %d remade textures in %ls\n", g_n, g_tex);
}
