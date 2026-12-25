// Offline check of gowc_modhook.dll: loads it into this exe (so it hooks this exe's imports), reads the
// archive through the hooked calls and compares members with the mod file and the original archive.
// test_vfs <dll> <psarc> <member replaced> <mod file> <member kept>
#include "common.h"

static u8* read_all(const wchar_t* p, u64* n) {
    HANDLE h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    LARGE_INTEGER s;
    GetFileSizeEx(h, &s);
    u8* b = malloc((size_t)s.QuadPart);
    DWORD got;
    pread_at(h, 0, b, (DWORD)s.QuadPart, &got);
    CloseHandle(h);
    *n = (u64)s.QuadPart;
    return b;
}

// a member's raw bytes (its blocks as stored) and its block sizes
static u8* member_raw(HANDLE h, const Toc* t, u32 i, u64* raw_len, BOOL seq) {
    const u8* e = t->toc + (u64)i * t->esz;
    u32 first = rd32(e + 16);
    u64 size = rd40(e + 20), off = rd40(e + 25), nb = (size + t->bs - 1) / t->bs, total = 0;
    const u8* bt = t->toc + (u64)t->esz * t->count;
    for (u64 b = 0; b < nb; b++) {
        u32 z = 0;
        for (u32 w = 0; w < t->width; w++) z = z << 8 | bt[(first + b) * t->width + w];
        total += z ? z : t->bs;
    }
    u8* buf = malloc((size_t)total);
    DWORD got = 0;
    if (seq) {   // the cellFsLseek + cellFsRead path
        LARGE_INTEGER d;
        d.QuadPart = (LONGLONG)off;
        SetFilePointerEx(h, d, NULL, FILE_BEGIN);
        ReadFile(h, buf, (DWORD)total, &got, NULL);
    } else {     // the aio path
        OVERLAPPED ov = {0};
        ov.Offset = (DWORD)off;
        ov.OffsetHigh = (DWORD)(off >> 32);
        ReadFile(h, buf, (DWORD)total, &got, &ov);
    }
    *raw_len = got == total ? total : 0;
    return buf;
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 6) return 2;
    if (!LoadLibraryW(argv[1])) { wprintf(L"load failed %lu\n", GetLastError()); return 1; }
    int fails = 0;
    char rep[256], keep[256];
    sprintf_s(rep, sizeof rep, "%ls", argv[3]);
    sprintf_s(keep, sizeof keep, "%ls", argv[5]);

    HANDLE real = CreateFileW(argv[2], GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);   // hooked
    LARGE_INTEGER vs;
    GetFileSizeEx(real, &vs);
    BY_HANDLE_FILE_INFORMATION fi;
    GetFileInformationByHandle(real, &fi);
    WIN32_FILE_ATTRIBUTE_DATA fa;
    GetFileAttributesExW(argv[2], GetFileExInfoStandard, &fa);
    u64 s1 = (u64)fi.nFileSizeHigh << 32 | fi.nFileSizeLow, s2 = (u64)fa.nFileSizeHigh << 32 | fa.nFileSizeLow;
    wprintf(L"virtual size %llu, by handle %llu, by path %llu\n", (u64)vs.QuadPart, s1, s2);
    if (s1 != (u64)vs.QuadPart || s2 != (u64)vs.QuadPart) fails++;

    // the same TOC read with the sequential path
    Toc t;
    if (!toc_read(real, &t)) { wprintf(L"virtual TOC unreadable\n"); return 1; }
    u32 ir = toc_find(&t, rep), ik = toc_find(&t, keep);
    wprintf(L"toc_len %u, entries %u, replaced #%u size %llu, kept #%u\n", t.toc_len, t.count, ir, toc_size(&t, ir), ik);

    u64 modn, rawn;
    u8* mod = read_all(argv[4], &modn);
    for (int seq = 0; seq < 2; seq++) {
        u8* raw = member_raw(real, &t, ir, &rawn, seq);
        BOOL ok = rawn == modn && toc_size(&t, ir) == modn && !memcmp(raw, mod, (size_t)modn);   // stored blocks
        wprintf(L"replaced member (%s read): %s\n", seq ? L"seek+read" : L"positional", ok ? L"matches the mod file" : L"WRONG");
        fails += !ok;
        free(raw);
    }

    // the kept member: same raw bytes as in the untouched archive
    {
        // the real archive: a file mapping (not hooked) shows its bytes as they are on disk
        HANDLE f = CreateFileW(argv[2], GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        HANDLE m = CreateFileMappingW(f, NULL, PAGE_READONLY, 0, 0, NULL);
        const u8* base = MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0);
        u32 toc0 = rd32(base + 12), esz = rd32(base + 16);
        u64 old_off = rd40(base + 32 + (u64)ik * esz + 25);
        u8* raw = member_raw(real, &t, ik, &rawn, 0);
        BOOL ok = rawn && !memcmp(raw, base + old_off, (size_t)rawn);
        wprintf(L"kept member: %llu raw bytes, %s (offset moved by %lld)\n", rawn, ok ? L"same as the original" : L"WRONG",
                (long long)(rd40(t.toc + (u64)ik * t.esz + 25) - old_off));
        fails += !ok;
        // header fields other than the TOC length unchanged
        ok = !memcmp(base, t.hdr, 12) && !memcmp(base + 16, t.hdr + 16, 4) && !memcmp(base + 24, t.hdr + 24, 8) && toc0 <= t.toc_len && rd32(base + 20) <= t.count;   // (new levels are entries of their own)
        wprintf(L"header: %s\n", ok ? L"ok" : L"WRONG");
        fails += !ok;
        // tail of the virtual file is the mod's last bytes
        u8 tail[16];
        DWORD got;
        OVERLAPPED ov = {0};
        u64 at = (u64)vs.QuadPart - 16;
        ov.Offset = (DWORD)at;
        ov.OffsetHigh = (DWORD)(at >> 32);
        ReadFile(real, tail, 16, &got, &ov);
        ok = got == 16 && !memcmp(tail, mod + modn - 16, 16);
        BOOL eof = !ReadFile(real, tail, 16, &got, (ov.Offset += 16, &ov)) && GetLastError() == ERROR_HANDLE_EOF && !got;
        wprintf(L"end of file: %s, read past it: %s\n", ok ? L"ok" : L"WRONG", eof ? L"EOF" : L"WRONG");
        fails += !ok + !eof;
        UnmapViewOfFile(base);
        CloseHandle(m);
        CloseHandle(f);
    }
    CloseHandle(real);
    wprintf(fails ? L"FAILED (%d)\n" : L"all ok\n", fails);
    return fails != 0;
}
