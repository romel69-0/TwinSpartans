// GoW1 mod engine: runs JavaScript mods inside gow1.exe (the PC port) with Windows' own script engine (Chakra).
// This file knows one function name of the game; all the rest is api.js, through `$`: memory, calls of any game
// function, hooks on any game function, keys, drawing over the game, files.
#define USE_EDGEMODE_JSRT
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <jsrt.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <algorithm>
#include <string>
#include <vector>
#include "reloc.h"
typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;

extern "C" u64 invoke12(void* fn, const u64* ints, const u64* floats, u64* xmm0);
extern "C" void hook_landing();

static std::wstring g_dir;
static u8* g_base;
static HMODULE g_self;
static SRWLOCK g_log_lock = SRWLOCK_INIT;

static void elog(const std::string& s) {
    AcquireSRWLockExclusive(&g_log_lock);
    FILE* f;
    if (!_wfopen_s(&f, (g_dir + L"\\engine.log").c_str(), L"ab")) { fprintf(f, "%s\n", s.c_str()); fclose(f); }
    ReleaseSRWLockExclusive(&g_log_lock);
}
static std::string utf8(const wchar_t* s, size_t n) {
    std::string r(WideCharToMultiByte(CP_UTF8, 0, s, (int)n, NULL, 0, NULL, NULL), 0);
    if (n) WideCharToMultiByte(CP_UTF8, 0, s, (int)n, &r[0], (int)r.size(), NULL, NULL);
    return r;
}
static std::wstring wide(const std::string& s) {
    std::wstring r(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), NULL, 0), 0);
    if (!s.empty()) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &r[0], (int)r.size());
    return r;
}
static bool read_file(const std::wstring& path, std::string* out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD n = GetFileSize(h, NULL), got = 0;
    out->resize(n);
    BOOL ok = !n || ReadFile(h, &(*out)[0], n, &got, NULL);
    CloseHandle(h);
    out->resize(got);
    return ok != 0;
}

// ---------------------------------------------------------------- memory below 4 GB (the game keeps 32-bit addresses)
// The port's arena takes all that is free there as it starts, so it is asked for it.
static void* (*r_arena)(u32 size, u32 align);
static u8* low_alloc(size_t n) {
    static u8 *at, *end;                    // pieces of a block of 1 MB. shortcut: never given back, free lists when mods need megabytes
    n = (n + 15) & ~(size_t)15;
    if (n > (size_t)(end - at)) {
        size_t size = n > 0x100000 ? n : 0x100000;
        u8* p = r_arena && size < 0x10000000 ? (u8*)r_arena((u32)size, 0x10000) : NULL;
        if (!p) return NULL;
        size = (size + 0xffff) & ~(size_t)0xffff;
        at = p; end = p + size;
    }
    u8* p = at;
    at += n;
    return p;
}
static u8* g_ring;                          // texts and vectors handed to the game for one call
#define RING 0x40000
static u8* ring(size_t n) {
    static size_t at;
    n = (n + 31) & ~(size_t)15;
    if (n > RING) return NULL;
    if (at + n > RING) at = 0;
    u8* p = g_ring + at;
    at += n;
    return p;
}
// a bad address in a mod must give an error, not close the game
static bool safe_copy(void* to, const void* from, size_t n) {
    __try { memcpy(to, from, n); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// ---------------------------------------------------------------- JavaScript values
static JsRuntimeHandle g_rt;
static JsContextRef g_ctx;
static DWORD g_thread;                      // the game's thread: scripts run on no other
static volatile LONG64 g_busy;              // when the script now running began (0: none)
static JsValueRef g_undef;

static JsValueRef num(double d) { JsValueRef v; JsDoubleToNumber(d, &v); return v; }
static JsValueRef text(const std::string& s) { std::wstring w = wide(s); JsValueRef v; JsPointerToString(w.c_str(), w.size(), &v); return v; }
static JsValueRef js_bool(bool b) { JsValueRef v; JsBoolToBoolean(b, &v); return v; }
static double to_num(JsValueRef v) {
    double d = 0;
    JsValueRef n;
    if (JsNumberToDouble(v, &d) != JsNoError && JsConvertValueToNumber(v, &n) == JsNoError) JsNumberToDouble(n, &d);
    return d;
}
static std::string to_text(JsValueRef v) {
    JsValueRef s;
    const wchar_t* p;
    size_t n;
    if (JsConvertValueToString(v, &s) != JsNoError || JsStringToPointer(s, &p, &n) != JsNoError) return "";
    return utf8(p, n);
}
static JsValueType type_of(JsValueRef v) { JsValueType t = JsUndefined; JsGetValueType(v, &t); return t; }
static JsPropertyIdRef prop(const wchar_t* name) { JsPropertyIdRef id; JsGetPropertyIdFromName(name, &id); return id; }
static JsValueRef item(JsValueRef a, int i) { JsValueRef v = g_undef; JsGetIndexedProperty(a, num(i), &v); return v; }
static int length(JsValueRef a) { JsValueRef v; return JsGetProperty(a, prop(L"length"), &v) == JsNoError ? (int)to_num(v) : 0; }
static JsValueRef fail(const std::string& s) { JsValueRef e; JsCreateError(text(s), &e); JsSetException(e); return g_undef; }
static u64 address(JsValueRef v) { double d = to_num(v); return d >= 0 && d < 1.8e19 ? (u64)d : (u64)(int64_t)d; }

static std::string error_text() {
    JsValueRef e, v;
    bool has = false;
    JsHasException(&has);
    if (!has || JsGetAndClearException(&e) != JsNoError) return "unknown error";
    if (type_of(e) != JsObject && type_of(e) != JsError) return to_text(e);
    if (JsGetProperty(e, prop(L"stack"), &v) == JsNoError && type_of(v) == JsString) return to_text(v);
    return to_text(e);
}

// a value to and from a register, by its letter: v nothing, p address, i u whole (signed or not), s h 16 bits (signed
// or not), b 8 bits, l 64 bits, f float, d double
static bool to_reg(char k, JsValueRef v, u64* r) {
    JsValueType t = type_of(v);
    *r = 0;
    if (t == JsString) {
        std::string s = to_text(v);
        u8* p = ring(s.size() + 1);
        if (!p) return false;
        memcpy(p, s.c_str(), s.size() + 1);
        *r = (u64)p;
    } else if (t == JsArray) {              // numbers: the game's floats in a row (a vector, a matrix)
        int n = length(v);
        u8* p = ring(4 * (size_t)(std::max)(n, 4));
        if (!p) return false;
        memset(p, 0, 16);
        for (int i = 0; i < n; i++) {
            float f = (float)to_num(item(v, i));
            u32 u;
            memcpy(&u, &f, 4);
            u = _byteswap_ulong(u);
            memcpy(p + 4 * i, &u, 4);
        }
        *r = (u64)p;
    } else if (k == 'f') { float f = (float)to_num(v); memcpy(r, &f, 4); }
    else if (k == 'd') { double d = to_num(v); memcpy(r, &d, 8); }
    else *r = address(v);
    return true;
}
static JsValueRef from_reg(char k, u64 i, u64 x) {
    float f;
    double d;
    switch (k) {
    case 'v': return g_undef;
    case 'f': memcpy(&f, &x, 4); return num(f);
    case 'd': memcpy(&d, &x, 8); return num(d);
    case 'i': return num((int32_t)i);
    case 'u': return num((u32)i);
    case 'h': return num((uint16_t)i);
    case 's': return num((int16_t)i);
    case 'b': return num((u8)i);
    default: return num((double)i);
    }
}

static DWORD call_safe(void* fn, const u64* ints, const u64* floats, u64* ret) {
    __try { ret[0] = invoke12(fn, ints, floats, &ret[1]); return 0; }
    __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION || GetExceptionCode() == EXCEPTION_ILLEGAL_INSTRUCTION
                  ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) { return GetExceptionCode(); }
}

// ---------------------------------------------------------------- hooks
struct Hook { u8* at; u8* old; std::string sig; char ret; JsValueRef fn; };   // old: the function's moved start, then a jump back
struct Frame { Hook* h; u64 ints[12], floats[4], ret[2]; bool called; Frame* up; int id; };
static std::vector<Hook*> g_hooks;
static Frame* g_frame;
static int g_frame_id;

// after a script call: what went wrong, or ""
static std::string trouble(JsErrorCode e) {
    if (e == JsNoError) return "";
    bool off = false;
    JsIsRuntimeExecutionDisabled(g_rt, &off);
    if (!off) return error_text();
    JsEnableRuntimeExecution(g_rt);
    return "ran for too long and was stopped (a loop that never ends?)";
}

extern "C" void hook_enter(Hook* h, u64* home, u64* x, u64* ret) {
    Frame f;
    f.h = h;
    f.called = false;
    memcpy(f.ints, home, sizeof f.ints);    // (past the arguments this reads the caller's own stack, always there)
    memcpy(f.floats, x, sizeof f.floats);
    if (!h->fn || GetCurrentThreadId() != g_thread) { ret[0] = invoke12(h->old, f.ints, f.floats, &ret[1]); return; }
    f.up = g_frame;
    f.id = ++g_frame_id;
    f.ret[0] = f.ret[1] = 0;
    g_frame = &f;
    LONG64 was = g_busy;
    g_busy = (LONG64)GetTickCount64();
    JsValueRef args[14], r = g_undef;
    int n = (int)h->sig.size();
    args[0] = g_undef;
    args[1] = num(f.id);
    for (int i = 0; i < n; i++) args[2 + i] = from_reg(h->sig[i], f.ints[i], i < 4 ? f.floats[i] : f.ints[i]);
    JsErrorCode e = JsCallFunction(h->fn, args, (unsigned short)(2 + n), &r);
    if (e != JsNoError) elog("error in a hook: " + trouble(e));
    g_frame = f.up;
    g_busy = was;
    if (e == JsNoError && type_of(r) != JsUndefined) {
        u64 v;
        to_reg(h->ret, r, &v);
        ret[0] = ret[1] = v;
        return;
    }
    if (e != JsNoError && !f.called) f.ret[0] = invoke12(h->old, f.ints, f.floats, &f.ret[1]);
    ret[0] = f.ret[0];
    ret[1] = f.ret[1];
}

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

#define STUB 96
#define CODE 0x40000
static u8* g_code;                          // the stubs, near the exe
static size_t g_code_at;

static void put_jump(u8* p, const void* to) {
    static const u8 j[6] = {0xff, 0x25, 0, 0, 0, 0};
    memcpy(p, j, 6);
    memcpy(p + 6, &to, 8);
}
static Hook* hook_at(u8* at, std::string* why) {
    for (Hook* h : g_hooks) if (h->at == at) return h;
    if (!g_code)
        for (u64 a = ((u64)g_base + 0x8000000) & ~0xffffull; a < (u64)g_base + 0x70000000 && !g_code; a += 0x10000)
            g_code = (u8*)VirtualAlloc((void*)a, CODE, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    DWORD was;                              // (in a running game the arena has all of it)
    if (!g_code && r_arena) g_code = (u8*)r_arena(CODE, 0x10000);
    if (g_code && !g_code_at && (g_code > g_base + 0x70000000 || !VirtualProtect(g_code, CODE, PAGE_EXECUTE_READWRITE, &was))) g_code = NULL;
    if (!g_code || g_code_at + STUB > CODE) { *why = "no room for more hooks"; return NULL; }
    Hook* h = new Hook{at, NULL, "", 'v', NULL};
    u8* s = g_code + g_code_at;
    s[0] = 0x49; s[1] = 0xbb;               // mov r11, the hook
    memcpy(s + 2, &h, 8);
    put_jump(s + 10, (void*)hook_landing);
    h->old = s + 32;
    u8 start[32];
    int n = safe_copy(start, at, sizeof start) ? relocate(at, h->old, (u64)h->old, 5) : 0;
    if (!n) { delete h; *why = "this function's first instructions cannot be moved"; return NULL; }
    put_jump(h->old + n, at + n);
    u8 b[5] = {0xe9};
    int32_t d = (int32_t)((s - at) - 5);
    memcpy(b + 1, &d, 4);
    if (!patch(at, b, 5)) { delete h; *why = "the function was busy"; return NULL; }
    g_code_at += STUB;
    g_hooks.push_back(h);
    return h;
}

// ---------------------------------------------------------------- drawing: a see-through window over the game
struct Item { int kind; float x, y, w, h, size; u32 color; std::wstring text; };  // 0 text, 1 box, 2 text centred on x; the picture is 1280 x 720
static std::vector<Item> g_items;
static SRWLOCK g_items_lock = SRWLOCK_INIT;
static HWND g_win, g_game;
#define NOTHING RGB(1, 0, 1)

static void fill(HDC dc, const RECT& r, COLORREF c) { HBRUSH b = CreateSolidBrush(c); FillRect(dc, &r, b); DeleteObject(b); }

static void paint(HDC dc, RECT r) {
    fill(dc, r, NOTHING);
    SetBkMode(dc, TRANSPARENT);
    AcquireSRWLockShared(&g_items_lock);
    std::vector<Item> items = g_items;
    ReleaseSRWLockShared(&g_items_lock);
    float s = r.bottom / 720.0f, x0 = (r.right - 1280 * s) / 2;
    for (const Item& t : items) {
        RECT q = {(LONG)(x0 + t.x * s), (LONG)(t.y * s), (LONG)(x0 + (t.x + t.w) * s), (LONG)((t.y + t.h) * s)};
        COLORREF c = RGB(t.color >> 16 & 255, t.color >> 8 & 255, t.color & 255);
        if (t.kind == 1) { fill(dc, q, c); continue; }
        HFONT f = CreateFontW(-(int)(t.size * s), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, NONANTIALIASED_QUALITY, 0, L"Segoe UI");
        HGDIOBJ old = SelectObject(dc, f);
        SetTextAlign(dc, t.kind == 2 ? TA_CENTER : TA_LEFT);
        int o = (std::max)(1, (int)(t.size * s / 16));
        SetTextColor(dc, RGB(8, 6, 4));     // a dark edge, to be read on any picture
        for (int k = 0; k < 4; k++) TextOutW(dc, q.left + (k & 1 ? o : -o), q.top + (k & 2 ? o : -o), t.text.c_str(), (int)t.text.size());
        SetTextColor(dc, c);
        TextOutW(dc, q.left, q.top, t.text.c_str(), (int)t.text.size());
        SelectObject(dc, old);
        DeleteObject(f);
    }
}
static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (m != WM_PAINT) return DefWindowProcW(h, m, wp, lp);
    PAINTSTRUCT ps;
    RECT r;
    HDC dc = BeginPaint(h, &ps);
    GetClientRect(h, &r);
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, r.right, r.bottom);
    HGDIOBJ old = SelectObject(mem, bmp);
    paint(mem, r);
    BitBlt(dc, 0, 0, r.right, r.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(h, &ps);
    return 0;
}
static BOOL CALLBACK find_game(HWND h, LPARAM) {
    DWORD pid;
    RECT r;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(h) || GetWindow(h, GW_OWNER) || (GetWindowLongW(h, GWL_EXSTYLE) & WS_EX_LAYERED)) return TRUE;
    GetClientRect(h, &r);
    if (r.right < 320) return TRUE;
    g_game = h;
    return FALSE;
}
static bool focused() {
    DWORD pid = 0;
    if (HWND w = GetForegroundWindow()) GetWindowThreadProcessId(w, &pid);
    return pid == GetCurrentProcessId();
}

static DWORD WINAPI window_thread(void*) {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = g_self;
    wc.lpszClassName = L"GoW1ModEngine";
    RegisterClassW(&wc);
    g_win = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT,
                            wc.lpszClassName, L"GoW1 mod engine", WS_POPUP, 0, 0, 64, 64, NULL, NULL, g_self, NULL);
    SetLayeredWindowAttributes(g_win, NOTHING, 255, LWA_COLORKEY);
    RECT was = {};
    bool up = false;
    for (;;) {
        MSG m;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        Sleep(15);
        LONG64 b = g_busy;                  // a script that never ends would freeze the game: stopped after eight seconds
        if (b && (LONG64)GetTickCount64() - b > 8000) { g_busy = 0; JsDisableRuntimeExecution(g_rt); }
        if (!g_game || !IsWindow(g_game)) { g_game = NULL; EnumWindows(find_game, 0); }
        AcquireSRWLockShared(&g_items_lock);
        bool want = !g_items.empty() && g_game && !IsIconic(g_game) && focused();
        ReleaseSRWLockShared(&g_items_lock);
        if (want) {
            RECT r;
            GetClientRect(g_game, &r);
            MapWindowPoints(g_game, NULL, (POINT*)&r, 2);
            if (!up || !EqualRect(&r, &was)) {
                was = r;
                SetWindowPos(g_win, HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
                InvalidateRect(g_win, NULL, FALSE);
            }
        } else if (up) ShowWindow(g_win, SW_HIDE);
        up = want;
    }
}

// ---------------------------------------------------------------- the exe's own table of names (gow1.exe is not stripped)
template <class F> static bool each_symbol(F f) {
    wchar_t path[MAX_PATH];
    std::string d;
    GetModuleFileNameW(NULL, path, MAX_PATH);
    if (!read_file(path, &d) || d.size() < 0x400) return false;
    auto at32 = [&](size_t i) { u32 v = 0; if (i + 4 <= d.size()) memcpy(&v, &d[i], 4); return v; };
    size_t pe = at32(0x3c), at = at32(pe + 12), count = at32(pe + 16), opt = at32(pe + 20) & 0xffff, names = at + 18 * count;
    if (!at || names >= d.size()) return false;
    for (size_t i = 0; i < count; i++) {
        size_t e = at + 18 * i, off = at32(e) ? e : names + at32(e + 4);
        int sec = (int16_t)(at32(e + 12) & 0xffff);
        if (sec > 0 && off < d.size())
            f(g_base + at32(pe + 24 + opt + 40 * (sec - 1) + 12) + at32(e + 8), std::string(&d[off], strnlen(&d[off], at32(e) ? 8 : d.size() - off)));
        i += (u8)d[e + 17];
    }
    return true;
}

// ---------------------------------------------------------------- `$`, what api.js sees
#define JSFN(name) static JsValueRef CALLBACK name(JsValueRef, bool, JsValueRef* a, unsigned short n, void*)
#define NEED(k) if (n <= k) return fail(std::string(__func__ + 3) + ": too few arguments")

JSFN(js_log) { NEED(1); elog(to_text(a[1])); return g_undef; }
JSFN(js_symbols) {                          // "address name" lines
    std::string out;
    out.reserve(4 << 20);
    if (!each_symbol([&](u8* at, const std::string& name) { char b[24]; snprintf(b, sizeof b, "%llx ", (u64)at); out += b + name + "\n"; }))
        return fail("this gow1.exe has no names");
    return text(out);
}

static int size_of(char k) { return k == 'f' || k == 'u' || k == 'i' ? 4 : k == 'h' || k == 's' ? 2 : k == 'b' ? 1 : k == 'l' || k == 'd' ? 8 : 0; }
static u64 turn(u64 v, int z) { return z == 4 ? _byteswap_ulong((u32)v) : z == 2 ? _byteswap_ushort((uint16_t)v) : z == 8 ? _byteswap_uint64(v) : v; }

// read(address, kind, little endian): the game keeps its numbers highest byte first; kind t: a text
JSFN(js_read) {
    NEED(2);
    u64 p = address(a[1]), v = 0;
    std::string ks = to_text(a[2]);
    char k = ks[0];
    if (k == 't') {
        char b[256];
        int i = 0;
        for (; i < 255; i++) { if (!safe_copy(b + i, (void*)(p + i), 1)) return fail("can't read that address"); if (!b[i]) break; }
        return text(std::string(b, i));
    }
    int z = size_of(k);
    if (!z) return fail("no such kind: " + ks);
    if (!safe_copy(&v, (void*)p, z)) return fail("can't read that address");
    if (n < 4 || !to_num(a[3])) v = turn(v, z);
    return from_reg(k, v, v);
}
JSFN(js_write) {
    NEED(3);
    u64 p = address(a[1]), v = 0;
    std::string ks = to_text(a[2]);
    char k = ks[0];
    if (k == 't') { std::string s = to_text(a[3]); return safe_copy((void*)p, s.c_str(), s.size() + 1) ? g_undef : fail("can't write that address"); }
    int z = size_of(k);
    if (!z) return fail("no such kind: " + ks);
    to_reg(k, a[3], &v);
    if (n < 5 || !to_num(a[4])) v = turn(v, z);
    return safe_copy((void*)p, &v, z) ? g_undef : fail("can't write that address");
}
static bool gather(JsValueRef arr, const std::string& sig, u64* ints, u64* floats) {
    int c = (std::min)(length(arr), 12);
    for (int i = 0; i < c; i++) {
        if (!to_reg(i < (int)sig.size() ? sig[i] : 'l', item(arr, i), &ints[i])) return false;
        if (i < 4) floats[i] = ints[i];
    }
    return true;
}
// call(address, argument kinds, result kind, [arguments])
JSFN(js_call) {
    NEED(4);
    u64 ints[12] = {}, floats[4] = {}, ret[2];
    std::string sig = to_text(a[2]), r = to_text(a[3]);
    if (!gather(a[4], sig, ints, floats)) return fail("an argument is too large");
    LONG64 was = InterlockedExchange64(&g_busy, 0);                 // (time in the game is not the script's)
    DWORD e = call_safe((void*)address(a[1]), ints, floats, ret);
    g_busy = was ? (LONG64)GetTickCount64() : 0;
    return e ? fail("the game's function failed (a bad address among the arguments?)") : from_reg(r[0], ret[0], ret[1]);
}
// hook(address, argument kinds, result kind, function or null): the function gets (frame, arguments...)
JSFN(js_hook) {
    NEED(4);
    std::string why, sig = to_text(a[2]), r = to_text(a[3]);
    if (sig.size() > 12) return fail("too many arguments to hook");
    Hook* h = hook_at((u8*)address(a[1]), &why);
    if (!h) return fail("can't hook: " + why);
    if (h->fn) JsRelease(h->fn, NULL);
    h->fn = NULL;
    h->sig = sig;
    h->ret = r[0];
    if (type_of(a[4]) == JsFunction) { JsAddRef(a[4], NULL); h->fn = a[4]; }
    return g_undef;
}
// orig(frame, [arguments] or nothing): the hooked function itself
JSFN(js_orig) {
    NEED(1);
    Frame* f = g_frame;
    for (int id = (int)to_num(a[1]); f && f->id != id;) f = f->up;
    if (!f) return fail("orig() works only inside its own hook");
    if (n > 2 && !gather(a[2], f->h->sig, f->ints, f->floats)) return fail("an argument is too large");
    f->called = true;
    LONG64 was = InterlockedExchange64(&g_busy, 0);
    f->ret[0] = invoke12(f->h->old, f->ints, f->floats, &f->ret[1]);    // a fault in here is the game's own, as without a hook
    g_busy = was ? (LONG64)GetTickCount64() : 0;
    return from_reg(f->h->ret, f->ret[0], f->ret[1]);
}
JSFN(js_alloc) { NEED(1); u8* p = low_alloc((size_t)to_num(a[1])); return p ? num((double)(u64)p) : fail("no memory below 4 GB"); }
// (the low bit: pressed since it was last asked, a tap shorter than a frame)
JSFN(js_key) { NEED(1); bool down = (GetAsyncKeyState((int)to_num(a[1])) & 0x8001) != 0; return js_bool(down && focused()); }
JSFN(js_now) {
    static LARGE_INTEGER f;
    LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return num((double)t.QuadPart / f.QuadPart);
}

// draw([kind, x, y, w, h, size, colour, text, ...])
JSFN(js_draw) {
    NEED(1);
    std::vector<Item> v;
    int c = length(a[1]);
    for (int i = 0; i + 8 <= c; i += 8) {
        float f[6];
        for (int k = 0; k < 6; k++) f[k] = (float)to_num(item(a[1], i + k));
        v.push_back({(int)f[0], f[1], f[2], f[3], f[4], f[5], (u32)to_num(item(a[1], i + 6)), wide(to_text(item(a[1], i + 7)))});
    }
    AcquireSRWLockExclusive(&g_items_lock);
    g_items.swap(v);
    ReleaseSRWLockExclusive(&g_items_lock);
    if (g_win) InvalidateRect(g_win, NULL, FALSE);
    return g_undef;
}

// files: only inside the engine's own folder
static bool own_path(JsValueRef v, std::wstring* p) {
    std::string s = to_text(v);
    if (s.empty() || s.find("..") != s.npos || s.find(':') != s.npos || s[0] == '\\' || s[0] == '/') return false;
    *p = g_dir + L"\\" + wide(s);
    return true;
}
JSFN(js_load) {
    NEED(1);
    std::wstring p;
    std::string d;
    if (!own_path(a[1], &p)) return fail("only files in the engine's folder");
    return read_file(p, &d) ? text(d.compare(0, 3, "\xef\xbb\xbf") ? d : d.substr(3)) : g_undef;
}
JSFN(js_save) {                             // written beside it and put in its place, so a crash leaves the old one
    NEED(2);
    std::wstring p;
    std::string s = to_text(a[2]);
    DWORD w = 0;
    if (!own_path(a[1], &p)) return fail("only files in the engine's folder");
    CreateDirectoryW(p.substr(0, p.find_last_of(L"\\/")).c_str(), NULL);
    HANDLE h = CreateFileW((p + L".new").c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return js_bool(false);
    BOOL ok = WriteFile(h, s.data(), (DWORD)s.size(), &w, NULL) && w == s.size();
    CloseHandle(h);
    return js_bool(ok && MoveFileExW((p + L".new").c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING));
}
// the command the starter window (or a test) left in command.js: read once
JSFN(js_command) {
    std::string d;
    std::wstring p = g_dir + L"\\command.js";
    return read_file(p, &d) && DeleteFileW(p.c_str()) ? text(d) : g_undef;
}
// the mods: "time name" lines (mods\x.js, and mods\x\main.js)
JSFN(js_mods) {
    std::string out;
    WIN32_FIND_DATAW d, e;
    HANDLE h = FindFirstFileW((g_dir + L"\\mods\\*").c_str(), &d);
    if (h == INVALID_HANDLE_VALUE) return text("");
    do {
        std::wstring name = d.cFileName;
        FILETIME t = d.ftLastWriteTime;
        if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            name += L"\\main.js";
            HANDLE q = name[0] == L'.' ? INVALID_HANDLE_VALUE : FindFirstFileW((g_dir + L"\\mods\\" + name).c_str(), &e);
            if (q == INVALID_HANDLE_VALUE) continue;
            FindClose(q);
            t = e.ftLastWriteTime;
        } else if (name.size() < 4 || _wcsicmp(name.c_str() + name.size() - 3, L".js")) continue;
        char b[40];
        snprintf(b, sizeof b, "%08lx%08lx ", t.dwHighDateTime, t.dwLowDateTime);
        out += b + utf8(name.c_str(), name.size()) + "\n";
    } while (FindNextFileW(h, &d));
    FindClose(h);
    return text(out);
}
// run(text, name): its value (a mistake goes on to the caller)
JSFN(js_run) {
    NEED(2);
    static JsSourceContext cookie = 1;
    JsValueRef r = g_undef;
    JsRunScript(wide(to_text(a[1])).c_str(), cookie++, wide(to_text(a[2])).c_str(), &r);
    return r;
}

static JsValueRef g_tick;                   // api.js's frame function

static bool start_scripts() {
    g_thread = GetCurrentThreadId();
    g_ring = low_alloc(RING);
    if (!g_ring) { elog("no memory below 4 GB, off"); return false; }
    if (JsCreateRuntime(JsRuntimeAttributeAllowScriptInterrupt, NULL, &g_rt) != JsNoError || JsCreateContext(g_rt, &g_ctx) != JsNoError ||
        JsSetCurrentContext(g_ctx) != JsNoError) { elog("Windows' script engine did not start, off"); return false; }
    JsGetUndefinedValue(&g_undef);
    JsValueRef global, o, f, r;
    JsGetGlobalObject(&global);
    JsCreateObject(&o);
    static const struct { const wchar_t* name; JsNativeFunction fn; } fns[] = {
        {L"log", js_log}, {L"symbols", js_symbols}, {L"read", js_read}, {L"write", js_write}, {L"call", js_call}, {L"hook", js_hook},
        {L"orig", js_orig}, {L"alloc", js_alloc}, {L"key", js_key}, {L"now", js_now}, {L"draw", js_draw}, {L"load", js_load},
        {L"save", js_save}, {L"command", js_command}, {L"mods", js_mods}, {L"run", js_run}};
    for (auto& x : fns) { JsCreateFunction(x.fn, NULL, &f); JsSetProperty(o, prop(x.name), f, true); }
    JsSetProperty(global, prop(L"$"), o, true);
    std::string src;
    if (!read_file(g_dir + L"\\api.js", &src)) { elog("api.js is missing, off"); return false; }
    JsErrorCode e = JsRunScript(wide(src).c_str(), 0, L"api.js", &r);
    if (e != JsNoError) { elog("api.js: " + trouble(e)); return false; }
    if (type_of(r) != JsFunction) { elog("api.js gave no frame function, off"); return false; }
    JsAddRef(r, NULL);
    g_tick = r;
    return true;
}

typedef void (*FrameFn)();
static FrameFn r_frame;
static void h_frame() {
    static int state;                       // 0 not begun, 1 on, 2 off
    if (!state) { state = 2; if (start_scripts()) state = 1; }
    if (state == 1 && GetCurrentThreadId() == g_thread) {
        JsValueRef arg = g_undef, r;
        g_busy = (LONG64)GetTickCount64();
        JsErrorCode e = JsCallFunction(g_tick, &arg, 1, &r);
        if (e != JsNoError) elog("engine: " + trouble(e));
        g_busy = 0;
    }
    r_frame();
}

// for test_reloc.py
extern "C" __declspec(dllexport) int test_relocate(const u8* from, u8* to, u64 at) { return relocate(from, to, at, 5); }

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    g_self = inst;
    DisableThreadLibraryCalls(inst);
    wchar_t p[1024];
    GetModuleFileNameW(inst, p, 1024);
    g_dir = p;
    g_dir.resize(g_dir.find_last_of(L'\\'));
    GetModuleFileNameW(NULL, p, 1024);
    const wchar_t* exe = wcsrchr(p, L'\\');
    if (!exe || _wcsicmp(exe + 1, L"gow1.exe")) return TRUE;        // (the test loads it too)
    DeleteFileW((g_dir + L"\\engine.log").c_str());
    g_base = (u8*)GetModuleHandleW(NULL);
    u8* at = NULL;
    each_symbol([&](u8* a, const std::string& name) {
        if (name == "_ZN4gowc4boot16game_frame_startEv") at = a;
        if (name == "_ZN4gowc5arena11alloc_blockEjj") r_arena = (void* (*)(u32, u32))a;
    });
    std::string why = "its frame function was not found";
    Hook* h = at ? hook_at(at, &why) : NULL;
    if (!h) { elog("not a gow1.exe this engine knows, off: " + why); return FALSE; }
    // this first hook goes straight to h_frame. (Until these two lines are done it goes through hook_landing, which
    // without a script only calls the function.)
    r_frame = (FrameFn)h->old;
    void* to = (void*)h_frame;
    InterlockedExchange64((LONG64*)(h->old - 16), (LONG64)to);
    g_hooks.clear();                        // (a mod that hooks it as well gets a hook of its own, in front)
    elog("mod engine loaded, waiting for the first frame");
    CloseHandle(CreateThread(NULL, 0, window_thread, NULL, 0, NULL));
    return TRUE;
}
