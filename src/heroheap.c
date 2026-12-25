// Hero memory for bigger hero models (GoW1).
//
// The port gives Kratos's WAD (WAD_R_Hero, r_hero<costume>.wad_ps3) a fixed 0x1f5000-byte heap, whatever
// its header asks for: level_heap_create's "WAD_R_Hero" case (mov ebp, 0x1f5000) and the Hero heap it is
// carved from (HERO_HEAP_SIZE override, a big-endian 0x001f5000 in .data; level_named_heap adds 0x300).
// A replacement r_hero0 that needs more crashes on load (a texture's allocation fails, gow1.exe+0x54265
// in v0.1.10). When an active mod replaces r_hero0, both are raised to what its header asks for plus the
// stock slack and a margin. Found by byte patterns, so not tied to one exe build.
#include "common.h"

void mlog(const char* fmt, ...);

#define STOCK_HERO   0x1f5000u
#define STOCK_SLACK  0x8800u     // stock 0x1f5000 - the stock r_hero0 header's 0x1ec800
#define MARGIN       0x100000u   // shortcut: a flat 1 MB for what the port allocates beyond the header; measure if a hero still runs out

u8* find_in(HMODULE m, const char* sec, const u8* pat, size_t n, int* count) {
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)((u8*)m + ((IMAGE_DOS_HEADER*)m)->e_lfanew);
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    u8* hit = NULL;
    *count = 0;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, s++) {
        if (strncmp((const char*)s->Name, sec, 8)) continue;
        u8* b = (u8*)m + s->VirtualAddress;
        DWORD len = min(s->Misc.VirtualSize, s->SizeOfRawData);
        for (DWORD o = 0; o + n <= len; o++)
            if (!memcmp(b + o, pat, n)) { hit = b + o; (*count)++; }
    }
    return hit;
}

void put(u8* at, const u8* bytes, size_t n) {
    DWORD old;
    VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy(at, bytes, n);
    VirtualProtect(at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, n);
}

// the file an active mod puts in place of an archive member, from the launcher's list (lines "archive\t/wad/...\tpath")
int mod_file(const wchar_t* dir, const wchar_t* member, wchar_t* path, int n) {
    wchar_t list[1024];
    _snwprintf_s(list, 1024, _TRUNCATE, L"%s\\active_mods.txt", dir);
    FILE* f = _wfopen(list, L"r, ccs=UTF-8");
    if (!f) return 0;
    wchar_t line[2048];
    int found = 0;
    while (!found && fgetws(line, 2048, f)) {
        line[wcscspn(line, L"\r\n")] = 0;
        wchar_t* a = wcschr(line, L'\t');
        wchar_t* b = a ? wcschr(a + 1, L'\t') : NULL;
        if (!b || (size_t)(b - a - 1) != wcslen(member) || _wcsnicmp(a + 1, member, b - a - 1)) continue;
        found = !wcscpy_s(path, n, b + 1);
    }
    fclose(f);
    return found;
}

static int replaced_hero_heap(const wchar_t* dir, u32* heap) {
    wchar_t path[2048];
    if (!mod_file(dir, L"/wad/r_hero0.wad_ps3", path, 2048)) return 0;
    FILE* w = _wfopen(path, L"rb");
    if (!w) return 0;
    u8 head[40];
    int ok = fread(head, 1, 40, w) == 40;
    fclose(w);
    if (ok) *heap = head[32] | head[33] << 8 | head[34] << 16 | (u32)head[35] << 24;
    return ok;
}

void heroheap_start(const wchar_t* dir) {
    u32 asked;
    if (!replaced_hero_heap(dir, &asked)) return;
    u32 want = (asked + STOCK_SLACK + MARGIN + 0xfff) & ~0xfffu;
    if (want <= STOCK_HERO) {
        mlog("hero heap: r_hero0 asks for 0x%x, the stock 0x%x is enough\n", asked, STOCK_HERO);
        return;
    }
    HMODULE m = GetModuleHandleW(NULL);
    static const u8 code[] = {0xbd, 0x00, 0x50, 0x1f, 0x00, 0x4c, 0x8b, 0x25};   // mov ebp, 0x1f5000; mov r12, [rip+..]
    static const u8 data[] = {0x00, 0x1f, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x41, 0xbf, 0xce, 0xe5};
    int nc, nd;
    u8* c = find_in(m, ".text", code, sizeof code, &nc);
    u8* d = find_in(m, ".data", data, sizeof data, &nd);
    if (nc != 1 || nd != 1) {
        mlog("hero heap: this gow1.exe's hero sizes were not found (%d, %d), left at 0x%x: the hero may crash\n", nc, nd,
             STOCK_HERO);
        return;
    }
    u8 le[4] = {(u8)want, (u8)(want >> 8), (u8)(want >> 16), (u8)(want >> 24)};
    u8 be[4] = {le[3], le[2], le[1], le[0]};
    put(c + 1, le, 4);
    put(d, be, 4);
    mlog("hero heap: r_hero0 asks for 0x%x; hero heaps 0x%x -> 0x%x\n", asked, STOCK_HERO, want);
}
