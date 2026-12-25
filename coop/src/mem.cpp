#include "mem.h"
#include <stdarg.h>
u8* g_base;
static std::unordered_map<std::string, u8*> g_names;
static int g_missing;

bool names_load() {
    wchar_t path[1024];
    GetModuleFileNameW(NULL, path, 1024);
    FILE* f = _wfopen(path, L"rb");
    if (!f) return false;
    std::string d;
    fseek(f, 0, SEEK_END); d.resize(ftell(f)); fseek(f, 0, SEEK_SET);
    d.resize(fread(&d[0], 1, d.size(), f));
    fclose(f);
    if (d.size() < 0x400) return false;
    auto at32 = [&](size_t i) { u32 v = 0; if (i + 4 <= d.size()) memcpy(&v, &d[i], 4); return v; };
    size_t pe = at32(0x3c), at = at32(pe + 12), count = at32(pe + 16), opt = at32(pe + 20) & 0xffff, names = at + 18 * count;
    if (!at || names >= d.size()) return false;
    for (size_t i = 0; i < count; i++) {
        size_t e = at + 18 * i, off = at32(e) ? e : names + at32(e + 4);
        int sec = (s16)(at32(e + 12) & 0xffff);
        if (sec > 0 && off < d.size())
            g_names[std::string(&d[off], strnlen(&d[off], at32(e) ? 8 : d.size() - off))] =
                g_base + at32(pe + 24 + opt + 40 * (sec - 1) + 12) + at32(e + 8);
        i += (u8)d[e + 17];
    }
    return true;
}
void* sym(const char* n) {
    auto i = g_names.find(n);
    if (i != g_names.end()) return i->second;
    clog("missing in this gow1.exe: %s", n);
    g_missing++;
    return NULL;
}
bool names_ok() { return !g_missing; }

// changes code while every other thread stands still, and none is inside the bytes that change
static bool patch(u8* at, const u8* bytes, int n) {
    for (int tries = 0; tries < 50; tries++) {
        std::vector<DWORD> ids;
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        THREADENTRY32 t = {sizeof t};
        if (Thread32First(snap, &t))
            do if (t.th32OwnerProcessID == GetCurrentProcessId() && t.th32ThreadID != GetCurrentThreadId()) ids.push_back(t.th32ThreadID);
            while (Thread32Next(snap, &t));
        CloseHandle(snap);
        std::vector<HANDLE> threads;
        threads.reserve(ids.size());        // no memory may be taken while the others stand still: one may hold its lock
        bool ok = true;
        for (DWORD id : ids) {
            HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, id);
            if (!h) continue;
            if (SuspendThread(h) == (DWORD)-1) { CloseHandle(h); continue; }
            threads.push_back(h);
            CONTEXT c;
            c.ContextFlags = CONTEXT_CONTROL;
            if (GetThreadContext(h, &c) && c.Rip > (u64)at && c.Rip < (u64)at + n) ok = false;
        }
        DWORD old;
        bool done = ok && VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old);
        if (done) {
            memcpy(at, bytes, n);
            VirtualProtect(at, n, old, &old);
            FlushInstructionCache(GetCurrentProcess(), at, n);
        }
        for (HANDLE h : threads) { ResumeThread(h); CloseHandle(h); }
        if (ok) return done;
        Sleep(1);
    }
    return false;
}
static void put_jump(u8* p, const void* to) {
    static const u8 j[6] = {0xff, 0x25, 0, 0, 0, 0};
    memcpy(p, j, 6);
    memcpy(p + 6, &to, 8);
}
void* hook(const char* name, void* mine) {
    const int STUB = 64, CODE = 0x10000;
    static u8* code;
    static int used;
    u8* at = (u8*)sym(name);
    if (!at) return NULL;
    for (u64 a = ((u64)g_base + 0x8000000) & ~0xffffull; !code && a < (u64)g_base + 0x70000000; a += 0x10000)
        code = (u8*)VirtualAlloc((void*)a, CODE, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if (!code || used + STUB > CODE) { clog("no room for the hook of %s", name); g_missing++; return NULL; }
    u8* s = code + used;
    put_jump(s, mine);
    int n = relocate(at, s + 16, (u64)s + 16, 5);
    if (!n) { clog("cannot hook %s", name); g_missing++; return NULL; }
    put_jump(s + 16 + n, at + n);
    u8 b[5] = {0xe9};
    s32 d = (s32)(s - at) - 5;
    memcpy(b + 1, &d, 4);
    if (!patch(at, b, 5)) { clog("busy: %s", name); g_missing++; return NULL; }
    used += STUB;
    return s + 16;
}
