#include "ui.h"
#include <algorithm>
static HWND g_win, g_game;
static CRITICAL_SECTION g_lock;
static std::wstring g_panel, g_note, g_shown;
static u64 g_note_end;
static volatile bool g_open;
static volatile LONG g_choice;
static BOOL CALLBACK find_game(HWND w, LPARAM out) {
    DWORD pid; wchar_t c[64];
    GetWindowThreadProcessId(w, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(w) || w == g_win || GetWindow(w, GW_OWNER)) return TRUE;
    GetClassNameW(w, c, 64);
    if (!wcscmp(c, L"ConsoleWindowClass") || GetWindowLongW(w, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;
    *(HWND*)out = w;
    return FALSE;
}
static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m != WM_PAINT) return DefWindowProcW(w, m, a, b);
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(w, &ps);
    RECT r;
    GetClientRect(w, &r);
    HBRUSH back = CreateSolidBrush(RGB(18, 15, 13)), edge = CreateSolidBrush(RGB(150, 112, 52));
    FillRect(dc, &r, back); FrameRect(dc, &r, edge);
    HFONT f = CreateFontW(-20, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI"), old = (HFONT)SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(232, 214, 178));
    InflateRect(&r, -18, -10);
    DrawTextW(dc, g_shown.c_str(), -1, &r, DT_LEFT | DT_NOPREFIX | DT_WORDBREAK);
    SelectObject(dc, old); DeleteObject(f); DeleteObject(back); DeleteObject(edge);
    EndPaint(w, &ps);
    return 0;
}
static DWORD WINAPI run(void*) {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = proc; wc.hInstance = GetModuleHandleW(NULL); wc.lpszClassName = L"GowCoop"; wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassW(&wc);
    g_win = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT, wc.lpszClassName, L"Co-op", WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL);
    SetLayeredWindowAttributes(g_win, 0, 235, LWA_ALPHA);
    static const int keys[] = {VK_F10, '1', '2', '3', '4', VK_ESCAPE};
    bool was[6] = {};
    for (;;) {
        MSG m;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        Sleep(30);
        if (!g_game || !IsWindow(g_game)) { g_game = NULL; EnumWindows(find_game, (LPARAM)&g_game); }
        HWND front = GetForegroundWindow();
        bool mine = front && front == g_game;
        for (int i = 0; i < 6; i++) {
            bool now = mine && GetAsyncKeyState(keys[i]) & 0x8000;
            if (now && !was[i]) {
                if (!i) g_open = !g_open;
                else if (g_open) { if (i < 5) InterlockedExchange(&g_choice, i); if (i >= 3) g_open = false; }
            }
            was[i] = now;
        }
        EnterCriticalSection(&g_lock);
        std::wstring t = g_open ? g_panel : GetTickCount64() < g_note_end ? g_note : L"";
        LeaveCriticalSection(&g_lock);
        if (!mine || t.empty()) { ShowWindow(g_win, SW_HIDE); continue; }
        RECT g, r = {0, 0, 620, 0};
        GetClientRect(g_game, &g); MapWindowPoints(g_game, NULL, (POINT*)&g, 2);
        r.right = std::min<LONG>(620, g.right - g.left - 80);
        if (t != g_shown) { g_shown = t; InvalidateRect(g_win, NULL, TRUE); }
        HDC dc = GetDC(g_win);
        HFONT f = CreateFontW(-20, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI"), old = (HFONT)SelectObject(dc, f);
        DrawTextW(dc, t.c_str(), -1, &r, DT_LEFT | DT_NOPREFIX | DT_WORDBREAK | DT_CALCRECT);
        SelectObject(dc, old); DeleteObject(f); ReleaseDC(g_win, dc);
        int w = r.right + 40, h = r.bottom + 22;
        SetWindowPos(g_win, HWND_TOPMOST, (g.left + g.right - w) / 2, g.top + (g_open ? (g.bottom - g.top - h) / 3 : 24), w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}
void ui_start() { InitializeCriticalSection(&g_lock); CloseHandle(CreateThread(NULL, 0, run, NULL, 0, NULL)); }
void ui_open(bool on) { g_open = on; }
int ui_choice() { return (int)InterlockedExchange(&g_choice, 0); }
void ui_panel(const std::wstring& t) { EnterCriticalSection(&g_lock); g_panel = t; LeaveCriticalSection(&g_lock); }
void ui_note(const std::wstring& t, int sec) { EnterCriticalSection(&g_lock); g_note = t; g_note_end = GetTickCount64() + sec * 1000; LeaveCriticalSection(&g_lock); }
static const char* clip_file() { static char f[MAX_PATH]; static bool has = GetEnvironmentVariableA("GOWC_COOP_CLIP", f, MAX_PATH) != 0; return has ? f : NULL; }      // tests: a file, never the player's clipboard
static bool clip_open() { for (int i = 0; i < 10; i++) { if (OpenClipboard(NULL)) return true; Sleep(5); } return false; }      // (the chat may still hold it just after a copy)
unsigned clip_count() {
    if (!clip_file()) return GetClipboardSequenceNumber();
    WIN32_FILE_ATTRIBUTE_DATA d;
    return GetFileAttributesExA(clip_file(), GetFileExInfoStandard, &d) ? d.ftLastWriteTime.dwLowDateTime : 0;
}
std::string clip_get() {
    std::string s;
    if (clip_file()) { if (FILE* f = fopen(clip_file(), "r")) { char b[400] = {}; fread(b, 1, 399, f); fclose(f); s = b; } return s; }
    if (!clip_open()) return s;
    if (HANDLE h = GetClipboardData(CF_TEXT)) if (const char* p = (const char*)GlobalLock(h)) { s.assign(p, strnlen(p, std::min<size_t>(GlobalSize(h), 4000))); GlobalUnlock(h); }
    CloseClipboard();
    return s;
}
void clip_set(const std::string& s) {
    if (clip_file()) { if (FILE* f = fopen(clip_file(), "w")) { fputs(s.c_str(), f); fclose(f); } return; }
    if (!clip_open()) return;
    EmptyClipboard();
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, s.size() + 1);
    if (h) { memcpy(GlobalLock(h), s.c_str(), s.size() + 1); GlobalUnlock(h); SetClipboardData(CF_TEXT, h); }
    CloseClipboard();
}
