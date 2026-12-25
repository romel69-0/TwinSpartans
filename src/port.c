// Which version of the port this is, and where it keeps what our mods use. The sources name every address as v0.1.10 has it;
// port_at turns that into this version's.
#include "common.h"
#include "port_table.h"

#define STAMP_110 0x6b22ce26u   // both games

void mlog(const char* fmt, ...);

static int is_two(void) {
    static int two = -1;
    if (two < 0) {
        wchar_t exe[1024] = L"";
        GetModuleFileNameW(NULL, exe, 1024);
        size_t n = wcslen(exe);
        two = n >= 8 && !_wcsicmp(exe + n - 8, L"gow2.exe");
    }
    return two;
}

int port_version(void) {   // 110, 117; 0: one the addresses are not known for
    u8* b = (u8*)GetModuleHandleW(NULL);
    u32 s = ((IMAGE_NT_HEADERS*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew))->FileHeader.TimeDateStamp;
    return s == STAMP_110 ? 110 : s == (is_two() ? STAMP2_117 : STAMP1_117) ? 117 : 0;
}

unsigned port_at(unsigned a) {
    static int v = -1;
    if (v < 0) v = port_version();
    if (v == 110) return a;
    const u32 (*t)[2] = is_two() ? PORT2 : PORT1;
    int n = is_two() ? sizeof PORT2 / 8 : sizeof PORT1 / 8;
    for (int i = 0; i < n; i++) if (t[i][0] == a) return t[i][1];
    mlog("port: no address for %#x\n", a);
    return 0;
}
