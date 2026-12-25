// Give items (the "items" line in active_mods.txt), part of gowc_modhook.dll: a menu that gives Kratos one weapon,
// magic or power-up at a time.
//
// Open: in the pause menu hold L2 + R2 for one second, or press F7. Up / Down: one item, Left / Right: the level to
// give (weapons and magic), A (cross) or Enter: give it, B (circle), Esc or F7: close.
//
// Items go through the game's own player_item_add (port src/gow1/game/player.cpp), as a chest's do. Weapon and magic
// levels are the game's variables (Lightning_Level .. Blades_Level, Game +0x1ec..+0x200), which the upgrade screen
// writes too: the game loads the new level's files itself once it goes on. Everything that touches the game runs on
// its thread (items_tick, from the pad read). Addresses: port.c.
#include <windows.h>
#include "port.h"
#include <stdint.h>
#include <stdio.h>
#include <xinput.h>

void mlog(const char* fmt, ...);
int levelmenu_is_open(void);
int spawner_hides_input(void);

#define F_ITEM_ADD port_at(0x1a4930)    // void player_item_add(PlayerCtl*, u32 item, s32 count, s32 prompt)
#define F_ITEM_MAX port_at(0x1adcd0)    // u32 player_stat_max(PlayerCtl*, u32 item)
#define F_BLOCK_AT port_at(0x1a7880)    // u8* player_block_at(u32 off): the player's state and tweaks
#define F_SET_ORBS port_at(0x1ab900)    // void player_set_orbs(PlayerCtl*, s32)
#define P_STATICS port_at(0x5bed20)     // -> game statics (+0xe8 the Game)
#define P_FLOW port_at(0x5c6d18)        // -> flow (+0x20 state: 11 playing, 12 paused)

typedef void (*ItemAddFn)(void*, uint32_t, int32_t, int32_t);
typedef uint32_t (*ItemMaxFn)(void*, uint32_t);
typedef unsigned char* (*BlockFn)(uint32_t);
typedef void (*SetOrbsFn)(void*, int32_t);

enum { BLADES, ITEM, RAGE, HEALTH, MAGIC, ORBS, STAT };
// ITEM: the game's item number (arg), levels 1..levels kept in the Game's word `var` (0: no levels).
// BLADES: levels only. STAT: `arg` is the stat raised to its top (health / magic bar).
static const struct { int kind, arg, levels, var; const char* name; } kItems[] = {
    {BLADES, 0, 5, 0x200, "Blades of Chaos"},
    {BLADES, 5, 0, 0x200, "Blade of the Gods"},
    {ITEM, 7, 3, 0x1fc, "Blade of Artemis"},
    {ITEM, 3, 3, 0x1ec, "Poseidon's Rage"},
    {ITEM, 4, 3, 0x1f0, "Medusa's Gaze"},
    {ITEM, 5, 3, 0x1f4, "Zeus' Fury"},
    {ITEM, 6, 3, 0x1f8, "Army of Hades"},
    {ITEM, 9, 0, 0, "Poseidon's Trident (breathe underwater)"},
    {RAGE, 0, 0, 0, "Rage of the Gods: full"},
    {HEALTH, 0, 0, 0, "Health: full"},
    {MAGIC, 0, 0, 0, "Magic: full"},
    {STAT, 10, 0, 0, "Longer health bar (all Gorgon Eyes)"},
    {STAT, 11, 0, 0, "Longer magic bar (all Phoenix Feathers)"},
    {ORBS, 5000, 0, 0, "Red orbs: 5000 more"},
};
#define N_ITEMS ((int)(sizeof kItems / sizeof kItems[0]))

static unsigned char* g_base;
static int g_ok, g_cursor, g_level[N_ITEMS];
static volatile LONG g_open, g_block, g_req = -1;   // g_req: kItems index + 256 * level, or -1
static char g_note[128];
static HWND g_win, g_game;
static DWORD(WINAPI* real_XInputGetState)(DWORD, XINPUT_STATE*);

static uint32_t be32(const void* p) { return _byteswap_ulong(*(const uint32_t*)p); }
static void wbe32(void* p, uint32_t v) { *(uint32_t*)p = _byteswap_ulong(v); }
static float bef(const void* p) { uint32_t u = be32(p); return *(float*)&u; }
static unsigned char* gp(uint32_t a) { return (unsigned char*)(uintptr_t)a; }
static unsigned char* block(uint32_t off) { return ((BlockFn)(g_base + F_BLOCK_AT))(off); }
static int flow_state(void) { unsigned char* f = *(unsigned char**)(g_base + P_FLOW); return f ? (int)be32(f + 0x20) : -1; }
static int block_on(LONG b) { return b && (LONG)GetTickCount() - b < 0; }
int items_hides_input(void) { return (g_open && flow_state() == 12) || block_on(g_block); }

static void fill_magic(void) { *(uint32_t*)block(0x3f0) = *(uint32_t*)block(0x14 + 4 * *block(0x40b)); }

static void give(int i, int level) {
    unsigned char* p = gp(be32(block(0x628)));   // the player object: +4 Kratos's creature
    unsigned char* st = *(unsigned char**)(g_base + P_STATICS);
    unsigned char* game = st ? gp(be32(st + 0xe8)) : NULL;
    unsigned char* kratos = p ? gp(be32(p + 4)) : NULL;
    const char* name = kItems[i].name;
    int arg = kItems[i].arg;
    ItemAddFn add = (ItemAddFn)(g_base + F_ITEM_ADD);
    if (!game || !kratos) { snprintf(g_note, sizeof g_note, "Kratos is not here."); return; }
    snprintf(g_note, sizeof g_note, "Given: %s", name);
    switch (kItems[i].kind) {
    case BLADES:
        wbe32(game + 0x200, arg ? arg : level);
        if (!arg) snprintf(g_note, sizeof g_note, "Given: %s, level %d", name, level + 1);
        break;
    case ITEM:
        add(p, arg, 1, 0);   // nothing when already owned
        if (kItems[i].levels) {
            wbe32(game + kItems[i].var, level);
            snprintf(g_note, sizeof g_note, "Given: %s, level %d", name, level + 1);
        }
        if (arg >= 3 && arg <= 6) fill_magic();
        break;
    case RAGE: {
        uint32_t blades = be32(game + 0x200);
        if (!be32(block(0x88 + 0x48 * blades))) {   // "Allow God Mode" of the blades' level
            snprintf(g_note, sizeof g_note, "Rage does not work with these blades.");
            return;
        }
        float full = 100.0f;
        wbe32(block(0x3f4), *(uint32_t*)&full);
        wbe32(p + 0xc, be32(p + 0xc) | 0x40);        // ready
        break;
    }
    case HEALTH: *(uint32_t*)(kratos + 0x164) = *(uint32_t*)(kratos + 0x168); break;
    case MAGIC: fill_magic(); break;
    case STAT: {
        int left = (int)((ItemMaxFn)(g_base + F_ITEM_MAX))(p, arg) - *block(arg == 10 ? 0x413 : 0x414);
        if (left > 0) add(p, arg, left, 0);
        else snprintf(g_note, sizeof g_note, "Already at its longest.");
        break;
    }
    case ORBS: {
        unsigned char* o = block(0x3fc);
        ((SetOrbsFn)(g_base + F_SET_ORBS))(p, (o[0] << 8 | o[1]) + arg);   // the game caps it at 60000
        break;
    }
    }
    wbe32(p + 0x1b0, 1);   // the HUD is drawn again
    unsigned char* s = block(0x40a);
    mlog("items: %s | health %.0f/%.0f magic %.0f rage %.0f orbs %u owned %02x%02x bars %u %u levels %u %u %u %u %u blades %u\n",
         g_note, bef(kratos + 0x164), bef(kratos + 0x168), bef(block(0x3f0)), bef(block(0x3f4)), block(0x3fc)[0] << 8 | block(0x3fc)[1],
         block(0x416)[0], block(0x416)[1], s[0], s[1], be32(game + 0x1ec), be32(game + 0x1f0), be32(game + 0x1f4),
         be32(game + 0x1f8), be32(game + 0x1fc), be32(game + 0x200));
}

// test aid, as the spawner's: lines "<item> <level>" (both from 0) in item_cmd.txt next to the DLL, one a second
static wchar_t g_cmd[1024];
static void run_cmd_file(void) {
    FILE* f = _wfopen(g_cmd, L"r");
    if (!f) return;
    int i, lv;
    while (fscanf_s(f, "%d %d", &i, &lv) == 2) if (i >= 0 && i < N_ITEMS && lv >= 0 && lv <= max(kItems[i].levels - 1, 0)) give(i, lv);
    fclose(f);
    _wremove(g_cmd);
}

void items_tick(void) {
    if (!g_ok) return;
    int st = flow_state();
    if (st != 11 && st != 12) return;
    static unsigned ticks;
    if (++ticks % 60 == 0) run_cmd_file();
    LONG r = InterlockedExchange(&g_req, -1);
    if (r < 0) return;
    give(r & 255, r >> 8);
    InvalidateRect(g_win, NULL, FALSE);
}

// ---- the menu: a window of its own over the game's, as the level select's and the spawner's

static void text(HDC dc, int size, int weight, COLORREF c, const char* s, RECT r, UINT align) {
    HFONT f = CreateFontW(-size, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HGDIOBJ old = SelectObject(dc, f);
    SetTextColor(dc, c);
    DrawTextA(dc, s, -1, &r, align | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, old);
    DeleteObject(f);
}

static void fill(HDC dc, RECT r, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c);
    FillRect(dc, &r, b);
    DeleteObject(b);
}

static void draw(HDC dc, RECT r) {
    int w = r.right, h = r.bottom, line = h / (N_ITEMS + 5);
    fill(dc, r, RGB(16, 10, 8));
    fill(dc, (RECT){0, 0, w, 4}, RGB(150, 40, 25));
    fill(dc, (RECT){0, h - 4, w, h}, RGB(150, 40, 25));
    SetBkMode(dc, TRANSPARENT);
    text(dc, line * 9 / 10, FW_BOLD, RGB(230, 200, 150), "GIVE ITEM", (RECT){0, line / 3, w, line * 3 / 2}, DT_CENTER);
    text(dc, line * 45 / 100, FW_NORMAL, RGB(170, 150, 130), "Up/Down: item    Left/Right: level    A / Enter: give    B / Esc: close",
         (RECT){0, line * 3 / 2, w, line * 2}, DT_CENTER);
    for (int i = 0; i < N_ITEMS; i++) {
        RECT row = {w / 14, line * 5 / 2 + i * line, w - w / 14, line * 7 / 2 + i * line};
        COLORREF c = i == g_cursor ? RGB(255, 235, 200) : RGB(200, 180, 160);
        if (i == g_cursor) fill(dc, row, RGB(120, 30, 20));
        row.left += line / 2;
        row.right -= line / 2;
        text(dc, line * 6 / 10, FW_SEMIBOLD, c, kItems[i].name, row, DT_LEFT);
        if (kItems[i].levels) {
            char s[24];
            snprintf(s, sizeof s, "< level %d >", g_level[i] + 1);
            text(dc, line * 6 / 10, FW_SEMIBOLD, c, s, row, DT_RIGHT);
        }
    }
    text(dc, line * 55 / 100, FW_NORMAL, RGB(230, 200, 150), g_note, (RECT){0, line * 5 / 2 + N_ITEMS * line, w, h - 6}, DT_CENTER);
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
    RECT r;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId() || h == g_win || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    GetClientRect(h, &r);
    if (r.right < 320) return TRUE;
    *(HWND*)lp = h;
    return FALSE;
}

static void show(int on) {
    if (!on) { ShowWindow(g_win, SW_HIDE); return; }
    if (!g_game || !IsWindow(g_game)) EnumWindows(find_game, (LPARAM)&g_game);
    RECT r = {0, 0, 1280, 720};
    if (g_game) {
        GetClientRect(g_game, &r);
        MapWindowPoints(g_game, NULL, (POINT*)&r, 2);
    }
    int gw = r.right - r.left, gh = r.bottom - r.top, w = gw * 45 / 100, h = gh * 80 / 100;
    SetWindowPos(g_win, HWND_TOPMOST, r.left + (gw - w) / 2, r.top + (gh - h) / 2, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(g_win, NULL, FALSE);
}

#define B_UP 0x0001
#define B_DOWN 0x0002
#define B_LEFT 0x0004
#define B_RIGHT 0x0008
#define B_A 0x1000
#define B_B 0x2000
#define K_F7 0x10000
#define K_ESC 0x20000
#define K_ENTER 0x40000
#define B_L2R2 0x80000   // both triggers held

static unsigned read_input(void) {
    unsigned b = 0;
    XINPUT_STATE s;
    if (real_XInputGetState && real_XInputGetState(0, &s) == ERROR_SUCCESS) {
        b = s.Gamepad.wButtons;
        if (s.Gamepad.sThumbLY > 20000) b |= B_UP;
        if (s.Gamepad.sThumbLY < -20000) b |= B_DOWN;
        if (s.Gamepad.sThumbLX < -20000) b |= B_LEFT;
        if (s.Gamepad.sThumbLX > 20000) b |= B_RIGHT;
        if (s.Gamepad.bLeftTrigger > 100 && s.Gamepad.bRightTrigger > 100) b |= B_L2R2;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    if (pid == GetCurrentProcessId()) {
        static const struct { int vk; unsigned bit; } keys[] = {
            {VK_UP, B_UP}, {VK_DOWN, B_DOWN}, {VK_LEFT, B_LEFT}, {VK_RIGHT, B_RIGHT},
            {VK_F7, K_F7}, {VK_ESCAPE, K_ESC}, {VK_RETURN, K_ENTER}};
        for (int i = 0; i < (int)(sizeof keys / sizeof keys[0]); i++)
            if (GetAsyncKeyState(keys[i].vk) & 0x8000) b |= keys[i].bit;
    }
    return b;
}

static DWORD WINAPI menu_thread(void* arg) {
    (void)arg;
    WNDCLASSW wc = {0};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"GoW1GiveItem";
    RegisterClassW(&wc);
    g_win = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT,
                            wc.lpszClassName, L"Give item", WS_POPUP, 0, 0, 400, 600, NULL, NULL, wc.hInstance, NULL);
    SetLayeredWindowAttributes(g_win, 0, 248, LWA_ALPHA);
    unsigned prev = 0, combo = 0, repeat = 0;
    for (;;) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(16);
        unsigned b = read_input(), pressed = b & ~prev;
        prev = b;
        int st = flow_state();
        // the block ends once the menu's own buttons are let go, and after one second at most
        if (g_block && (!(b & (B_A | B_B | B_L2R2 | K_F7 | K_ESC | K_ENTER)) || !block_on(g_block))) g_block = 0;
        if (!g_open) {
            combo = st == 12 && (b & B_L2R2) ? combo + 1 : 0;
            if (st == 12 && !levelmenu_is_open() && !spawner_hides_input() && (combo == 60 || (pressed & K_F7))) {
                g_open = 1;
                g_note[0] = 0;
                combo = 0;
                show(1);
            }
            continue;
        }
        if (st != 12) {   // the pause menu went away under it
            g_open = 0;
            show(0);
            continue;
        }
        unsigned nav = b & (B_UP | B_DOWN), step = pressed & (B_UP | B_DOWN | B_LEFT | B_RIGHT);
        if (nav && !step && ++repeat > 20 && repeat % 6 == 0) step = nav;
        if (!nav) repeat = 0;
        if (step & B_UP) g_cursor = (g_cursor + N_ITEMS - 1) % N_ITEMS;
        if (step & B_DOWN) g_cursor = (g_cursor + 1) % N_ITEMS;
        if ((step & B_LEFT) && g_level[g_cursor] > 0) g_level[g_cursor]--;
        if ((step & B_RIGHT) && g_level[g_cursor] < kItems[g_cursor].levels - 1) g_level[g_cursor]++;
        if (step) {
            g_note[0] = 0;
            InvalidateRect(g_win, NULL, FALSE);
        }
        if (pressed & (B_B | K_ESC | K_F7)) {
            g_open = 0;
            g_block = (LONG)(GetTickCount() + 1000) | 1;
            show(0);
        } else if (pressed & (B_A | K_ENTER)) {
            g_req = g_cursor | g_level[g_cursor] << 8;
        }
    }
}

void items_start(const wchar_t* dir) {
    g_base = (unsigned char*)GetModuleHandleW(NULL);
    if (!port_version()) { mlog("give item: not made for this version of the port, off\n"); return; }
    _snwprintf_s(g_cmd, 1024, _TRUNCATE, L"%s\\item_cmd.txt", dir);
    HMODULE x = LoadLibraryW(L"xinput1_4.dll");
    if (x) real_XInputGetState = (DWORD(WINAPI*)(DWORD, XINPUT_STATE*))GetProcAddress(x, "XInputGetState");
    g_ok = 1;
    CloseHandle(CreateThread(NULL, 0, menu_thread, NULL, 0, NULL));
    mlog("give item on: pause, then hold L2 + R2 or press F7\n");
}
