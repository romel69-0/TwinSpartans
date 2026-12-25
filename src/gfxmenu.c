// The graphics menu (with the "graphics" line in active_mods.txt), part of gowc_modhook.dll: the ray tracing quality and
// the main looks (brightness, colour match, reflections, metal, leaves, glow, focus, motion blur, before/after), while the
// game runs, in both games. "Keep for this place" gives the level its own settings (places.ini, [level] sections).
//
// Open: F5, or hold both sticks pressed in (L3 + R3) for one second. Up / Down: a row, Left / Right: change it (A or
// Enter flips a switch), B (circle), Esc or F5: close. While it is open the game sees no pad and no keys (levelmenu.c's hooks ask
// gfxmenu_hides_input). The choice is written into graphics.ini, which graphics.cpp reads again by itself.
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xinput.h>

void mlog(const char* fmt, ...);

static const char* kQuality[] = {"Low", "Medium", "High", "Ultra"};
static const char* kLook[] = {"Faithful", "Remaster", "Cinematic"};
// the rows: a graphics.ini key, its range and step; the last two rows are switches of their own
static const struct { const char *name, *key, *what; float lo, hi, step, def; } kRows[] = {
    {"Ray tracing quality", "quality", "Low and Medium: faster. High: as made. Ultra: twice the rays", 1, 4, 1, 3},
    {"Time of day", "hour", "the sun, the moon and the stars of any hour. Story: the time each place has in the game", 0, 24, 0.5f, 0},
    {"Time passes", "day_minutes", "so many minutes a whole day takes, off: the hour stands still", 0, 60, 5, 0},
    {"Lightning", "storm", "flashing light! stormy places: the ship and the fight with Zeus", 0, 2, 1, 1},
    {"Omens", "omens", "an eclipse at 17:00, a red moon at night. Needs a time of day", 0, 2, 1, 1},
    {"Look", "preset", "sets all below; a setting you change afterwards stays yours", 1, 3, 1, 2},
    {"Brightness", "exposure", "1: as bright as the game itself", 0.5f, 2, 0.05f, 1},
    {"Keep the game's colours", "match", "0: the new light's own colours, 1: the hue the game had", 0, 1, 0.1f, 0.6f},
    {"Reflections", "reflections", "water, metal and polished floors", 0, 2, 0.1f, 1},
    {"Metal", "metal", "how much bronze, gold and steel mirror", 0, 2, 0.1f, 1},
    {"Sun through leaves", "leaves", "leaves glow with the sun behind them", 0, 3, 0.25f, 1},
    {"Glow around lights", "bloom", "the soft halo of lamps, fire and sky", 0, 2, 0.05f, 0.6f},
    {"Sharpness", "sharp", "contrast adaptive sharpening", 0, 1, 0.05f, 0.6f},
    {"Depth of field", "focus", "far and near things out of focus", 0, 2, 0.1f, 0},
    {"Motion blur", "motionblur", "what moves fast is drawn out", 0, 2, 0.05f, 0},
    {"Surface depth", "surface", "stones, cracks and planks stand out and cast tiny shadows", 0, 2, 0.25f, 1},
    {"Close-up detail", "closeup", "fine grain on stone, wood, metal, skin and cloth up close", 0, 2, 0.25f, 1},
    {"New sky", "sky", "a real sky gradient, sun glow and stars over the painted sky", 0, 1, 0.1f, 0.7f},
    {"Clouds", "clouds", "drifting clouds lit by the sun: 0 none, 1 some, 2 overcast", 0, 2, 0.25f, 1},
    {"Ground mist", "mist", "low fog in drifting banks over the ground", 0, 3, 0.25f, 1},
    {"Rain", "rain", "rain streaks and rippling puddles in wet places", 0, 2, 0.25f, 1},
    {"This area: brightness", "trim", "every area has its own light: this one brighter or darker", 0.3f, 4, 0.1f, 1},
    {"This area: light in the shade", "skylight", "how much light the sky throws into the shade here", 0, 6, 0.1f, 1.5f},
    {"This area: reach of fires", "fire_reach", "how far torches and fires light the walls here", 0.4f, 3, 0.1f, 1.2f},
    {"This area: sun or moon from", "sun_side", "the side it shines from, in degrees round the compass", 0, 345, 15, 0},
    {"This area: height of the sun", "sun_up", "degrees above the horizon: low is long shadows", 5, 85, 5, 35},
    {"Before / after", "split", "left half: the game as it was", 0, 1, 1, 0},
    {"Keep for this place", NULL, "these settings in this place only (places.ini)", 0, 1, 1, 0},
};
#define N_ROWS (int)(sizeof kRows / sizeof kRows[0])
#define ROW_PLACE (N_ROWS - 1)

static wchar_t g_ini[1024], g_places[1024];
static volatile LONG g_open, g_block;
static int g_cursor, g_own;            // g_own: this place has its own settings
static float g_val[32];
static char g_level[96];               // the level, or level:area where the area has a light of its own
static HWND g_win, g_game;
static DWORD(WINAPI* real_XInputGetState)(DWORD, XINPUT_STATE*);
const char *graphics_level(void), *graphics_area(void);      // graphics.cpp
int graphics_value(const char* key, float* v);

// rows that say something about the area alone go to its own section always; the split, the look and the quality never to an area's
static int of_area(int i) { return !strncmp(kRows[i].name, "This area", 9); }
static int global(int i) { return !kRows[i].key || !strcmp(kRows[i].key, "split") || !strcmp(kRows[i].key, "hour") || !strcmp(kRows[i].key, "day_minutes") || !strcmp(kRows[i].key, "storm") || !strcmp(kRows[i].key, "omens") || (strchr(g_level, ':') && (!strcmp(kRows[i].key, "preset") || !strcmp(kRows[i].key, "quality"))); }
static int block_on(LONG b) { return b && (LONG)GetTickCount() - b < 0; }
int gfxmenu_hides_input(void) { return g_open || block_on(g_block); }

// ---- graphics.ini and places.ini: find and change one line
static char* read_file(const wchar_t* path, long* n) {
    FILE* f = _wfopen(path, L"rb");
    if (!f) { *n = 0; char* e = (char*)malloc(1); if (e) e[0] = 0; return e; }
    fseek(f, 0, SEEK_END);
    *n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* s = (char*)malloc(*n + 1);
    if (s && fread(s, 1, *n, f) != (size_t)*n) { free(s); s = NULL; }
    fclose(f);
    if (s) s[*n] = 0;
    return s;
}
static int write_file(const wchar_t* path, const char* a, size_t na, const char* b, size_t nb, const char* c, size_t nc) {
    wchar_t tmp[1040];
    _snwprintf_s(tmp, 1040, _TRUNCATE, L"%s.new", path);
    FILE* f = _wfopen(tmp, L"wb");
    int ok = 0;
    if (f) {
        ok = fwrite(a, 1, na, f) == na && fwrite(b, 1, nb, f) == nb && fwrite(c, 1, nc, f) == nc;
        ok = fclose(f) == 0 && ok;
    }
    // (replaced whole, so a half-written file is never read)
    if (ok) ok = MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING) != 0;
    if (!ok) _wremove(tmp);
    return ok;
}
// the part of s a section covers: from after its [name] line to the next section (all of s for name NULL)
static void section(char* s, const char* name, char** from, char** to) {
    *from = *to = NULL;
    if (!name) { *from = s; *to = s + strlen(s); return; }
    char head[104];
    _snprintf_s(head, sizeof head, _TRUNCATE, "[%s]", name);
    for (char* p = s; (p = strstr(p, head)) != NULL; p++)
        if (p == s || p[-1] == '\n') {
            *from = strchr(p, '\n') ? strchr(p, '\n') + 1 : p + strlen(p);
            char* q = *from;
            while (*q && !(*q == '[' && (q == s || q[-1] == '\n'))) q++;
            *to = q;
            return;
        }
}
static char* key_line(char* from, char* to, const char* key) {   // "key=" at a line's start, within [from, to)
    size_t n = strlen(key);
    for (char* p = from; p && p < to && (p = strstr(p, key)) != NULL && p < to; p++)
        if ((p == from || p[-1] == '\n') && p[n] == '=') return p;
    return NULL;
}
static int read_key(const wchar_t* path, const char* sec, const char* key, float* v) {
    long n;
    char *s = read_file(path, &n), *a, *b;
    int ok = 0;
    if (s) {
        section(s, sec, &a, &b);
        char* q = a ? key_line(a, b, key) : NULL;
        if (q) { *v = (float)atof(q + strlen(key) + 1); ok = 1; }
    }
    free(s);
    return ok;
}
static int write_key(const wchar_t* path, const char* sec, const char* key, float v) {
    long n;
    char *s = read_file(path, &n), *a, *b, line[96];
    if (!s) return 0;
    _snprintf_s(line, sizeof line, _TRUNCATE, "%s=%g", key, v);
    section(s, sec, &a, &b);
    int ok;
    if (!a) {                                           // a new section at the end
        char head[112];
        _snprintf_s(head, sizeof head, _TRUNCATE, "%s[%s]\r\n", n && s[n - 1] != '\n' ? "\r\n" : "", sec);
        char tail[100];
        _snprintf_s(tail, sizeof tail, _TRUNCATE, "%s\r\n", line);
        ok = write_file(path, s, n, head, strlen(head), tail, strlen(tail));
    } else {
        char* q = key_line(a, b, key);
        if (q) {
            char* end = q;
            while (*end && *end != '\r' && *end != '\n') end++;
            ok = write_file(path, s, q - s, line, strlen(line), end, s + n - end);
        } else {                                        // a new line at the section's end
            char add[100];
            _snprintf_s(add, sizeof add, _TRUNCATE, "%s%s\r\n", b > s && b[-1] != '\n' ? "\r\n" : "", line);
            ok = write_file(path, s, b - s, add, strlen(add), b, s + n - b);
        }
    }
    free(s);
    return ok;
}
static int drop_section(const wchar_t* path, const char* sec) {
    long n;
    char *s = read_file(path, &n), *a, *b;
    if (!s) return 0;
    section(s, sec, &a, &b);
    int ok = 1;
    if (a) {
        char* head = a;                                 // back to the "[" of the head line
        while (head > s && head[-1] != '[') head--;
        if (head > s) head--;
        ok = write_file(path, s, head - s, "", 0, b, s + n - b);
    }
    free(s);
    return ok;
}
// the menu's values: this place's own where it has them, else graphics.ini's, else the defaults
static void load_values(void) {
    const char* l = graphics_area();
    if (!l[0]) l = graphics_level();
    strncpy_s(g_level, sizeof g_level, l ? l : "", _TRUNCATE);
    float dummy;
    g_own = 0;
    for (int i = 0; i < ROW_PLACE; i++) {
        g_val[i] = kRows[i].def;
        if (!graphics_value(kRows[i].key, &g_val[i])) read_key(g_ini, NULL, kRows[i].key, &g_val[i]);      // (what is in use: presets count)
        float own;
        if (g_level[0] && !of_area(i) && read_key(g_places, g_level, kRows[i].key, &own)) g_own = 1;
    }
    if (g_level[0] && read_key(g_places, g_level, "quality", &dummy)) g_own = 1;
    g_val[ROW_PLACE] = (float)g_own;
}
static void set_row(int i, float v) {
    if (v < kRows[i].lo) v = kRows[i].lo;
    if (v > kRows[i].hi) v = kRows[i].hi;
    v = kRows[i].lo + kRows[i].step * (float)(int)((v - kRows[i].lo) / kRows[i].step + 0.5f);
    int ok;
    if (i == ROW_PLACE) {
        if (!g_level[0]) { mlog("graphics menu: the place is not known yet\n"); return; }
        if (v > 0.5f) { ok = 1; for (int k = 0; k < ROW_PLACE; k++) if (!global(k)) ok = write_key(g_places, g_level, kRows[k].key, g_val[k]) && ok; }
        else ok = drop_section(g_places, g_level);
        if (ok) { g_own = v > 0.5f; g_val[i] = (float)g_own; mlog("graphics menu: %s has %s settings\n", g_level, g_own ? "its own" : "no own"); load_values(); }
    } else {
        // (the split is a look only, never kept for a place)
        if (of_area(i) && !strchr(g_level, ':')) { mlog("graphics menu: this place has no light of its own\n"); return; }
        int here = (g_own || of_area(i)) && !global(i);
        ok = write_key(here ? g_places : g_ini, here ? g_level : NULL, kRows[i].key, v);
        if (ok) { g_val[i] = v; mlog("graphics menu: %s=%g%s%s\n", kRows[i].key, v, here ? " in " : "", here ? g_level : ""); }
    }
    if (!ok) mlog("graphics menu: could not write the settings\n");
}

// ---- the window, over the game's, as the other menus
static void fill(HDC dc, int x0, int y0, int x1, int y1, COLORREF c) {
    RECT r = {x0, y0, x1, y1};
    HBRUSH b = CreateSolidBrush(c);
    FillRect(dc, &r, b);
    DeleteObject(b);
}
static void text(HDC dc, int size, int weight, COLORREF c, const char* s, int x0, int y0, int x1, int y1, UINT align) {
    RECT r = {x0, y0, x1, y1};
    HFONT f = CreateFontW(-size, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HGDIOBJ old = SelectObject(dc, f);
    SetTextColor(dc, c);
    DrawTextA(dc, s, -1, &r, align | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, old);
    DeleteObject(f);
}
static void draw(HDC dc, int w, int h) {
    int line = h / (N_ROWS + 4);
    char v[64], head[96];
    fill(dc, 0, 0, w, h, RGB(16, 10, 8));
    fill(dc, 0, 0, w, 4, RGB(150, 40, 25));
    fill(dc, 0, h - 4, w, h, RGB(150, 40, 25));
    SetBkMode(dc, TRANSPARENT);
    _snprintf_s(head, sizeof head, _TRUNCATE, g_own ? "GRAPHICS: %s ONLY" : "GRAPHICS%s", g_own ? g_level : "");
    text(dc, line * 8 / 10, FW_BOLD, RGB(230, 200, 150), head, 0, line / 4, w, line * 5 / 4, DT_CENTER);
    text(dc, line * 42 / 100, FW_NORMAL, RGB(170, 150, 130), "Up/Down: pick    Left/Right: change    B / Esc / F5: close", 0, line * 5 / 4, w, line * 2, DT_CENTER);
    for (int i = 0; i < N_ROWS; i++) {
        int y0 = line * 2 + i * line, y1 = y0 + line - line / 8, x0 = w / 20, x1 = w - w / 20;
        COLORREF c = i == g_cursor ? RGB(255, 235, 200) : RGB(200, 180, 160);
        if (i == g_cursor) fill(dc, x0, y0, x1, y1, RGB(120, 30, 20));
        text(dc, line * 46 / 100, FW_SEMIBOLD, c, kRows[i].name, x0 + line / 3, y0, x1, y0 + line * 6 / 10, DT_LEFT);
        text(dc, line * 32 / 100, FW_NORMAL, RGB(170, 150, 130), kRows[i].what, x0 + line / 3, y0 + line * 5 / 10, x1, y1, DT_LEFT);
        if (i == 0) _snprintf_s(v, sizeof v, _TRUNCATE, "< %s >", kQuality[(int)g_val[0] - 1 & 3]);
        else if (kRows[i].key && !strcmp(kRows[i].key, "preset")) _snprintf_s(v, sizeof v, _TRUNCATE, "< %s >", kLook[((int)(g_val[i] + 0.5f) + 2) % 3]);
        else if (kRows[i].key && !strcmp(kRows[i].key, "hour") && g_val[i] <= 0) _snprintf_s(v, sizeof v, _TRUNCATE, "< story >");
        else if (kRows[i].key && !strcmp(kRows[i].key, "hour")) _snprintf_s(v, sizeof v, _TRUNCATE, "< %02d:%02d >", (int)g_val[i] % 24, (int)(g_val[i] * 60 + 0.5f) % 60);
        else if (kRows[i].key && !strcmp(kRows[i].key, "day_minutes")) _snprintf_s(v, sizeof v, _TRUNCATE, g_val[i] > 0 ? "< a day in %.0f min >" : "< off >", g_val[i]);
        else if (kRows[i].step >= 5) _snprintf_s(v, sizeof v, _TRUNCATE, "< %.0f >", g_val[i]);
        else if (kRows[i].key && !strcmp(kRows[i].key, "omens")) _snprintf_s(v, sizeof v, _TRUNCATE, "< %s >", g_val[i] > 1.5f ? "every day" : g_val[i] > 0.5f ? "every third day" : "off");
        else if (kRows[i].key && !strcmp(kRows[i].key, "storm")) _snprintf_s(v, sizeof v, _TRUNCATE, "< %s >", g_val[i] > 1.5f ? "everywhere" : g_val[i] > 0.5f ? "stormy places" : "off");
        else if (kRows[i].step >= 1) _snprintf_s(v, sizeof v, _TRUNCATE, "< %s >", g_val[i] > 0.5f ? "on" : "off");
        else _snprintf_s(v, sizeof v, _TRUNCATE, "< %.2f >", g_val[i]);
        text(dc, line * 46 / 100, FW_SEMIBOLD, RGB(240, 190, 90), v, x0, y0, x1 - line / 3, y1, DT_RIGHT);
    }
    text(dc, line * 36 / 100, FW_NORMAL, RGB(150, 130, 110), g_level[0] ? g_level : "", 0, h - line, w - line / 3, h - 4, DT_RIGHT);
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
        draw(mem, r.right, r.bottom);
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
    int gw = r.right - r.left, gh = r.bottom - r.top, w = gw * 46 / 100, h = gh * 80 / 100;
    SetWindowPos(g_win, HWND_TOPMOST, r.left + (gw - w) / 2, r.top + (gh - h) / 2, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(g_win, NULL, FALSE);
}

#define B_UP 0x0001
#define B_DOWN 0x0002
#define B_LEFT 0x0004
#define B_RIGHT 0x0008
#define B_L3R3 0x00c0   // XINPUT_GAMEPAD_LEFT_THUMB | RIGHT_THUMB
#define B_A 0x1000
#define B_B 0x2000
#define K_F5 0x10000
#define K_ESC 0x20000
#define K_ENTER 0x40000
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
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    if (pid == GetCurrentProcessId()) {   // (the real GetAsyncKeyState: the hooked one hides keys while open)
        static const struct { int vk; unsigned bit; } keys[] = {{VK_UP, B_UP}, {VK_DOWN, B_DOWN}, {VK_LEFT, B_LEFT}, {VK_RIGHT, B_RIGHT}, {VK_F5, K_F5}, {VK_ESCAPE, K_ESC}, {VK_RETURN, K_ENTER}};
        for (int i = 0; i < (int)(sizeof keys / sizeof keys[0]); i++)
            if (GetAsyncKeyState(keys[i].vk) & 0x8000) b |= keys[i].bit;
    }
    // a test aid: GOWC_MENUTEST=<ms> opens the menu that long after start, then Down, Right (brightness up) and closes, a second apart
    static DWORD t0, at = 1;
    if (at == 1) { char v[16]; at = GetEnvironmentVariableA("GOWC_MENUTEST", v, 16) ? (DWORD)atoi(v) : 0; t0 = GetTickCount(); }
    if (at) {
        DWORD t = GetTickCount() - t0;
        static const unsigned seq[4] = {K_F5, B_DOWN, B_RIGHT, K_ESC};
        for (int i = 0; i < 4; i++) if (t >= at + i * 1000u && t < at + i * 1000u + 100) b |= seq[i];
    }
    return b;
}
static DWORD WINAPI menu_thread(void* arg) {
    (void)arg;
    WNDCLASSW wc = {0};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"GowcGraphicsMenu";
    RegisterClassW(&wc);
    g_win = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT,
                            wc.lpszClassName, L"Graphics", WS_POPUP, 0, 0, 400, 400, NULL, NULL, wc.hInstance, NULL);
    SetLayeredWindowAttributes(g_win, 0, 248, LWA_ALPHA);
    unsigned prev = 0, combo = 0, held = 0;
    for (;;) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(16);
        unsigned b = read_input(), pressed = b & ~prev;
        prev = b;
        // after closing, the game sees nothing until the menu's buttons are let go (one second at most)
        if (g_block && (!(b & (B_A | B_B | B_L3R3 | K_F5 | K_ESC | K_ENTER)) || !block_on(g_block))) g_block = 0;
        if (!g_open) {
            combo = (b & B_L3R3) == B_L3R3 ? combo + 1 : 0;
            if (combo == 60 || (pressed & K_F5)) {
                load_values();
                combo = 0;
                g_open = 1;
                show(1);
            }
            continue;
        }
        // left / right held: the value keeps changing, after a while faster
        held = b & (B_LEFT | B_RIGHT) ? held + 1 : 0;
        if (held > 24 && held % 6 == 0) pressed |= b & (B_LEFT | B_RIGHT);
        if (pressed & B_UP) g_cursor = (g_cursor + N_ROWS - 1) % N_ROWS;
        if (pressed & B_DOWN) g_cursor = (g_cursor + 1) % N_ROWS;
        if (pressed & (B_LEFT | B_RIGHT)) set_row(g_cursor, g_val[g_cursor] + kRows[g_cursor].step * (pressed & B_LEFT ? -1.f : 1.f));
        else if ((pressed & (B_A | K_ENTER)) && kRows[g_cursor].hi - kRows[g_cursor].lo < 1.5f && kRows[g_cursor].step >= 1) set_row(g_cursor, g_val[g_cursor] > 0.5f ? 0.f : 1.f);   // (A flips a switch)
        if (pressed & (B_UP | B_DOWN | B_LEFT | B_RIGHT | B_A | K_ENTER)) InvalidateRect(g_win, NULL, FALSE);
        if (pressed & (B_B | K_ESC | K_F5)) {
            g_open = 0;
            g_block = (LONG)(GetTickCount() + 1000) | 1;
            show(0);
        }
    }
}

void gfxmenu_start(const wchar_t* dir) {
    if (!GetEnvironmentVariableW(L"GOWC_INI", g_ini, 1024)) _snwprintf_s(g_ini, 1024, _TRUNCATE, L"%s\\graphics.ini", dir);   // (as graphics.cpp)
    wcscpy_s(g_places, 1024, g_ini);
    wchar_t* cut = wcsrchr(g_places, L'\\');
    if (!cut) cut = wcsrchr(g_places, L'/');
    if (cut) wcscpy_s(cut + 1, 1024 - (cut + 1 - g_places), L"places.ini");
    HMODULE x = LoadLibraryW(L"xinput1_4.dll");
    if (x) real_XInputGetState = (DWORD(WINAPI*)(DWORD, XINPUT_STATE*))GetProcAddress(x, "XInputGetState");
    CloseHandle(CreateThread(NULL, 0, menu_thread, NULL, 0, NULL));
    mlog("graphics menu on: F5, or hold L3 + R3\n");
}
