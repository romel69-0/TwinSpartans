// Modern graphics, part of gowc_modhook.dll: ray traced light from the levels' own lights, torches and fires, bounced
// light, shadows and reflections (rtx.cpp catches the triangles; rtx.hlsl), bloom and a filmic picture for GoW1, drawn by
// the GPU over the finished 3D scene. Without a ray tracing card, or with rtx=0, the older effects read from the picture
// and its depth take their place.
//
// Where: the port calls ups::upscale once a frame with the scene's picture and depth at the render size, after the 3D
// scene and before the game's glow, rain and HUD. That one call goes through here first, so the HUD is never touched.
// The call is only made while the port's own upscaler is on (settings.ini Upscaler=FSR or DLSS).
// The shaders are in graphics.hlsl and the strengths in graphics.ini beside this DLL; both are read again when they
// change, also while the game runs. F6 turns the effects off and on.
// Checked by the version of the port (port.c) and by the bytes replaced.
extern "C" {
#include "common.h"
void mlog(const char* fmt, ...);
u8* near_page(u8* exe);                        // combat.c
void call_to(u8* site, u8* stub, void* fn);    // combat.c
void graphics_start(const wchar_t* dir);
}
#include "rtx.h"
#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")
#include <d3dcompiler.h>
#include <math.h>
#include <initializer_list>
#include <string>
#include <vector>

#include "gow2_addr.h"         // G_LEVELS
static bool g_two;             // in gow2.exe; the addresses are gow1.exe's until graphics_start puts the other ones in
static u32 AT_UPSCALE = 0x42ddbf;   // D3D12Backend::ups_insert (inlined in ups_after_draw): call ups::upscale
static u32 F_UPSCALE = 0x2edee0;   
static u32 CAMS = 0x718e20;   // ups::g_cams[16], 0x38 bytes each
static u32 FLIPS = 0xc32898;   // ups::S.flips: the number of the frame being drawn (a camera's tag) ...
static u32 CAM_OFS = 0xc32828;   // ... plus this test offset
static u32 CLASSES = 0x5ae360;   // -> be32[]: the game's object managers by class; 1: the placed objects
#define CHECKPOINT port_at(0x5c9400)     // -> the save data buffer (levelmenu.c)
#define START_NAME port_at(0x5c6d00)
static u32 LIGHTS = 0x5ae848;   // -> be32: the game's light manager (class 6); its list holds one manager per loaded level

struct Tex { ID3D12Resource* res; D3D12_RESOURCE_STATES* state; u32 fmt; };
struct Cam { u64 tag; float pos[3], back[3], tan_x, area, tan_y, zn, zf; };
static_assert(sizeof(Cam) == 0x38, "the port's camera record");
typedef bool (*UpscaleFn)(ID3D12GraphicsCommandList*, Tex*, Tex*, u32, u32, u32, u32);

static UpscaleFn g_upscale;
static u8* g_exe;
static wchar_t g_dir[1024];

// what the shaders get (graphics.hlsl K): whole rows of four
struct K {
    float size[4];                                  // render width, height, 1 / them
    float tan_x, tan_y, zn, zf;
    float right[3], frame, up[3], debug, fwd[3], split;
    float sun[3], sun_len;                          // in the camera's axes (x right, y up, z forward)
    float ao, gi, shadow, reflect;
    float bloom, contrast, saturation, exposure;
    float radius, relight, fade, rt;                // rt 1: ray traced
    float vignette, torches, haze, lights;
    float back[3][4];                               // a point of this frame's camera space in the last frame's
    float last_tan[2], keep, sun_size;              // keep 0: the last frame shows another place
    float sun_color[3], albedo_gain;
    float ambient[3], sky_light;
    float base, detail, shine, shafts;
    float glow, fresh, wet, sharp;
    float eye[3], fine;
    float quality, metal, polish, key;              // key: how bright a picture of this place should be on average
    float base_sun[3], time;                        // where the sun stands before it was turned (camera's axes); seconds
    float fog, dof, motion, rim;
    float bars, balance[3];                         // balance: the new light's colour turned toward the game's (read_match)
    float materials, leaves, new_sky, clouds;       // materials: metal trim, water, leaves told by their texture; leaves: sun through them; new_sky: how much of the new sky shows; clouds: how many
    float mist, rain, surface, closeup;             // mist: low drifting fog over the ground; rain: streaks and ripples where the level is wet; surface: depth of stone and wood (shapes, cracks, self-shadow); closeup: fine material detail on stone, wood, metal, skin and cloth up close
    float lit_gain, preset, fog_bright, fog_tint;   // see shared.hlsl
    float blacks, glare, fog_cap, body_light;       // see shared.hlsl
    float lamp_size, fog_height, ripples, upscale;  // see shared.hlsl
    float gold, water, bold, place;                 // (place: counts the places, so that rtx.hlsl's cells of one are not taken for the next one's) see shared.hlsl
    float lift, gamma, gain, warmth;                // see shared.hlsl
    float halation, streaks, film_grain, indoor;   // see shared.hlsl
    float fixed, expose, rescale, trim;             // an area's own light (areas.ini), see shared.hlsl
    float adapt, darkest, brightest, fire_cap;
    float sky_fill[3], sky_own;
    float sky_low[3], hours, sky_high[3], sunset;   // (hours: 0 the story's own time, else 1 + how much the stars show; see the clock)
    float shade_tint[3], by_night, light_tint[3], heaven;
    float flash, flash_now, bolt_side, bolt_seed;   // the storm: a lightning's light, the same as 0..1, where it strikes (radians round the compass), its shape
    float eclipse, moon_off, blood, shown;      // the omens: how dark the eclipse has made it, where the moon stands before the sun (in the sun's radii; 9: no eclipse), how red the moon is
    float thrift, thrift_pad[3];                    // 0..1: how many bounce rays are left out because the card falls behind (steady)
};
static K g_k;
static float g_sun[3] = {0.45f, 0.8f, 0.4f};
static bool g_on = true;      // F6
static float g_match = 0.6f;   // graphics.ini match=: how far the new light's colour turns toward the game's (read_match)
static float g_track_min = 0.6f, g_track_max = 1.8f, g_track_time = 1.5f;   // graphics.ini track_min/max/time: the brightness factor's range, and how many seconds it takes to follow
static float g_use = 1;       // graphics.ini on=
static float g_rtx = 1, g_level_sun = 1, g_flicker = 1, g_sunlight = 1, g_moonlight = 1, g_torches = 1, g_magic = 1, g_wet = 1, g_rain = 0, g_floors = 1, g_sun_high = 2, g_sun_size = 0.015f, g_moon_size = 0.045f;
static bool g_moon;
// an area's light sheet (areas.ini; places.ini may say otherwise). expose 0: the area has none, the light is found while playing, as before
static float g_areas = 1, g_is_moon, g_sun_side, g_sun_up = 35, g_sun_power = 1, g_expose, g_change = 1, g_fire_reach = 1, g_fire_far = 2500;
static float g_sun_tint[3] = {1, 1, 1}, g_sky_tint[3] = {0.6f, 0.8f, 1}, g_fire_tint[3] = {1, 0.43f, 0.14f}, g_aim[3] = {5, 18, 80};
static float g_hour, g_day_minutes;          // graphics.ini hour= and day_minutes=: see the clock
static float g_hour_side = 1000;              // where the clock's sun stands at noon and the moon at midnight, in degrees (1000: at the area's sun_side)
static float g_storm = 1, g_thunder = 0.6f;   // graphics.ini storm= and thunder=: see Storm
static float g_steady = 1;                   // graphics.ini steady=: fewer bounce rays while the card falls behind 60 pictures a second
static float g_free[6];                      // how much open sky there is at five spots of the picture, and at the sun or moon itself (rtx.hlsl suns)
static float g_omens = 1;                    // graphics.ini omens=: see Hours::omen
static float g_sun_turn, g_sun_stands;       // what the clock adds to the area's sun side, and how high the sun or moon is then
struct Placed { float pos[3], range, color[3], power, size, flicker; };       // a lamp set by hand: lamp = x y z reach #colour power size flicker
static Placed g_placed[16]; static int g_nplaced;

enum { HDR, DEPTH, NORMAL, GI, GI2, RAY, RAY2, ALBEDO, FACE, WAY, WAY2, AIR, AIR2, LIT, GAIN0, GAIN1, SKY0, SKY1, SUNS, PIC, SOFT0, SOFT1, PAST_C0, PAST_C1, PAST_D0, PAST_D1, PAST_A0, PAST_A1, PAST_B0, PAST_B1, PAST_N0, PAST_N1, FOUND0, FOUND1, WORTH0, WORTH1, B0, B1, B2, B3, B4, B5, B6, U0, U1, U2, U3, U4, U5, NTEX };
enum { P_PREP, P_NORMAL, P_GI, P_BLUR_X, P_BLUR_Y, P_RAY, P_DOWN0, P_DOWN, P_UP, P_FINAL, P_PAST, P_SMOOTH, P_LIT, P_METER, P_TRACE, P_SHARE, P_SUNS, P_LENS, P_SOFT, P_SOFT2, NPASS };
static const char* const ENTRY[NPASS] = {"prep", "normals", "gi", "blur_x", "blur_y", "rays", "bright", "half_size", "add_up", "final", "past", "smooth", "lit", "measure", "trace", "share", "suns", "lens", "soft", "soft_even"};
static const DXGI_FORMAT F16 = DXGI_FORMAT_R16G16B16A16_FLOAT;
static DXGI_FORMAT format_of(int i) { return i == DEPTH ? DXGI_FORMAT_R32_FLOAT : i == SUNS || i >= FOUND0 && i <= WORTH1 ? DXGI_FORMAT_R32G32B32A32_FLOAT : F16; }
#define SRVS 13         // textures of one pass
#define RING 8          // frames a descriptor stays untouched (the port has at most 4 in flight)
#define PASSES 40       // at most, per frame
#define PART (PASSES * SRVS + MAX_SHAPES)   // descriptors of a frame: the passes' textures, then the caught shapes'
#define PARTS_AT (KEPT_AT + KEPT_SHAPES)    // before them the remembered shapes' textures
#define HEAP (PARTS_AT + RING * PART)

static ID3D12Device* g_dev;
static ID3D12RootSignature* g_root;
static ID3D12DescriptorHeap *g_srv, *g_rtv;
static UINT g_srv_inc, g_rtv_inc;
static ID3D12Resource* g_tex[NTEX];
static D3D12_RESOURCE_STATES g_state[NTEX];
static u32 g_w, g_h;
static u64 g_frame;
struct Pipes { ID3D12PipelineState* p[NPASS]; DXGI_FORMAT out; };
static Pipes* volatile g_pipes;
static volatile LONG g_busy;
static DXGI_FORMAT g_out;
struct Grave { u64 at; IUnknown* what; };
static std::vector<Grave> g_grave;

static void bury(IUnknown* p) { if (p) g_grave.push_back({g_frame + 16, p}); }

// ---------------------------------------------------------------- files
static u64 stamp_of(const wchar_t* name) {
    wchar_t path[1024];
    WIN32_FILE_ATTRIBUTE_DATA a;
    _snwprintf_s(path, 1024, _TRUNCATE, L"%s\\%s", g_dir, name);
    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &a)) return 0;
    return (u64)a.ftLastWriteTime.dwHighDateTime << 32 | a.ftLastWriteTime.dwLowDateTime;
}

static const char* level_name();
// resolution: at least this share of the window's size is what the game (and the rays) draw, whatever UpscaleMode in the port's
// settings.ini says ("Performance" is half: a 540p picture on a 1080p screen, soft in every texture). Its table of window size over
// drawn size (Native, Quality, Balanced, Performance, Ultra Performance) is turned in memory; no file of the port is touched
static float g_sunlit = 0;      // the share of the view the sun reaches where it stands now
static float g_res = 0, g_day = 1.35f;      // (daylight: how much brighter than the game a sunlit place may be: the makers' picture was made for a 2005 television)
static u32 RATIOS = 0x5ed520;   // ups::kFsrRatio, float[5]
static int g_win_h;                      // the window's height, once known
static void apply_resolution() {
    static const float MADE[5] = {1, 1.5f, 1.7f, 2, 3};
    static float done = 0;
    static int fits = -1, done_h;
    float* t = (float*)(g_exe + RATIOS);
    if (g_res == done && g_win_h == done_h) return;
    // (an even number of rows: at 1114x627 a thin dark line lay across every floor. The port rounds up)
    float r = g_res;
    if (r > 0 && r < 1 && g_win_h > 200) r = (2 * floorf(g_win_h * r / 2 + 0.5f) - 0.3f) / g_win_h;
    if (fits < 0) fits = !memcmp(t, MADE, sizeof MADE);
    done = g_res; done_h = g_win_h;
    DWORD old;
    if (!fits || !VirtualProtect(t, sizeof MADE, PAGE_READWRITE, &old)) { mlog("graphics: resolution= not possible with this game file\n"); return; }
    for (int i = 0; i < 5; i++) t[i] = r > 0 && MADE[i] > 1 / r ? 1 / r : MADE[i];
    VirtualProtect(t, sizeof MADE, old, &old);
    mlog("graphics: drawn at %.0f %% of the window's size at least\n", g_res * 100);
}
// graphics.ini, then areas.ini (made by tools/areas.py: every area's own light) and places.ini (the graphics menu's, and by hand) beside it:
// [Level] sections whose lines count in that level only, [Level:Area] in that area of it only. An area is a group of cameras as the game's makers named it
enum { SLIDES, JUMPS, BY_STOPS };       // how a knob goes from one area's value to the next one's
struct Knob { const char* name; float* to; float lo, hi; int how = SLIDES, n = 1; };      // n 3: a colour (#rrggbb, or three numbers)
static const Knob* g_knobs;
static int g_nknobs;
static float g_goal[200][3], g_made[200][3];       // where each knob is going; what it is when no file names it
// preset=1/2/3 (graphics.ini or places.ini): Faithful (close to the game as it was, cleaner), Remaster (the default look),
// Cinematic (deeper, moodier, more glow and air). It sets these knobs; a knob written after it in the ini overrides it
static const struct { const char* key; float v[3]; } PRESETS[] = {
    {"match", {0.85f, 0.35f, 0.3f}}, {"saturation", {1.0f, 1.25f, 1.3f}}, {"contrast", {0.7f, 0.7f, 0.75f}}, {"blacks", {0.9f, 0.8f, 0.9f}},
    {"bloom", {0.3f, 0.6f, 0.9f}}, {"glare", {0.8f, 1, 1.3f}}, {"fog_cap", {0.5f, 0.6f, 0.7f}}, {"sharp", {0.45f, 0.4f, 0.4f}},
    {"vignette", {0.1f, 0.25f, 0.4f}}, {"sky", {0.4f, 0.7f, 0.9f}}, {"clouds", {0.6f, 1, 1.2f}}, {"mist", {0.5f, 0.5f, 0.9f}}, {"haze", {0.8f, 0.5f, 0.8f}},
    {"shafts", {0.8f, 1.5f, 2}}, {"closeup", {0.75f, 1, 1.25f}}, {"surface", {0.75f, 1, 1.25f}}, {"reflections", {0.7f, 1, 1.15f}},
    {"halation", {0, 0.5f, 1}}, {"streaks", {0, 0.4f, 0.8f}}, {"filmgrain", {0, 0.25f, 0.5f}}, {"focus", {0, 0, 0.35f}}, {"motionblur", {0, 0, 0.12f}}, {"rim", {0.7f, 1, 1.3f}}, {"skylight", {0.9f, 2.2f, 2}}, {"daylight", {1, 1.35f, 1.3f}}, {"fog_bright", {0.85f, 0.7f, 0.65f}}, {"lamp_size", {0.8f, 1, 1.25f}}, {"fog_height", {2500, 1500, 1100}}, {"bold", {0, 1, 1.2f}}};
// ---- the areas
struct Area { std::string level, name; float ball[4]; std::vector<std::string> cams; };
static std::vector<Area> g_area_list;
static const Area* g_area;              // where the hero is now (NULL: not known)
static u32 HERO_CAM = 0x88b670, CAM_NAME = 0x7a8, LEVEL_SLOTS = 0x88bff0, SLOT_FLAGS = 0x68;       // the pointer to the hero's camera, its volume's name; the two level slots
static u32 be(u32 a);
static bool camera_name(char* out) {
    out[0] = 0;
    __try { const u32 c = _byteswap_ulong(*(u32*)(g_exe + HERO_CAM)); if (c) { memcpy(out, (char*)(u64)(c + CAM_NAME), 23); out[23] = 0; } } __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; }
    return out[0] && _stricmp(out, "None") && _stricmp(out, "default");
}
static void loaded_levels(char out[2][16]) {
    for (int i = 0; i < 2; i++) {
        out[i][0] = 0;
        __try { const u32 l = _byteswap_ulong(*(u32*)(g_exe + LEVEL_SLOTS + 4 * i)); if (l && be(l + SLOT_FLAGS)) { memcpy(out[i], (char*)(u64)l, g_two ? 15 : 10); out[i][15] = 0; } } __except (EXCEPTION_EXECUTE_HANDLER) { out[i][0] = 0; }
    }
}
static const char* level_here() { return g_area ? g_area->level.c_str() : level_name(); }
// true: another area. A name must stand for 0.4 s (cameras hand over to and fro at a border), but counts at once where the picture cuts
static float g_at[3];          // the camera's place in the world
static const Area* g_next; static char g_next_cam[24];
static bool find_area(bool cut) {
    static u64 since; const Area*& next = g_next; char (&was)[24] = g_next_cam;
    char cam[24], lv[2][16];
    if (g_area_list.empty()) { next = NULL; was[0] = 0; const bool had = g_area != NULL; g_area = NULL; return had; }
    if (camera_name(cam) && strcmp(cam, was)) {
        strcpy_s(was, cam); loaded_levels(lv);
        const Area* found = NULL; float best = -1;
        for (const Area& a : g_area_list) {
            if (_stricmp(a.level.c_str(), lv[0]) && _stricmp(a.level.c_str(), lv[1])) continue;
            for (const std::string& c : a.cams) if (!_strnicmp(c.c_str(), cam, 19)) {           // (two levels may use one name: the one whose place this is)
                float d = 0; for (int i = 0; i < 3; i++) d += (g_at[i] - a.ball[i]) * (g_at[i] - a.ball[i]);
                const float worth = (&a == g_area ? 2.f : 1.f) + (d < a.ball[3] * a.ball[3] ? 4 : 0) + (!_stricmp(a.level.c_str(), level_name()) ? 0.5f : 0);
                if (worth > best) { best = worth; found = &a; }
                break;
            }
        }
        if (found != next) { next = found; since = GetTickCount64(); }
    }
    if (next) {                                                           // (the level is gone and the new one has no camera of its own yet: do not keep the old light)
        loaded_levels(lv);
        if (_stricmp(next->level.c_str(), lv[0]) && _stricmp(next->level.c_str(), lv[1])) { next = NULL; was[0] = 0; }
    }
    if (!next) {                                                          // (no camera known here: the smallest area around, unless there is one already)
        loaded_levels(lv);
        const bool still = g_area && (!_stricmp(g_area->level.c_str(), lv[0]) || !_stricmp(g_area->level.c_str(), lv[1]));
        if (still) return false;
        const Area* found = NULL;
        for (const Area& a : g_area_list) {
            if (_stricmp(a.level.c_str(), lv[0]) && _stricmp(a.level.c_str(), lv[1])) continue;
            float d = 0; for (int i = 0; i < 3; i++) d += (g_at[i] - a.ball[i]) * (g_at[i] - a.ball[i]);
            if (d < a.ball[3] * a.ball[3] && (!found || a.ball[3] < found->ball[3])) found = &a;
        }
        if (found == g_area) return false;
        g_area = found; return true;
    }
    if (next == g_area || (g_area && !cut && GetTickCount64() - since < 400)) return false;
    g_area = next;
    return true;
}
struct Text { u64 stamp = 1; std::vector<std::string> lines; };       // a file as last read: areas.ini is long, and read again at every border
static const Text& text_of(int which) {
    static Text T[3];
    static const wchar_t* const NAME[3] = {L"graphics.ini", L"areas.ini", L"places.ini"};
    static wchar_t own[1024]; static const bool test = GetEnvironmentVariableW(L"GOWC_INI", own, 1024) != 0;       // (tests have their own)
    wchar_t path[1024]; WIN32_FILE_ATTRIBUTE_DATA d;
    _snwprintf_s(path, 1024, _TRUNCATE, L"%s\\%s", g_dir, NAME[which]);
    if (test) {
        wcscpy_s(path, own);
        wchar_t *c1 = wcsrchr(path, L'\\'), *c2 = wcsrchr(path, L'/'), *cut = c1 > c2 ? c1 : c2;
        if (which && cut) wcscpy_s(cut + 1, 1024 - (cut + 1 - path), NAME[which]);
    }
    Text& t = T[which];
    const u64 now = GetFileAttributesExW(path, GetFileExInfoStandard, &d) ? (u64)d.ftLastWriteTime.dwHighDateTime << 32 | d.ftLastWriteTime.dwLowDateTime : 0;
    if (now == t.stamp) return t;
    t.stamp = now; t.lines.clear();
    if (which == 1) { g_area = g_next = NULL; g_next_cam[0] = 0; g_area_list.clear(); }
    FILE* f = now ? _wfsopen(path, L"r", _SH_DENYNO) : NULL;
    if (!f) return t;
    static char line[4096];
    while (fgets(line, sizeof line, f)) {
        size_t n = strlen(line), i = 0;
        while (n && (u8)line[n - 1] <= ' ') line[--n] = 0;
        while (line[i] == ' ' || line[i] == '\t') i++;
        if (!line[i] || line[i] == ';') continue;
        if (which == 1) {
            char l[32], a[64], *tok, *rest;
            if (sscanf_s(line + i, "[%31[^]:]:%63[^]]", l, 32u, a, 64u) == 2) g_area_list.push_back({l, a, {0, 0, 0, 0}, {}});
            else if (!strncmp(line + i, "cams =", 6)) { if (!g_area_list.empty()) for (tok = strtok_s(line + i + 6, " ", &rest); tok; tok = strtok_s(NULL, " ", &rest)) g_area_list.back().cams.push_back(tok); continue; }
            else if (!strncmp(line + i, "ball =", 6)) { if (!g_area_list.empty()) { float* b = g_area_list.back().ball; sscanf_s(line + i + 6, "%f %f %f %f", b, b + 1, b + 2, b + 3); } continue; }
        }
        t.lines.push_back(line + i);
    }
    fclose(f);
    if (which == 1) mlog("graphics: areas.ini: %d areas\n", (int)g_area_list.size());
    return t;
}
// one, two or three numbers, or #rrggbb as light values. How many came
static int numbers(const char* s, float* v) {
    while (*s == ' ') s++;
    u32 c;
    if (*s == '#') { if (sscanf_s(s + 1, "%6x", &c) != 1) return 0; for (int i = 0; i < 3; i++) v[i] = powf((c >> (16 - 8 * i) & 255) / 255.f, 2.2f); return 3; }
    const int n = sscanf_s(s, "%f %f %f", v, v + 1, v + 2);
    return n < 0 ? 0 : n;
}
static void read_ini(bool jump) {
    static const Knob F[] = {
        {"areas", &g_areas, 0, 1, JUMPS}, {"moon", &g_is_moon, 0, 1, JUMPS}, {"sun_side", &g_sun_side, -360, 360, JUMPS}, {"hour_side", &g_hour_side, -360, 1000, JUMPS}, {"sun_up", &g_sun_up, -10, 90, JUMPS}, {"sun_color", g_sun_tint, 0, 4, SLIDES, 3}, {"sun_power", &g_sun_power, 0, 20},
        {"sky_color", g_sky_tint, 0, 4, SLIDES, 3}, {"sky_low", g_k.sky_low, 0, 4, SLIDES, 3}, {"sky_high", g_k.sky_high, 0, 4, SLIDES, 3}, {"expose", &g_expose, 0, 200, BY_STOPS}, {"trim", &g_k.trim, 0.05f, 20, BY_STOPS}, {"adapt", &g_k.adapt, 0, 3},
        {"darkest", &g_k.darkest, 0, 1}, {"brightest", &g_k.brightest, 0.2f, 50}, {"aim", g_aim, 0.1f, 100, SLIDES, 3}, {"change", &g_change, 0.05f, 10, JUMPS}, {"fire_color", g_fire_tint, 0, 4, SLIDES, 3}, {"fire_reach", &g_fire_reach, 0.2f, 4}, {"fire_far", &g_fire_far, 200, 20000}, {"fire_cap", &g_k.fire_cap, 1, 50},
        {"shade_tint", g_k.shade_tint, 0, 4, SLIDES, 3}, {"light_tint", g_k.light_tint, 0, 4, SLIDES, 3},
        {"ao", &g_k.ao, 0, 2}, {"bounce", &g_k.gi, 0, 4}, {"shadows", &g_k.shadow, 0, 1}, {"shadow_length", &g_k.sun_len, 5, 400},
        {"reflections", &g_k.reflect, 0, 2}, {"bloom", &g_k.bloom, 0, 2}, {"contrast", &g_k.contrast, 0, 1},
        {"saturation", &g_k.saturation, 0, 2}, {"exposure", &g_k.exposure, 0.2f, 4}, {"radius", &g_k.radius, 5, 300},
        {"relight", &g_k.relight, 0, 1}, {"fade", &g_k.fade, 100, 10000}, {"vignette", &g_k.vignette, 0, 1},
        {"on", &g_use, 0, 1, JUMPS}, {"resolution", &g_res, 0, 1, JUMPS}, {"daylight", &g_day, 0.5f, 3}, {"debug", &g_k.debug, 0, 20, JUMPS}, {"split", &g_k.split, 0, 1, JUMPS},
        {"rtx", &g_rtx, 0, 1, JUMPS}, {"torches", &g_torches, 0, 8}, {"flicker", &g_flicker, 0, 4}, {"magic", &g_magic, 0, 8}, {"sunlight", &g_sunlight, 0, 8}, {"moonlight", &g_moonlight, 0, 8},
        {"skylight", &g_k.sky_light, 0, 8}, {"glow", &g_k.glow, 0, 8}, {"painted", &g_k.base, 0, 1}, {"relief", &g_k.detail, 0, 4}, {"wet", &g_wet, 0, 2}, {"sharp", &g_k.sharp, 0, 2}, {"grain", &g_k.fine, 0, 2}, {"shine", &g_k.shine, 0, 4}, {"shafts", &g_k.shafts, 0, 8}, {"haze", &g_k.haze, 0, 4}, {"sun_size", &g_sun_size, 0, 0.3f}, {"moon_size", &g_moon_size, 0, 0.3f},
        {"quality", &g_k.quality, 1, 4, JUMPS}, {"fog", &g_k.fog, 0, 4}, {"focus", &g_k.dof, 0, 2}, {"motionblur", &g_k.motion, 0, 2}, {"rim", &g_k.rim, 0, 4}, {"bars", &g_k.bars, 0, 1, JUMPS}, {"halation", &g_k.halation, 0, 3}, {"streaks", &g_k.streaks, 0, 3}, {"filmgrain", &g_k.film_grain, 0, 3}, {"indoor", &g_k.indoor, 0, 1}, {"match", &g_match, 0, 1}, {"materials", &g_k.materials, 0, 2}, {"leaves", &g_k.leaves, 0, 3}, {"sky", &g_k.new_sky, 0, 1}, {"clouds", &g_k.clouds, 0, 2}, {"mist", &g_k.mist, 0, 3}, {"surface", &g_k.surface, 0, 2}, {"closeup", &g_k.closeup, 0, 2}, {"rain", &g_rain, 0, 2}, {"metal", &g_k.metal, 0, 2}, {"floors", &g_floors, 0, 2}, {"albedo_gain", &g_k.albedo_gain, 0.2f, 4}, {"level_sun", &g_level_sun, 0, 1}, {"blacks", &g_k.blacks, 0, 2}, {"glare", &g_k.glare, 0, 4}, {"fog_cap", &g_k.fog_cap, 0, 1}, {"body_light", &g_k.body_light, 0, 2}, {"fog_bright", &g_k.fog_bright, 0, 2}, {"fog_tint", &g_k.fog_tint, -1, 1}, {"lamp_size", &g_k.lamp_size, 0, 3}, {"fog_height", &g_k.fog_height, 0, 20000}, {"ripples", &g_k.ripples, 0, 3}, {"gold", &g_k.gold, 0, 2}, {"bold", &g_k.bold, 0, 1.5f}, {"lift", &g_k.lift, -0.1f, 0.1f}, {"gamma", &g_k.gamma, 0.5f, 2}, {"gain", &g_k.gain, 0.5f, 2}, {"warmth", &g_k.warmth, -1, 1}, {"water", &g_k.water, 0, 2}, {"track_min", &g_track_min, 0.2f, 1}, {"track_max", &g_track_max, 1, 4}, {"track_time", &g_track_time, 0.1f, 10},
        {"hour", &g_hour, 0, 24, JUMPS}, {"day_minutes", &g_day_minutes, 0, 1440, JUMPS}, {"storm", &g_storm, 0, 2, JUMPS}, {"thunder", &g_thunder, 0, 1, JUMPS}, {"omens", &g_omens, 0, 2, JUMPS}, {"steady", &g_steady, 0, 1, JUMPS},
        {"sun_high", &g_sun_high, 0.2f, 20}, {"sun_x", &g_sun[0], -1, 1}, {"sun_y", &g_sun[1], 0.05f, 1}, {"sun_z", &g_sun[2], -1, 1}};
    static_assert(sizeof F / sizeof F[0] <= 200, "g_goal");
    static float had[200][3];
    const bool first = !g_knobs;
    g_knobs = F; g_nknobs = (int)(sizeof F / sizeof F[0]);
    for (int i = 0; i < g_nknobs; i++) { if (first) memcpy(g_made[i], F[i].to, 4 * F[i].n); memcpy(had[i], F[i].to, 4 * F[i].n); memcpy(F[i].to, g_made[i], 4 * F[i].n); }
    g_nplaced = 0; g_k.preset = 0;
    text_of(1);                                                           // (it says which areas there are)
    int used = 0;
    // the files' order: graphics.ini; the level in places.ini, then in areas.ini; the area in areas.ini, then in places.ini (what the menu keeps). The last word wins
    static const struct { int file; bool area; } PASS[5] = {{0, false}, {2, false}, {1, false}, {1, true}, {2, true}};
    for (auto& p : PASS) {
        const char* here = level_here();
        if ((p.file == 1 && (g_areas < 0.5f || g_k.preset == 1)) || (p.area && !g_area)) continue;
        bool mine = !p.file;
        for (const std::string& l : text_of(p.file).lines) {
            char sec[96], key[64]; float v[3]; int at = 0;
            if (l[0] == '[') {                                            // [Olymp01] that level; [Olymp*] every level whose name starts so; [Olymp01:Cams] an area of it
                if (sscanf_s(l.c_str(), "[%95[^]]", sec, 96u) != 1) continue;
                char* area = strchr(sec, ':');
                if (area) *area++ = 0;
                const size_t n = strlen(sec);
                mine = p.file && here[0] && (area != NULL) == p.area && (n && sec[n - 1] == '*' ? !_strnicmp(sec, here, n - 1) : !_stricmp(sec, here)) && (!area || !_stricmp(area, g_area->name.c_str()));
                continue;
            }
            if (!mine || sscanf_s(l.c_str(), "%63[a-z_] = %n", key, 64u, &at) != 1 || !at) continue;
            const char* rest = l.c_str() + at;
            if (!strcmp(key, "lamp")) {
                Placed q = {{0, 0, 0}, 300, {1, 0.43f, 0.14f}, 1, 8, 0}; char c[16] = "";
                if (g_nplaced < 16 && sscanf_s(rest, "%f %f %f %f %15s %f %f %f", q.pos, q.pos + 1, q.pos + 2, &q.range, c, 16u, &q.power, &q.size, &q.flicker) >= 5 && numbers(c, q.color) == 3 && q.range > 1 && q.range < 20000) g_placed[g_nplaced++] = q;
                continue;
            }
            const int n = numbers(rest, v);
            if (n && !strcmp(key, "preset")) {
                const int k = (int)(v[0] + 0.5f);
                g_k.preset = (float)k;
                if (k >= 1 && k <= 3) for (auto& q : PRESETS) for (auto& e : F) if (!strcmp(q.key, e.name)) *e.to = q.v[k - 1];
                used += p.file > 0;
            } else for (auto& e : F) if (n >= e.n && !strcmp(key, e.name)) { for (int i = 0; i < e.n; i++) e.to[i] = v[i] < e.lo ? e.lo : v[i] > e.hi ? e.hi : v[i]; used += p.file > 0; }
        }
    }
    if (g_areas < 0.5f || g_k.preset == 1) g_expose = 0;
    g_nknobs = (int)(sizeof F / sizeof F[0]);
    for (int i = 0; i < g_nknobs; i++) { memcpy(g_goal[i], F[i].to, 4 * F[i].n); if (!first && !jump && F[i].how != JUMPS) memcpy(F[i].to, had[i], 4 * F[i].n); }
    static std::string said;
    const std::string where = std::string(level_here()) + (g_area ? ":" + g_area->name : "");
    if (said != where) { said = where; mlog("graphics: places.ini: %d line(s) for %s\n", used, level_name()[0] ? level_name() : "(no level yet)"); mlog("graphics: area %s\n", where.c_str()); }
}
// from one area's light to the next one's: within `change` seconds; at once where the picture cuts
static void slide(bool cut) {
    static u64 was; const u64 now = GetTickCount64();
    const float k = cut ? 1 : 1 - expf(-3 * fminf((now - was) * 0.001f, 0.1f) / g_change);
    was = now;
    for (int i = 0; i < g_nknobs; i++) for (int j = 0; j < g_knobs[i].n; j++) {
        float& v = g_knobs[i].to[j]; const float to = g_goal[i][j];
        if (v == to) continue;
        if (k == 1 || fabsf(v - to) < 1e-4f * (1 + fabsf(to)) || g_knobs[i].how == JUMPS) v = to;
        else if (g_knobs[i].how == BY_STOPS) v = v > 0 && to > 0 ? v * powf(to / v, k) : to;
        else v += (to - v) * k;
    }
}
extern "C" const char* graphics_level() { return level_here(); }
extern "C" const char* graphics_area() { static char s[96]; if (!g_area || !g_expose) return ""; _snprintf_s(s, 96, _TRUNCATE, "%s:%s", g_area->level.c_str(), g_area->name.c_str()); return s; }   // (for the graphics menu)
extern "C" int graphics_value(const char* key, float* v) {              // the value in use now (presets and places counted)
    if (!strcmp(key, "preset")) { *v = g_k.preset; return g_k.preset >= 1; }
    for (int i = 0; i < g_nknobs; i++) if (!strcmp(g_knobs[i].name, key)) { *v = g_goal[i][0]; return 1; }
    return 0;
}

// ---------------------------------------------------------------- shaders, made on their own thread
static bool read_blob(const wchar_t* name, ID3DBlob** out) {
    wchar_t path[1024];
    _snwprintf_s(path, 1024, _TRUNCATE, L"%s\\%s", g_dir, name);
    return SUCCEEDED(D3DReadFileToBlob(path, out));
}
static DWORD WINAPI make_pipes(void*) {
    wchar_t path[1024];
    _snwprintf_s(path, 1024, _TRUNCATE, L"%s\\graphics.hlsl", g_dir);
    ID3DBlob *vs = NULL, *err = NULL;
    Pipes* n = (Pipes*)calloc(1, sizeof(Pipes));
    n->out = g_out;
    HRESULT hr = D3DCompileFromFile(path, NULL, D3D_COMPILE_STANDARD_FILE_INCLUDE, "vs", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vs, &err);
    for (int i = 0; SUCCEEDED(hr) && i < NPASS; i++) {
        ID3DBlob *ps = NULL, *vs6 = NULL;
        if (err) { err->Release(); err = NULL; }
        if (i == P_TRACE || i == P_SHARE || i == P_SUNS) {            // (made by build.bat from rtx.hlsl: Windows' own compiler knows no rays)
            if (!rtx_ready()) continue;
            ID3DBlob* cs = NULL;
            if (i == P_TRACE && read_blob(L"rtx_cs.cso", &cs)) { rtx_normals(cs->GetBufferPointer(), cs->GetBufferSize()); cs->Release(); }
            if (!read_blob(L"rtx_vs.cso", &vs6) || !read_blob(i == P_SHARE ? L"rtx_share.cso" : i == P_SUNS ? L"rtx_suns.cso" : L"rtx_ps.cso", &ps)) { mlog("graphics: no rtx_vs.cso / rtx_ps.cso: no ray tracing\n"); if (vs6) vs6->Release(); continue; }
        } else hr = D3DCompileFromFile(path, NULL, D3D_COMPILE_STANDARD_FILE_INCLUDE, ENTRY[i], "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &ps, &err);
        if (FAILED(hr)) break;
        ID3DBlob* v = vs6 ? vs6 : vs;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d = {};
        d.pRootSignature = g_root;
        d.VS = {v->GetBufferPointer(), v->GetBufferSize()};
        d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        // the picture's alpha is a mask the game uses later: it is left as it was
        for (auto& b : d.BlendState.RenderTarget) b.RenderTargetWriteMask = i == P_FINAL ? 7 : 15;
        d.SampleMask = ~0u;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.NumRenderTargets = i == P_PREP || i == P_METER ? 2 : i == P_SMOOTH ? 4 : i == P_PAST ? 5 : i == P_TRACE ? 8 : i == P_SHARE ? 2 : 1;
        for (UINT k = 0; k < d.NumRenderTargets; k++) d.RTVFormats[k] = F16;
        if (i == P_FINAL) d.RTVFormats[0] = n->out;
        if (i == P_PREP) d.RTVFormats[1] = format_of(DEPTH);
        if (i == P_PAST) d.RTVFormats[2] = format_of(PAST_N0);
        if (i == P_SUNS) d.RTVFormats[0] = format_of(SUNS);
        if (i == P_TRACE) d.RTVFormats[6] = d.RTVFormats[7] = format_of(FOUND0);
        d.SampleDesc.Count = 1;
        HRESULT h = g_dev->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&n->p[i]));
        ps->Release();
        if (vs6) vs6->Release();
        if (FAILED(h)) { mlog("graphics: no pipeline for %s (%08lx)\n", ENTRY[i], h); if (i != P_TRACE && i != P_SHARE && i != P_SUNS) hr = h; }
    }
    if (FAILED(hr)) {
        mlog("graphics: shaders not usable (%08lx): %.700s\n", hr, err ? (const char*)err->GetBufferPointer() : "");
        for (auto p : n->p) if (p) p->Release();
        free(n);
    } else {
        mlog("graphics: shaders ready%s\n", n->p[P_TRACE] ? ", with ray tracing" : "");
        Pipes* old = (Pipes*)InterlockedExchangePointer((void* volatile*)&g_pipes, n);
        if (old) { Sleep(1000); for (auto p : old->p) if (p) p->Release(); free(old); }   // (frames still using them are done by then)
    }
    if (err) err->Release();
    if (vs) vs->Release();
    InterlockedExchange(&g_busy, 0);
    return 0;
}

static ID3D12Resource* g_up;       // the frames' constants and lights
static u8* g_up_at;
static u32 g_up_used;
#define UP_PART (64 * 1024)
static void* up(u32 n, D3D12_GPU_VIRTUAL_ADDRESS* gpu) {
    u32 at = (u32)(g_frame % RING) * UP_PART + g_up_used;
    g_up_used += (n + 255) & ~255u;
    *gpu = g_up->GetGPUVirtualAddress() + at;
    return g_up_at + at;
}

static bool init(ID3D12GraphicsCommandList* cl) {
    if (FAILED(cl->GetDevice(IID_PPV_ARGS(&g_dev)))) return false;
    D3D12_DESCRIPTOR_RANGE r = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, SRVS, 0, 0, 0}, all = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, HEAP, 0, 2, 0};
    D3D12_ROOT_PARAMETER p[10] = {};
    p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    p[1].ParameterType = p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    p[1].DescriptorTable = {1, &r};
    p[2].DescriptorTable = {1, &all};                      // the caught shapes' textures
    p[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    p[3].Constants = {1, 0, 4};                            // the first texture's size, the pass's step
    for (int i = 4; i < 9; i++) { p[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[i].Descriptor = {(UINT)(i - 4), 1}; }   // rtx.hlsl: scene, shapes, vertices, lights, directions
    p[9].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV; p[9].Descriptor = {0, 1};      // rtx.hlsl: the light remembered per place
    D3D12_STATIC_SAMPLER_DESC s[2] = {};
    for (int i = 0; i < 2; i++) {
        s[i].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        s[i].AddressU = s[i].AddressV = s[i].AddressW = i ? D3D12_TEXTURE_ADDRESS_MODE_WRAP : D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        s[i].MaxLOD = 100;
        s[i].ShaderRegister = i;
    }
    D3D12_ROOT_SIGNATURE_DESC rd = {10, p, 2, s, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ID3DBlob *b = NULL, *e = NULL;
    if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &b, &e))) return false;
    HRESULT hr = g_dev->CreateRootSignature(0, b->GetBufferPointer(), b->GetBufferSize(), IID_PPV_ARGS(&g_root));
    b->Release();
    D3D12_DESCRIPTOR_HEAP_DESC sh = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, HEAP, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    D3D12_DESCRIPTOR_HEAP_DESC rh = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, NTEX + 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    if (FAILED(hr) || FAILED(g_dev->CreateDescriptorHeap(&sh, IID_PPV_ARGS(&g_srv))) || FAILED(g_dev->CreateDescriptorHeap(&rh, IID_PPV_ARGS(&g_rtv)))) return false;
    D3D12_HEAP_PROPERTIES hp = {D3D12_HEAP_TYPE_UPLOAD};
    D3D12_RESOURCE_DESC bd = {};
    bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bd.Width = RING * UP_PART; bd.Height = 1; bd.DepthOrArraySize = 1; bd.MipLevels = 1; bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, NULL, IID_PPV_ARGS(&g_up))) || FAILED(g_up->Map(0, NULL, (void**)&g_up_at))) return false;
    g_srv_inc = g_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    g_rtv_inc = g_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    rtx_setup();
    g_rtx_heap = g_srv->GetCPUDescriptorHandleForHeapStart(); g_rtx_inc = g_srv_inc; g_rtx_srv = g_srv;
    return true;
}

static D3D12_CPU_DESCRIPTOR_HANDLE rtv(int i) { return {g_rtv->GetCPUDescriptorHandleForHeapStart().ptr + (SIZE_T)i * g_rtv_inc}; }
static void size_of(int i, u32* w, u32* h) {
    if (i >= GAIN0 && i <= SKY1) { *w = *h = 1; return; }
    if (i == SUNS) { *w = 16; *h = 1; return; }      // 8 sun sides, the two pictures' colours, the open sky at six spots (rtx.hlsl suns)
    int s = i >= U0 ? i - U0 + 1 : i >= B0 ? i - B0 + 1 : i == SOFT0 || i == SOFT1 ? 1 : 0;
    *w = g_w >> s ? g_w >> s : 1;
    *h = g_h >> s ? g_h >> s : 1;
}

static bool make_textures(u32 w, u32 h) {
    if (g_w == w && g_h == h && g_tex[0]) return true;
    for (auto& t : g_tex) { bury(t); t = NULL; }
    g_w = w; g_h = h;
    for (int i = 0; i < NTEX; i++) {
        D3D12_RESOURCE_DESC d = {};
        D3D12_HEAP_PROPERTIES hp = {D3D12_HEAP_TYPE_DEFAULT};
        u32 tw, th;
        size_of(i, &tw, &th);
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.Width = tw; d.Height = th; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1;
        d.Format = format_of(i);
        d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        g_state[i] = D3D12_RESOURCE_STATE_RENDER_TARGET;
        if (FAILED(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, g_state[i], NULL, IID_PPV_ARGS(&g_tex[i])))) {
            for (auto& t : g_tex) { bury(t); t = NULL; }
            return false;
        }
        g_dev->CreateRenderTargetView(g_tex[i], NULL, rtv(i));
    }
    mlog("graphics: %ux%u\n", w, h);
    return true;
}

// ---------------------------------------------------------------- one frame
static void to(ID3D12GraphicsCommandList* cl, ID3D12Resource* r, D3D12_RESOURCE_STATES* cur, D3D12_RESOURCE_STATES want) {
    if (*cur == want) return;
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, *cur, want};
    cl->ResourceBarrier(1, &b);
    *cur = want;
}
static const D3D12_RESOURCE_STATES READ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
static int g_pass;

static void view(int slot, ID3D12Resource* r, DXGI_FORMAT f) {
    D3D12_SHADER_RESOURCE_VIEW_DESC d = {};
    d.Format = f;
    d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    d.Texture2D.MipLevels = 1;
    g_dev->CreateShaderResourceView(r, &d, {g_srv->GetCPUDescriptorHandleForHeapStart().ptr + (SIZE_T)slot * g_srv_inc});
}
static int next_slot() { return PARTS_AT + (int)(g_frame % RING) * PART + g_pass++ * SRVS; }
static D3D12_GPU_VIRTUAL_ADDRESS g_k_at, g_lights_at;
static bool g_traced;

// a test aid (GOWC_PASSMS=1): the card's time of every pass, in the log every 600 frames
static ID3D12QueryHeap* g_pq; static ID3D12Resource* g_pq_back; static u64* g_pq_at; static int g_pq_n[RING]; static int g_pq_what[RING][48]; static double g_pq_ms[NPASS + 1]; static int g_pq_used;
static void pass_time(ID3D12GraphicsCommandList* cl, int what) {
    static const bool on = GetEnvironmentVariableA("GOWC_PASSMS", NULL, 0) != 0;
    if (!on) return;
    if (!g_pq) {
        D3D12_QUERY_HEAP_DESC q = {D3D12_QUERY_HEAP_TYPE_TIMESTAMP, RING * 48, 0};
        D3D12_HEAP_PROPERTIES hp = {D3D12_HEAP_TYPE_READBACK};
        D3D12_RESOURCE_DESC d = {};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = RING * 48 * 8; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(g_dev->CreateQueryHeap(&q, IID_PPV_ARGS(&g_pq))) || FAILED(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, NULL, IID_PPV_ARGS(&g_pq_back))) || FAILED(g_pq_back->Map(0, NULL, (void**)&g_pq_at))) { g_pq = NULL; return; }
    }
    const int f = (int)(g_frame % RING);
    if (what < 0) {                                       // the frame starts: what this slot measured RING frames ago
        double sum[NPASS + 1] = {}; bool ok = g_pq_n[f] > 1;
        for (int i = 1; i < g_pq_n[f]; i++) { double ms = (double)(INT64)(g_pq_at[f * 48 + i] - g_pq_at[f * 48 + i - 1]) * 1e-6; ok = ok && ms >= 0 && ms < 100; sum[g_pq_what[f][i]] += ms; }
        if (ok) for (int i = 0; i <= NPASS; i++) g_pq_ms[i] += (sum[i] - g_pq_ms[i]) * 0.1;      // (a pass used several times: all of them)
        g_pq_n[f] = 0;
        if (g_frame % 60 == 0) { char b[1024]; int n = 0; for (int i = 0; i <= NPASS; i++) n += _snprintf_s(b + n, sizeof b - n, _TRUNCATE, "%s %.2f, ", i < NPASS ? ENTRY[i] : "build", g_pq_ms[i]); mlog("graphics: pass ms (q %.1f): %s\n", g_k.quality, b); }
    }
    if (g_pq_n[f] >= 47) return;
    g_pq_what[f][g_pq_n[f]] = what < 0 ? NPASS : what;
    cl->EndQuery(g_pq, D3D12_QUERY_TYPE_TIMESTAMP, f * 48 + g_pq_n[f]++);
}
static void pass_times_done(ID3D12GraphicsCommandList* cl) { const int f = (int)(g_frame % RING); if (g_pq && g_pq_n[f]) cl->ResolveQueryData(g_pq, D3D12_QUERY_TYPE_TIMESTAMP, f * 48, g_pq_n[f], g_pq_back, f * 48 * 8); }
static int g_what;
static void fill(ID3D12GraphicsCommandList* cl, ID3D12PipelineState* pipe, int slot, std::initializer_list<int> dst, u32 w, u32 h, u32 sw, u32 sh, float step = 0) {
    D3D12_CPU_DESCRIPTOR_HANDLE t[8];
    UINT n = 0;
    for (int i : dst) t[n++] = rtv(i);
    D3D12_VIEWPORT vp = {0, 0, (float)w, (float)h, 0, 1};
    D3D12_RECT sc = {0, 0, (LONG)w, (LONG)h};
    const float src[4] = {(float)sw, (float)sh, step, 0};
    cl->SetPipelineState(pipe);
    cl->SetGraphicsRootConstantBufferView(0, g_k_at);
    cl->SetGraphicsRootDescriptorTable(1, {g_srv->GetGPUDescriptorHandleForHeapStart().ptr + (UINT64)slot * g_srv_inc});
    cl->SetGraphicsRoot32BitConstants(3, 4, src, 0);
    cl->OMSetRenderTargets(n, t, FALSE, NULL);
    cl->RSSetViewports(1, &vp);
    cl->RSSetScissorRects(1, &sc);
    cl->DrawInstanced(3, 1, 0, 0);
    pass_time(cl, g_what);
}

// draws a pass into textures `dst` (NTEX: the game's picture, already a target) from up to SRVS textures of ours
// (-1: none; -2: the port's motion vectors)
static void pass(ID3D12GraphicsCommandList* cl, const Pipes* p, int what, std::initializer_list<int> dst, std::initializer_list<int> src, float step = 0) {
    int slot = next_slot(), n = 0;
    u32 w, h, sw, sh;
    for (int s : src) {
        if (s >= 0) { to(cl, g_tex[s], &g_state[s], READ); view(slot + n++, g_tex[s], format_of(s)); }
        else view(slot + n++, s == -2 ? g_rtx_motion : NULL, F16);
    }
    for (; n < SRVS; n++) view(slot + n, NULL, F16);
    size_of(*src.begin(), &sw, &sh);
    if (*dst.begin() == NTEX) { w = g_w; h = g_h; }
    else { for (int d : dst) to(cl, g_tex[d], &g_state[d], D3D12_RESOURCE_STATE_RENDER_TARGET); size_of(*dst.begin(), &w, &h); }
    g_what = what;
    fill(cl, p->p[what], slot, dst, w, h, sw, sh, step);
}

// this frame's answer about the sun's sides, copied to where the processor can read it (read_suns, RING frames on)
static ID3D12Resource* g_suns_back; static float* g_suns_at;
static void keep_suns(ID3D12GraphicsCommandList* cl) {
    if (!g_suns_back) {
        D3D12_HEAP_PROPERTIES hp = {D3D12_HEAP_TYPE_READBACK};
        D3D12_RESOURCE_DESC d = {};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = RING * 256; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, NULL, IID_PPV_ARGS(&g_suns_back))) || FAILED(g_suns_back->Map(0, NULL, (void**)&g_suns_at))) return;
    }
    if (!g_suns_at) return;
    to(cl, g_tex[SUNS], &g_state[SUNS], D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION from = {g_tex[SUNS], D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX}, into = {g_suns_back, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    into.PlacedFootprint = {(g_frame % RING) * 256, {format_of(SUNS), 16, 1, 1, 256}};
    cl->CopyTextureRegion(&into, 0, 0, 0, &from, NULL);
}

// how long the card takes for each part, for the log
enum { T_START, T_BUILT, T_PREPPED, T_TRACE1, T_TRACED, T_SMOOTH, T_END, T_N };
static ID3D12QueryHeap* g_times; static ID3D12Resource* g_times_back; static u64* g_times_at; static double g_ms[T_N]; static const double g_tick = 1;   // shortcut: NVIDIA cards tick in nanoseconds; others would need the queue's frequency
static void mark(ID3D12GraphicsCommandList* cl, int what) {
    if (!g_times) {
        D3D12_QUERY_HEAP_DESC q = {D3D12_QUERY_HEAP_TYPE_TIMESTAMP, RING * T_N, 0};
        D3D12_HEAP_PROPERTIES hp = {D3D12_HEAP_TYPE_READBACK};
        D3D12_RESOURCE_DESC d = {};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = RING * T_N * 8; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(g_dev->CreateQueryHeap(&q, IID_PPV_ARGS(&g_times))) || FAILED(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, NULL, IID_PPV_ARGS(&g_times_back))) ||
            FAILED(g_times_back->Map(0, NULL, (void**)&g_times_at))) return;
    }
    if (!g_times_at) return;
    const int part = (int)(g_frame % RING) * T_N;
    if (what == T_START)                                  // (what the frame eight before this one took)
        for (int i = 1; i < T_N; i++) { const double ms = (double)(INT64)(g_times_at[part + i] - g_times_at[part + i - 1]) * 1e-6 * g_tick; if (ms >= 0 && ms < 200) g_ms[i] += (ms - g_ms[i]) * 0.05; }
    cl->EndQuery(g_times, D3D12_QUERY_TYPE_TIMESTAMP, part + what);
    if (what == T_END) cl->ResolveQueryData(g_times, D3D12_QUERY_TYPE_TIMESTAMP, part, T_N, g_times_back, part * 8);
}

static u64 g_sets;             // the levels loaded, as one number
static bool camera() {
    u64 want = *(volatile u64*)(g_exe + FLIPS) + *(volatile u64*)(g_exe + CAM_OFS);
    const Cam c = *(const Cam*)(g_exe + CAMS + 0x38 * (want & 15));
    if (c.tag != want || !(c.zn > 0 && c.zf > c.zn && c.tan_x > 0 && c.tan_y > 0)) return false;   // a menu or a movie
    float* f = g_k.fwd; float* r = g_k.right; float* u = g_k.up;
    for (int i = 0; i < 3; i++) f[i] = -c.back[i];
    float n = sqrtf(f[0] * f[0] + f[2] * f[2]);
    if (n < 1e-3f) return false;
    r[0] = -f[2] / n; r[1] = 0; r[2] = f[0] / n;           // forward x world up (the port keeps no roll)
    u[0] = r[1] * f[2] - r[2] * f[1]; u[1] = r[2] * f[0] - r[0] * f[2]; u[2] = r[0] * f[1] - r[1] * f[0];
    g_k.tan_x = c.tan_x; g_k.tan_y = c.tan_y; g_k.zn = c.zn; g_k.zf = c.zf;
    // where a point of this frame's camera space was in the last frame's
    static float was[4][3], was_tan[2];        // position, axes
    static u64 was_frame;
    const float* now[4] = {c.pos, r, u, f};
    float far_ = 0, turn = 0;
    for (int i = 0; i < 3; i++) { far_ += (c.pos[i] - was[0][i]) * (c.pos[i] - was[0][i]); turn += f[i] * was[3][i]; }
    static char was_level[32];
    const bool new_level = level_name()[0] && strcmp(was_level, level_name()) != 0;      // (a level streamed in without a pause: its old geometry must go too; no name while loading is no change)
    if (new_level) strncpy_s(was_level, level_name(), 31);
    g_k.fresh = was_frame + 60 < g_frame || far_ > 6000.f * 6000 || new_level;      // a load, or somewhere else altogether
    if (g_k.fresh > 0.5f) { rtx_forget(); g_k.place = (float)(((int)g_k.place + 1) & 4095); }
    // a cut: a jump or a turn of the camera, or a zoom (the lens changes by more than 8 %)
    const bool zoom = was_tan[1] > 0 && fabsf(c.tan_y / was_tan[1] - 1) > 0.08f;
    g_k.keep = was_frame + 1 == g_frame && far_ < 150 * 150 && turn > 0.9f && !zoom && !new_level;
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) g_k.back[i][j] = now[j + 1][0] * was[i + 1][0] + now[j + 1][1] * was[i + 1][1] + now[j + 1][2] * was[i + 1][2];
        g_k.back[i][3] = (c.pos[0] - was[0][0]) * was[i + 1][0] + (c.pos[1] - was[0][1]) * was[i + 1][1] + (c.pos[2] - was[0][2]) * was[i + 1][2];
    }
    g_k.last_tan[0] = was_tan[0]; g_k.last_tan[1] = was_tan[1];
    for (int i = 0; i < 4; i++) memcpy(was[i], now[i], 12);
    was_tan[0] = c.tan_x; was_tan[1] = c.tan_y; was_frame = g_frame;
    memcpy(g_at, c.pos, 12);
    memcpy(g_k.eye, c.pos, 12);
    return true;
}

// ---------------------------------------------------------------- the lights
// Every level comes with lights: sunlight and moonlight per area (a direction and a colour) and points (magic, blades).
// The game uses them on characters only; the level itself is painted once and for all. Torches and fires have no such
// light, but each has a sound object or a model with a telling name. All are read from the game's memory each frame.
struct Light { float pos[3], range, color[3], size; };     // rtx.hlsl Light, in camera space
#define MAX_LIGHTS 96
struct Lamp { float pos[3], range, color[3], size, far_; };
static Lamp g_lamp[1024];
static int g_lamps;
static void* g_light_out;

static u32 be(u32 a) { return _byteswap_ulong(*(const u32*)(u64)a); }
static float bef(u32 a) { u32 v = be(a); float f; memcpy(&f, &v, 4); return f; }
static void add_lamp(const float* pos, float range, float r, float g, float b, float size) {
    float d = 0;
    for (int i = 0; i < 3; i++) d += (pos[i] - g_at[i]) * (pos[i] - g_at[i]);
    if (g_lamps < 1024 && d < g_fire_far * g_fire_far) g_lamp[g_lamps++] = {{pos[0], pos[1], pos[2]}, range, {r, g, b}, size, d};
}

// the names of things that burn, what they give and how far above their origin
static const struct { const char* part; float range, r, g, b, up; } BURNS[] = {
    {"sndgrp", 0}, {"fireball", 0}, {"trigger", 0}, {"firefl", 0}, {"fireplane", 0}, {"firepart", 0},     // (not a fire in one place)
    // (the colour is the one the level's makers gave their own lights beside torches, a little warmer)
    {"bigfire", 620, 3.4f, 2.0f, 1.0f, 45}, {"bigtorch", 420, 2.3f, 1.45f, 0.8f, 10}, {"torch", 300, 0.85f, 0.55f, 0.31f, 6}, {"brazier", 380, 2.2f, 1.4f, 0.75f, 25},
    {"sndfire", 450, 2.4f, 1.45f, 0.75f, 35}, {"bowl", 340, 1.3f, 0.82f, 0.45f, 12}, {"glowfire", 300, 1.0f, 0.64f, 0.36f, 4}, {"candle", 130, 0.9f, 0.6f, 0.35f, 4},
    {"lantern", 260, 1.5f, 1.0f, 0.55f, 0}, {"swinginlamp", 260, 1.5f, 1.0f, 0.55f, 0}, {"lampcorridor", 260, 1.5f, 1.0f, 0.55f, 0}, {"lampglow", 260, 1.5f, 1.0f, 0.55f, 0}, {"lampflare", 260, 1.5f, 1.0f, 0.55f, 0}};

static FILE* g_dump;
static void thing(u32 o) {
    char name[25] = {};
    u32 def = be(o + 0x1c);
    if (!def) return;
    for (int i = 0; i < 24 && (name[i] = (char)tolower(*(const char*)(u64)(def + (g_two ? 8 : 0xc) + i))); i++) {}
    float pos[3];
    for (int i = 0; i < 3; i++) pos[i] = bef(o + 0x50 + 4 * i);                     // its matrix at +0x20, rows; the last is the place
    u32 up_ = be(o + 0x18);                                                         // inside what it belongs to, and so on
    for (int k = 0; k < 8 && up_; k++, up_ = be(up_ + 0x18)) {
        float q[3];
        for (int i = 0; i < 3; i++) q[i] = pos[0] * bef(up_ + 0x20 + 4 * i) + pos[1] * bef(up_ + 0x30 + 4 * i) + pos[2] * bef(up_ + 0x40 + 4 * i) + bef(up_ + 0x50 + 4 * i);
        memcpy(pos, q, 12);
    }
    if (g_dump) fprintf(g_dump, "obj %s %.0f %.0f %.0f state %x flags %x\n", name, pos[0], pos[1], pos[2], be(o + 4), be(o + 0xf0));
    for (auto& b : BURNS)
        if (strstr(name, b.part)) {
            if (b.range && (pos[0] || pos[1] || pos[2])) { pos[1] += b.up; add_lamp(pos, b.range, b.r, b.g, b.b, b.range * 0.028f); }      // (a flame is as wide as it is strong: soft shadows)
            return;
        }
}
static void walk(u32 node, int deep, int* guard) {        // a level's objects: a tree, the children in a ring at +0xb4
    u32 ring = be(node + 0xb4);
    if (!ring || deep > 30) return;
    for (u32 e = be(ring); e != ring && ++*guard < 20000; e = be(e)) { u32 o = be(e + 8); thing(o); walk(o, deep + 1, guard); }
}

// The game's thread may change the lists meanwhile: the walks are bounded, and a bad pointer ends them.
static void read_things() {
    int guard = 0;
    __try {
        u32 set = _byteswap_ulong((*(u32**)(g_exe + CLASSES))[1]);
        if (!set) return;
        u32 top = be(be(be(set + 0x24) + 12 * be(set + 0x44)) + 4 * be(set + 0xd4)) - 4;
        for (u32 s = be(top + 0x24); s && guard++ < 20000; s = be(s)) walk(be(s - 12 + 0x28), 0, &guard);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static float spread_of(u32 l, float d) {                  // how much of a zone's light is left at that distance (as the game has it)
    float near_ = bef(l + 0xc4), edge = bef(l + 0xc8), range = bef(l + 0xcc);
    if (d >= range) return 0;
    if (!(edge >= 0 && edge <= 1)) edge = 0;
    return d <= near_ || range - near_ < 1 ? 1 : 1 + (edge - 1) * (d - near_) / (range - near_);
}
static void read_lights(float* sun, float* color, float* ambient) {       // sun: the summed direction to the light at Kratos' place, about
    int guard = 0;
    float at[3], any[3] = {};
    for (int i = 0; i < 3; i++) at[i] = g_at[i] + g_k.fwd[i] * 250;
    __try {
        u32 top = _byteswap_ulong(**(u32**)(g_exe + LIGHTS));
        if (!top) return;
        u64 sets = 0;
        for (u32 s = be(top + 0x24); s && guard++ < 64; s = be(s)) {           // (links point 8 bytes into the object)
            sets += (u64)s * 0x9E3779B97F4A7C15ull;
            for (u32 a = be(s - 12 + 0x24); a && guard++ < 4096; a = be(a)) {
                u32 l = a - 8, flags = be(l + 0xc0);
                float pos[3], c[3], dir[3], strength = bef(l + 0x3c) * bef(l + (g_two ? 0xdc : 0xe0)), range = bef(l + 0xcc), d = 0;
                for (int i = 0; i < 3; i++) { pos[i] = bef(l + 0x10 + 4 * i); dir[i] = bef(l + 0x20 + 4 * i); c[i] = bef(l + 0x30 + 4 * i); d += (pos[i] - at[i]) * (pos[i] - at[i]); }
                if (g_dump) fprintf(g_dump, "light flags %u pos %.0f %.0f %.0f dir %.2f %.2f %.2f colour %.2f %.2f %.2f strength %.2f range %.0f\n", flags, pos[0], pos[1], pos[2], dir[0], dir[1], dir[2], c[0], c[1], c[2], strength, range);
                if (!(strength > 0.01f && strength < 100 && range > 1)) continue;
                if (flags & 1) { if (range < 4000) add_lamp(pos, range * 1.6f, c[0] * strength * 0.5f * g_magic, c[1] * strength * 0.5f * g_magic, c[2] * strength * 0.5f * g_magic, 4); continue; }
                const float there = spread_of(l, sqrtf(d));
                if (!(flags & 2)) { for (int i = 0; i < 3; i++) ambient[i] = fmaxf(ambient[i], c[i] * strength * there); continue; }
                float w = strength * fmaxf(there, 0.02f * fmaxf(0, 1 - sqrtf(d) / 8000));        // (between zones: the nearest)
                for (int i = 0; i < 3; i++) { any[i] += dir[i] * w; if (flags & 4) { sun[i] += dir[i] * w; color[i] += c[i] * w; } }
            }
        }
        if (sets != g_sets) { if (g_sets) rtx_forget(); g_sets = sets; }        // a level came or went
        if (sun[0] * sun[0] + sun[1] * sun[1] + sun[2] * sun[2] < 1e-4f) for (int i = 0; i < 3; i++) sun[i] = any[i];
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// What stands in the sky of each part of the game: the levels' own lights say it only in colour, and not always that.
struct Sky { const char* level; bool moon; float r, g, b, power, wet, polish; };
static const Sky SKIES[] = {
    {"Athn", true, 0.74f, 0.87f, 1, 2.8f, 0.35f, 0.9f}, {"Atret", true, 0.52f, 0.70f, 1, 2.4f, 0.6f, 0.4f},      // the storm at sea, Athens in the night
    {"Sewr", true, 0.46f, 0.66f, 1, 0.2f, 0.7f, 0.7f},
    {"Dest", false, 1, 0.84f, 0.62f, 1.8f, 0, 0},                                               // sand in the air
    {"Pand", false, 1, 0.90f, 0.74f, 2.6f, 0, 0.7f}, {"Olymp", false, 1, 0.93f, 0.82f, 2.4f, 0, 1},
    {"Hdes", false, 1, 0.42f, 0.20f, 1.0f, 0, 0.4f},                                               // no sun there, but the fires below the clouds
    {"Arena", false, 1, 0.80f, 0.66f, 1.8f, 0, 0.6f},                                              // a red storm in the sky: moonlight turned the grey stone violet
    {"Athn01", true, 0.62f, 0.80f, 1, 2.8f, 0.7f, 0.5f}};                                       // (the ship in the storm at sea: rain, the decks wet; the last that fits wins)
// the second game (the first moon and the first sun at the same places: find_lights falls back on them)
static const Sky SKIES2[] = {
    {"rhod", true, 0.58f, 0.72f, 1, 1.3f, 0.45f, 0.6f}, {"atlas", true, 0.50f, 0.66f, 1, 0.8f, 0, 0.4f},       // Rhodes in the night; below the world
    {"bog", true, 0.56f, 0.74f, 0.9f, 1.6f, 0.7f, 0.3f}, {"zeus", true, 0.62f, 0.76f, 1, 2.2f, 0.6f, 0.6f},
    {"pega", false, 1, 0.86f, 0.66f, 2.4f, 0, 0.3f}, {"isle", false, 1, 0.90f, 0.76f, 2.4f, 0, 0.5f},
    {"spir", false, 1, 0.88f, 0.72f, 2.2f, 0, 0.5f}, {"pal", false, 1, 0.87f, 0.68f, 2.4f, 0, 0.8f},
    {"free", false, 1, 0.90f, 0.76f, 2.2f, 0, 0.5f}, {"cmbt", false, 1, 0.90f, 0.76f, 2.2f, 0, 0.5f}};
// the level being played, for the log ("" when unknown)
static const char* level_name() {
    static char out[32];
    out[0] = 0;
    __try {
        if (g_two) {
            for (int i = 0; i < 2; i++) {
                u32 s = _byteswap_ulong(*(u32*)(g_exe + G_LEVELS + 0x454 + 4 * i));
                if (s && (be(s + 0x24) & 14) == 14 && _strnicmp((char*)(u64)s, "R_", 2)) { strncpy_s(out, (char*)(u64)s, 31); break; }      // (not the hero's shell)
            }
        } else {
            const char* save = *(const char**)(g_exe + CHECKPOINT);
            const char* name = save[8] ? save + 8 : save[0x13] ? save + 0x13 : *(const char**)(g_exe + START_NAME);
            strncpy_s(out, name, 31);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; }
    return out;
}
// Each place keeps the colours the makers gave it: the new light's picture on average (rtx.hlsl suns, pixel 9) is turned, slowly,
// toward the hue of the game's own (pixel 8), which holds the level's skybox, its painted light and its fog. graphics.ini match=
// says how far (0: not at all, 1: the game's hue). Its brightness is brought to the game's too, in full: so exposure=1 shows each
// place as bright as the makers had it, in both games, and exposure= stays a plain multiplier over that
static void read_match(const float* v) {
    for (int i = 0; i < 8; i++) if (!(v[i] >= 0 && v[i] < 1e4f)) return;
    if (g_k.fixed > 0.5f) { for (int k = 0; k < 3; k++) g_k.balance[k] = 1; g_k.lit_gain = 1; return; }
    static float bal[3] = {1, 1, 1}, gain = 1, shown = 1;
    static char level[32]; static u64 hold;
    // a new level (or a load): forget what was measured, and for a few frames more, since what the card measured comes back
    // RING frames late and would still be the last level's picture
    if (g_k.fresh > 0.5f || (level_name()[0] && strcmp(level, level_name()))) { strncpy_s(level, level_name(), 31); bal[0] = bal[1] = bal[2] = gain = shown = 1; hold = g_frame + RING + 4; }
    if (g_frame < hold) { for (int k = 0; k < 3; k++) g_k.balance[k] = 1; g_k.lit_gain = 1; return; }
    // the new picture as it would be without the turn (on screen a turn of light by b shows as about b^(1/2.2)), then the
    // turn that brings its hue match of the way to the game's
    float o[3], n[3], want[3] = {1, 1, 1};
    for (int k = 0; k < 3; k++) { o[k] = fmaxf(v[k], 1e-4f); n[k] = fmaxf(v[4 + k], 1e-4f) / powf(bal[k], 1 / 2.2f); }
    const float lo = 0.2126f * o[0] + 0.7152f * o[1] + 0.0722f * o[2], ln = 0.2126f * n[0] + 0.7152f * n[1] + 0.0722f * n[2];
    if (v[3] > 32 && v[7] > 32 && lo > 0.01f && ln > 0.01f) {
        for (int k = 0; k < 3; k++) want[k] = fmaxf(0.75f, fminf(1.35f, powf((o[k] / lo) / (n[k] / ln), 2.2f * g_match)));
        // how far the hue may go: the warm of torch-lit rooms is the house grade (warm allowed to red/blue 1.4, cool only to 0.88);
        // green and magenta only a few per cent (a green dungeon or a pink fog must not tint the whole picture)
        const float rb = want[0] / want[2], rb_ok = fmaxf(0.88f, fminf(1.4f, rb)), f = sqrtf(rb_ok / rb);
        want[0] *= f; want[2] /= f;
        const float gm = want[1] / sqrtf(want[0] * want[2]);
        want[1] *= fmaxf(0.95f, fminf(1.03f, gm)) / gm;
        const float l = 0.2126f * want[0] + 0.7152f * want[1] + 0.0722f * want[2];
        for (int k = 0; k < 3; k++) want[k] /= l;                           // (the hue here; the brightness below)
        // pixel 9 is measured with the gain and exposure already in: light times b shows about b^(1/2.2) brighter on screen. The
        // aim is the game's brightness times exposure. Up at most 1.5 % a frame (no pumping when a flash or a dark doorway passes),
        // down 4 %: turning from a dark wall to a bright window must not glare for seconds
        // Under the sun a camera would open up as far as the sunlit part of the view asks for, however dim the makers' picture was
        // (many gardens and courts of 2007 are grey as dusk): at least so bright on screen. Rooms the sun does not reach stay dark
        const float sunny = g_moon ? 0 : fmaxf(0, fminf(1, g_sunlit * 2.5f)), floor_ = 0.31f * sunny * fminf(g_day / 1.35f, 1.4f);
        const float dim = fmaxf(0, fminf(1, (0.32f - lo) / 0.12f));        // (what the makers drew bright already stays: pale rock and marble burned out)
        const float aim = fmaxf(lo * powf(1 + (g_day - 1) * (g_moon ? 0.8f : 1) * dim, 1 / 2.2f), floor_) * (1 - 0.28f * g_k.indoor);      // (a closed room is dark but for its fires and windows)
        const float step = logf(powf(aim / ln, 2.2f) * g_k.exposure) * 0.05f;
        gain = fmaxf(g_track_min, fminf(g_track_max, gain * expf(fmaxf(-0.04f, fminf(0.015f, step)))));
    }
    for (int k = 0; k < 3; k++) { bal[k] += (want[k] - bal[k]) * 0.01f; g_k.balance[k] = bal[k]; }
    shown += (gain - shown) * (1 - expf(-1 / (60 * g_track_time)));       // followed over track_time seconds: no pumping
    g_k.lit_gain = shown;
    if (g_frame % 600 == 0) mlog("graphics: colours of %s: the game %.3f %.3f %.3f, the new picture %.3f %.3f %.3f, turned by %.2f %.2f %.2f, brightness x%.2f (aims at x%.2f), sunlit %.2f\n",
                                 level_name(), v[0], v[1], v[2], v[4], v[5], v[6], bal[0], bal[1], bal[2], shown, gain, g_sunlit);
}
static int sky_of_level() {
    int k = -1;
    __try {
        if (g_two) {                                       // the level slot that is loaded and started (gow2.c play_slot)
            for (int i = 0; i < 2; i++) {
                u32 s = _byteswap_ulong(*(u32*)(g_exe + G_LEVELS + 0x454 + 4 * i));
                if (!s || (be(s + 0x24) & 14) != 14) continue;
                for (int j = 0; j < (int)(sizeof SKIES2 / sizeof SKIES2[0]); j++) if (!_strnicmp((char*)(u64)s, SKIES2[j].level, strlen(SKIES2[j].level))) k = j;
            }
            return k;
        }
        const char* save = *(const char**)(g_exe + CHECKPOINT);                            // the checkpoint's levels, else the one a game starts in
        const char* name = save[8] ? save + 8 : save[0x13] ? save + 0x13 : *(const char**)(g_exe + START_NAME);
        for (int i = 0; i < (int)(sizeof SKIES / sizeof SKIES[0]); i++) if (!strncmp(name, SKIES[i].level, strlen(SKIES[i].level))) k = i;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return k;
}

// Which side the sun comes from. The makers' main light often falls straight down, or a wall keeps it off everything in
// view: the place then looks flat. rtx.hlsl `suns` tries eight sides every frame (each 45 degrees on) and tells how much of
// the view each would light; as on a film set, the side that lights the place well is taken and kept.
static float g_side[8]; static int g_sides_seen;
static void read_suns() {
    if (!g_suns_at) return;
    const float* v = g_suns_at + (g_frame % RING) * 64;    // (what the card wrote RING frames ago)
    read_match(v + 32);
    for (int i = 0; i < 6; i++) if (v[40 + 4 * i] >= 0 && v[40 + 4 * i] <= 1) g_free[i] += (v[40 + 4 * i] - g_free[i]) * 0.12f;
    if (!(v[1] > 8)) return;
    for (int i = 0; i < 8; i++) if (!(v[4 * i] >= 0 && v[4 * i] <= 1)) return;
    for (int i = 0; i < 8; i++) g_side[i] += (v[4 * i] - g_side[i]) * (g_sides_seen < 30 ? 1.f / (g_sides_seen + 1) : 0.04f);
    g_sides_seen++;
}
static int nearer(const void* a, const void* b) { float d = ((const Lamp*)a)->far_ - ((const Lamp*)b)->far_; return d < 0 ? -1 : d > 0; }
// ---- the clock: any hour of the day in every place under the open sky
// hour 0: the time the story has there (areas.ini). Else that hour, 24 is midnight; day_minutes: so many minutes a whole day takes,
// 0: it stands still. Sun and moon go their way round the side the area's own light comes from, so they reach what that one
// reaches. The lens opens as the sun goes, from an area's day to its night: fires need no rule of their own, they are as strong
// at noon, and only then nobody sees them. Hades has no sky and keeps its light.
// Closed rooms with a window, a grating or a hole (sun_power above 0.5): day comes in where the makers painted light from outside
// (rtx.hlsl open_air), and the lens closes a little; at night the fires are alone. Rooms deep inside keep the light they have.
// What an area's sheet says is only replaced for this frame (Hours puts it back), so that slide() and the menu never see it
struct HourKey { float up, sun[3], sky[3], low[3], high[3], shade[3], light[3], aim[3]; };
static const HourKey HOURS[] = {      // by the height of the sun in degrees
    {-14, {0.62f, 0.76f, 1.05f}, {0.42f, 0.58f, 0.86f}, {0.030f, 0.055f, 0.105f}, {0.006f, 0.012f, 0.034f}, {0.92f, 0.97f, 1.07f}, {1.00f, 0.97f, 0.90f}, {4, 14, 68}},
    { -7, {0.62f, 0.76f, 1.05f}, {0.44f, 0.56f, 0.86f}, {0.170f, 0.170f, 0.300f}, {0.024f, 0.048f, 0.130f}, {0.92f, 0.96f, 1.09f}, {1.05f, 0.96f, 0.90f}, {5, 17, 72}},
    { -1, {1.00f, 0.36f, 0.10f}, {0.62f, 0.60f, 0.78f}, {0.620f, 0.330f, 0.250f}, {0.075f, 0.120f, 0.280f}, {0.95f, 0.96f, 1.07f}, {1.12f, 0.95f, 0.82f}, {6, 23, 84}},
    {  5, {1.00f, 0.47f, 0.16f}, {0.60f, 0.68f, 0.94f}, {0.880f, 0.560f, 0.330f}, {0.140f, 0.220f, 0.430f}, {0.92f, 0.95f, 1.10f}, {1.12f, 0.97f, 0.80f}, {8, 28, 92}},
    { 16, {1.00f, 0.70f, 0.40f}, {0.56f, 0.72f, 1.00f}, {0.720f, 0.680f, 0.620f}, {0.090f, 0.210f, 0.520f}, {0.93f, 0.96f, 1.08f}, {1.06f, 0.99f, 0.88f}, {9, 33, 94}},
    { 40, {1.00f, 0.90f, 0.76f}, {0.48f, 0.68f, 1.00f}, {0.560f, 0.780f, 1.080f}, {0.075f, 0.230f, 0.700f}, {0.92f, 0.97f, 1.08f}, {1.02f, 1.00f, 0.95f}, {9, 36, 95}}};
static float step_to(float a, float b, float x) { x = fmaxf(0, fminf(1, (x - a) / (b - a))); return x * x * (3 - 2 * x); }
struct Hours {
    float kept[200][3]; bool on;
    static int& day_() { static int n = 0; return n; }     // (days gone by since the clock began to run)
    // The omens (omens=: 0 none, 1 every third day, 2 every day): an eclipse about 17:00, a red moon the night after. In these games the camera
    // is fixed and the sun mostly out of the picture: when an omen begins, its sun or moon takes a place the camera sees, and keeps it
    void omen(float at, bool moon, bool open_, bool story_night) {
        g_k.eclipse = g_k.blood = 0; g_k.moon_off = 9;
        const float since = fmodf(at + 12, 24);            // hours since noon: one evening and its night are one day
        if (g_omens < 0.5f || (g_omens < 1.5f && day_() % 3 != 1)) { chosen() = 0; return; }
        auto to = [](float* p, float x, float y, float z, float k) { const float q[3] = {x, y, z}; for (int i = 0; i < 3; i++) p[i] += (q[i] - p[i]) * k; };
        const float from_ = fabsf(at - 17), come = moon ? 1 : step_to(14, 15.9f, at) * step_to(18.7f, 18.1f, at);
        const int which = moon ? 2 : come > 0 ? 1 : 0;
        if (!which) { chosen() = 0; return; }
        static float side, height; static const void* where;
        static float lost, shown = 1; static u64 was;      // out of the picture for 8 seconds: it goes out, and comes up where the camera looks now
        const u64 t = GetTickCount64(); const float dt = fminf((t - was) * 0.001f, 0.1f), pitch = asinf(fmaxf(-1, fminf(1, g_k.fwd[1]))) * 57.29578f; was = t;
        const bool sees = fabsf(remainderf(side - atan2f(g_k.fwd[0], g_k.fwd[2]) * 57.29578f, 360)) < atanf(g_k.tan_x) * 57.29578f && fabsf(height - pitch) < atanf(g_k.tan_y) * 57.29578f && g_free[5] > 0.75f;
        static const float SPOT[5] = {0.78f, 0.25f, 0.62f, 0.40f, 0.14f};      // (as in rtx.hlsl suns)
        static int settle;                                 // (a new view's sky is known some frames later: chosen again then)
        int best = 0; for (int i = 1; i < 5; i++) if (g_free[i] > g_free[best] + (best ? 0 : 0.1f)) best = i;
        lost = sees || !open_ || pitch + atanf(0.38f * g_k.tan_y) * 57.29578f <= 3 || g_free[best] < 0.6f ? 0 : lost + dt;
        shown = fmaxf(0, fminf(1, shown + (lost > 5 ? -dt : dt)));
        const bool fresh_ = chosen() != which || (g_k.keep < 0.5f && where != g_area);
        if (fresh_) settle = 40;
        if (fresh_ || (settle > 0 && --settle == 0 && !sees) || (lost > 5 && shown <= 0)) {
            lost = 0;
            chosen() = which; where = g_area;
            side = (atan2f(g_k.fwd[0], g_k.fwd[2]) + atanf((1 - 2 * SPOT[best]) * g_k.tan_x)) * 57.29578f;
            height = fminf(38, (asinf(fmaxf(-1, fminf(1, g_k.fwd[1]))) + atanf(0.38f * g_k.tan_y)) * 57.29578f);
        }
        if (open_ && height > 3) {                         // (a camera that looks down shows no sky: they stay where the hour has them)
            const float base_ = g_hour_side < 999 ? g_hour_side : g_sun_side;
            g_sun_turn += remainderf(side - base_ - g_sun_turn, 360) * come; g_sun_stands += (fmaxf(9, height) - g_sun_stands) * come;
        }
        auto thin = [](float k) { g_k.mist *= 1 - 0.8f * k; g_k.shafts *= 1 - 0.7f * k; g_k.fog *= 1 - 0.5f * k; };       // (looking into the light, the lit air was a pale wall before the sky)
        g_k.shown = shown; g_sun_power *= shown;
        if (!moon) {
            const float off = fmaxf(0, from_ - 0.25f) / 0.75f * 2.05f, e = step_to(1.5f, 0.04f, off);       // (wholly dark for half an hour)
            if (off < 2.05f) g_k.moon_off = at < 17 ? -off : off;
            g_k.eclipse = e; thin(e);
            to(g_sun_tint, 0.80f, 0.90f, 1.10f, e); to(g_sky_tint, 0.50f, 0.62f, 0.90f, e); to(g_k.shade_tint, 0.90f, 0.98f, 1.10f, e); to(g_k.light_tint, 1.02f, 1.00f, 0.96f, e);
            to(g_k.sky_low, 0.30f, 0.13f, 0.065f, e); to(g_k.sky_high, 0.006f, 0.013f, 0.040f, e); to(g_aim, 6, 21, 80, e);
            g_sun_power *= 1 - 0.93f * e; g_k.sky_light *= 1 - 0.58f * e; g_expose *= 1 + 2.4f * e;
            g_k.sunset *= 1 - e; g_k.hours = fmaxf(g_k.hours, 1 + 0.8f * e); if (!story_night) { g_k.by_night = fmaxf(g_k.by_night, e); g_k.darkest *= 1 - 0.6f * e; }       // (the painted daylight goes as it does at night)
        } else {
            const float r = step_to(7, 8.2f, since) * step_to(17, 15.8f, since); g_k.blood = r; thin(1.15f * r);
            to(g_sun_tint, 1.00f, 0.30f, 0.19f, r); g_sun_power *= 1 - 0.45f * r; to(g_sky_tint, 0.80f, 0.42f, 0.48f, r); to(g_k.shade_tint, 1.05f, 0.94f, 0.99f, r); to(g_k.light_tint, 1.12f, 0.93f, 0.84f, r);
            to(g_k.sky_low, 0.085f, 0.017f, 0.018f, r); to(g_k.sky_high, 0.014f, 0.003f, 0.008f, r);
        }
    }
    static int& chosen() { static int n = 0; return n; }
    static float clock(bool* runs) {                       // what time it is, or below 0: the story's
        static float now_ = -1, set_ = 0; static bool goes; static u64 was;
        const u64 t = GetTickCount64(); const float dt = fminf((t - was) * 0.001f, 0.1f); was = t;
        *runs = g_day_minutes > 0;
        if (g_hour <= 0 && !*runs) { now_ = -1; set_ = 0; return -1; }
        if (now_ < 0) { now_ = g_hour > 0 ? g_hour : g_is_moon > 0.5f ? 22.f : 10.f; set_ = g_hour; goes = false; }
        if (g_hour != set_) { set_ = g_hour; goes = g_hour > 0; }
        if (goes) {                                        // another hour chosen: the sky turns there, the short way round, four hours a second
            const float d = remainderf(set_ - now_, 24), s = 4 * dt;
            if (fabsf(d) <= s) { now_ = set_; goes = false; } else now_ += d > 0 ? s : -s;
        } else if (*runs) { const float b = now_; now_ += dt * 24 / (60 * g_day_minutes); if (b < 12 && now_ >= 12) day_()++; }
        now_ = fmodf(now_ + 24, 24);
        return now_;
    }
    Hours() {
        bool runs; const float at = clock(&runs);
        static bool had; const bool own = g_expose > 0 && at >= 0;
        const bool closed = g_k.indoor >= 0.95f;
        on = own && g_sun_power > 0.5f && !(g_area && !_stricmp(g_area->name.c_str(), "ThroatCams"));      // (sun_power 0: a room no light from outside gets into. And no day shines down the Hydra's throat)
        if (on != had) { had = on; g_k.place = (float)(((int)g_k.place + 1) & 4095); }        // (all remembered light is another time's)
        g_k.hours = g_k.sunset = g_k.by_night = g_k.eclipse = g_k.blood = 0; g_k.moon_off = 9; g_rtx_no_veil = on && !closed;        // (a closed room keeps its haze: a hall of lava lost its red air)
        if (!on) return;
        for (int i = 0; i < g_nknobs; i++) memcpy(kept[i], g_knobs[i].to, 4 * g_knobs[i].n);
        const float own_lens = g_expose, own_aim[3] = {g_aim[0], g_aim[1], g_aim[2]};
        float own_shade[3], own_light[3]; memcpy(own_shade, g_k.shade_tint, 12); memcpy(own_light, g_k.light_tint, 12);
        const float up_ = 4 + 52 * sinf((at - 6) * 0.2617994f), in = g_k.indoor / 0.8f;
        int k = 0; while (k < 4 && up_ > HOURS[k + 1].up) k++;
        const HourKey &a = HOURS[k], &b = HOURS[k + 1]; const float f = fmaxf(0, fminf(1, (up_ - a.up) / (b.up - a.up)));
        auto mix = [&](float* to_, const float* p, const float* q) { for (int i = 0; i < 3; i++) to_[i] = p[i] + (q[i] - p[i]) * f; };
        mix(g_sun_tint, a.sun, b.sun); mix(g_sky_tint, a.sky, b.sky); mix(g_k.sky_low, a.low, b.low); mix(g_k.sky_high, a.high, b.high); mix(g_k.shade_tint, a.shade, b.shade); mix(g_k.light_tint, a.light, b.light);
        float aim[3]; mix(aim, a.aim, b.aim); for (int i = 0; i < 3; i++) g_aim[i] = aim[i] * (i == 1 ? 1 - 0.35f * fminf(in, 1) : 1);
        const bool story_night = g_is_moon > 0.5f, moon = up_ < -7;
        const float day = step_to(-12, 6, up_);
        if (story_night && moon && in > 0.85f) g_rtx_no_veil = false;        // (at night a night hall keeps the blue sheets in its windows: they glowed white)
        // sky and lens, in stops between the area's day and its night
        float lens = expf(logf(16 * powf(1.5f, in)) * (1 - step_to(-9, 6, up_)) + logf(powf(6, powf(in, 1.6f))) * step_to(-9, 6, up_));
        const float s = step_to(-12, 8, up_), sky = expf(logf(0.0117f * (1.5f - 0.6f * in)) * (1 - s) + logf(0.375f * (0.9f - 0.4f * in)) * s);
        float strong = moon ? step_to(-7, -12, up_) : 0.55f * step_to(-0.5f, 5, up_) + 0.45f * step_to(4, 28, up_);
        if (closed) {                                      // (measured for its fires: the room's own lens and aim stay the middle)
            lens = own_lens * (1.15f - 0.55f * day); strong *= 0.5f;
            for (int i = 0; i < 3; i++) { g_aim[i] = own_aim[i] * (i == 2 ? 1 : 0.85f + 0.5f * day); g_k.shade_tint[i] = 0.5f * (g_k.shade_tint[i] + own_shade[i]); g_k.light_tint[i] = 0.5f * (g_k.light_tint[i] + own_light[i]); }
        }
        g_is_moon = moon ? 1.f : 0.f; g_expose = lens; g_sun_power = strong;
        g_k.sky_light = sky / ((moon ? 0.078f * g_moonlight / 1.9f : 2.5f * g_sunlight) * 0.15f + 1e-6f);
        g_sun_size = 0.012f + 0.022f * step_to(20, 2, up_);
        const float since = fmodf(at + 6, 24);             // hours since six in the evening
        g_sun_stands = moon ? 4 + 36 * sinf(3.14159f * since / 12) : fmaxf(up_, 0.5f);
        if (closed) g_sun_stands = fmaxf(g_sun_stands, 35);        // (it comes in from above, by shafts and gratings: a low one never got over the walls)
        g_sun_turn = moon ? (since - 6) * 13 : (at - 12) * 13;
        if (!closed && in > 0.85f && !story_night && !moon) { g_sun_stands = fmaxf(5, g_sun_up + 0.3f * (up_ - 36)); g_sun_turn *= 0.4f; }        // (a hall has its windows on one side: the sun stays before them)
        // the makers' own picture is of another time: it limits less, and lights less
        g_k.by_night = story_night ? 0 : 1 - day;
        if (story_night) { g_k.brightest += (50 - g_k.brightest) * day; } else { g_k.darkest *= 1 - 0.8f * (1 - day); }
        g_k.adapt = 0.9f;
        const float low = step_to(-6, 3, up_) * step_to(24, 8, up_);
        g_k.fog *= 1 - (closed ? 0.95f : 0.85f) * day * fminf(in, 1); if (closed) g_k.mist *= 1 - 0.85f * day;        // (daylight made a hall's fog a milky wall)
        g_k.mist += (at < 12 ? 0.8f : 0.3f) * low * (1 - fminf(in, 1)); g_k.shafts *= 1 + 0.6f * low;
        g_k.hours = 1 + step_to(-5, -13, up_); g_k.sunset = step_to(-11, -1, up_) * step_to(15, 3, up_); g_k.heaven = at * 0.2617994f;
        omen(at, moon, in <= 0.85f, story_night);
    }
    ~Hours() { if (on) for (int i = 0; i < g_nknobs; i++) memcpy(g_knobs[i].to, kept[i], 4 * g_knobs[i].n); }
};
// ---- the storm: lightning over the stormy places (storm=1) or everywhere (2). It flashes from where the moon or sun stands, whose
// shadow rays are there already, so it costs nothing; the bolt itself is drawn in the sky (graphics.hlsl bolt_sky). Two strokes at
// most in a flash and seconds between them: far under the three a second that can harm people who react to flicker
static short* rumble(int n, unsigned seed, float near_) {  // thunder, made here: noise ever deeper and fainter, with a crack in front when it is close
    short* s = (short*)malloc(n * 2); float* v = (float*)malloc(n * 4), top = 0.01f; if (!s || !v) { free(s); free(v); return NULL; }
    float a = 0, b = 0, c = 0, swell = 1, to = 1;
    for (int i = 0; i < n; i++) {
        const float t = i / 22050.f; seed = seed * 1664525u + 1013904223u; const float w = (int)seed / 2147483648.f;
        if (i % 3300 == 0) to = 0.35f + 0.65f * ((seed >> 8 & 255) / 255.f);
        swell += (to - swell) * 0.0006f;
        const float k = 0.035f + 0.16f * near_ * expf(-t * 2.5f);
        a += (w - a) * k; b += (a - b) * k; c += (b - c) * 0.016f;       // (c: what is too deep for speakers, taken off)
        const float crack = near_ * w * expf(-t * 14) * 0.35f, end = fminf(1, (n - i) / 11025.f);
        v[i] = ((b - c) * 7 * swell * expf(-t * 0.55f) * fminf(1, t * (2 + 30 * near_)) + crack) * end;
        top = fmaxf(top, fabsf(v[i]));
    }
    for (int i = 0; i < n; i++) s[i] = (short)(32000 * tanhf(v[i] * 1.6f / top));
    free(v);
    return s;
}
static bool g_silent;
static DWORD WINAPI thunder(void* p) {                     // (a thread: it waits as long as sound takes to arrive)
    const float far_ = (float)(size_t)p * 0.001f; const int n = 22050 * 5;     // kilometres
    short* s = rumble(n, GetTickCount() | 1, fmaxf(0, 1 - far_ / 1.5f));
    u8* w = (u8*)malloc(44 + n * 2);
    if (s && w) {
        const u32 h[11] = {0x46464952, 36u + n * 2, 0x45564157, 0x20746d66, 16, 1 | 1 << 16, 22050, 44100, 2 | 16 << 16, 0x61746164, n * 2u};
        const float loud = g_thunder * (1.1f - 0.13f * far_); for (int i = 0; i < n; i++) s[i] = (short)(s[i] * fmaxf(0.1f, fminf(1, loud)));
        memcpy(w, h, 44); memcpy(w + 44, s, n * 2);
        char to[512]; FILE* f;                             // a test aid: the sound as a file
        if (GetEnvironmentVariableA("GOWC_THUNDER", to, 512) && !fopen_s(&f, to, "wb")) { fwrite(w, 1, 44 + n * 2, f); fclose(f); }
        Sleep((DWORD)(far_ * 2900));
        DWORD id = 0; GetWindowThreadProcessId(GetForegroundWindow(), &id);
        if (!g_silent && id == GetCurrentProcessId()) PlaySoundA((LPCSTR)w, NULL, SND_MEMORY | SND_SYNC | SND_NODEFAULT);
    }
    free(s); free(w); return 0;
}
static void storm() {
    static float next = 4, since = 0, power, second; static u64 was; static unsigned seed = GetTickCount() | 1;
    const u64 t = GetTickCount64(); const float dt = fminf((t - was) * 0.001f, 0.1f); was = t;
    auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return (seed >> 8 & 0xffff) / 65535.f; };
    g_k.flash = g_k.flash_now = 0;
    static char lv[32]; if (g_frame % 30 == 0) strncpy_s(lv, level_name(), 31);
    if (g_storm < 0.5f || (g_storm < 1.5f && _strnicmp(lv, "Athn01", 6) && _strnicmp(lv, "zeus", 4))) { since = 99; return; }
    if ((next -= dt) <= 0) {
        static bool asked; if (!asked) { asked = true; char v[8]; g_silent = GetEnvironmentVariableA("GOWC_OFFSCREEN", v, 8) != 0; }
        static float always = -1; if (always < 0) { char v[16]; always = GetEnvironmentVariableA("GOWC_STORM_EVERY", v, 16) ? (float)atof(v) : 0; }      // a test aid
        const float far_ = 0.4f + 5 * rnd() * rnd();
        next = always > 0 ? always : 7 + 15 * rnd(); since = 0; second = 0.17f + 0.12f * rnd(); power = 1 / (0.75f + 0.45f * far_);
        g_k.bolt_side = atan2f(g_k.fwd[0], g_k.fwd[2]) + (rnd() - 0.5f) * 1.3f; g_k.bolt_seed = rnd() * 90;
        if (g_thunder > 0) { HANDLE h = CreateThread(NULL, 0, thunder, (void*)(size_t)(far_ * 1000), 0, NULL); if (h) CloseHandle(h); }
    }
    since += dt;
    static int hold = -1; if (hold < 0) { char v[8]; hold = GetEnvironmentVariableA("GOWC_STORM_HOLD", v, 8) != 0; }      // a test aid: the flash stands still
    if (hold) { since = second = 0.05f; next = 9; power = 1; g_k.bolt_side = atan2f(g_k.fwd[0], g_k.fwd[2]) + 0.25f; g_k.bolt_seed = 12; }
    if (since > 1.6f) return;
    g_k.flash_now = power * (expf(-since / 0.06f) + (since > second ? 0.75f * expf(-(since - second) / 0.22f) : 0));
    g_k.flash = g_k.flash_now * 1.2f * (g_k.fixed > 0.5f ? g_k.expose : 4);
}
static void find_lights() {
    static char to[512]; static DWORD to_n = GetEnvironmentVariableA("GOWC_LIGHTS", to, 512);       // a test aid: the lights and objects of the moment, every 5 seconds or so
    static float sun[3] = {0.45f, 0.8f, 0.4f}, color[3] = {1, 1, 1};
    static Lamp keep[512];
    static int kept;
    // One scale for all light: sun, moon and fire are as strong everywhere, and each area only says how far the lens is opened (expose).
    // It is multiplied in here and not at the end: what the rays find then stays in the range their formats and limits are made for
    const bool own = g_expose > 0;
    const float FIRE = 0.16f, SUN = 2.5f, MOON = 0.078f;
    static float exposed = 1;
    g_k.fixed = own ? 1.f : 0.f; g_k.expose = own ? g_expose : 1; g_k.rescale = g_k.expose / exposed; exposed = g_k.expose;
    if (to_n && g_frame % 300 == 150) fopen_s(&g_dump, to, "a");
    if (g_dump) fprintf(g_dump, "== frame %llu, camera %.0f %.0f %.0f\n", g_frame, g_at[0], g_at[1], g_at[2]);
    if (g_frame % 30 == 0 || g_dump) {                     // things that burn stay where they are
        g_lamps = 0;
        read_things();
        kept = g_lamps < 512 ? g_lamps : 512;
        memcpy(keep, g_lamp, sizeof(Lamp) * kept);
    }
    g_lamps = 0;
    for (int i = 0; i < kept; i++) {                       // each with its own flicker
        Lamp& l = keep[i];
        float t = GetTickCount64() % 1000000 * 0.001f, p = l.pos[0] * 0.37f + l.pos[2] * 0.73f;
        float f = 1 + g_flicker * (0.04f * sinf(t * 3.1f + p) + 0.025f * sinf(t * 7.3f + p * 2));     // (calm: many of them at once are restless)
        f *= own ? FIRE * g_torches * g_expose : g_torches * 2.8f;
        if (own) add_lamp(l.pos, l.range * g_fire_reach, l.color[0] * f * g_fire_tint[0], l.color[0] * f * g_fire_tint[1], l.color[0] * f * g_fire_tint[2], l.size);
        else add_lamp(l.pos, l.range, l.color[0] * f, l.color[1] * 0.9f * f, l.color[2] * 0.76f * f, l.size);
    }
    for (int i = 0; own && i < g_nplaced; i++) {           // the lamps set by hand for this area
        const Placed& q = g_placed[i]; const float t = GetTickCount64() % 1000000 * 0.001f, f = q.power * FIRE * g_expose * (1 + q.flicker * (0.04f * sinf(t * 3.1f + i) + 0.025f * sinf(t * 7.3f + 2 * i)));
        add_lamp(q.pos, q.range, q.color[0] * f, q.color[1] * f, q.color[2] * f, q.size);
    }
    float want[3] = {}, c[3] = {}, amb[3] = {};
    static float power, ambient[3];
    read_lights(want, c, amb);
    if (g_dump) { fclose(g_dump); g_dump = NULL; }
    float n = sqrtf(want[0] * want[0] + want[1] * want[1] + want[2] * want[2]), m = fmaxf(c[0], fmaxf(c[1], c[2]));
    const bool level = g_level_sun > 0.5f && n > 1e-3f;
    const float ease = g_k.keep > 0 ? 0.04f : 1.0f;        // from one area to the next without a jump
    // blue light is the moon's (or a storm's), all other the sun's. Each has its own strength, and a little of its own tint
    const int in = sky_of_level();
    if (in >= 0) g_moon = (g_two ? SKIES2 : SKIES)[in].moon; else if (level && m > 0) g_moon = c[2] > c[0] * 1.03f;
    // (where the night's main light is yellow, the makers meant the room's fires: the moon keeps its own colour. And some of their
    // lights take away, with colours below 0: a corridor's moon was yellow without any blue, and drew green stains)
    const bool fires = g_moon && c[2] < c[0];
    for (int i = 0; i < 3; i++) {
        sun[i] += ((level ? want[i] / n : g_sun[i]) - sun[i]) * ease;
        color[i] += ((level && m > 0 && !fires ? fmaxf(c[i] / m, 0.1f) : 1) - color[i]) * ease;
    }
    const float given = !level ? 0.8f : m > 0 ? fminf(m, 1.3f) : 0;
    power += ((in >= 0 || given >= 0.12f ? 0.45f + given * 0.55f : given * 4) - power) * ease;       // (where the level has a sky, it has its light)
    const auto& sky = (g_two ? SKIES2 : SKIES)[in >= 0 ? in : g_moon ? 0 : 4];
    const float tint[3] = {sky.r, sky.g, sky.b};
    g_k.wet = sky.wet * g_wet * (strncmp(sky.level, "Sewr", 4) ? 1 - g_k.indoor : 1);      // (rain leaves no puddles in a corridor or a cabin; the sewers are wet by themselves)
    g_k.sun_size = g_moon ? g_moon_size : g_sun_size;
    g_k.rain = in >= 0 && sky.wet >= 0.55f ? g_rain : 0;                   // (it rains in the stormy and swampy places)
    g_k.polish = sky.polish * g_floors;
    g_k.key = g_moon ? 0.075f : sky.g < 0.6f ? 0.10f : 0.20f;
    for (int i = 0; i < 3; i++) {
        g_k.sun_color[i] = color[i] * power * tint[i] * sky.power * (g_moon ? g_moonlight : g_sunlight);
        ambient[i] += (amb[i] - ambient[i]) * ease;
        g_k.ambient[i] = ambient[i] * (g_moon ? 0.25f : 0.5f);
    }
    if (own) {
        g_moon = g_is_moon > 0.5f;
        const float l = 0.2126f * g_sun_tint[0] + 0.7152f * g_sun_tint[1] + 0.0722f * g_sun_tint[2] + 1e-4f, m_ = 0.2126f * g_sky_tint[0] + 0.7152f * g_sky_tint[1] + 0.0722f * g_sky_tint[2] + 1e-4f;
        const float day = (g_moon ? MOON * g_moonlight / 1.9f : SUN * g_sunlight) * g_expose;       // (1.9 and 1: graphics.ini's values, so that its sliders still work)
        for (int i = 0; i < 3; i++) { g_k.sun_color[i] = g_sun_tint[i] / l * day * g_sun_power; g_k.sky_fill[i] = g_sky_tint[i] / m_ * day * 0.15f * g_k.sky_light; }
        g_k.sun_size = g_moon ? g_moon_size : g_sun_size;
        g_k.wet = sky.wet * g_wet * (strncmp(sky.level, "Sewr", 4) ? 1 - g_k.indoor : 1);
        // the brightness the middle of the picture should have, as light before the film (shared.hlsl film, for a grey)
        float lo_ = 1e-4f, hi_ = 4;
        for (int i = 0; i < 24; i++) {
            const float c_ = sqrtf(lo_ * hi_); float x = fmaxf(0, fminf(1, (log2f(c_) + 12.47393f) / 16.5f)); const float x2 = x * x, x4 = x2 * x2;
            x = 15.5f * x4 * x2 - 40.14f * x4 * x + 31.96f * x4 - 6.868f * x2 * x + 0.4298f * x2 + 0.1191f * x - 0.00232f; x = powf(fmaxf(x, 0), 1 + 0.6f * g_k.contrast);
            const float t_ = 0.06f * g_k.blacks + 1e-4f; x = x * (x * (1 + t_) / (x + t_)) * (1 + 0.6f * g_k.contrast * x * x);
            (x < g_aim[1] * 0.01f ? lo_ : hi_) = c_;
        }
        g_k.key = lo_ / fmaxf(g_k.exposure, 0.05f);
    }
    g_k.sky_own = own && g_k.sky_high[0] + g_k.sky_high[1] + g_k.sky_high[2] + g_k.sky_low[0] + g_k.sky_low[1] + g_k.sky_low[2] > 0 ? 1.f : 0.f;
    // the makers' light often falls straight down; from lower in the sky it casts long shadows (at most 55 degrees up)
    float from[3] = {sun[0], sun[1], sun[2]}, flat = sqrtf(sun[0] * sun[0] + sun[2] * sun[2]);
    // (the second game has lights from below, for drama on faces: a sun under the floor lights nothing. It stands 42 degrees up at least)
    from[1] = fmaxf(fabsf(from[1]), 0.9f * flat);
    const bool high = from[1] > g_sun_high * flat;
    static float stands[2];                                // the fixed sun: its side and height, in degrees
    static bool was_own;
    if (own) {
        // It does not wander: another side means another place. Seen from one to the other it goes out and comes up again
        static float up_ = 1;
        const bool moves = fabsf(remainderf(g_sun_side - stands[0], 360)) > 2 || fabsf(g_sun_up - stands[1]) > 2;
        up_ = fmaxf(0, fminf(1, up_ + (moves ? -0.05f : 0.03f)));
        if (!was_own || g_k.keep < 0.5f || (moves && up_ <= 0)) { if (moves) g_k.place = (float)(((int)g_k.place + 1) & 4095); stands[0] = g_sun_side; stands[1] = g_sun_up; if (g_k.keep < 0.5f || !was_own) up_ = 1; }
        for (int i = 0; i < 3; i++) g_k.sun_color[i] *= up_;
        const bool hours = g_k.hours > 0.5f;               // (the clock moves it slowly: no going out and coming up again)
        const float a = ((hours && g_hour_side < 999 ? g_hour_side : stands[0]) + (hours ? g_sun_turn : 0)) * 0.01745329f, b = (hours ? g_sun_stands : stands[1]) * 0.01745329f;
        from[0] = sinf(a) * cosf(b); from[1] = sinf(b); from[2] = cosf(a) * cosf(b);
        read_suns();
        g_k.base_sun[0] = sinf(b) * g_k.right[1] + cosf(b) * g_k.right[2]; g_k.base_sun[1] = sinf(b) * g_k.up[1] + cosf(b) * g_k.up[2]; g_k.base_sun[2] = sinf(b) * g_k.fwd[1] + cosf(b) * g_k.fwd[2];
        if (g_k.keep < 0.5f) g_sides_seen = 0;
        was_own = true;
    } else {
    was_own = false;
    if (high) {
        if (flat < 1e-3f) { from[0] = g_sun[0]; from[2] = g_sun[2]; flat = sqrtf(from[0] * from[0] + from[2] * from[2]) + 1e-6f; }
        from[1] = g_sun_high * flat;
    }
    {
        static float turn = 0, goal = 0;
        static int dark = 0, rest = 0;
        const float STEP = 0.78539816f;
        // (1: straight from behind the camera, where every shadow hides behind what casts it: flat, as a photo with a flash. Light from the
        // side or from ahead draws the shapes; half the view lit is plenty)
        auto behind = [&](float t) { float f = sqrtf(g_k.fwd[0] * g_k.fwd[0] + g_k.fwd[2] * g_k.fwd[2]) * flat + 1e-6f, c = cosf(t), s = sinf(t);
            return -((from[0] * c - from[2] * s) * g_k.fwd[0] + (from[0] * s + from[2] * c) * g_k.fwd[2]) / f; };
        auto best = [&]() { int k = 0; float top = -9; for (int i = 0; i < 8; i++) { float v = fminf(g_side[i], 0.45f) - 0.3f * fmaxf(behind(i * STEP), 0) - 0.3f * fmaxf(g_side[i] - 0.7f, 0) - (high || !i ? 0 : 0.12f); if (v > top) { top = v; k = i; } } return k; };
        if (g_k.fresh > 0.5f) {
            float off = 9;
            for (int k = 0; high && k < 8; k += 2) { float o = fabsf(behind(k * STEP) + 0.3f); if (o < off) { off = o; goal = k * STEP; } }
            if (!high) goal = 0;
            turn = goal; g_sides_seen = 0; dark = rest = 0;
        }
        const int seen = g_sides_seen;
        read_suns();
        if (g_sides_seen == 40 && seen == 39) turn = goal = best() * STEP;          // (the place has only just faded in)
        g_sunlit = g_sides_seen > 8 && g_k.sun_color[1] > 0.3f ? g_side[((int)floorf(goal / STEP + 0.5f) % 8 + 8) % 8] : 0;
        const int at = (int)lroundf(goal / STEP) & 7;
        dark = g_sides_seen > 40 && g_side[at] < fmaxf(0.03f, 0.45f * g_side[best()]) ? dark + 1 : 0;
        if (rest > 0) rest--;
        if (dark > 150 && !rest) { int k = best(); rest = 1800; dark = 0; if (g_side[k] > 0.15f) goal = k * STEP; }      // an area the sun does not reach at all: it moves on, slowly
        // (it goes out, and comes up again on the new side: swinging round, as it did, it dragged every shadow over the ground)
        static float up_ = 1;
        const bool moves = fabsf(remainderf(goal - turn, 6.2831853f)) > 0.01f;
        up_ = fmaxf(0, fminf(1, up_ + (moves ? -0.03f : 0.012f)));
        if (moves && up_ <= 0) turn = goal;
        for (int i = 0; i < 3; i++) g_k.sun_color[i] *= up_;
        if (g_frame % 600 == 0) mlog("graphics: sun side %d of %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f\n", at, g_side[0], g_side[1], g_side[2], g_side[3], g_side[4], g_side[5], g_side[6], g_side[7]);
        n = sqrtf(flat * flat + from[1] * from[1]) + 1e-6f;
        for (int i = 0; i < 3; i++) g_k.base_sun[i] = 0;
        for (int i = 0; i < 3; i++) { g_k.base_sun[0] += from[i] * g_k.right[i] / n; g_k.base_sun[1] += from[i] * g_k.up[i] / n; g_k.base_sun[2] += from[i] * g_k.fwd[i] / n; }
        float c = cosf(turn), q = sinf(turn), x = from[0];
        from[0] = x * c - from[2] * q; from[2] = x * q + from[2] * c;
    }
    }
    n = sqrtf(from[0] * from[0] + from[1] * from[1] + from[2] * from[2]);
    g_k.sun[0] = g_k.sun[1] = g_k.sun[2] = 0;
    for (int i = 0; i < 3 && n > 1e-3f; i++) { g_k.sun[0] += from[i] * g_k.right[i] / n; g_k.sun[1] += from[i] * g_k.up[i] / n; g_k.sun[2] += from[i] * g_k.fwd[i] / n; }
    qsort(g_lamp, g_lamps, sizeof(Lamp), nearer);
    Light* out = (Light*)up(sizeof(Light) * MAX_LIGHTS, &g_lights_at);
    g_light_out = out;
    int count = 0;
    for (int i = 0; i < g_lamps && count < MAX_LIGHTS; i++) {
        const Lamp& l = g_lamp[i];
        bool twin = false;                                 // (a torch often has a glow, a fire and a sound in one place)
        for (int k = 0; k < i && !twin; k++) {
            float d = 0;
            for (int j = 0; j < 3; j++) d += (g_lamp[k].pos[j] - l.pos[j]) * (g_lamp[k].pos[j] - l.pos[j]);
            twin = d < 30 * 30;
        }
        float v[3] = {l.pos[0] - g_at[0], l.pos[1] - g_at[1], l.pos[2] - g_at[2]}, z = v[0] * g_k.fwd[0] + v[1] * g_k.fwd[1] + v[2] * g_k.fwd[2];
        if (twin || z < -l.range) continue;
        // a wall that was never in view cannot throw a shadow: a fire out of sight fades with its distance, or it would
        // shine through walls nobody knows of
        float x = v[0] * g_k.right[0] + v[2] * g_k.right[2], y = v[0] * g_k.up[0] + v[1] * g_k.up[1] + v[2] * g_k.up[2];
        float out_ = z > 1 ? fmaxf(fabsf(x) / (z * g_k.tan_x), fabsf(y) / (z * g_k.tan_y)) - 1 : 9, gone = fminf(1, fmaxf(0, out_ * 2));
        float f = 1 - gone * fminf(1, fmaxf(0, sqrtf(l.far_) - 300) / 900);
        if (f < 0.01f) continue;
        out[count++] = {{x, y, z}, l.range, {l.color[0] * f, l.color[1] * f, l.color[2] * f}, l.size};
    }
    g_k.lights = (float)count;
    static char facts[512]; static const DWORD facts_n = GetEnvironmentVariableA("GOWC_FACTS", facts, 512);      // a test aid for obj/tour.py: where we are and what the light finds there (sides: 0, 45, .. 315 degrees, how much of the view a light from there reaches)
    if (facts_n && g_frame % 20 == 0) {
        FILE* f = NULL; fopen_s(&f, facts, "w");
        if (f) { char cam[24]; camera_name(cam);
            fprintf(f, "%llu %s %s %s lights %d burning %d own %d sun %.0f %.0f expose %.3f key %.4f sides", g_frame, level_here()[0] ? level_here() : "-", g_area ? g_area->name.c_str() : "-", cam[0] ? cam : "-", count, kept, (int)own, stands[0], stands[1], g_k.expose, g_k.key);
            for (int i = 0; i < 8; i++) fprintf(f, " %.2f", g_side[(8 - i) & 7]);
            fprintf(f, "\n"); fclose(f); }
    }
}

// Photo mode: F7 renders two seconds at Ultra without motion blur (the light gathers over the frames), then saves the
// picture as the game hands it to the upscaler (photos\photo_<date>_<time>.bmp beside graphics.ini's folder)
static int g_photo;                  // frames left before the picture is taken
static u64 g_photo_ready;            // the frame its copy can be read (0: none waiting)
static ID3D12Resource* g_photo_back;
static u32 g_photo_w, g_photo_h, g_photo_fmt, g_photo_pitch;
static void key() {
    static bool was, was7;
    DWORD pid = 0;
    bool now = (GetAsyncKeyState(VK_F6) & 0x8000) != 0, now7 = (GetAsyncKeyState(VK_F7) & 0x8000) != 0;
    if ((now && !was) || (now7 && !was7)) GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    if (pid == GetCurrentProcessId()) {
        if (now && !was) { g_on = !g_on; mlog("graphics: %s\n", g_on ? "on" : "off"); }
        if (now7 && !was7 && !g_photo && !g_photo_ready) { g_photo = 120; mlog("graphics: photo in two seconds, hold still\n"); }
    }
    was = now; was7 = now7;
    static DWORD at = 1, t0;                                                  // a test aid: GOWC_PHOTOTEST=<ms> takes a photo that long after start
    if (at == 1) { char v[16]; at = GetEnvironmentVariableA("GOWC_PHOTOTEST", v, 16) ? (DWORD)atoi(v) : 0; t0 = GetTickCount(); }
    if (at && GetTickCount() - t0 >= at) { at = 0; g_photo = 120; mlog("graphics: photo test\n"); }
}
// one pixel of the picture as 8 bit sRGB-ish blue, green, red (the formats the port hands over)
static void photo_pixel(const u8* p, u32 fmt, u8* bgr) {
    float c[3];
    if (fmt == DXGI_FORMAT_R16G16B16A16_FLOAT) {
        for (int k = 0; k < 3; k++) {
            uint16_t h = ((const uint16_t*)p)[k];
            u32 e = h >> 10 & 31, m = h & 1023;
            float v = e ? ldexpf(1 + m / 1024.f, (int)e - 15) : ldexpf(m / 1024.f, -14);
            c[k] = h >> 15 ? 0 : powf(fminf(v, 1), 1 / 2.2f);
        }
    } else if (fmt == DXGI_FORMAT_R10G10B10A2_UNORM) {
        u32 v = *(const u32*)p;
        for (int k = 0; k < 3; k++) c[k] = (v >> (10 * k) & 1023) / 1023.f;
    } else if (fmt == DXGI_FORMAT_B8G8R8A8_UNORM || fmt == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB) {
        c[0] = p[2] / 255.f; c[1] = p[1] / 255.f; c[2] = p[0] / 255.f;
    } else { c[0] = p[0] / 255.f; c[1] = p[1] / 255.f; c[2] = p[2] / 255.f; }
    for (int k = 0; k < 3; k++) bgr[2 - k] = (u8)(fminf(fmaxf(c[k], 0), 1) * 255 + 0.5f);
}
static u32 photo_bytes(u32 fmt) { return fmt == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4; }
static void photo_copy(ID3D12GraphicsCommandList* cl, Tex* color, u32 w, u32 h) {
    const D3D12_RESOURCE_DESC rd = color->res->GetDesc();
    if (rd.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || rd.SampleDesc.Count != 1 || rd.Width < w || rd.Height < h) { mlog("graphics: the picture cannot be copied for a photo\n"); return; }
    const u32 fmt = color->fmt, bpp = photo_bytes(fmt), pitch = (w * bpp + 255) & ~255u;   // (the copy in the resource's own format: it may be typeless)
    if (!g_photo_back || g_photo_w != w || g_photo_h != h || g_photo_fmt != fmt) {
        bury(g_photo_back); g_photo_back = NULL;
        D3D12_HEAP_PROPERTIES hp = {D3D12_HEAP_TYPE_READBACK};
        D3D12_RESOURCE_DESC d = {};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = (u64)pitch * h; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(g_dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST, NULL, IID_PPV_ARGS(&g_photo_back)))) { mlog("graphics: no memory for the photo\n"); return; }
        g_photo_w = w; g_photo_h = h; g_photo_fmt = fmt; g_photo_pitch = pitch;
    }
    to(cl, color->res, color->state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION from = {color->res, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX}, into = {g_photo_back, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    into.PlacedFootprint = {0, {rd.Format, w, h, 1, pitch}};
    const D3D12_BOX box = {0, 0, 0, w, h, 1};                                    // (the texture may be larger than the picture in it)
    cl->CopyTextureRegion(&into, 0, 0, 0, &from, &box);
    to(cl, color->res, color->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    g_photo_ready = g_frame + RING;
    mlog("graphics: photo taken (%ux%u, format %u)\n", w, h, fmt);                                              // (the card is done with it by then)
}
static void photo_save() {
    u8* m = NULL;
    D3D12_RANGE all = {0, (SIZE_T)g_photo_pitch * g_photo_h};
    g_photo_ready = 0;
    if (FAILED(g_photo_back->Map(0, &all, (void**)&m)) || !m) { mlog("graphics: the photo could not be read\n"); return; }
    wchar_t dir[1024], path[1100];
    _snwprintf_s(dir, 1024, _TRUNCATE, L"%s\\photos", g_dir);
    CreateDirectoryW(dir, NULL);
    SYSTEMTIME t; GetLocalTime(&t);
    _snwprintf_s(path, 1100, _TRUNCATE, L"%s\\photo_%04d%02d%02d_%02d%02d%02d.bmp", dir, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    const u32 w = g_photo_w, h = g_photo_h, row = (w * 3 + 3) & ~3u, bpp = photo_bytes(g_photo_fmt);
    std::vector<u8> out(54 + (size_t)row * h, 0);
    u8* b = out.data();
    b[0] = 'B'; b[1] = 'M'; *(u32*)(b + 2) = (u32)out.size(); *(u32*)(b + 10) = 54; *(u32*)(b + 14) = 40;
    *(int*)(b + 18) = (int)w; *(int*)(b + 22) = (int)h; *(uint16_t*)(b + 26) = 1; *(uint16_t*)(b + 28) = 24; *(u32*)(b + 34) = row * h;
    for (u32 y = 0; y < h; y++)
        for (u32 x = 0; x < w; x++) photo_pixel(m + (size_t)y * g_photo_pitch + (size_t)x * bpp, g_photo_fmt, b + 54 + (size_t)(h - 1 - y) * row + x * 3);   // (a bitmap is stored bottom up)
    D3D12_RANGE none = {0, 0};
    g_photo_back->Unmap(0, &none);
    FILE* f = NULL;
    _wfopen_s(&f, path, L"wb");
    bool ok = f && fwrite(b, 1, out.size(), f) == out.size();
    if (f) ok = fclose(f) == 0 && ok;
    mlog(ok ? "graphics: photo saved (%ux%u) in the photos folder\n" : "graphics: the photo could not be saved\n", w, h);
}

static void draw(ID3D12GraphicsCommandList* cl, Tex* color, Tex* depth, u32 w, u32 h) {
    static bool bad, said;
    static u64 t_ini, t_hlsl;
    if (bad || !color->res || !depth->res || !w || !h) return;
    if (!g_dev && !init(cl)) { bad = true; mlog("graphics: Direct3D set-up failed, effects off\n"); return; }
    g_frame++;
    for (size_t i = 0; i < g_grave.size();)
        if (g_grave[i].at <= g_frame) { g_grave[i].what->Release(); g_grave[i] = g_grave.back(); g_grave.pop_back(); } else i++;
    DXGI_FORMAT out = (DXGI_FORMAT)color->fmt;
    static const bool test = GetEnvironmentVariableW(L"GOWC_INI", NULL, 0) != 0;
    if (g_frame % (test ? 8 : 30) == 1 || out != g_out) {
        static char was_level[32];
        u64 t = stamp_of(L"graphics.ini") + stamp_of(L"places.ini") + stamp_of(L"areas.ini");
        if (t != t_ini || test || strcmp(was_level, level_name())) { const bool load = strcmp(was_level, level_name()) != 0; t_ini = t; strncpy_s(was_level, level_name(), 31); read_ini(load); apply_resolution(); }
        t = stamp_of(L"graphics.hlsl") + stamp_of(L"shared.hlsl") + stamp_of(L"rtx_ps.cso");
        if ((t != t_hlsl || out != g_out) && !InterlockedExchange(&g_busy, 1)) {
            t_hlsl = t; g_out = out;
            HANDLE th = CreateThread(NULL, 0, make_pipes, NULL, 0, NULL);
            if (th) CloseHandle(th); else g_busy = 0;
        }
    }
    key();
    if (g_photo_ready && g_frame >= g_photo_ready) photo_save();
    // (the photo's frames: Ultra and no motion blur, for this frame only; read_ini's values come back after it)
    struct Keep { float q, m; ~Keep() { g_k.quality = q; g_k.motion = m; } } keep_ = {g_k.quality, g_k.motion};
    if (g_photo > 0) { g_k.quality = 4; g_k.motion = 0; }
    // the card falls behind (a heavy place, or it is hot and has slowed down): bounce rays go first, the eye misses them least
    const float mine_ = (float)(g_ms[T_BUILT] + g_ms[T_PREPPED] + g_ms[T_TRACE1] + g_ms[T_TRACED] + g_ms[T_SMOOTH] + g_ms[T_END]);
    g_k.thrift = g_steady < 0.5f || g_k.quality > 3.5f ? 0 : fmaxf(0, fminf(1, g_k.thrift + fmaxf(-0.004f, fminf(0.01f, (mine_ - 11.5f) * 0.004f))));
    const Pipes* p = g_pipes;
    g_rtx_want = g_on && g_use > 0.5f && g_rtx > 0.5f;
    if (!g_on || g_use < 0.5f || !p || p->out != out || !camera()) return;
    if (!make_textures(w, h)) { bad = true; mlog("graphics: no video memory, effects off\n"); return; }
    if (!said) {
        said = true;
        mlog("graphics: running, picture format %u, depth format %u, near %.0f far %.0f, view %.3f x %.3f\n", color->fmt, depth->fmt, g_k.zn, g_k.zf, g_k.tan_x, g_k.tan_y);
    }
    g_k.size[0] = (float)w; g_k.size[1] = (float)h; g_k.size[2] = 1.0f / w; g_k.size[3] = 1.0f / h;
    g_k.frame = (float)(g_frame & 2047);
    g_k.time = (float)(GetTickCount64() % 3600000) * 0.001f;
    {   // how much the port stretches our picture onto the window (1.5: 720p on a 1080p screen): the sharpening is set for it
        static HWND win; static u64 looked;
        if (!win || (g_frame & 255) == 0) {
            struct S { static BOOL CALLBACK f(HWND hw, LPARAM lp) { DWORD id; GetWindowThreadProcessId(hw, &id); if (id == GetCurrentProcessId() && IsWindowVisible(hw) && !GetWindow(hw, GW_OWNER)) { *(HWND*)lp = hw; return FALSE; } return TRUE; } };
            if (looked != g_frame) { looked = g_frame; win = NULL; EnumWindows(S::f, (LPARAM)&win); }
        }
        RECT rc;
        g_k.upscale = win && GetClientRect(win, &rc) && rc.bottom > 0 ? (float)rc.bottom / h : 1;
        if (win && rc.bottom > 200) { g_win_h = rc.bottom; apply_resolution(); }
    }
    g_pass = 0;
    g_up_used = 0;
    const bool cut = g_k.keep < 0.5f;
    if (find_area(cut)) read_ini(cut);
    slide(cut);
    const Hours hours_;
    find_lights();
    storm();
    int shapes = 0;
    mark(cl, T_START);
    pass_time(cl, -1);
    if (g_rtx_want && p->p[P_TRACE] && p->p[P_SHARE]) {
        const int at = PARTS_AT + (int)(g_frame % RING) * PART + PASSES * SRVS;
        for (int i = 0; i < MAX_SHAPES && g_frame <= RING; i++) view(at + i, NULL, F16);
        Eye eye;
        memcpy(eye.pos, g_at, 12); memcpy(eye.right, g_k.right, 12); memcpy(eye.up, g_k.up, 12); memcpy(eye.fwd, g_k.fwd, 12);
        eye.tan_x = g_k.tan_x; eye.tan_y = g_k.tan_y;
        shapes = rtx_build(cl, eye, at, g_frame);
    }
    static char trace[512]; static DWORD trace_n = GetEnvironmentVariableA("GOWC_TRACE", trace, 512);      // a test aid: what the light is made of, frame by frame
    if (trace_n) {
        static FILE* f; if (!f) fopen_s(&f, trace, "w");
        float sum = 0; const Light* l = (const Light*)g_light_out; for (int i = 0; i < (int)g_k.lights; i++) sum += l[i].color[0];
        float s[3]; for (int i = 0; i < 3; i++) s[i] = g_k.sun[0] * g_k.right[i] + g_k.sun[1] * g_k.up[i] + g_k.sun[2] * g_k.fwd[i];
        if (f) { fprintf(f, "%llu %u keep %.0f fresh %.0f traced %d lights %.0f sum %.2f shapes %d solid %d glow %d kept %d unseen %d lost %d sun %.3f %.3f %.3f power %.3f amb %.3f at %.0f %.0f %.0f motion %d\n", g_frame, GetTickCount(), g_k.keep, g_k.fresh, (int)g_traced, g_k.lights, sum, shapes,
            (int)g_rtx_solid, (int)g_rtx_glow, (int)g_rtx_kept, (int)g_rtx_unseen, (int)g_rtx_lost, s[0], s[1], s[2], g_k.sun_color[1], g_k.ambient[1], g_at[0], g_at[1], g_at[2], g_rtx_motion ? 1 : 0); if (g_frame % 60 == 0) fflush(f); }
    }
    if (!shapes) g_traced = false;
    if (!g_traced) { g_k.keep = 0; g_k.fresh = 1; g_k.balance[0] = g_k.balance[1] = g_k.balance[2] = 1; g_k.lit_gain = 1; }
    g_k.rt = shapes ? 1.0f : 0.0f;
    memcpy(up(sizeof g_k, &g_k_at), &g_k, sizeof g_k);
    mark(cl, T_BUILT);
    g_what = NPASS; pass_time(cl, NPASS);
    ID3D12DescriptorHeap* heaps[1] = {g_srv};
    cl->SetDescriptorHeaps(1, heaps);
    cl->SetGraphicsRootSignature(g_root);
    cl->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    // the game's picture and depth into ours: light values and distances
    int slot = next_slot();
    to(cl, color->res, color->state, READ);
    to(cl, depth->res, depth->state, READ);
    view(slot, color->res, out);
    view(slot + 1, depth->res, (DXGI_FORMAT)depth->fmt);
    for (int i = 2; i < SRVS; i++) view(slot + i, NULL, F16);
    for (int i : {HDR, DEPTH}) to(cl, g_tex[i], &g_state[i], D3D12_RESOURCE_STATE_RENDER_TARGET);
    g_what = P_PREP;
    fill(cl, p->p[P_PREP], slot, {HDR, DEPTH}, w, h, w, h);
    pass(cl, p, P_NORMAL, {NORMAL}, {HDR, DEPTH});
    mark(cl, T_PREPPED);
    D3D12_RESOURCE_STATES m = D3D12_RESOURCE_STATE_RENDER_TARGET;       // (the port's motion vectors: read until the last pass)
    if (shapes) {
        const int now = (int)(g_frame & 1), was = !now;
        cl->SetGraphicsRootDescriptorTable(2, g_srv->GetGPUDescriptorHandleForHeapStart());
        cl->SetGraphicsRootShaderResourceView(4, g_rtx_tlas);
        cl->SetGraphicsRootShaderResourceView(5, g_rtx_shapes);
        cl->SetGraphicsRootShaderResourceView(6, g_rtx_verts);
        cl->SetGraphicsRootShaderResourceView(7, g_lights_at);
        cl->SetGraphicsRootShaderResourceView(8, g_rtx_norms ? g_rtx_norms : g_rtx_verts);
        cl->SetGraphicsRootUnorderedAccessView(9, g_rtx_cells);
        if (g_rtx_motion) to(cl, g_rtx_motion, &m, READ);
        pass(cl, p, P_TRACE, {GI, RAY, ALBEDO, FACE, WAY, AIR, FOUND0 + now, WORTH0 + now}, {HDR, DEPTH, NORMAL, SKY0 + was, LIT, PAST_N0 + was, FOUND0 + was, WORTH0 + was, -2});
        mark(cl, T_TRACE1);
        pass(cl, p, P_SHARE, {GI2, WAY2}, {HDR, DEPTH, NORMAL, GI, WAY, FACE, FOUND0 + now, WORTH0 + now});
        mark(cl, T_TRACED);
        pass(cl, p, P_PAST, {PAST_A0 + now, PAST_B0 + now, PAST_N0 + now, PAST_C0 + now, PAST_D0 + now},
             {GI2, DEPTH, NORMAL, RAY, PAST_A0 + was, PAST_B0 + was, PAST_N0 + was, -2, WAY2, PAST_C0 + was, AIR, PAST_D0 + was});
        if (g_k.quality > 3.5) {           // (high: four rounds; below: three, the finest left out)
            pass(cl, p, P_SMOOTH, {GI2, RAY2, WAY2, AIR2}, {PAST_A0 + now, DEPTH, NORMAL, PAST_B0 + now, PAST_N0 + now, PAST_C0 + now, PAST_D0 + now, FACE}, 1);
            pass(cl, p, P_SMOOTH, {GI, RAY, WAY, AIR}, {GI2, DEPTH, NORMAL, RAY2, PAST_N0 + now, WAY2, AIR2, FACE}, 2);
        } else pass(cl, p, P_SMOOTH, {GI, RAY, WAY, AIR}, {PAST_A0 + now, DEPTH, NORMAL, PAST_B0 + now, PAST_N0 + now, PAST_C0 + now, PAST_D0 + now, FACE}, 2);   // low: three rounds
        pass(cl, p, P_SMOOTH, {GI2, RAY2, WAY2, AIR2}, {GI, DEPTH, NORMAL, RAY, PAST_N0 + now, WAY, AIR, FACE}, 4);
        pass(cl, p, P_SMOOTH, {GI, RAY, WAY, AIR}, {GI2, DEPTH, NORMAL, RAY2, PAST_N0 + now, WAY2, AIR2, FACE}, 8);
        mark(cl, T_SMOOTH);
        pass(cl, p, P_LIT, {LIT}, {HDR, DEPTH, NORMAL, GI, RAY, GAIN0 + was, ALBEDO, FACE, WAY, AIR});
        pass(cl, p, P_METER, {GAIN0 + now, SKY0 + now}, {HDR, DEPTH, LIT, GAIN0 + was, SKY0 + was, FACE, ALBEDO});
        if (p->p[P_SUNS]) { pass(cl, p, P_SUNS, {SUNS}, {HDR, DEPTH, NORMAL, ALBEDO, FACE, LIT, GAIN0 + now}); keep_suns(cl); }
        g_traced = true;
    } else {
        pass(cl, p, P_GI, {GI}, {HDR, DEPTH, NORMAL});
        pass(cl, p, P_BLUR_X, {GI2}, {GI, DEPTH, NORMAL});
        pass(cl, p, P_BLUR_Y, {GI}, {GI2, DEPTH, NORMAL});
        pass(cl, p, P_RAY, {RAY}, {HDR, DEPTH, NORMAL});
        pass(cl, p, P_BLUR_X, {RAY2}, {RAY, DEPTH, NORMAL});
        pass(cl, p, P_BLUR_Y, {RAY}, {RAY2, DEPTH, NORMAL});
    }
    const int gain = GAIN0 + (int)(g_frame & 1);
    if (shapes) pass(cl, p, P_DOWN0, {B0}, {LIT, gain}); else pass(cl, p, P_DOWN0, {B0}, {HDR});
    for (int i = B1; i <= B6; i++) pass(cl, p, P_DOWN, {i}, {i - 1});
    pass(cl, p, P_UP, {U5}, {B6, B5});
    for (int i = 4; i >= 0; i--) pass(cl, p, P_UP, {U0 + i}, {U0 + i + 1, B0 + i});
    pass(cl, p, P_LENS, {PIC}, {HDR, DEPTH, NORMAL, GI, RAY, U0, U3, shapes ? LIT : -1, shapes ? gain : -1, shapes ? AIR : -1, shapes ? FACE : -1, shapes ? SKY0 + (int)(g_frame & 1) : -1});
    pass(cl, p, P_SOFT, {SOFT0}, {PIC});
    pass(cl, p, P_SOFT2, {SOFT1}, {SOFT0});
    D3D12_RENDER_TARGET_VIEW_DESC rd = {};
    rd.Format = out;
    rd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    g_dev->CreateRenderTargetView(color->res, &rd, rtv(NTEX));
    to(cl, color->res, color->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
    pass(cl, p, P_FINAL, {NTEX}, {HDR, DEPTH, NORMAL, GI, RAY, PIC, shapes ? ALBEDO : -1, SOFT1, shapes ? gain : -1, shapes ? FACE : -1, shapes ? AIR : -1, shapes ? -2 : -1, shapes ? WAY : -1});
    if (g_photo > 0 && --g_photo == 0) photo_copy(cl, color, w, h);
    if (shapes && g_rtx_motion) to(cl, g_rtx_motion, &m, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (shapes) mark(cl, T_END);
    pass_times_done(cl);
    static LARGE_INTEGER was_, now_t, hz;                    // how the frames really come, slow ones too
    static float whole, worst; static int slow_;
    if (!hz.QuadPart) QueryPerformanceFrequency(&hz);
    QueryPerformanceCounter(&now_t);
    const float took = was_.QuadPart ? (float)((now_t.QuadPart - was_.QuadPart) * 1000.0 / hz.QuadPart) : 0;
    was_ = now_t; whole += took; worst = fmaxf(worst, took); slow_ += took > 50;
    if (g_frame % 240 == 0) { mlog("graphics: %.1f frames a second, the slowest %.0f ms, %d over 50 ms\n", 240000 / fmaxf(whole, 1), worst, slow_); whole = worst = 0; slow_ = 0; }
    if (g_frame % 240 == 0) mlog("graphics: card ms (q %.0f, %.0fx%.0f): build %.1f, rays %.1f, smooth %.1f, picture %.1f (prep %.1f, trace %.1f, share %.1f)\n", g_k.quality, g_k.size[0], g_k.size[1], g_ms[T_BUILT], g_ms[T_PREPPED] + g_ms[T_TRACE1] + g_ms[T_TRACED], g_ms[T_SMOOTH], g_ms[T_END], g_ms[T_PREPPED], g_ms[T_TRACE1], g_ms[T_TRACED]);
    if (g_frame % (GetEnvironmentVariableA("GOWC_LIGHTS", NULL, 0) ? 150 : 600) == 0) mlog("graphics: %d shapes (%u moving, %u glows, %u lost; %u kept, %u of them out of sight), %u triangles anew, %.0f lights, %s %.2f %.2f %.2f, ambient %.2f %.2f %.2f\n", shapes, g_rtx_solid, g_rtx_glow, g_rtx_lost, g_rtx_kept, g_rtx_unseen, g_rtx_tris,
        g_k.lights, g_moon ? "moon" : "sun", g_k.sun_color[0], g_k.sun_color[1], g_k.sun_color[2], g_k.ambient[0], g_k.ambient[1], g_k.ambient[2]);
}

static bool upscale(ID3D12GraphicsCommandList* cl, Tex* color, Tex* depth, u32 rw, u32 rh, u32 ow, u32 oh) {
    draw(cl, color, depth, rw, rh);
    rtx_done(cl);
    return g_upscale(cl, color, depth, rw, rh, ow, oh);
}

void graphics_start(const wchar_t* dir) {
    wcscpy_s(g_dir, dir);
    g_exe = (u8*)GetModuleHandleW(NULL);
    wchar_t exe[1024] = L"";
    GetModuleFileNameW(NULL, exe, 1024);
    if (wcslen(exe) > 8 && !_wcsicmp(exe + wcslen(exe) - 8, L"gow2.exe")) {      // found by obj/match.py
        g_two = true;
        AT_UPSCALE = 0x4aa3cf; F_UPSCALE = 0x36a040; CAMS = 0x783b30; FLIPS = 0xc752f8; CAM_OFS = 0xc75288; CLASSES = 0x62a380; LIGHTS = 0x62a790; RATIOS = 0x669490;
        HERO_CAM = 0x8b74f0; CAM_NAME = 0x130; SLOT_FLAGS = 0x24;
    }
    if (!port_version()) { mlog("graphics: not made for this version of the port: effects off\n"); return; }
    for (u32* a : {&AT_UPSCALE, &F_UPSCALE, &CAMS, &FLIPS, &CAM_OFS, &CLASSES, &LIGHTS, &RATIOS, &HERO_CAM}) *a = port_at(*a);
    LEVEL_SLOTS = g_two ? G_LEVELS + 0x454 : port_at(LEVEL_SLOTS);
    INT32 rel = F_UPSCALE - (AT_UPSCALE + 5);
    if (g_exe[AT_UPSCALE] != 0xe8 || memcmp(g_exe + AT_UPSCALE + 1, &rel, 4)) {
        mlog("graphics: unexpected code: effects off\n");
        return;
    }
    g_k.ao = 1; g_k.gi = 1; g_k.shadow = 0.5f; g_k.sun_len = 110; g_k.reflect = 0.6f; g_k.bloom = 0.5f; g_k.contrast = 0.35f;
    g_k.torches = g_k.haze = g_k.sky_light = g_k.glow = g_k.detail = g_k.shine = g_k.shafts = g_k.fine = 1; g_k.sharp = 0.6f; g_k.base = 0.1f; g_k.quality = 3; g_k.fog = g_k.rim = 1; g_k.dof = g_k.motion = 0; g_k.metal = 1; g_k.albedo_gain = 1; g_k.saturation = 1.1f; g_k.exposure = 1; g_k.radius = 45; g_k.relight = 0.35f; g_k.fade = 2500; g_k.vignette = 0.25f; g_k.materials = g_k.leaves = g_k.clouds = g_k.mist = g_k.surface = g_k.closeup = 1; g_k.new_sky = 0.7f; g_k.balance[0] = g_k.balance[1] = g_k.balance[2] = 1; g_k.lit_gain = 1; g_k.blacks = 1; g_k.glare = 1; g_k.fog_cap = 0.6f; g_k.body_light = 1; g_k.fog_bright = 0.7f; g_k.fog_tint = 0; g_k.lamp_size = 1; g_k.fog_height = 1500; g_k.ripples = 1; g_k.gold = g_k.water = 1; g_k.bold = 1; g_k.lift = 0; g_k.gamma = g_k.gain = 1; g_k.warmth = 0;
    g_k.expose = g_k.rescale = g_k.trim = 1; g_k.adapt = 0.5f; g_k.darkest = 0.5f; g_k.brightest = 4; g_k.fire_cap = 1.6f; for (int i = 0; i < 3; i++) g_k.shade_tint[i] = g_k.light_tint[i] = 1;
    read_ini(true);
    apply_resolution();
    u8* stub = near_page(g_exe);
    if (!stub) { mlog("graphics: no memory near gow1.exe: effects off\n"); return; }
    g_upscale = (UpscaleFn)(g_exe + F_UPSCALE);
    call_to(g_exe + AT_UPSCALE, stub, (void*)upscale);
    mlog("graphics: waiting for the first upscaled frame (needs Upscaler=FSR or DLSS in settings.ini)\n");
}
