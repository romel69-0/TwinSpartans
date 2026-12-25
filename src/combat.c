// Held weapons that hit (for movesets with a sword or staff), part of gowc_modhook.dll.
//
// The game sweeps the Blades for hits only while they fly on their chains (blade effect mode 2); held in the hands
// (mode 1) they pass through everybody. When the active mod that replaces r_perm (God of War 2: r_hero00) has a "moveset.txt" beside it, the
// sweep also runs in mode 1, held weapons reach farther than they look (reach=<units> past the tip), and the wall test
// that pulls a blade back to what it touched leaves held weapons alone. When a blade hurts is still up to the
// hit windows of the playing move. Checked by the version of the port and by the bytes replaced.
#include "common.h"
#include <math.h>

void mlog(const char* fmt, ...);
int mod_file(const wchar_t* dir, const wchar_t* member, wchar_t* path, int n);   // heroheap.c
void put(u8* at, const u8* bytes, size_t n);                                      // heroheap.c

// Where the code is (in v0.1.10, see port.c). mode: cmp word [rsi+n], 0x200 (big-endian 2); jne past the sweep. Calls of segment: the sweep's, the wall test's.
// segment: s32 level_hit_segment(level, const Vec4* from, const Vec4* to), big-endian floats
static const struct { u32 mode, sweep, wall, segment; u8 cmp[11]; } SITES[2] = {
    {0x15b940, 0x15bc6c, 0x15bd69, 0xae7d0, {0x66, 0x81, 0xbe, 0x92, 0, 0, 0, 0x00, 0x02, 0x0f, 0x85}},   // gow1.exe, blade_fx_frame
    {0xc5056, 0xc563f, 0xc5114, 0x76fc0, {0x66, 0x81, 0x7e, 0x16, 0x00, 0x02, 0x0f, 0x85}},               // gow2.exe, chained_collide2
};
#define HELD 34.0f           // owner's middle to blade's middle: an arm and half a blade, less than any throw
#define TIP 6.0f             // blade's middle to the baton's tip

typedef int (*SegmentFn)(void*, const u32*, const u32*);
static SegmentFn g_segment;
static float g_reach = 18.0f;

static float bef(u32 v) { v = _byteswap_ulong(v); return *(float*)&v; }
static u32 tobe(float f) { return _byteswap_ulong(*(u32*)&f); }

static float away(const u32* a, const u32* b, float d[3]) {
    for (int i = 0; i < 3; i++) d[i] = bef(b[i]) - bef(a[i]);
    return sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
}

static int sweep(void* level, const u32* from, const u32* to) {
    float d[3], len = away(from, to, d);
    if (!(len > 1.0f && len < HELD)) return g_segment(level, from, to);
    __declspec(align(16)) u32 a[4], b[4];
    float k = (len + TIP + g_reach) / len, flat = sqrtf(d[0] * d[0] + d[2] * d[2]);
    for (int i = 0; i < 3; i++) b[i] = tobe(bef(from[i]) + d[i] * k);
    b[3] = to[3];
    memcpy(a, from, 16);
    int hit = g_segment(level, a, b);
    if (flat > 6.0f) {   // the same way level with the hips: small or crouching foes under a high swing
        k = (len + TIP + g_reach) / flat;
        b[0] = tobe(bef(from[0]) + d[0] * k);
        b[1] = from[1];
        b[2] = tobe(bef(from[2]) + d[2] * k);
        memcpy(a, from, 16);
        hit |= g_segment(level, a, b);
    }
    return hit;
}

static int wall(void* level, const u32* from, const u32* to) {
    float d[3];
    return away(from, to, d) < HELD ? 0 : g_segment(level, from, to);
}

void call_to(u8* site, u8* stub, void* fn) {   // call rel32 -> stub: jmp [rip]; fn
    static const u8 jmp[] = {0xff, 0x25, 0, 0, 0, 0};
    memcpy(stub, jmp, 6);
    memcpy(stub + 6, &fn, 8);
    INT32 rel = (INT32)(stub - (site + 5));
    put(site + 1, (u8*)&rel, 4);
}

// a page near enough to the exe for a 32-bit call
u8* near_page(u8* b) {
    u8* stub = NULL;
    DWORD image = ((IMAGE_NT_HEADERS*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew))->OptionalHeader.SizeOfImage;
    for (u64 i = 1; !stub && i < 0x6000; i++) {
        stub = VirtualAlloc(b + ((image + 0xffffull) & ~0xffffull) + i * 0x10000, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        if (!stub && (u64)b > (i + 1) * 0x10000)
            stub = VirtualAlloc(b - i * 0x10000, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    }
    return stub;
}

void combat_start(const wchar_t* dir, int two) {
    wchar_t path[1024];
    if (!mod_file(dir, two ? L"/wad/r_hero00.wad_ps3" : L"/wad/r_perm.wad_ps3", path, 1024)) return;
    wchar_t* s = wcsrchr(path, L'\\');
    if (!s || s - path > 1000) return;
    wcscpy_s(s + 1, 1024 - (s + 1 - path), L"moveset.txt");
    FILE* f = _wfopen(path, L"r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        float v;
        if (sscanf_s(line, "reach=%f", &v) == 1 && v >= 0.0f && v <= 200.0f) g_reach = v;
    }
    fclose(f);
    u8* b = (u8*)GetModuleHandleW(NULL);
    if (!port_version()) { mlog("moveset: not made for this version of the port: held weapons will not hit\n"); return; }
    u32 at_sweep = port_at(SITES[two].sweep), at_wall = port_at(SITES[two].wall), segment = port_at(SITES[two].segment);
    u32 mode = port_at(SITES[two].mode);
    const u8* cmp = SITES[two].cmp;
    int n = two ? 8 : 11;
    INT32 s1 = (INT32)(segment - (at_sweep + 5)), s2 = (INT32)(segment - (at_wall + 5));
    if (memcmp(b + mode, cmp, n) || b[at_sweep] != 0xe8 || memcmp(b + at_sweep + 1, &s1, 4) ||
        b[at_wall] != 0xe8 || memcmp(b + at_wall + 1, &s2, 4)) {
        mlog("moveset: unexpected code: held weapons will not hit\n");
        return;
    }
    u8* stub = near_page(b);
    if (!stub) { mlog("moveset: no memory near the game: held weapons will not hit\n"); return; }
    u8 held[11];   // any mode but 0 (on the back)
    memcpy(held, cmp, n);
    held[n - 3] = 0;
    held[n - 1] = 0x84;
    g_segment = (SegmentFn)(b + segment);
    call_to(b + at_sweep, stub, sweep);
    call_to(b + at_wall, stub + 16, wall);
    put(b + mode, held, n);
    mlog("moveset: held weapons hit, %.0f units past the tip\n", g_reach);
}
