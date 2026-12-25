// Level select for GoW1 (the "level_menu" line in active_mods.txt), part of gowc_modhook.dll.
//
// Open: in the pause menu, hold L3 + R3 (both stick clicks) for one second, or press F8. It only opens while
// the game is paused, so nothing pressed in a fight can open it. While it is open the game gets an idle pad
// and no keys (the XInputGetState and GetAsyncKeyState hooks in modhook.c ask levelmenu_hides_input).
//   Up / Down: one level, Left / Right: ten, A (cross) or Enter: load, B (circle), Esc or F8: close.
// The menu is a window of its own over the game's window (layered, never active), drawn with GDI.
//
// Loading uses the game's own "continue from checkpoint", as the pause menu does (port
// src/gow1/game/game_flow.cpp game_flow_pause_frame and game_flow_continue):
//   1. the checkpoint (the save data buffer, game_start.cpp game_load_read) gets the level: its first level
//      slot's name (+8, 10 bytes) and flag (+0x12, 1); the second slot (+0x13..+0x1d) cleared; the camera
//      snapshot's level set to it
//   2. the start level name (g_00505720) set to it and the flow's +0x90 set: once the level is in, the game
//      flow puts Kratos at the level's start point (game_flow_level_in_frame, player_to_start)
//   3. the pause menu's choice (game +0x278) set to 1 (continue), then its "done" (+0x280): on its next
//      frame the game runs game_flow_continue itself, on its own thread.
// Until the game saves a new checkpoint, a restart (after a death) goes back to that level's start too.
//
// The game's data is reached through the pointer table gow1.exe keeps in .rdata (read from its code, see
// NOTES.md); those offsets are for GOWC-PC v0.1.4's gow1.exe only, checked by its link time stamp.
#include <windows.h>
#include "port.h"
#include <xinput.h>
#include <stdio.h>
#include <string.h>

typedef struct { const char *name, *area; } Level;
#include "levels.h"

void mlog(const char* fmt, ...);

#define EXE_STAMP     0x6b1aa525u   // gow1.exe of GOWC-PC v0.1.4 (the addresses below)
static unsigned P_FLOW =        0x438b30;      // -> the game flow (g_0053b060): +0x20 state, +0x90 start the hero at the start point
static unsigned P_STATICS =     0x430b30;      // -> g_game_statics: +0xe8 the game object (32-bit, big-endian)
static unsigned P_START_NAME =  0x438b18;      // -> g_00505720, the start level's name (16 bytes)
static unsigned P_SAVE_BUF =    0x43b228;      // -> the save data buffer (the checkpoint)
#define FLOW_STATE    0x20
#define FLOW_TO_START 0x90
#define GAME_CHOICE   0x278
#define GAME_DONE     0x280
#define STATE_LEVEL_IN 9
#define STATE_PLAYING 11
#define STATE_PAUSED  12
#define CP_MAGIC      0xcafebad1u
#define N_STOCK       ((int)(sizeof kLevels / sizeof kLevels[0]))
#define N_LEVELS      (g_new + N_STOCK)
#define ROWS          13            // rows shown at once

// levels of mods, first in the list (modhook.c read_list finds them when the game opens its archive)
static char g_new_names[64][10];
static Level g_new_levels[64];
static volatile int g_new;
void levelmenu_add(const char* name) {
    if (g_new >= 64 || strlen(name) > 9) return;
    strcpy_s(g_new_names[g_new], 10, name);
    g_new_levels[g_new] = (Level){g_new_names[g_new], "Mod level"};
    g_new++;
}
static const Level* level_at(int i) { return i < g_new ? &g_new_levels[i] : &kLevels[i - g_new]; }

static unsigned char* g_base;
static volatile LONG g_open;        // the menu is up
static volatile LONG g_block;       // after the menu closed: the tick count input stays hidden until (0: none)
static DWORD(WINAPI* real_XInputGetState)(DWORD, XINPUT_STATE*);
static HWND g_win, g_game;
static int g_cursor;
static char g_note[128];            // a line under the list (why a load was refused)

// pending: the level loaded from the menu, until the game saves another checkpoint
static int g_pending;
static char g_pending_name[16], g_saved_start[16];
static unsigned char g_cp_snap[0xb0];

static unsigned be32(const volatile unsigned char* p) { return (unsigned)p[0] << 24 | (unsigned)p[1] << 16 | (unsigned)p[2] << 8 | p[3]; }
static void wbe32(volatile unsigned char* p, unsigned v) { p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16); p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)v; }
static unsigned char* slot(unsigned rva) { return *(unsigned char**)(g_base + rva); }
static unsigned char* flow(void) { return slot(P_FLOW); }
static unsigned char* game_obj(void) {
    unsigned char* st = slot(P_STATICS);
    return st ? (unsigned char*)(UINT_PTR)be32(st + 0xe8) : NULL;
}
static int flow_state(void) { unsigned char* f = g_base ? flow() : NULL; return f ? (int)be32(f + FLOW_STATE) : -1; }

int spawner_hides_input(void);
int items_hides_input(void);
int gow2_hides_input(void);   // gow2.c
int gfxmenu_hides_input(void);   // gfxmenu.c
int levelmenu_is_open(void) { return g_open; }
// Decided on the game's thread, so input can never stay hidden: an open menu hides it only while the game is
// paused, and the block after closing runs out by the clock (the menu thread ends it sooner, once the menu's
// buttons are let go).
static int block_on(LONG b) { return b && (LONG)GetTickCount() - b < 0; }
int levelmenu_hides_input(void) {
    return (g_open && flow_state() == STATE_PAUSED) || block_on(g_block) || spawner_hides_input() || items_hides_input() || gow2_hides_input() || gfxmenu_hides_input();
}

// ---- drawing

static void draw(HDC dc, RECT r) {
    int w = r.right, h = r.bottom;
    HBRUSH bg = CreateSolidBrush(RGB(16, 10, 8));
    FillRect(dc, &r, bg);
    DeleteObject(bg);
    HBRUSH edge = CreateSolidBrush(RGB(150, 40, 25));
    RECT top = {0, 0, w, 4}, bottom = {0, h - 4, w, h};
    FillRect(dc, &top, edge);
    FillRect(dc, &bottom, edge);
    SetBkMode(dc, TRANSPARENT);
    int line = h / (ROWS + 5);
    HFONT title = CreateFontW(-line * 9 / 10, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HFONT body = CreateFontW(-line * 6 / 10, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HFONT fsmall = CreateFontW(-line * 45 / 100, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HGDIOBJ old = SelectObject(dc, title);
    SetTextColor(dc, RGB(230, 200, 150));
    RECT t = {0, line / 3, w, line * 3 / 2};
    DrawTextW(dc, L"LEVEL SELECT", -1, &t, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, fsmall);
    SetTextColor(dc, RGB(170, 150, 130));
    RECT hint = {0, line * 3 / 2, w, line * 2};
    DrawTextW(dc, L"Up/Down: level    Left/Right: 10    A / Enter: load    B / Esc: close", -1, &hint, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    int first = g_cursor - ROWS / 2;
    if (first > N_LEVELS - ROWS) first = N_LEVELS - ROWS;
    if (first < 0) first = 0;
    SelectObject(dc, body);
    for (int i = 0; i < ROWS && first + i < N_LEVELS; i++) {
        int k = first + i, y = line * 5 / 2 + i * line;
        RECT row = {w / 12, y, w - w / 12, y + line};
        if (k == g_cursor) {
            HBRUSH hl = CreateSolidBrush(RGB(120, 30, 20));
            FillRect(dc, &row, hl);
            DeleteObject(hl);
        }
        SetTextColor(dc, k == g_cursor ? RGB(255, 235, 200) : RGB(200, 180, 160));
        wchar_t name[32], area[64];
        swprintf(name, 32, L"   %hs", level_at(k)->name);
        swprintf(area, 64, L"%hs   ", level_at(k)->area);
        DrawTextW(dc, name, -1, &row, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        DrawTextW(dc, area, -1, &row, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }
    SelectObject(dc, fsmall);
    wchar_t foot[160];
    if (g_note[0]) swprintf(foot, 160, L"%hs", g_note);
    else swprintf(foot, 160, L"%d of %d", g_cursor + 1, N_LEVELS);
    SetTextColor(dc, g_note[0] ? RGB(255, 140, 110) : RGB(150, 130, 115));
    RECT f = {0, line * 5 / 2 + ROWS * line, w, h - 6};
    DrawTextW(dc, foot, -1, &f, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, old);
    DeleteObject(title);
    DeleteObject(body);
    DeleteObject(fsmall);
}

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r;
        GetClientRect(h, &r);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, r.right, r.bottom);
        HGDIOBJ old = SelectObject(mem, bmp);
        draw(mem, r);
        BitBlt(dc, 0, 0, r.right, r.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(h, &ps);
        return 0;
    }
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(h, m, wp, lp);
}

static BOOL CALLBACK find_game(HWND h, LPARAM lp) {
    DWORD pid;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId() || h == g_win || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    RECT r;
    GetClientRect(h, &r);
    if (r.right < 320) return TRUE;
    *(HWND*)lp = h;
    return FALSE;
}

static void show(int on) {
    if (!on) {
        ShowWindow(g_win, SW_HIDE);
        return;
    }
    if (!g_game || !IsWindow(g_game)) EnumWindows(find_game, (LPARAM)&g_game);
    RECT r = {0, 0, 1280, 720};
    if (g_game) {
        GetClientRect(g_game, &r);
        MapWindowPoints(g_game, NULL, (POINT*)&r, 2);
    }
    int gw = r.right - r.left, gh = r.bottom - r.top;
    int w = gw * 45 / 100, h = gh * 80 / 100;
    SetWindowPos(g_win, HWND_TOPMOST, r.left + (gw - w) / 2, r.top + (gh - h) / 2, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(g_win, NULL, FALSE);
}

// ---- loading

static int load_level(const char* name) {
    unsigned char *f = flow(), *g = game_obj(), *cp = slot(P_SAVE_BUF), *start = slot(P_START_NAME);
    if (!f || !g || !cp || !start || flow_state() != STATE_PAUSED || be32(g + GAME_DONE) != 0) {
        strcpy_s(g_note, sizeof g_note, "Can't load right now: open the pause menu first.");
        return 0;
    }
    if (be32(cp) != CP_MAGIC) {
        strcpy_s(g_note, sizeof g_note, "No checkpoint yet: play until the game saves one.");
        return 0;
    }
    memset(cp + 8, 0, 0x16);
    memcpy(cp + 8, name, strlen(name));
    cp[0x12] = 1;
    // the camera snapshot (+0xae: its name, +0xc6 the level it is in as "WAD_<level>") is put back before
    // Kratos is placed, and the port crashes when that level is gone; with the new level there the unknown
    // camera name falls back to the default camera, and the start point picks its own
    memset(cp + 0xc6, 0, 0x20);
    memcpy(cp + 0xc6, "WAD_", 4);
    memcpy(cp + 0xca, name, strlen(name));
    if (!g_pending) memcpy(g_saved_start, start, 16);
    memset(start, 0, 16);
    memcpy(start, name, strlen(name));
    strcpy_s(g_pending_name, sizeof g_pending_name, name);
    memcpy(g_cp_snap, cp, sizeof g_cp_snap);
    g_pending = 1;
    wbe32(f + FLOW_TO_START, 1);
    wbe32(g + GAME_CHOICE, 1);
    MemoryBarrier();
    wbe32(g + GAME_DONE, 1);
    mlog("level select: loading %s\n", name);
    return 1;
}

// after a load from the menu: a restart from that same checkpoint (a death) starts the level at its start
// point again; once the game saves a checkpoint of its own the menu lets go. The start level name gets its
// old value back while the game plays.
static void watch_pending(void) {
    unsigned char *f = flow(), *cp = slot(P_SAVE_BUF), *start = slot(P_START_NAME);
    if (!g_pending || !f || !cp || !start) return;
    int st = flow_state();
    if (memcmp(cp, g_cp_snap, sizeof g_cp_snap)) {
        g_pending = 0;
        memcpy(start, g_saved_start, 16);
        mlog("level select: the game saved a new checkpoint\n");
        return;
    }
    if (st == STATE_LEVEL_IN && be32(f + FLOW_TO_START) == 0 && _stricmp((char*)start, g_pending_name)) {
        memset(start, 0, 16);
        memcpy(start, g_pending_name, strlen(g_pending_name));
        wbe32(f + FLOW_TO_START, 1);
        mlog("level select: restart, back to the start of %s\n", g_pending_name);
    } else if (st == STATE_PLAYING && be32(f + FLOW_TO_START) == 0 && !_stricmp((char*)start, g_pending_name)) {
        memcpy(start, g_saved_start, 16);
    }
}

// ---- input

#define B_UP 0x0001
#define B_DOWN 0x0002
#define B_LEFT 0x0004
#define B_RIGHT 0x0008
#define B_A 0x1000
#define B_B 0x2000
#define B_L3 0x0040
#define B_R3 0x0080
#define K_F8 0x10000   // keyboard bits beside the XInput ones
#define K_ESC 0x20000
#define K_ENTER 0x40000

static int game_focused(void) {
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

static unsigned read_input(void) {
    unsigned b = 0;
    XINPUT_STATE s;
    if (real_XInputGetState && real_XInputGetState(0, &s) == ERROR_SUCCESS) {
        b = s.Gamepad.wButtons;
        if (s.Gamepad.sThumbLY > 20000) b |= B_UP;
        if (s.Gamepad.sThumbLY < -20000) b |= B_DOWN;
        if (s.Gamepad.sThumbLX < -20000) b |= B_LEFT;
        if (s.Gamepad.sThumbLX > 20000) b |= B_RIGHT;
    }
    if (game_focused()) {
        static const struct { int vk; unsigned bit; } keys[] = {
            {VK_UP, B_UP}, {VK_DOWN, B_DOWN}, {VK_LEFT, B_LEFT}, {VK_RIGHT, B_RIGHT},
            {VK_F8, K_F8}, {VK_ESCAPE, K_ESC}, {VK_RETURN, K_ENTER}};
        for (int i = 0; i < (int)(sizeof keys / sizeof keys[0]); i++)
            if (GetAsyncKeyState(keys[i].vk) & 0x8000) b |= keys[i].bit;
    }
    return b;
}

// test aid, as gow2.c's: "level <name>" in level_cmd.txt next to the DLL, taken once the game is paused
static wchar_t g_cmd[1024];
volatile LONG g_cmd_waits;            // a command file lies there and the game is not paused: 1 Select and X are pressed for it, 2 (gow2.c) only X (lm_XInputGetState)
static void run_cmd_file(void) {
    FILE* f = _wfopen(g_cmd, L"r");
    if (!f) return;
    char name[32];
    int got = fscanf_s(f, "level %31s", name, 32);
    fclose(f);
    _wremove(g_cmd);
    for (int i = 0; got == 1 && i < N_LEVELS; i++) if (!_stricmp(name, level_at(i)->name)) { if (!load_level(level_at(i)->name)) mlog("level select: %s: %s (choice %x, done %x)\n", name, g_note, be32(game_obj() + GAME_CHOICE), be32(game_obj() + GAME_DONE)); return; }
    mlog("level select: no level called %s\n", got == 1 ? name : "?");
}

static DWORD WINAPI menu_thread(void* arg) {
    WNDCLASSW wc = {0};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"GoW1LevelSelect";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassW(&wc);
    g_win = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT,
                            wc.lpszClassName, L"Level select", WS_POPUP, 0, 0, 400, 600, NULL, NULL, wc.hInstance, NULL);
    SetLayeredWindowAttributes(g_win, 0, 248, LWA_ALPHA);
    unsigned prev = 0, combo = 0, repeat = 0;
    for (;;) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(16);
        watch_pending();
        unsigned b = read_input(), pressed = b & ~prev;
        prev = b;
        int st = flow_state();
        // the block ends once the menu's own buttons are let go (sticks, the d-pad and other keys do not hold it),
        // and after one second at most
        if (g_block && (!(b & (B_A | B_B | B_L3 | B_R3 | K_F8 | K_ESC | K_ENTER)) || !block_on(g_block))) g_block = 0;
        static unsigned ticks;
        if (st == STATE_PAUSED && ++ticks % 20 == 0) run_cmd_file();
        static unsigned looks;
        if (++looks % 20 == 0) g_cmd_waits = st != STATE_PAUSED && GetFileAttributesW(g_cmd) != INVALID_FILE_ATTRIBUTES;
        if (!g_open) {
            combo = st == STATE_PAUSED && (b & (B_L3 | B_R3)) == (B_L3 | B_R3) ? combo + 1 : 0;
            if (st == STATE_PAUSED && !spawner_hides_input() && !items_hides_input() && (combo == 60 || (pressed & K_F8))) {
                g_open = 1;
                g_note[0] = 0;
                combo = 0;
                show(1);
            }
            continue;
        }
        if (st != STATE_PAUSED) {   // the pause menu went away under it
            g_open = 0;
            show(0);
            continue;
        }
        unsigned nav = b & (B_UP | B_DOWN | B_LEFT | B_RIGHT);
        unsigned step = pressed & nav;
        if (nav && !step && ++repeat > 20 && repeat % 4 == 0) step = nav;   // held: repeat after a third of a second
        if (!nav) repeat = 0;
        int old = g_cursor;
        if (step & B_UP) g_cursor--;
        if (step & B_DOWN) g_cursor++;
        if (step & B_LEFT) g_cursor -= 10;
        if (step & B_RIGHT) g_cursor += 10;
        if (g_cursor < 0) g_cursor = 0;
        if (g_cursor >= N_LEVELS) g_cursor = N_LEVELS - 1;
        if (old != g_cursor) {
            g_note[0] = 0;
            InvalidateRect(g_win, NULL, FALSE);
        }
        if (pressed & (B_B | K_ESC | K_F8)) {
            g_open = 0;
            g_block = (LONG)(GetTickCount() + 1000) | 1;
            show(0);
        } else if (pressed & (B_A | K_ENTER)) {
            if (load_level(level_at(g_cursor)->name)) {
                g_open = 0;
                g_block = (LONG)(GetTickCount() + 1000) | 1;
                show(0);
            } else {
                InvalidateRect(g_win, NULL, FALSE);
            }
        }
    }
}

// called by DllMain in gow1.exe when the launcher turned the level select on
void levelmenu_start(const wchar_t* dir) {
    _snwprintf_s(g_cmd, 1024, _TRUNCATE, L"%s\\level_cmd.txt", dir);
    g_base = (unsigned char*)GetModuleHandleW(NULL);
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(g_base + ((IMAGE_DOS_HEADER*)g_base)->e_lfanew);
    if (port_version()) {   // found from game_flow_pause_frame (cheat 0x8b044410) at 0x177480
        P_FLOW = port_at(0x5c6d18); P_STATICS = port_at(0x5bed20); P_START_NAME = port_at(0x5c6d00); P_SAVE_BUF = port_at(0x5c9400);
    } else if (nt->FileHeader.TimeDateStamp != EXE_STAMP) {
        mlog("level select: this gow1.exe (stamp %08lx) is not one it was made for (GOWC-PC v0.1.4, v0.1.10, v0.1.17), off\n",
             nt->FileHeader.TimeDateStamp);
        return;
    }
    HMODULE x = LoadLibraryW(L"xinput1_4.dll");
    if (x) real_XInputGetState = (DWORD(WINAPI*)(DWORD, XINPUT_STATE*))GetProcAddress(x, "XInputGetState");
    mlog("level select on (%d levels): pause, then hold L3 + R3 or press F8\n", N_LEVELS);
    CloseHandle(CreateThread(NULL, 0, menu_thread, NULL, 0, NULL));
}

// ---- the hooks (in gow1.exe's import table, modhook.c): while the menu is up the game sees an idle pad and
// no keys

void spawner_tick(void);
void items_tick(void);
void gow2_tick(void);

DWORD WINAPI lm_XInputGetState(DWORD i, XINPUT_STATE* s) {
    spawner_tick();   // spawner.c: the game thread's pad read
    items_tick();     // items.c
    gow2_tick();      // gow2.c
    if (!real_XInputGetState) {
        HMODULE x = LoadLibraryW(L"xinput1_4.dll");
        real_XInputGetState = x ? (DWORD(WINAPI*)(DWORD, XINPUT_STATE*))GetProcAddress(x, "XInputGetState") : NULL;
        if (!real_XInputGetState) return ERROR_DEVICE_NOT_CONNECTED;
    }
    DWORD r = real_XInputGetState(i, s);
    int hide = levelmenu_hides_input();
    static DWORD hidden_since;   // a test aid: input hidden for long is logged (once per stretch)
    if (!hide) hidden_since = 0;
    else if (!hidden_since) hidden_since = GetTickCount() | 2;
    else if (hidden_since != 1 && GetTickCount() - hidden_since > 3000) {
        mlog("input hidden for 3 s: level select open %ld block %ld, spawner %d, items %d, game state %d\n", g_open, g_block,
             spawner_hides_input(), items_hides_input(), flow_state());
        hidden_since = 1;
    }
    if (r == ERROR_SUCCESS && hide) memset(&s->Gamepad, 0, sizeof s->Gamepad);
    // a test aid (only with GOWC_INI, as graphics.cpp): "walk.txt" next to that ini holds how many ms to walk forward
    static wchar_t walk[1024]; static DWORD walk_n = 1, until, look;
    if (walk_n == 1) {
        walk_n = GetEnvironmentVariableW(L"GOWC_INI", walk, 1000);
        wchar_t* end = walk_n ? max(wcsrchr(walk, L'/'), wcsrchr(walk, L'\\')) : NULL;
        if (end) wcscpy_s(end + 1, 1024 - (end + 1 - walk), L"walk.txt"); else walk_n = 0;
    }
    const DWORD now = GetTickCount(), at = now % 1200;
    if (i == 0 && walk_n && now - look > 100) {
        FILE* f = GetFileAttributesW(walk) != INVALID_FILE_ATTRIBUTES ? _wfopen(walk, L"r") : NULL;
        int ms = 0;
        look = now;
        if (f) { if (fscanf_s(f, "%d", &ms) == 1) until = now + ms; fclose(f); _wremove(walk); }
    }
    const int walks = i == 0 && walk_n && (LONG)(until - now) > 0;
    const WORD key = i || !g_cmd_waits ? 0 : at < 150 && g_cmd_waits == 1 ? XINPUT_GAMEPAD_BACK : at > 600 && at < 750 ? XINPUT_GAMEPAD_A : 0;      // (X: "restart from the last checkpoint" where Kratos has died)
    if (key || walks) {
        memset(s, 0, sizeof *s);
        s->dwPacketNumber = now;
        s->Gamepad.wButtons = key;
        if (walks) s->Gamepad.sThumbLY = 32000;
        return ERROR_SUCCESS;
    }
    return r;
}

SHORT WINAPI lm_GetAsyncKeyState(int vk) {
    return levelmenu_hides_input() ? 0 : GetAsyncKeyState(vk);
}
