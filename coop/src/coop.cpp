#include <algorithm>
// God of War 1 (PC port) online co-op. Each player runs a whole game of their own; this DLL shows the friend's Kratos in
// it and keeps the two worlds alike. Everything it calls is found by name in the player's own gow1.exe.
#include "net.h"
#include "pose.h"
#include "ui.h"
#include <map>
#include <shlwapi.h>
static std::wstring g_dir;
static CRITICAL_SECTION g_log_lock;
void clog(const char* fmt, ...) {
    char b[1024];
    va_list v;
    va_start(v, fmt); vsnprintf(b, sizeof b, fmt, v); va_end(v);
    EnterCriticalSection(&g_log_lock);
    wchar_t name[64] = L"coop.log", port[32];
    if (GetEnvironmentVariableW(L"GOWC_COOP_LOG", port, 32)) swprintf(name, 64, L"%s", port);
    if (FILE* f = _wfopen((g_dir + L"\\" + name).c_str(), L"a")) { fprintf(f, "%8.2f %s\n", GetTickCount64() % 100000000 / 1000.0, b); fclose(f); }
    LeaveCriticalSection(&g_log_lock);
}

// ---------------------------------------------------------------- the game
static u8 *v_classes, *v_player, *v_stamp, *v_flow, *v_state, *v_levels, *v_heroes, *v_records, *v_save, *v_statics, *v_fade_keys, *v_movie, *v_lists;
static u8* (*f_level_find)(u8* set, const char* name);
static u8* (*f_lset)(u8*);
static u8* (*f_sub_at)(u8*, u32);
static u32 (*f_name_hash)(const char*, u32);
static u8* (*f_spawn)(void*, const void*, u32, s32, u32, s32, s32, const void*);
static void (*f_anims_off)(u8*);
static void (*f_movie_stop)();
static u32 (*f_uses_heap)(u8*, u8*);
static void (*f_class_off)(u8*, u32);
static void* (*f_find_named)(const char*);
static s32 (*f_cache_free)(const char*);
static void (*f_attach)(u8*, u8*, s16);
static void (*f_actor_xform)(u8*, const u8*);
static void (*f_hurt)(u8*, s32);
static void (*f_die)(u8*);
static u8* (*f_handler_of)(u8*);
static const char* (*f_handler_level)(u8*);
static u8* (*f_entity_of)(void*);
static s32 (*f_save_to)(u8*, u32);
static void (*f_snapshot)(u8*);
static void (*f_continue)();
static void (*f_start_bonus)();
static void (*f_death_clear)();
static u8* (*f_fade_out)();
static u8* (*f_music)();
static void (*f_music_mix)(float, u8*, u32);
static void* f_enabled_counted;
static void (*o_frame)();
static void (*o_prefill)(const char*, s32);
static void (*o_hero_spawn)();
static void (*o_model_update)(u8*, u64);
static void (*o_think)(u8*);
static void (*o_fire)(u8*, u8*);
static void (*o_links)(u8*, u8*);
static void (*o_place)(u8*, const char*);
static s32 (*o_load_pair)(const char*, const char*, s32);

static void (*f_ctl_stop)(u8*);
static u8* (*f_spawner)(u8*, u16*, const u8*);
static void (*f_spawn_params)(u8*, u8*);
static void* f_act_spawn;
static u8 *v_handles, *v_material_fx, *v_kid_slot, *v_items;
static void (*o_play_link)(u8*, const u8*);
static u32 (*o_deal)(s32, u8*, u8*, u16, u8*, u8*, u8*, u32, u16, u8*, const u8*);
static void (*o_react)(u8*, u32, s32, s32, s32, const u8*, const u8*);
static s32 (*o_contact)(u8*, u32, u16, u8*, s32, u16, u8*);
static float (*o_combat_hit)(u8*, float, s32, s32, s32, const u8*, s32, s32);

static void* vfn(u8* obj, int slot) { return ((void**)rp(obj))[slot]; }
static u8* cls(u32 i) { return rp(v_classes + 4 * i); }
static u8* hero_creature() { u8* p = rp(v_player); return p ? rp(p + 4) : NULL; }
static u8* hero_inst() { u8* c = hero_creature(); return c ? rp(c + 4) : NULL; }
static int flow() { return (int)r32(v_state); }
static bool paused(int f) { return f == 12 || f == 13 || f == 18; }          // a menu over the game, which waits
static const char* def_name(u8* inst) { u8* d = rp(inst + 0x1c); return d ? (const char*)d + 0xc : ""; }
static void touch(u8* inst) {                                    // after a change of its matrix or joints
    u64 s = r64(v_stamp) + 1;
    w64(v_stamp, s);
    w64(inst + 0x68, s16(r16(inst + 0x60)) == -1 ? s : 0);
}
// (stage 10 without "go": a film that is loaded and waits for its scene, often for minutes)
static bool film() { return r32(v_movie) && !((int)r32(v_movie) == 10 && !r32(v_movie - 0x614 + 0x708)); }
// Memory with a 32-bit address, as the game's own data wants it (from the game, which holds all of it). Never given back.
static u8* (*f_block)(u32, u32);
static u8* low(int n) {
    static u8* at; static int left;
    n = (n + 15) & ~15;
    if (n > left) left = 0x10000, at = f_block(left, 0x10000);
    left -= n; at += n; return at - n;
}
// What is made for the friend goes into a heap of its own: the levels' heaps are sized for one Kratos.
static u8* (*f_heap_create)(void*, u32, const char*, u32);
static void* (*o_heap_alloc)(u8*, u32, u32);
static int g_ours_on; static u8* g_heap;
static void* h_heap_alloc(u8* h, u32 size, u32 align) { return o_heap_alloc(g_ours_on && g_heap ? g_heap : h, size, align); }
struct OurHeap {
    OurHeap() { if (!g_heap) g_heap = f_heap_create(f_block(0x600000, 0x10000), 0x600000, "coop", 16); g_ours_on++; }
    ~OurHeap() { g_ours_on--; }
};
static u32 first_handle(u8* in) { u8* h = rp(in + 0xf4); u8* n = h ? rp(h) : NULL; return n && n != h ? r32(n + 8) : 0; }
static u8* handle_obj(u32 h) { u8* e = rp(v_handles) + 8 + (h & 0x1ff) * 12; return h && r32(e) == h ? rp(e + 8) : NULL; }
static u64 now_ms() { return GetTickCount64(); }
static float dist2(const float* a, const float* b) { float d = 0; for (int i = 0; i < 3; i++) d += (a[i] - b[i]) * (a[i] - b[i]); return d; }

// The levels in play here: names of the slots whose world runs (none: "").
struct Levels { char n[2][10]; };
static Levels levels_here() {
    Levels l = {};
    for (int i = 0; i < 2; i++) {
        u8* s = rp(v_levels + 0x41c + 4 * i);
        if (!s || !(r32(s + 0x68) & 1) || !rp(s + 0x5c) || !(r16(rp(s + 0x5c) + 8) & 4)) continue;
        if (_strnicmp((char*)s, "R_Shell", 7)) memcpy(l.n[i], s, 9);
    }
    return l;
}
static bool in_levels(const Levels& l, const char* n) { return *n && (!_strnicmp(l.n[0], n, 9) || !_strnicmp(l.n[1], n, 9)); }
static bool share_level(const Levels& a, const Levels& b) { return in_levels(a, b.n[0]) || in_levels(a, b.n[1]); }
static const char* level_name(const Levels& l) { return *l.n[0] ? l.n[0] : l.n[1]; }

// ---------------------------------------------------------------- the friend
struct Sample { u32 t; Joint root; float hp; int n; Joint j[MAXJ]; };
struct Track {                                                    // a body as the friend's game sends it, shown 100 ms later
    Sample s[6]; int count = 0; Joint cur[MAXJ] = {}; Joint now_root; Joint now[MAXJ]; int n = 0; float hp = 0;
    void add(u32 t, const Joint& root, float hp_, int num) {
        if (count && (s32)(t - s[0].t) <= 0) return;
        memmove(s + 1, s, sizeof(Sample) * 5);
        s[0].t = t; s[0].root = root; s[0].hp = hp_; s[0].n = num; memcpy(s[0].j, cur, sizeof(Joint) * num);
        if (count < 6) count++;
    }
    bool at(u32 t) {
        if (!count) return false;
        int i = 0;
        while (i + 1 < count && (s32)(s[i].t - t) > 0) i++;
        const Sample &a = s[i], &b = s[i ? i - 1 : 0];
        n = a.n; hp = s[0].hp;
        float k = i && b.n == a.n && b.t != a.t ? fminf(fmaxf((s32)(t - a.t) / (float)(b.t - a.t), 0), 1) : 0;
        if (dist2(a.root.t, b.root.t) > 500 * 500) k = k < .5f ? 0.f : 1.f;    // put elsewhere, not walked
        now_root = joint_mix(a.root, b.root, k);
        for (int q = 0; q < n; q++) now[q] = k ? joint_mix(a.j[q], b.j[q], k) : a.j[q];
        return true;
    }
};
static Net g_net;
static Levels g_flev;                                             // where the friend is
static u8 g_fitems[5]; static int g_fflow; static u64 g_fseen; static float g_fpos[3], g_fhp, g_fhpmax;
static s32 g_clock; static bool g_clock_set;                      // the friend's clock - ours, the fastest packet's
static u32 friend_time() { return (u32)now_ms() + g_clock - 100; }
static void clock_in(u32 t) {
    s32 d = (s32)(t - (u32)now_ms());
    if (!g_clock_set || abs(d - g_clock) > 2000) g_clock = d, g_clock_set = true;
    else if (d > g_clock) g_clock = d;
    else { static u64 last; if (now_ms() - last > 1000) last = now_ms(), g_clock--; }          // (clocks drift)
}
static bool friend_here() { return g_net.linked && now_ms() - g_fseen < 2000 && share_level(g_flev, levels_here()); }
static void sure(char type, const void* p, int n) { std::string m(1, type); m.append((const char*)p, n); g_net.send_sure(m); }

static void root_write(Buf& b, const Joint& j) { u8 q[6]; quat_pack(j.q, q); b.put(q, 6); b.put(j.t, 12); b.put(j.s, 12); }
static bool root_read(Buf& b, Joint& j) {
    u8 q[6]; b.get(q, 6); quat_unpack(q, j.q); b.get(j.t, 12); b.get(j.s, 12);
    for (int i = 0; i < 3; i++) if (!finite_ok(j.t[i]) || !(fabsf(j.s[i]) < 100)) return false;
    return !b.bad;
}
static int joints_of(u8* model, Joint* j) {
    int n = std::min<int>(r16(model + 0x5c), MAXJ);
    u8* l = rp(model + 0x50);
    if (!l) return 0;
    for (int i = 0; i < n; i++) j[i] = joint_of(mget(l + 64 * i));
    return n;
}
static void joints_set(u8* model, const Joint* j, int n) {
    u8* l = rp(model + 0x50);
    if (l && n == r16(model + 0x5c)) for (int i = 0; i < n; i++) mput(l + 64 * i, matrix_of(j[i]));
}

// ---------------------------------------------------------------- the second Kratos
static u8 *g_puppet, *g_puppet_def, *g_puppet_hero;
static Track g_body;
static Joint g_model_root;
static u8 g_f8[4];
static int g_quiet;                                              // effects made now are shown there without being told
struct Arm { u8 shown; s16 mode, joint; float hit; u8 trail; u16 on; u8 scale; u8 f8[4]; Joint at; u8 n; Joint j[8]; };       // one of his two weapons
static Arm g_arms[2]; static int g_arm_count; static u8 g_tint[3] = {64, 64, 64};
// The friend's weapons: the game's own weapon code (the blades' fire, trails and chains too) runs a second time, for a holder made
// here whose body is the second Kratos.
static u8 *g_holder, *g_waura, *g_wctl;
static void (*f_set_weapon)(u8*, s32);
static void (*f_arm_show)(u8*, s32);
static void (*f_arm_hide)(u8*, s32);
static void (*f_aura_frame)(u8*);
static void (*f_class_on)(u8*, u32);
static void (*o_release)(u8*);
static void (*o_aura_release)(u8*);
static void (*o_set_look)(u8*, const char*, const char*, const char*, const char*);
static u8* arm_of(u8* aura, int k) { return aura + 4 + 0x34 * k; }
static bool heros(u8* actor) { return actor && actor != g_holder && (s32)r32(actor + 0x160) < 0; }
static u8* hero_aura() { u8* c = hero_creature(); return c ? ((u8* (*)(u8*))vfn(c, 13))(c) : NULL; }
static void waura_clear() {
    memset(g_waura, 0, 0x78); w32(g_waura + 0x6c, ~0u); w32(g_waura + 0x70, a32(g_holder));
    for (int k = 0; k < 2; k++) w32(arm_of(g_waura, k) + 4, ~0u), w32(arm_of(g_waura, k) + 0xc, 2);
}
static void holder_make() {
    if (g_holder) return;
    u8* t = low(64 * 8); g_holder = low(0x400); g_waura = low(0x80); g_wctl = low(0x210);
    memset(g_holder, 0, 0x400); memset(g_wctl, 0, 0x210);
    void* none = (void*)+[](u8*) -> u8* { return NULL; };
    for (int i = 0; i < 64; i++) memcpy(t + 8 * i, &none, 8);
    void *ctl = (void*)+[](u8*) -> u8* { return g_wctl; }, *aura = (void*)+[](u8*) -> u8* { return g_waura; };
    memcpy(t + 8 * 12, &ctl, 8); memcpy(t + 8 * 13, &aura, 8);
    w32(g_holder, a32(t)); w32(g_holder + 0x160, 0x80000000);
    waura_clear();
}
static void h_aura_release(u8* a) {
    if (g_waura && a != g_waura && heros(rp(a + 0x70))) w32(g_holder + 0x18c, r32(rp(a + 0x70) + 0x18c)), o_aura_release(g_waura), waura_clear();
    o_aura_release(a);
}
static void h_set_look(u8* e, const char* a, const char* b, const char* c, const char* d) {
    o_set_look(e, a, b, c, d);
    if (g_waura && heros(rp(e + 0x80))) if (u8* mine = rp(arm_of(g_waura, r16(e + 0x90) & 1) + 8)) { OurHeap own; o_set_look(mine, a, b, c, d); }
}
// An object's fires, sparks and trails: which of them run (bit 15: its model shows), and how strong.
static u8* kid(u8* in, u32 c) { return rp(in + 0xb8 + 4 * r32(v_kid_slot + 4 * c)); }
static u32 kind_of(u8* o) { return r32(o + 8) >> 16 & 0xfff; }
static bool active(u8* hdr) { return r16(hdr + 4) & 4; }
// by_kind: a bit for each kind, not for each part: the two players' blades can be of different levels, with other parts.
static u16 parts_get(u8* in, u8* scale, bool by_kind = false) {
    u16 on = 0; int i = 0; *scale = 100;
    for (u8* l = kid(in, 30); l && i < 15; l = rp(l), i++) {
        u8* o = l - 0x1c; bool trail = kind_of(o) == 11;
        if (trail ? o[0x14c] != 0 : active(o + 8)) on |= 1 << (by_kind ? std::min<int>(kind_of(o), 14) : i);
        if (kind_of(o) <= 10) *scale = (u8)fminf(fmaxf(rf(o + 0xb4) * 100, 0), 250);
    }
    u8* m = kid(in, 15);
    return m && active(m - 0x14) ? on | 0x8000 : on;
}
static void parts_set(u8* in, u16 on, u8 scale, bool by_kind = false) {
    int i = 0;
    for (u8* l = kid(in, 30); l && i < 15; l = rp(l), i++) {
        u8* o = l - 0x1c; bool want = on >> (by_kind ? std::min<int>(kind_of(o), 14) : i) & 1;
        if (kind_of(o) == 11) { o[0x14c] = want; continue; }
        if (kind_of(o) <= 10) wf(o + 0xb4, scale / 100.f);
        if (want != active(o + 8)) { u8* c = cls(r16(o + 10)); ((void (*)(u8*, u8*))vfn(c, want ? 6 : 8))(c, o + 8); }
    }
}
static u8* level_at(const char* name) { u8* world = f_lset(cls(27)); return f_level_find(f_sub_at(world, r32(world + 0xd4)), name); }
static void level_in(u8* wl) { u8 *hdr = wl + 4, *c = cls(r32(hdr) & 0xffff); ((void (*)(u8*, u8*))vfn(c, 16))(c, hdr); }      // (a level is a class manager: its header is at +4)
static void level_out() { ((u32 (*)(u8*))vfn(cls(27), 17))(cls(27)); }
static void puppet_make() {
    g_puppet = NULL;
    u8* wl = level_at("WAD_R_Hero");
    if (!wl) { clog("no hero level"); return; }
    level_in(wl);
    u8 m[64];
    M4 id = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -10000, 0, 1}};
    mput(m, id);
    g_puppet = f_spawn(NULL, m, f_name_hash("goHero", 0), 1, 0, 0, 0, NULL);
    level_out();
    g_puppet_def = g_puppet ? rp(g_puppet + 0x1c) : NULL;
    g_puppet_hero = hero_inst();
    clog("second Kratos: %p", g_puppet);
}
static void h_prefill(const char* name, s32 n) { o_prefill(name, name && !strcmp(name, "goHero") ? n + 1 : n); }
static void h_hero_spawn() { o_hero_spawn(); if (!g_puppet || g_puppet_hero != hero_inst()) puppet_make(); }

static void body_send() {
    static u64 last;
    static PoseOut out;
    static int turn;
    u64 t = now_ms();
    if (t - last < 33) return;
    last = t;
    u8 b[1150];
    Buf w(b, sizeof b);
    u8 *me = hero_inst(), *c = hero_creature();
    Levels lv = levels_here();
    w.w<u8>('K'); w.w<u32>((u32)t); w.w<u8>((u8)flow()); w.put(&lv, sizeof lv); w.put(v_items, 5);
    w.w<u8>(me != NULL);
    if (me) {
        static Joint j[MAXJ];
        u8* model = rp(me + 0xfc);
        w.w<float>(rf(c + 0x164)); w.w<float>(rf(c + 0x168)); w.put(me + 0xf8, 4);
        root_write(w, joint_of(mget(me + 0x20))); root_write(w, joint_of(mget(model)));
        int n = joints_of(model, j);
        if (n) pose_write(w, j, n, out, 1150 - w.at - 8 * n);
    }
    if (!w.bad) g_net.send_now(b, w.at); else { static bool told; if (!told) clog("own body does not fit: %d", w.at); told = true; }
    if (!me || ++turn % 2) return;
    Buf k(b, sizeof b);                                          // the weapons: at half the rate
    u8 *aura = hero_aura(), *skin = kid(me, 15), scale;
    k.w<u8>('W');
    for (int i = 0; i < 3; i++) k.w<u8>(skin ? (u8)fminf(fmaxf(rf(skin - 0x14 + 0xb0 + 4 * i) * 64, 0), 255) : 64);
    int at = k.at, count = 0; k.w<u8>(0);
    for (int i = 0; aura && i < 2; i++, count++) {
        u8 *arm = arm_of(aura, i), *in = rp(arm), *e = rp(arm + 8);
        k.w<u8>(!in ? 2 : r32(arm + 0xc) & 2 ? 1 : 0);
        if (!in) continue;
        u8* trail = e ? rp(e + 0xb4) : NULL;
        k.w<s16>(e ? (s16)r16(e + 0x92) : 0); k.w<s16>((s16)r16(in + 0x60)); k.w<float>(e ? rf(e + 0xa4) : 100); k.w<u8>(trail ? trail[0x14c] : 0);
        k.w<u16>(parts_get(in, &scale, true)); k.w(scale); k.put(in + 0xf8, 4); root_write(k, joint_of(mget(in + 0x20)));
        u8* model = rp(in + 0xfc);
        int n = model && rp(model + 0x50) ? std::min<int>(r16(model + 0x5c), 8) : 0;
        k.w<u8>((u8)n);
        for (int q = 0; q < n; q++) root_write(k, joint_of(mget(rp(model + 0x50) + 64 * q)));
    }
    b[at] = (u8)count;
    if (!k.bad) g_net.send_now(b, k.at);
}
static void body_take(Buf& r) {
    u32 t = r.r<u32>();
    g_fflow = r.r<u8>();
    Levels lv; r.get(&lv, sizeof lv); lv.n[0][9] = lv.n[1][9] = 0;
    u8 items[5]; r.get(items, 5);
    bool body = r.r<u8>() != 0;
    if (r.bad) return;
    clock_in(t); memcpy(g_fitems, items, 5); g_flev = lv; g_fseen = now_ms();
    if (!body) return;
    float hp = r.r<float>(), top = r.r<float>();
    u8 f8[4]; r.get(f8, 4);
    Joint root, mr; int n;
    if (!root_read(r, root) || !root_read(r, mr) || !pose_read(r, g_body.cur, &n)) return;
    g_fhp = hp; g_fhpmax = top; memcpy(g_f8, f8, 4); g_model_root = mr; memcpy(g_fpos, root.t, 12);
    g_body.add(t, root, hp, n);
}
static void arms_take(Buf& r) {
    Arm a[2] = {}; u8 tint[3]; r.get(tint, 3);
    int n = r.r<u8>();
    if (n > 2) return;
    for (int i = 0; i < n; i++) {
        Arm& k = a[i]; k.shown = r.r<u8>();
        if (k.shown == 2) { k.shown = 0; continue; }
        k.mode = r.r<s16>(); k.joint = r.r<s16>(); k.hit = r.r<float>(); k.trail = r.r<u8>(); k.on = r.r<u16>(); k.scale = r.r<u8>(); r.get(k.f8, 4);
        if (!root_read(r, k.at) || (k.n = r.r<u8>()) > 8) return;
        for (int q = 0; q < k.n; q++) if (!root_read(r, k.j[q])) return;
    }
    if (r.bad) return;
    memcpy(g_arms, a, sizeof a); g_arm_count = n; memcpy(g_tint, tint, 3);
}
static void arms_frame(bool shown) {
    u8 *ours = hero_aura(), *model = rp(g_puppet + 0xfc);
    holder_make(); w32(g_holder + 4, a32(g_puppet));
    if (ours && rp(arm_of(ours, 0)) && !rp(arm_of(g_waura, 0))) {      // our Kratos has his weapons: the friend's get the same
        OurHeap own; w32(g_waura + 0x74, 0); f_set_weapon(g_waura, (s32)r32(ours + 0x6c));
        clog("the friend's weapons: %s %s", rp(arm_of(g_waura, 0)) ? def_name(rp(arm_of(g_waura, 0))) : "none", rp(arm_of(g_waura, 1)) ? def_name(rp(arm_of(g_waura, 1))) : "none");
    }
    for (int k = 0; k < 2; k++) {
        u8 *arm = arm_of(g_waura, k), *in = rp(arm), *e = rp(arm + 8);
        if (!in) continue;
        const Arm& a = g_arms[k]; bool want = shown && k < g_arm_count && a.shown;
        if (want != !!(r32(arm + 0xc) & 2)) (want ? f_arm_show : f_arm_hide)(g_waura, k);
        f_class_off(in, 0x11);
        if (!want) { w32(in + 0xf8, 0); continue; }
        if (e) { w16(e + 0x92, a.mode); wf(e + 0xa4, a.hit); if (rp(e + 0xb4)) rp(e + 0xb4)[0x14c] = a.trail; }
    }
    // The sparks of the friend's blades on walls are made here, with our Kratos' voice.
    if (shown) { u8* c = hero_creature(); w32(g_holder + 0x18c, c ? r32(c + 0x18c) : 0); if (c) g_quiet++, f_aura_frame(g_waura), g_quiet--; }
    for (int k = 0; k < 2; k++) {
        u8 *arm = arm_of(g_waura, k), *in = rp(arm); const Arm& a = g_arms[k];
        if (!in || !(r32(arm + 0xc) & 2)) continue;
        parts_set(in, a.on, a.scale, true);
        if (!rp(arm + 8)) {
            if (!rp(in + 0x18)) f_attach(g_puppet, in, 0);
            w16(in + 0x60, (u16)(a.joint < (int)r16(model + 0x5c) ? a.joint : 0)); mput(in + 0x20, matrix_of(a.at));
        }
        u8* hm = rp(in + 0xfc);
        if (hm && rp(hm + 0x50) && r16(hm + 0x5c) >= a.n) for (int q = 0; q < a.n; q++) mput(rp(hm + 0x50) + 64 * q, matrix_of(a.j[q]));
        memcpy(in + 0xf8, a.f8, 4);
        touch(in);
    }
}
static void puppet_frame() {
    u8* pu = g_puppet;
    if (!pu) return;
    if (!hero_inst() || hero_inst() != g_puppet_hero || rp(pu + 0x1c) != g_puppet_def) { g_puppet = NULL; if (g_waura) waura_clear(); clog("second Kratos went with the hero"); return; }
    bool shown = friend_here() && g_body.at(friend_time());
    f_anims_off(pu);
    f_class_off(pu, 0x11);                                       // not solid: he would push us off ledges
    if (!shown) { w32(pu + 0xf8, 0); arms_frame(false); return; }
    mput(pu + 0x20, matrix_of(g_body.now_root));
    u8* model = rp(pu + 0xfc);
    mput(model, matrix_of(g_model_root));
    joints_set(model, g_body.now, g_body.n);
    memcpy(pu + 0xf8, g_f8, 4);                                  // 0: hidden (every new body, until its brain shows it)
    for (u8* l = kid(pu, 15); l; l = rp(l)) for (int i = 0; i < 3; i++) wf(l - 0x14 + 0xb0 + 4 * i, g_tint[i] / 64.f);
    touch(pu);
    arms_frame(true);
}

// ---------------------------------------------------------------- the enemies: each is run by one of the two games
// Both games have their own copy of an enemy; `both`: the two copies know each other. The owner's game thinks for it and sends its
// pose ('E'), its moves ('M') and its death ('D'); the other one shows those, and sends the hits of its Kratos ('H').
struct Event { u32 t; char type; std::string data; };
struct Hurt { u64 at; float d; };
struct Foe {
    u8 *ai, *creature, *inst, *model, *ctl; u16 uid = 0, hid = 0; u32 key = 0; bool theirs = false, dead = false, both = false; u32 seen = 0;
    u64 born = now_ms(), heard = 0, hit = 0, near_since = 0, killed = 0, local_until = 0, clash = 0, clash_last = 0; float hp = 0, told = 0; Track* tr = NULL; PoseOut out; char level[10] = {};
    std::vector<Event> events; std::vector<Hurt> hurts;          // hits of ours the owner's health does not show yet
    bool boss() const { return rf(creature + 0x168) >= 800; }
};
#pragma pack(push, 1)
struct Notice { u16 uid; u32 key; u16 hid; char level[10]; float pos[3]; u32 age; float hp; };      // an enemy the other game should find or make
struct Hit {                                                      // a blow of a move: enough for the other game to do the same
    float dmg; s8 kind; s32 mat; s16 joint; u16 move; u8 ev[0x1e]; float at[4], n[4], line[4]; s32 a, b, y; u8 react;
};
struct Hit2 { float amount; s32 a, b; float push[4]; s32 mask, kind; };                   // a blow without a move: magic, arrows
#pragma pack(pop)
struct News { Notice n; u64 at, heard; bool tried; };
static std::map<u8*, Foe> g_foes;                                 // by the AI's address
static std::unordered_map<u8*, Foe*> g_by_model;                  // those the friend runs: shown in the friend's pose
static std::unordered_map<u8*, Foe*> g_by_ctl;
static std::map<u16, News> g_news;
static u16 g_next_uid = 1; static u32 g_round;
static bool g_replay, g_our_blow, g_with;
static Foe* foe_of(u16 uid) { for (auto& f : g_foes) if (f.second.uid == uid && uid) return &f.second; return NULL; }
static Foe* foe_by_ctl(u8* c) { auto i = g_by_ctl.find(c); return i == g_by_ctl.end() ? NULL : i->second; }
static void foes_forget() { for (auto& f : g_foes) delete f.second.tr; g_foes.clear(); g_by_model.clear(); g_by_ctl.clear(); g_news.clear(); }
static void theirs(Foe& f, bool on) {
    f.theirs = on; f.near_since = f.clash = f.local_until = 0; f.heard = now_ms(); f.hurts.clear();
    if (on) { if (!f.tr) f.tr = new Track; f.tr->count = 0; f.tr->n = 0; }
    f.hp = rf(f.creature + 0x164); f.told = 0;
}
static u16 host_uid() { u16 u = g_next_uid; g_next_uid &= 0x7fff; if (!++g_next_uid) g_next_uid = 1; return u; }
static void unpair(Foe& f) { if (f.theirs) theirs(f, false); f.both = false; f.events.clear(); if (!g_net.host) f.uid = 0, f.born = now_ms(); else if (f.uid & 0x8000) f.uid = host_uid(); }      // (a number from the guest is good for that pairing only)
static void foes_apart() { for (auto& f : g_foes) if (!f.second.killed) unpair(f.second); g_news.clear(); }
static void claim(Foe& f, bool force) { theirs(f, false); f.hit = now_ms(); u8 b[3]; memcpy(b, &f.uid, 2); b[2] = force; sure('C', b, 3); }
static void h_think(u8* ai) {
    auto f = g_foes.find(ai);
    if (f != g_foes.end() && f->second.theirs && g_net.linked) return;       // the friend's game thinks for it
    o_think(ai);
}
static void h_model_update(u8* m, u64 stamp) {                    // the friend's pose over what the animations here say
    if (!g_by_model.empty()) {
        auto i = g_by_model.find(m);
        if (i != g_by_model.end() && i->second->tr->n) {
            Foe& f = *i->second;
            s64 since = (s64)(now_ms() - f.local_until);         // it flinches from our own blow first, then goes over to the friend's view
            if (since >= 250) { mput(f.inst + 0x20, matrix_of(f.tr->now_root)); joints_set(m, f.tr->now, f.tr->n); }
            else if (since >= 0) {
                static Joint j[MAXJ];
                float k = since / 250.f;
                if (joints_of(m, j) == f.tr->n) { for (int i = 0; i < f.tr->n; i++) j[i] = joint_mix(j[i], f.tr->now[i], k); joints_set(m, j, f.tr->n); }
            }
        }
    }
    o_model_update(m, stamp);
}

// ---- moves
static bool reaction(const u8* link) { int k = (s8)link[0x1c]; return k == 0xd || k == 0xe || k == 0x15 || k == 0x10; }
static void h_play_link(u8* c, const u8* l) {
    Foe* f = g_net.linked ? foe_by_ctl(c) : NULL;
    if (!f || !f->both || g_replay) { o_play_link(c, l); return; }
    if (f->theirs) {                                              // only the friend's game chooses its moves; the flinch from our blow comes at once
        if (g_our_blow && reaction(l)) { f->local_until = now_ms() + 1200; o_play_link(c, l); }
        else f_ctl_stop(c);
        return;
    }
    o_play_link(c, l);
    if (!g_with || f->dead) return;
    u8 b[2 + 4 + 0x24]; u32 t = (u32)now_ms();
    memcpy(b, &f->uid, 2); memcpy(b + 2, &t, 4); memcpy(b + 6, l, 0x24);
    if (r32(c + 0x4c) != a32(l) || (s8)l[0x1c] == 0x12 || (r16(rp(c + 0x54) + 0xe) & 0x60)) w16(b + 6 + 6, 0xffff);      // none, or a grab, which needs its partner: the pose alone shows it
    sure('M', b, sizeof b);
}
static void move_replay(Foe& f, const std::string& d) {
    static u8* ring = low(256 * 0x30); static int at;             // the game keeps the link's address while the move plays
    if (d.size() != 0x24) return;
    u8* l = ring + 0x30 * (at++ & 255);
    memcpy(l, d.data(), 0x24);
    if (reaction(l) && now_ms() < f.local_until) return;          // already shown
    f.local_until = 0;
    w32(f.ctl + 0x80, 0);                                         // its target is the friend's Kratos, not ours
    g_replay = true; o_play_link(f.ctl, l); g_replay = false;
}

// ---- blows
static struct { Foe* f; Hit h; } g_blow;
static void blow_send(Foe& f, u8 type, const void* p, int n) {
    u8 b[200]; memcpy(b, &f.uid, 2); b[2] = type; memcpy(b + 3, p, n); sure('H', b, 3 + n);
}
static bool our_ctl(u8* c) { return hero_creature() && rp(c + 0x48) == hero_creature(); }
static u32 h_deal(s32 kind, u8* att, u8* actl, u16 aj, u8* vic, u8* vact, u8* vctl, u32 mat, u16 vj, u8* hit, const u8* e) {
    Foe* f = g_net.linked && !g_replay && our_ctl(actl) ? foe_by_ctl(vctl) : NULL;
    if (f && (!f->both || rf(vact + 0x164) <= 0)) f = NULL;
    // An enemy strikes one that the friend's game runs (Kratos' family, last fight): that game has the same blow, so here it only shows.
    if (Foe* v = !f && g_net.linked && !g_replay && !our_ctl(actl) && foe_by_ctl(actl) ? foe_by_ctl(vctl) : NULL; v && v->both && v->theirs && rf(vact + 0x164) > 0) {
        float had = rf(vact + 0x164);
        wf(vact + 0x164, had + 10000);
        u32 r = o_deal(kind, att, actl, aj, vic, vact, vctl, mat, vj, hit, e);
        wf(vact + 0x164, had);
        return r;
    }
    float before = rf(vctl + 0x64), hp = rf(vact + 0x164);
    if (f) g_quiet++;
    u32 r = o_deal(kind, att, actl, aj, vic, vact, vctl, mat, vj, hit, e);
    if (!f) return r;
    g_quiet--;
    Hit& h = g_blow.h; memset(&h, 0, sizeof h); g_blow.f = f;
    h.dmg = rf(vctl + 0x64) - before; h.kind = (s8)kind; h.joint = (s16)vj; memcpy(h.ev, e, 0x1e);
    h.mat = mat ? (s32)r32((u8*)(u64)mat + r32(v_material_fx)) : -1;
    if (rp(actl + 0x4c) && rp(actl + 0x54)) h.move = r16(rp(actl + 0x54) + 0xe);
    for (int i = 0; i < 4; i++) { h.at[i] = hit ? rf(hit + 4 * i) - (i < 3 ? rf(vic + 0x20 + 48 + 4 * i) : 0) : 0; h.n[i] = hit ? rf(hit + 16 + 4 * i) : 0; }
    if (f->theirs) hp -= rf(vact + 0x164), f->hurts.push_back({now_ms(), hp}), f->told += hp;
    return r;
}
static void h_react(u8* c, u32 r, s32 a, s32 b, s32 y, const u8* e, const u8* line) {
    bool ours = g_blow.f && g_blow.f->ctl == c && !g_replay;
    if (ours) { Hit& h = g_blow.h; h.react = 1; h.a = a; h.b = b; h.y = y; for (int i = 0; i < 4; i++) h.line[i] = rf(line + 4 * i); }
    bool was = g_our_blow; g_our_blow = was || ours;
    o_react(c, r, a, b, y, e, line);
    g_our_blow = was;
}
static s32 h_contact(u8* vic, u32 mat, u16 vj, u8* att, s32 kind, u16 aj, u8* hit) {
    g_blow.f = NULL;
    s32 r = o_contact(vic, mat, vj, att, kind, aj, hit);
    if (Foe* f = g_blow.f) {
        g_blow.f = NULL;
        u8* v = f->inst; Hit& h = g_blow.h;
        if (!h.react) for (int i = 0; i < 3; i++) h.line[i] = rf(v + 0x20 + 48 + 4 * i) - rf(hero_inst() + 0x20 + 48 + 4 * i);
        blow_send(*f, 1, &h, sizeof h);
    }
    return r;
}
static float h_combat_hit(u8* c, float amount, s32 a, s32 b, s32 who, const u8* push, s32 mask, s32 kind) {
    Foe* f = g_net.linked && !g_replay ? foe_by_ctl(c) : NULL;
    if (!f || !f->both || !f->theirs) return o_combat_hit(c, amount, a, b, who, push, mask, kind);
    Hit2 h = {amount, a, b, {}, mask, kind};
    for (int i = 0; i < 4; i++) h.push[i] = rf(push + 4 * i);
    float hp = rf(f->creature + 0x164);
    bool was = g_our_blow; g_our_blow = true;
    float r = o_combat_hit(c, amount, a, b, who, push, mask, kind);
    g_our_blow = was;
    float d = hp - rf(f->creature + 0x164);
    if (d > 0) f->hurts.push_back({now_ms(), d}), f->told += d;
    if (r != 0) blow_send(*f, 2, &h, sizeof h);
    return r;
}
static void vec_put(u8* p, const float* v) { for (int i = 0; i < 4; i++) wf(p + 4 * i, v[i]); }
static void blow_take(Foe& f, Buf& r) {
    u8 type = r.r<u8>();
    bool own = !f.theirs;
    u8 *cr = f.creature, *c = f.ctl;
    float hp = rf(cr + 0x164);
    if (r.bad || hp <= 0 || f.killed) return;
    if (own) f.hit = now_ms();
    if (type == 0) { float d = r.r<float>(); if (!r.bad && own && d > 0 && d < 1e5f) f_hurt(f.ai, (s32)ceilf(d)); clog("friend hurt %u: %.1f", f.uid, d); return; }
    if (type == 2) {
        Hit2 h; r.get(&h, sizeof h);
        for (float v : h.push) if (!finite_ok(v)) return;
        if (r.bad || !own || !(h.amount >= 0 && h.amount < 1e5f)) return;
        alignas(16) u8 push[16]; vec_put(push, h.push);
        o_combat_hit(c, h.amount, h.a, h.b, -1, push, h.mask, h.kind);
        clog("friend hit %u without a move: %.1f, %.0f left", f.uid, h.amount, rf(cr + 0x164));
        return;
    }
    Hit h; r.get(&h, sizeof h);
    u8 *me = hero_inst(), *hc = hero_creature();
    if (r.bad || !me || !(h.dmg >= 0 && h.dmg < 1e5f)) return;
    for (int i = 0; i < 4; i++) if (!finite_ok(h.at[i]) || !finite_ok(h.n[i]) || !finite_ok(h.line[i])) return;
    if (own && (r32(c + 0x1ac) & 2)) { clog("friend's blow on %u: it can't be hit now", f.uid); return; }
    static u8 *ctl = low(0x210), *move = low(0x40), *mat = low(0x400), *hit = low(0x40), *ev = low(0x20), *line = low(0x10);
    if (r32(v_material_fx) > 0x3f0) return;
    u8* mine = ((u8* (*)(u8*))vfn(hc, 12))(hc);                   // the friend's Kratos strikes as a copy of ours would
    memcpy(ctl, mine, 0x208); memset(move, 0, 0x40); w16(move + 0xe, h.move);
    w32(ctl + 0x54, a32(move)); w32(ctl + 0x44, 0); w32(ctl + 0x80, first_handle(f.inst));
    memset(mat, 0, 0x400); w32(mat + r32(v_material_fx), h.mat);
    memset(hit, 0, 0x40);
    for (int i = 0; i < 3; i++) h.at[i] += rf(f.inst + 0x20 + 48 + 4 * i);
    vec_put(hit, h.at); vec_put(hit + 16, h.n); w32(hit + 0x24, a32(f.inst));
    u8* c1 = cls(1); u8* lvl = ((u8* (*)(u8*, u8*))vfn(c1, 20))(c1, f.inst);
    w32(hit + 0x28, r32(lvl + 0x88));
    memcpy(ev, h.ev, 0x1e); ev[0x19] = 0;                         // (no combo and no health by this call)
    vec_put(line, h.line);
    if (h.joint >= (int)r16(f.model + 0x5c)) h.joint = -1;
    float sum = rf(c + 0x64);
    if (own) wf(c + 0x64, sum + h.dmg);
    g_replay = true;
    u32 what = o_deal(h.kind, me, ctl, 0, f.inst, cr, c, h.mat == -1 ? 0 : a32(mat), (u16)h.joint, hit, ev);
    g_replay = false;
    if (!own) { wf(c + 0x64, sum); return; }
    memcpy(ev, h.ev, 0x1e);
    if (h.dmg >= hp) what |= 3;
    if (((s32 (*)(u8*, float))vfn(cr, 8))(cr, h.dmg)) what |= 6;
    if (what & 2) o_react(c, what, h.a, h.b, h.y, ev, line);
    clog("friend hit %u: %.1f, %.0f left", f.uid, h.dmg, rf(cr + 0x164));
}
// Our Kratos holds it, or it holds him: only one game can play that.
static bool tied_to_us(Foe& f) {
    u8* hc = hero_creature(); u8* mine = ((u8* (*)(u8*))vfn(hc, 12))(hc);
    return handle_obj(r32(mine + 0x84)) == f.creature || handle_obj(r32(f.ctl + 0x84)) == hc;
}
static void kill_here(Foe& f) {
    if (f.killed) return;
    theirs(f, false); f.killed = now_ms(); f.dead = true;
    if (rf(f.creature + 0x164) <= 0) return;
    clog("enemy %u: the friend killed it", f.uid);
    u8* l = rp(f.ctl + 0x4c);
    if (l && l[0x1c] == 0xe) ((s32 (*)(u8*, float))vfn(f.creature, 8))(f.creature, 10000);      // it is falling already
    else { g_replay = true; f_hurt(f.ai, 10000); g_replay = false; }
}
// A friend's enemy that is not here is made by the handler that made the friend's.
static bool copy_make(const Notice& n) {
    for (int i = 0; i < 2; i++) {
        u8 *rec = v_records + 0x6c * i, *list = rp(rec + 0x64);
        if (!list || !rp(rec + 0x68) || n.hid >= r16(rec + 0x62)) continue;
        u8* o = rp(list + 4 * n.hid);
        const char* l = o ? f_handler_level(o) : NULL;
        if (!l || _strnicmp(l, n.level, 9)) continue;
        if (vfn(o, 6) != f_act_spawn) { clog("enemy %u can't be made: not from a spawner (%s)", n.uid, rp(o + 0x54) ? (char*)rp(o + 0x54) : "-"); return false; }
        static u8 *m = low(64), *params = low(16);
        M4 id = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, n.pos[0], n.pos[1], n.pos[2], 1}};
        mput(m, id); memset(params, 0, 16);
        f_spawn_params(o, params);
        u8* in = (s16)r16(params) > 0 ? f_spawner(o, (u16*)params, m) : NULL;
        clog("enemy %u made here by %s: %p", n.uid, rp(o + 0x54) ? (char*)rp(o + 0x54) : "-", in);
        return in != NULL;
    }
    return false;
}
// While one pauses or sees a film the other fights on alone. Together again, the lower health counts, and what died meanwhile dies there too.
struct Killed { u32 key; u16 hid; };
static std::vector<Killed> g_killed;
static void killed_alone(Foe& f) { if (!g_with && friend_here() && g_killed.size() < 64) g_killed.push_back({f.key, f.hid}); }
static void lower_hp(Foe& f, float hp) { float h = rf(f.creature + 0x164); if (finite_ok(hp) && hp > 0 && h > hp) wf(f.creature + 0x164, hp); f.hp = rf(f.creature + 0x164); }
static void foes_pair(u64 t, const float* me) {                   // the friend's enemies find ours
    for (auto i = g_news.begin(); i != g_news.end();) {
        const Notice& n = i->second.n;
        Foe* best = NULL; float bd = 0; bool bh = false;
        for (auto& p : g_foes) if (Foe& f = p.second; !f.both && f.key == n.key && !f.dead && rf(f.creature + 0x164) > 0) {
            float d = dist2(mget(f.inst + 0x20).m + 12, n.pos); bool h = f.hid == n.hid;
            if (!best || h > bh || (h == bh && d < bd)) best = &f, bd = d, bh = h;
        }
        auto k = std::find_if(g_killed.begin(), g_killed.end(), [&](const Killed& d) { return d.key == n.key && d.hid == n.hid; });
        if (!bh && k != g_killed.end()) {                          // (before it takes the place of another that lives)
            g_killed.erase(k);
            u8 b[7]; u32 now = (u32)t; memcpy(b, &n.uid, 2); b[2] = 1; memcpy(b + 3, &n.hp, 4); sure('B', b, 7); memcpy(b + 2, &now, 4); sure('D', b, 6);
            clog("the friend's enemy %u died here meanwhile", n.uid);
            i = g_news.erase(i); continue;
        }
        if (best && g_net.host && n.uid >= 0x8000 && !i->second.tried) { i = g_news.erase(i); continue; }       // our own notice settles this pair
        if (best) {
            best->uid = n.uid; best->both = true; lower_hp(*best, n.hp);
            bool ours = (s64)(t - best->born) > (s64)n.age + 3000;      // ours is the older fight: it goes on
            theirs(*best, !ours);
            u8 b[7]; memcpy(b, &n.uid, 2); b[2] = ours; memcpy(b + 3, &best->hp, 4); sure('B', b, 7);
            clog("enemy %u is ours too (%.0f away), %s", n.uid, sqrtf(bd), ours ? "we run it" : "the friend runs it");
            i = g_news.erase(i); continue;
        }
        if (!i->second.tried && t - i->second.at > 2500 && g_foes.size() < 24 && !film() && dist2(me, n.pos) < 1200 * 1200) { i->second.tried = true; if (!copy_make(n)) clog("the friend's enemy %u is not here", n.uid); }
        if (t - i->second.heard > 8000) i = g_news.erase(i); else ++i;
    }
}
static void foes_frame() {
    int fl = flow();
    g_with = friend_here() && g_fflow == 11 && fl == 11;
    if (paused(fl)) return;
    if (fl != 11) { if (!g_foes.empty()) foes_forget(); return; }
    u64 t = now_ms();
    static u64 with_at, since;
    if (!friend_here() || (since && t - since > 15000)) g_killed.clear();
    if (g_with) { if (!since) since = t; with_at = t; } else { if (since && t - with_at > 2500) foes_apart(); if (t - with_at > 2500) since = 0; }
    g_round++;
    Levels here = levels_here();
    u8 *me = hero_inst(), *head = v_heroes + 0x38c;
    if (!me || !rp(head)) return;
    M4 mm = mget(me + 0x20);
    int guard = 0;
    for (u8* n = rp(head); n && n != head && guard++ < 512; n = rp(n)) {
        u8* ai = rp(n + 8);
        u8* c = ai ? rp(ai + 4) : NULL;
        u8* in = c ? rp(c + 4) : NULL;
        if (!in || !rp(in + 0xfc)) continue;
        auto it = g_foes.find(ai);
        if (it != g_foes.end() && it->second.inst != in) { g_by_ctl.erase(it->second.ctl); delete it->second.tr; g_foes.erase(it); it = g_foes.end(); }
        if (it == g_foes.end()) {
            Foe f; f.ai = ai; f.creature = c; f.inst = in; f.hp = rf(c + 0x164); f.ctl = ((u8* (*)(u8*))vfn(c, 12))(c);
            u8* h = f_handler_of(in);
            const char* l = h ? f_handler_level(h) : NULL;
            if (l) strncpy(f.level, l, 9);
            if (h) f.hid = r16(h + 0x46);
            std::string id = std::string(l ? l : "") + "|" + def_name(in);
            for (char ch : id) f.key = f.key * 16777619 ^ (u8)tolower(ch);
            if (g_net.host) f.uid = host_uid();
            it = g_foes.emplace(ai, f).first;
            g_by_ctl[f.ctl] = &it->second;
            clog("enemy %s of '%s' %u hp %.0f, handler %d %s%s, %d joints", def_name(in), f.level, f.uid, f.hp, f.hid, h && rp(h + 0x54) ? (char*)rp(h + 0x54) : "-", h && vfn(h, 6) == f_act_spawn ? "" : " (no spawner)", r16(rp(in + 0xfc) + 0x5c));
        }
        Foe& f = it->second;
        f.seen = g_round; f.model = rp(in + 0xfc);
    }
    for (auto i = g_foes.begin(); i != g_foes.end();) {          // gone while its level stays: it died
        Foe& f = i->second;
        if (f.seen == g_round) { ++i; continue; }
        if (!f.dead && !f.theirs && f.both && g_with && (!*f.level || in_levels(here, f.level))) {
            bool killed = f.hp <= 0 || t - f.hit < 3000;         // (a finisher takes it away with health left; else it only got too far from us)
            u8 b[6]; u32 now = (u32)t; memcpy(b, &f.uid, 2); memcpy(b + 2, &now, 4);
            sure(killed ? 'D' : 'G', b, 6); clog("enemy %u is gone%s", f.uid, killed ? ", killed" : "");
        }
        else if (!f.dead && !f.killed && (f.hp <= 0 || t - f.hit < 3000)) killed_alone(f);
        g_by_ctl.erase(f.ctl); delete f.tr; i = g_foes.erase(i);
    }
    if (g_with) foes_pair(t, mm.m + 12);
    static u64 last, noticed;
    static int turn;
    if (g_with && t - noticed > 2000) {                          // those the friend's game has not answered for
        noticed = t;
        std::string m;
        for (auto& p : g_foes) {
            Foe& f = p.second;
            if (f.both || f.dead || f.hp <= 0 || (!g_net.host && t - std::max(f.born, since) < 4500)) continue;       // (the host's come first)
            if (!f.uid) { f.uid = g_next_uid++ | 0x8000; clog("enemy %u: only we have it", f.uid); }
            Notice n = {f.uid, f.key, f.hid}; memcpy(n.level, f.level, 10); n.age = (u32)(t - f.born); n.hp = f.hp;
            M4 at = mget(f.inst + 0x20); memcpy(n.pos, at.m + 12, 12);
            m.append((char*)&n, sizeof n);
            if (m.size() > 900) sure('N', m.data(), (int)m.size()), m.clear();
        }
        if (!m.empty()) sure('N', m.data(), (int)m.size());
    }
    bool send = g_with && t - last >= 50;
    if (send) last = t;
    int count = 0, mine = 0;
    for (auto& p : g_foes) mine += p.second.both && !p.second.theirs;
    g_by_model.clear();
    for (auto& p : g_foes) {
        Foe& f = p.second;
        float hp = rf(f.creature + 0x164);
        if (f.killed) { if (hp > 0 && t - f.killed > 1500) { f_die(f.ai); f.killed = t; } continue; }
        for (size_t i = 0; i < f.events.size();) {
            Event& e = f.events[i];
            if (f.theirs && (s32)(friend_time() - e.t) < 0) break;
            std::string d = e.data; char type = e.type;
            f.events.erase(f.events.begin() + i);
            if (type == 'D') { kill_here(f); break; }
            if (f.theirs) move_replay(f, d);
        }
        if (f.killed) continue;
        if (f.both && f.theirs) {
            if ((s64)(t - f.heard) > 2000 || !g_net.linked) { clog("enemy %u: no news, ours again", f.uid); unpair(f); continue; }
            if (hp <= 0) { clog("enemy %u died of our blow", f.uid); claim(f, true); continue; }
            if (tied_to_us(f)) { clog("enemy %u in a grab with us", f.uid); claim(f, true); continue; }
            float d = f.hp - hp - f.told;                        // hurt by something that is no blow of ours
            if (d > .01f) { blow_send(f, 0, &d, 4); f.hurts.push_back({t, d}); clog("hurt the friend's enemy %u: %.1f", f.uid, d); }
            if (!f.boss() && (f.told > 0 || d > .01f) && (s64)(t - f.hit) > 1500) { clog("enemy %u claimed by a hit", f.uid); claim(f, false); continue; }
            f.told = 0;
            if (f.tr->at(friend_time())) {
                if (t >= f.local_until) {
                    Joint root = f.tr->now_root;
                    if (t - f.local_until < 250) root = joint_mix(joint_of(mget(f.inst + 0x20)), root, (t - f.local_until) / 250.f);
                    u8 m[64];
                    mput(m, matrix_of(root)); mput(f.inst + 0x20, matrix_of(root));
                    f_actor_xform(f.creature, m);
                }
                float due = 0;
                for (size_t i = 0; i < f.hurts.size();) if (t - f.hurts[i].at > (u64)g_net.ping + 300) f.hurts.erase(f.hurts.begin() + i); else due += f.hurts[i++].d;
                if (f.tr->hp >= 1) wf(f.creature + 0x164, fmaxf(f.tr->hp - due, 1));
                g_by_model[f.model] = &f;
                touch(f.inst);
            }
            f.hp = rf(f.creature + 0x164);
            continue;
        }
        if (hp < f.hp - .01f) f.hit = t;
        f.hp = hp;
        if (!g_with && hp <= 0 && !f.dead) { f.dead = true; killed_alone(f); }
        if (!f.uid || !g_with || !f.both) continue;
        if (hp <= 0) { if (!f.dead) { f.dead = true; u8 b[6]; u32 now = (u32)t; memcpy(b, &f.uid, 2); memcpy(b + 2, &now, 4); sure('D', b, 6); clog("enemy %u died", f.uid); } continue; }
        M4 m = mget(f.inst + 0x20);
        float a = dist2(m.m + 12, mm.m + 12), b = dist2(m.m + 12, g_fpos);
        if (!f.boss() && b < a * .5f && a > 200 * 200 && (s64)(t - f.hit) > 1500 && g_fhp >= 1 && !tied_to_us(f)) {      // the friend is clearly nearer: the friend's game takes it
            if (!f.near_since) f.near_since = t;
            if (t - f.near_since > 800) { sure('G', &f.uid, 2); theirs(f, true); clog("enemy %u given", f.uid); continue; }
        } else f.near_since = 0;
        if (!send || (mine > 8 && (count++ + turn) % ((mine + 7) / 8))) continue;  // eight at a time, 20 times a second
        static Joint j[MAXJ];
        u8 buf[1150]; Buf w(buf, sizeof buf);
        int num = joints_of(f.model, j);
        if (!num) continue;
        w.w<u8>('E'); w.w<u32>((u32)t); w.w<u16>(f.uid); w.w<float>(hp); w.w<u8>((s64)(t - f.hit) < 1500);
        root_write(w, joint_of(m));
        pose_write(w, j, num, f.out, std::min(180, 1150 - w.at - 1 - 6 * num - 3 * ((num + 7) / 8)));
        if (!w.bad) g_net.send_now(buf, w.at); else { static u32 told; if (told != f.key) { told = f.key; clog("enemy %u does not fit: %d joints", f.uid, num); } }
    }
    if (send) turn++;
}
static void foe_take(Buf& r) {
    u32 t = r.r<u32>(); u16 uid = r.r<u16>(); float hp = r.r<float>(); bool hot = r.r<u8>() != 0;
    Joint root;
    if (!uid || !root_read(r, root) || !finite_ok(hp) || flow() != 11) return;
    Foe* f = foe_of(uid);
    u64 now = now_ms();
    if (!f || !f->both) {                                        // (ours began anew, or it got too far from us)
        static std::map<u16, u64> said;
        if (now - said[uid] > 1500) { said[uid] = now; sure('U', &uid, 2); }
        return;
    }
    if (!f->theirs) {                                            // each thinks it runs it
        if (f->dead) return;
        if (now - f->clash_last > 500) f->clash = now;
        f->clash_last = now;
        if (now - f->clash > (u64)g_net.ping + 600) { f->clash = now; clog("enemy %u was run by both", uid); if (g_net.host) claim(*f, true); else theirs(*f, true); }
        return;
    }
    int n;
    if (!pose_read(r, f->tr->cur, &n)) return;
    f->heard = now;
    if (hot) f->hit = f->heard;
    f->tr->add(t, root, hp, n);
}
static void foe_message(char type, Buf& r) {
    u64 now = now_ms();
    if (type == 'N') {
        for (int k = r.n / (int)sizeof(Notice); k > 0; k--) {
            Notice n; r.get(&n, sizeof n); n.level[9] = 0;
            if (r.bad || !n.uid || (n.uid >= 0x8000) != g_net.host || g_news.size() > 200 || !finite_ok(n.pos[0]) || !finite_ok(n.pos[1]) || !finite_ok(n.pos[2])) continue;
            if (foe_of(n.uid)) continue;
            News& w = g_news[n.uid]; if (!w.at) w.at = now; w.n = n; w.heard = now;
        }
        return;
    }
    u16 uid = r.r<u16>();
    Foe* f = foe_of(uid);
    if (!f || r.bad || f->killed) return;
    if (type == 'B') { bool runs = r.r<u8>() != 0; lower_hp(*f, r.r<float>()); f->both = true; if (runs) theirs(*f, true); else f->theirs = false; clog("the friend has enemy %u too%s", uid, runs ? " and runs it" : ""); return; }
    if (!f->both) return;
    if (type == 'U') { clog("enemy %u is not at the friend's any more", uid); unpair(*f); }
    else if (type == 'C') {                                      // both hit it at once: the host keeps it
        bool force = r.r<u8>() != 0;
        if (g_net.host && !force && !f->theirs && now - f->hit < 300) claim(*f, true); else if (!f->dead && !(tied_to_us(*f) && g_net.host)) theirs(*f, true);
    } else if (type == 'G') { theirs(*f, false); f->hit = 0; clog("enemy %u taken over", uid); }
    else if (type == 'H') blow_take(*f, r);
    else if (type == 'M' || type == 'D') {
        u32 t = r.r<u32>();
        if (!r.bad && f->events.size() < 64) f->events.push_back({t, type, std::string((char*)r.p + r.at, r.n - r.at)});
    }
}

// ---------------------------------------------------------------- magic and other effects of our Kratos: made in the friend's game too
struct FxState { u32 t; u8 to; u16 whose; s16 joint; Joint at; u8 f8[4]; u16 on; u8 scale; u8 n; Joint j[8]; };      // to: 0 the world, 1 Kratos, 2 his weapon, 3 another effect, 4 an enemy
struct Fx { u8 *in, *def, *anim; u16 id; char lev[24], name[24]; bool ctx, told; u64 born, sent; std::string last; std::vector<u32> clips; };
struct FxIn { char lev[24], name[24]; u8 *in, *def, *wl, *owner; u32 start, end; bool ended, failed; std::vector<FxState> q; std::vector<std::pair<u32, u32>> clips; };
static std::vector<Fx> g_fx;                                      // ours
static std::map<u16, FxIn> g_fxin;                                // the friend's
static u16 g_fx_id; static int g_in_hero;
static u8* (*o_from_def)(const u8*);
static u32 (*o_clip)(u8*, u32, void*, u32, s32, s32);
static void (*o_events)(u8*);
static void (*o_items)(u8*);
static void (*f_detach)(u8*, u8*);
static void (*f_seek)(u8*, float);
static const char* const MAGIC_LEVELS[5] = {"WAD_R_Lghtn", "WAD_R_Medhd", "WAD_R_Thblt", "WAD_R_Rdead", "WAD_R_Brsrk"};
static bool magic_level(const char* n) { for (auto m : MAGIC_LEVELS) if (!_stricmp(m, n)) return true; return false; }
static u8* fx_anim(u8* in) { u8* l = kid(in, 3); return l ? l - 0x14 : NULL; }
static void fx_end(const Fx& f) { if (f.told) { u8 b[6]; memcpy(b, &f.id, 2); u32 t = (u32)now_ms(); memcpy(b + 2, &t, 4); sure('Z', b, 6); } }
static void fx_gone(u8* in) { for (size_t i = 0; i < g_fx.size(); i++) if (g_fx[i].in == in) { fx_end(g_fx[i]); g_fx.erase(g_fx.begin() + i); break; } }
static u8* h_from_def(const u8* def) {
    u8* in = o_from_def(def);
    if (!in || !g_net.linked || g_quiet || g_replay || flow() != 11) return in;
    fx_gone(in);
    if (g_fx.size() >= 48) return in;
    Fx f = {in, (u8*)def, fx_anim(in)};
    f.id = ++g_fx_id; f.ctx = g_in_hero > 0; f.born = now_ms();
    strncpy(f.name, (const char*)def + 0xc, 23);
    u8* wl = (u8*)(u64)((u32 (*)(u8*))vfn(cls(27), 18))(cls(27));
    if (wl && rp(wl + 0x34)) strncpy(f.lev, (char*)rp(wl + 0x34) + 0x34, 23);
    g_fx.push_back(f);
    return in;
}
static void h_release(u8* in) { if (!g_fx.empty()) fx_gone(in); o_release(in); }
static u32 h_clip(u8* anim, u32 clip, void* out, u32 room, s32 a, s32 b) {
    if (!g_fx.empty() && anim) for (auto& f : g_fx) if (f.anim == anim) {
        if (!f.told) f.clips.push_back(clip);
        else { u8 m[10]; u32 t = (u32)now_ms(); memcpy(m, &f.id, 2); memcpy(m + 2, &t, 4); memcpy(m + 6, &clip, 4); sure('Y', m, 10); }
        break;
    }
    return o_clip(anim, clip, out, room, a, b);
}
static void h_events(u8* c) { bool ours = our_ctl(c); g_in_hero += ours; o_events(c); g_in_hero -= ours; }
// The magics' files are loaded for the one who has them. While the friend has one that we do not, the game is told that we do, but
// only where it decides what to load.
static void h_items(u8* p) {
    u8* w = rp(v_statics + 0xe8) + 0x1ec; bool lent[5] = {};
    if (friend_here() && flow() == 11) for (int i = 0; i < 5; i++) if (!(r32(w + 4 * i) & 0xff) && g_fitems[i] && g_fitems[i] < 4) lent[i] = true, w32(w + 4 * i, g_fitems[i]);
    o_items(p);
    for (int i = 0; i < 5; i++) if (lent[i]) w32(w + 4 * i, 0), v_items[i] = 0;
}
static bool fx_ours(Fx& f) {
    u8* aura = hero_aura();
    for (int k = 0; aura && k < 2; k++) if (rp(arm_of(aura, k)) == f.in) return false;
    if (r32(f.in + 0xec) & 0x100 || StrStrIA(f.name, "goTarget") || StrStrIA(f.name, "MiniGame") || StrStrIA(f.name, "Camera")) return false;
    if (f.ctx || magic_level(f.lev)) return true;
    u8* root = f.in;
    for (int i = 0; i < 8 && rp(root + 0x18); i++) root = rp(root + 0x18);
    if (root == hero_inst()) return true;
    for (auto& o : g_fx) if (o.told && o.in == root) return true;
    return false;
}
static void fx_state(const Fx& f, Buf& w) {
    u8 *in = f.in, *o = rp(in + 0x18), to = 0, scale; u16 whose = 0; s16 joint = (s16)r16(in + 0x60);
    const u8* m = in + 0x20;
    if (o && joint != -1) {
        u8* aura = hero_aura();
        if (o == hero_inst()) to = 1;
        for (u16 k = 0; !to && aura && k < 2; k++) if (rp(arm_of(aura, k)) == o) to = 2, whose = k;
        for (auto& p : g_fx) if (!to && p.told && p.in == o) to = 3, whose = p.id;
        for (auto& p : g_foes) if (!to && p.second.both && p.second.inst == o) to = 4, whose = p.second.uid;
        if (!to) m = in + 0x70;                                  // (its place in the world, as the last picture had it)
    }
    w.w(to); w.w(whose); w.w(joint); root_write(w, joint_of(mget(m))); w.put(in + 0xf8, 4);
    u16 on = parts_get(in, &scale); w.w(on); w.w(scale);
    u8* model = rp(in + 0xfc);
    int n = model && rp(model + 0x50) && r16(model + 0x5c) <= 8 ? r16(model + 0x5c) : 0;
    w.w<u8>((u8)n);
    for (int q = 0; q < n; q++) root_write(w, joint_of(mget(rp(model + 0x50) + 64 * q)));
}
static bool fx_state_read(Buf& r, FxState& s) {
    s.to = r.r<u8>(); s.whose = r.r<u16>(); s.joint = r.r<s16>();
    if (!root_read(r, s.at)) return false;
    r.get(s.f8, 4); s.on = r.r<u16>(); s.scale = r.r<u8>(); s.n = r.r<u8>();
    if (s.n > 8) return false;
    for (int q = 0; q < s.n; q++) if (!root_read(r, s.j[q])) return false;
    return !r.bad;
}
static void fx_tell(const char* who, const char* name, u8* in) {                // test aid: GOWC_COOP_FX=1
    static bool on = getenv("GOWC_COOP_FX") != NULL;
    if (!on) return;
    char b[400]; int n = 0;
    for (u8* l = kid(in, 30); l && n < 300; l = rp(l)) { u8* o = l - 0x1c; n += snprintf(b + n, 400 - n, " %u:%x/%.2f", kind_of(o), r16(o + 12), kind_of(o) <= 10 ? rf(o + 0xb4) : o[0x14c]); }
    u8* m = kid(in, 15), *a = fx_anim(in); b[n] = 0;
    clog("%s %s: owner %x joint %d at %.1f %.1f %.1f f8 %02x%02x%02x%02x model %x anim %x flags %x parts%s", who, name, r32(in + 0x18), (s16)r16(in + 0x60), rf(in + 0x50), rf(in + 0x54), rf(in + 0x58), in[0xf8], in[0xf9], in[0xfa], in[0xfb], m ? r16(m - 0x14 + 4) : 0xffff, a ? r16(a + 4) : 0xffff, r32(in + 0xec), b);
}
static void fx_send() {
    static u64 last;
    u64 t = now_ms(); bool turn = t - last >= 45;
    if (turn) last = t;
    u8 b[1150]; Buf w(b, sizeof b); int count = 0;
    auto begin = [&] { w.at = 0; count = 0; w.w<u8>('X'); w.w<u32>((u32)t); w.w<u8>(0); };
    begin();
    for (size_t i = 0; i < g_fx.size(); i++) {
        Fx& f = g_fx[i];
        if (rp(f.in + 0x1c) != f.def) { fx_end(f); g_fx.erase(g_fx.begin() + i--); continue; }
        if (!f.told) {
            bool ours = fx_ours(f);
            static int logged;
            if (logged++ < 300) clog("effect %s of %s%s%s", f.name, f.lev, f.ctx ? ", in a move" : "", ours ? ": ours" : "");
            if (!ours) { g_fx.erase(g_fx.begin() + i--); continue; }
            u8 m[1000]; Buf s(m, sizeof m);
            s.w(f.id); s.w((u32)f.born); s.put(f.lev, 24); s.put(f.name, 24);
            u8 n = (u8)std::min<size_t>(f.clips.size(), 8); s.w(n);
            for (int k = 0; k < n; k++) s.w(f.clips[f.clips.size() - n + k]);
            fx_state(f, s);
            sure('F', m, s.at); f.told = true; f.sent = t;
            continue;
        }
        if (!turn) continue;
        if (t / 400 != (t - 45) / 400) fx_tell("ours", f.name, f.in);
        u8 one[400]; Buf s(one, sizeof one); fx_state(f, s);
        std::string now((char*)one, s.at);
        if (now == f.last && t - f.sent < 400) continue;
        if (w.at + 2 + s.at > w.n) { b[5] = (u8)count; g_net.send_now(b, w.at); begin(); }
        w.w(f.id); w.put(one, s.at); count++; f.last = now; f.sent = t;
    }
    if (count) b[5] = (u8)count, g_net.send_now(b, w.at);
}
static void fx_free(FxIn& f) {
    if (f.in && level_at(f.lev) == f.wl && rp(f.in + 0x1c) == f.def) o_release(f.in);
    f.in = NULL;
}
static void fx_forget() { for (auto& f : g_fx) fx_end(f); g_fx.clear(); for (auto& f : g_fxin) fx_free(f.second); g_fxin.clear(); }
static void fx_take(char type, Buf& r) {
    u16 id = r.r<u16>(); u32 t = r.r<u32>();
    if (r.bad || !friend_here() || flow() != 11) return;
    if (type == 'F') {
        FxIn f = {}; f.start = t; r.get(f.lev, 24); r.get(f.name, 24); f.lev[23] = f.name[23] = 0;
        int n = r.r<u8>(); if (n > 8 || g_fxin.size() >= 64) return;
        for (int i = 0; i < n; i++) f.clips.push_back({t, r.r<u32>()});
        FxState s = {}; if (!fx_state_read(r, s)) return;
        s.t = t; f.q.push_back(s);
        if (g_fxin.count(id)) fx_free(g_fxin[id]);
        g_fxin[id] = f;
    } else if (auto i = g_fxin.find(id); i != g_fxin.end()) {
        if (type == 'Z') i->second.ended = true, i->second.end = t;
        else i->second.clips.push_back({t, r.r<u32>()});
    }
}
static void fx_states(Buf& r) {
    u32 t = r.r<u32>(); int n = r.r<u8>();
    for (int i = 0; i < n && !r.bad; i++) {
        u16 id = r.r<u16>(); FxState s; if (!fx_state_read(r, s)) return;
        s.t = t; auto f = g_fxin.find(id);
        if (f == g_fxin.end() || (s32)(t - f->second.q.back().t) <= 0) continue;
        auto& q = f->second.q; q.push_back(s); if (q.size() > 24) q.erase(q.begin());
    }
}
static u8* fx_owner(const FxState& s, bool* wait) {
    if (s.to == 1) return g_puppet;
    if (s.to == 2) return g_waura && s.whose < 2 ? rp(arm_of(g_waura, s.whose)) : NULL;
    if (s.to == 3) { auto i = g_fxin.find(s.whose); if (i != g_fxin.end() && i->second.in) return i->second.in; *wait = true; }
    if (s.to == 4) if (Foe* f = foe_of(s.whose)) return f->inst;
    return NULL;
}
static bool fx_make(FxIn& f) {
    f.wl = level_at(f.lev);
    if (!f.wl) { static std::map<std::string, bool> told; if (!told[f.lev]) told[f.lev] = true, clog("no level %s here for effect %s", f.lev, f.name); return false; }
    level_in(f.wl);
    g_quiet++;
    const u8* def = (const u8*)f_find_named(f.name);
    if (def) {
        OurHeap own;
        if (f_cache_free(f.name) < 2) o_prefill(f.name, 1);      // never the last one: our own Kratos may need it
        f.in = o_from_def(def); f.def = (u8*)def;
    }
    g_quiet--;
    level_out();
    if (!f.in) { clog("no effect %s in %s", f.name, f.lev); return false; }
    static int logged; if (logged++ < 200) clog("the friend's effect %s of %s%s", f.name, f.lev, kid(f.in, 4) ? ", with a script" : "");
    f_class_off(f.in, 0x11); f_class_off(f.in, 4);               // looks only: its hits are the friend's game's
    return true;
}
static void fx_show(FxIn& f, u32 t) {
    size_t i = f.q.size() - 1;
    while (i && (s32)(f.q[i].t - t) > 0) i--;
    if (i) f.q.erase(f.q.begin(), f.q.begin() + i);
    FxState s = f.q[0]; bool wait = false;
    if (f.q.size() > 1 && f.q[1].to == s.to && f.q[1].whose == s.whose && f.q[1].n == s.n && f.q[1].t - s.t < 200) {
        const FxState& b = f.q[1]; float k = fminf(fmaxf((s32)(t - s.t) / (float)(b.t - s.t), 0), 1);
        if (dist2(s.at.t, b.at.t) < 400 * 400) s.at = joint_mix(s.at, b.at, k);
        for (int q = 0; q < s.n; q++) s.j[q] = joint_mix(s.j[q], b.j[q], k);
    }
    u8 *in = f.in, *o = fx_owner(s, &wait), *had = rp(in + 0x18);
    if (o != had) { if (had) f_detach(had, in); if (o) f_attach(o, in, s.joint); }
    w16(in + 0x60, o ? (u16)s.joint : 0xffff);
    mput(in + 0x20, matrix_of(s.at));
    u8* model = rp(in + 0xfc);
    if (s.n && model && rp(model + 0x50) && r16(model + 0x5c) == s.n) for (int q = 0; q < s.n; q++) mput(rp(model + 0x50) + 64 * q, matrix_of(s.j[q]));
    memcpy(in + 0xf8, s.f8, 4);
    if (u8* m = kid(in, 15)) if (active(m - 0x14) != !!(s.on & 0x8000)) (s.on & 0x8000 ? f_class_on : f_class_off)(in, 15);
    parts_set(in, s.on, s.scale);
    touch(in);
    for (size_t c = 0; c < f.clips.size(); c++) if ((s32)(t - f.clips[c].first) >= 0) {
        if (u8* a = fx_anim(in)) o_clip(a, f.clips[c].second, NULL, 0, 1, 0), f_seek(a, 0);
        f.clips.erase(f.clips.begin() + c--);
    }
}
static void fx_frame() {
    for (int i = 0; i < 2 && now_ms() / 400 != (now_ms() - 16) / 400; i++) {
        if (u8* a = hero_aura(); a && rp(arm_of(a, i))) fx_tell("our", "weapon", rp(arm_of(a, i)));
        if (u8* b = i ? g_puppet : hero_inst(); b && kid(b, 15) && getenv("GOWC_COOP_FX")) clog("skin of %s: %.2f %.2f %.2f", i ? "the friend" : "ours", rf(kid(b, 15) - 0x14 + 0xb0), rf(kid(b, 15) - 0x14 + 0xb4), rf(kid(b, 15) - 0x14 + 0xb8));
        if (g_waura && rp(arm_of(g_waura, i))) fx_tell("their", "weapon", rp(arm_of(g_waura, i)));
    }
    if (g_net.linked) fx_send(); else g_fx.clear();
    if (g_fxin.empty()) return;
    bool here = friend_here() && g_puppet; u32 t = friend_time();
    for (auto i = g_fxin.begin(); i != g_fxin.end();) {
        FxIn& f = i->second; bool wait = false;
        if (!here || (f.ended && (s32)(t - f.end) >= 0 && (f.in || f.failed || (s32)(t - f.end) > 1000))) { fx_free(f); i = g_fxin.erase(i); continue; }
        fx_owner(f.q[0], &wait);
        if (!f.in && !f.failed && !wait && (s32)(t - f.start) >= 0) f.failed = !fx_make(f);
        if (f.in) { fx_show(f, t); if (t / 400 != (t - 16) / 400) fx_tell("theirs", f.name, f.in); }
        ++i;
    }
}

// ---------------------------------------------------------------- the levels' scripts: what one Kratos sets off happens in both games
struct Undo { u8* o; u32 fired; u32 count; bool counted; };
static std::unordered_map<u8*, std::vector<Undo>*> g_marked;      // objects running because of the friend, with their chain's old state
static std::vector<std::vector<Undo>*> g_chains;
struct Done { u64 at = 0; int n = 0; bool again() { u64 t = now_ms(); if (at && t - at < (n < 4 ? 1000 : 10000)) return true; n = t - at < 20000 ? n + 1 : 1; at = t; return false; } };
static std::map<std::string, Done> g_done;                        // when each trigger was last sent or received; one that fires all the time gets rare
static std::vector<Undo>* g_chain;                                // set while the friend's trigger fires here
static int g_in_links;
static u8* running() { return rp(v_lists + 0xf0); }
static std::vector<Undo>* chain_now() { if (g_chain) return g_chain; auto i = g_marked.find(running()); return i == g_marked.end() ? NULL : i->second; }
static void h_links(u8* o, u8* e) { g_in_links++; o_links(o, e); g_in_links--; }
static void h_fire(u8* o, u8* e) {
    std::vector<Undo>* ch = chain_now();
    Undo u = {o, r32(o + 0x6c), 0, vfn(o, 0) == f_enabled_counted};
    if (u.counted) u.count = r32(o + 0xf8);
    o_fire(o, e);
    if (r32(o + 0x6c) == u.fired) return;                        // it could not fire now
    if (ch) { g_marked[o] = ch; ch->push_back(u); return; }
    g_marked.erase(o);
    if (g_in_links || !e || r16(e + 0x22) != 1 || !g_net.linked) return;     // only what the player here set off
    if (rp(o + 0x54) && StrStrIA((char*)rp(o + 0x54), "mgpDone")) return;    // the end of a movie: the friend's own movie ends by itself
    const char* l = f_handler_level(o);
    struct { char level[10]; u16 id; } m = {};
    if (!l) return;
    strncpy(m.level, l, 9); m.id = r16(o + 0x46);
    std::string key((char*)&m, sizeof m);
    if (const char* n = (char*)rp(o + 0x54)) for (const char* w : {"heroFall", "fallDeath", "FallAnim", "heroDeath", "heroDie", "playerDeath"}) if (StrStrIA(n, w)) return;      // one's death is one's own
    if (g_done[key].again()) return;
    clog("trigger %s %u %s sent", m.level, m.id, rp(o + 0x54) ? (char*)rp(o + 0x54) : "-");
    sure('T', &m, sizeof m);
}
// Some conditions read things that are only there while the game itself fires them (a movie's name): such a trigger is left alone.
static int may_fire(u8* o) {
    auto f = (u32 (*)(u8*))vfn(o, 0);
    __try { return f(o) != 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
static void trigger_take(Buf& r) {
    struct { char level[10]; u16 id; } m;
    r.get(&m, sizeof m); m.level[9] = 0;
    if (r.bad || flow() != 11 || !hero_inst()) return;
    for (int i = 0; i < 2; i++) {
        u8* rec = v_records + 0x6c * i;
        u8* list = rp(rec + 0x64);
        if (!list || !rp(rec + 0x68)) continue;
        for (int k = 0; k < r16(rec + 0x62); k++) {
            u8* o = rp(list + 4 * k);
            if (!o || r16(o + 0x46) != m.id) continue;
            const char* l = f_handler_level(o);
            if (!l || _strnicmp(l, m.level, 9)) continue;
            if (g_done[std::string((char*)&m, sizeof m)].again()) return;
            u8* e = f_entity_of(hero_inst());
            if (!e) return;
            if (int may = may_fire(o); may <= 0) { clog("trigger %s %u %s from the friend: %s", m.level, m.id, rp(o + 0x54) ? (char*)rp(o + 0x54) : "-", may ? "can't be fired from outside" : "off here"); return; }
            g_chains.push_back(g_chain = new std::vector<Undo>);
            h_fire(o, e);
            clog("trigger %s %u %s from the friend: %s", m.level, m.id, rp(o + 0x54) ? (char*)rp(o + 0x54) : "-", g_chain->empty() ? "had been done" : "done");
            g_chain = NULL;
            return;
        }
    }
}
static void marks_clear() { g_marked.clear(); for (auto c : g_chains) delete c; g_chains.clear(); }
// A door the friend walked through must not take the level away under our feet: the load is left out and its triggers are
// made ready again, so it happens when our Kratos gets there.
static s32 h_load_pair(const char* a, const char* b, s32 arg) {
    auto* ch = chain_now();
    if (ch) {
        Levels l = levels_here();
        for (auto& n : l.n) if (*n && (!a || _stricmp(n, a)) && (!b || _stricmp(n, b))) {
            clog("level change %s %s by the friend left out", a ? a : "-", b ? b : "-");
            for (auto& u : *ch) { w32(u.o + 0x6c, u.fired); if (u.counted) w32(u.o + 0xf8, u.count); }
            return 0;
        }
    }
    clog("levels %s %s wanted", a ? a : "-", b ? b : "-");
    return o_load_pair(a, b, arg);
}
static void h_place(u8* o, const char* v) { if (chain_now()) clog("the friend's move to a start point left out"); else o_place(o, v); }

// ---------------------------------------------------------------- going to the friend: the friend's game as a saved game, with our own Kratos in it
const int IMAGE = 0x14000, IMG_PLAYER = 30;                       // (magic, hero, two level names with flags, then the player's block)
static std::string g_image; static u32 g_image_total;
static bool g_want, g_give; static u64 g_asked_at, g_dead_at;
static void ask() { if (g_net.linked && now_ms() - g_asked_at > 4000) { g_asked_at = now_ms(); g_image.clear(); sure('R', "", 0); clog("asked for the friend's place"); } }

static bool quiet() { return !film() && !r32(v_levels + 8); }
// Falling down a pit: whoever comes to this place would fall as well, die, and be given as the next one's place, for ever.
static bool falling() {
    static float was; static u64 at; static bool f;
    if (now_ms() - at > 200) { float y = rf(hero_inst() + 0x20 + 52); f = now_ms() - at < 1000 && was - y > 60; was = y; at = now_ms(); }
    return f;
}
static void image_send() {
    static u64 told;
    if (flow() == 11 && hero_inst() && falling()) return;
    if (g_give && now_ms() - told > 3000) { told = now_ms(); clog("wanted: flow %d movie %d paused %d queue %d", flow(), r32(v_movie), r32(v_levels), r32(v_levels + 8)); }
    if (!g_give || flow() != 11 || !hero_inst() || !quiet() || rf(hero_creature() + 0x164) < 1) return;
    g_give = false;
    std::string kept((char*)v_save, IMAGE);                      // our own checkpoint: written over for a moment
    u8* img = v_save;
    memcpy(hero_creature() + 8, hero_inst() + 0x20, 64);         // his place goes into the image
    int n = f_save_to(img, IMAGE);
    clog("our place for the friend: %d bytes", n);
    n = std::min(n + 64, IMAGE);
    for (int at = 0; at < n; at += 1000) {
        std::string m; u32 h[2] = {(u32)n, (u32)at};
        m.append((char*)h, 8); m.append((char*)img + at, std::min(1000, n - at));
        if (n > IMG_PLAYER + 0x90) sure('I', m.data(), (int)m.size());
    }
    memcpy(v_save, kept.data(), IMAGE);
}
static void image_take(Buf& r) {
    u32 total = r.r<u32>(), at = r.r<u32>();
    if (r.bad || total > (u32)IMAGE || at != g_image.size() || !g_asked_at) return;
    g_image.append((char*)r.p + r.at, r.n - r.at);
    g_image_total = total;
}
// In an enemy's grab our Kratos plays an animation out of the enemy's file. The level change unloads that file and waits for the
// animation to end, but the game's time stands still then: it would wait for ever. So go when the grab is over.
static bool in_a_grab() {
    u8* c = hero_creature();
    u8* o = c ? ((u8* (*)(u8*))vfn(c, 11))(c) : NULL;
    u8* anim = o ? rp(o + 0xa4) : NULL;
    if (!anim) return false;
    for (int i = 0; i < 4; i++) {
        u8* a = rp(v_levels + 0x428 + 4 * i);
        if (a && r32(a + 0x10) & 1 && rp(a + 0xc) && f_uses_heap(anim, rp(a + 0xc))) return true;
    }
    return false;
}
static void image_use() {
    if (g_image.empty() || g_image.size() != g_image_total) return;
    int fl = flow();
    static u64 held;
    if (fl != 3 && in_a_grab() && !(fl == 14 && held && now_ms() - held > 6000)) {      // (dead: as the game's own restart does it)
        if (!held) held = now_ms(), clog("in an enemy's grab: going when it is over");
        return;
    }
    held = 0;
    u8* img = (u8*)&g_image[0];
    if (r32(img) != 0xcafebad1) { g_image.clear(); return; }
    if (film() || (int)r32(v_levels + 8) > 24 || (fl != 3 && fl != 11 && fl != 12 && fl != 14)) return;
    // The last boss has a camera of his own, tied to him, and he is not there yet in the first moment: begin with the usual one.
    if (char* cam = (char*)img + IMG_PLAYER + 0x90; !strncmp(cam, "AresCamera", 10)) { strcpy(cam, "default"); w32((u8*)cam + 0xb0, 1); }
    foes_forget(); fx_forget(); marks_clear(); g_done.clear();
    if (fl != 3 && r32(v_movie)) f_movie_stop();                 // as the scripts do it when they start again
    if (fl == 3) {
        w32(img + 4, 0);
        memcpy(v_save, img, g_image.size());
        w32(v_flow + 0xc4, 1); w32(v_flow + 0xcc, a32(v_save) + 8);        // the menu starts the level named there
        clog("joining from the menu: %s", (char*)v_save + 8);
    } else {
        static u8 mine[0x90];
        f_snapshot(mine);
        memcpy(img + IMG_PLAYER + 0x44, mine + 0x44, 0x4c);
        w32(img + 4, r32(rp(v_levels + 0x460) + 4));
        memcpy(v_save, img, g_image.size());
        u8* game = rp(v_statics + 0xe8);
        if (fl == 12) w32(game + 0x1bc, r32(v_flow + 0x28));
        if (fl == 14) {
            f_death_clear();
            wf(v_fade_keys + 0x5c, 0);
            u8* fo = f_fade_out();
            wf(fo, -1); w32(fo + 4, 0); w32(fo + 0x1c, 1); w16(fo + 0x20, 0);
            if (u8* mp = f_music()) f_music_mix(1, mp, 0);
        }
        clog("going to the friend: %.9s (from state %d)", (char*)img + 8, fl);
        f_continue();
    }
    g_image.clear(); g_asked_at = 0;
}

// ---------------------------------------------------------------- the session
static void on_sure(const u8* p, int n) {
    Buf r((void*)p, n);
    char type = r.r<char>();
    if (type == 'T') trigger_take(r);
    else if (type == 'R') g_give = true;
    else if (type == 'I') image_take(r);
    else if (type == 'F' || type == 'Y' || type == 'Z') fx_take(type, r);
    else foe_message(type, r);
}
static void on_now(const u8* p, int n) {
    Buf r((void*)p, n);
    char type = r.r<char>();
    if (type == 'K') body_take(r); else if (type == 'W') arms_take(r); else if (type == 'X') fx_states(r); else if (type == 'E') foe_take(r);
}
static std::string g_joined;                                     // the code we joined with
// The last friend, for "play together again": who hosted, the code, and where the friend's game was.
static std::wstring friend_file() { const char* l = getenv("GOWC_COOP_LOG"); std::string n = l ? std::string(l) + ".friend" : "coop_friend.txt"; return g_dir + L"\\" + std::wstring(n.begin(), n.end()); }
static void friend_keep() {
    if (FILE* f = _wfopen(friend_file().c_str(), L"w")) { fprintf(f, "%d %s %u %u\n", g_net.host, g_net.host ? code_make(g_net.key, g_net.pub, g_net.lan).c_str() : g_joined.c_str(), g_net.peer.ip, g_net.peer.port); fclose(f); }
}
static bool friend_known(int* host, char (&code)[64], Addr* at) {
    unsigned ip = 0, port = 0; FILE* f = _wfopen(friend_file().c_str(), L"r");
    if (!f) return false;
    bool ok = fscanf(f, "%d %63s %u %u", host, code, &ip, &port) == 4; fclose(f);
    at->ip = ip; at->port = (u16)port;
    return ok;
}
static bool g_joining;                                           // a new join, not the line coming back
static void on_link(bool on) {
    clog(on ? "the friend is here" : "the friend is gone");
    ui_note(on ? L"Your friend is here" : L"Your friend left the game", 5);
    g_body.count = 0; g_clock_set = false; g_fseen = 0; g_asked_at = 0; g_image.clear(); g_want = false;
    if (on && !g_net.host && g_joining) g_want = true;           // who joins comes to the host's campaign
    if (on) g_joining = false, friend_keep(), ui_open(false);
    foes_apart(); fx_forget();
}
// tests: the places of this level's triggers, for a Kratos to visit
static void handlers_list(const char* cmd) {
    FILE* f = fopen((std::string(cmd) + ".list").c_str(), "w");
    static void* pos = (void*)sym("_ZN4gowc4game11handler_posEPNS_6engine4Vec4EPNS0_14LevelScriptObjE");
    if (!f || !pos) return;
    for (int i = 0; i < 2; i++) {
        u8 *rec = v_records + 0x6c * i, *list = rp(rec + 0x64);
        if (list && rp(rec + 0x68)) for (int k = 0; k < r16(rec + 0x62); k++) if (u8* o = rp(list + 4 * k))
        {
            alignas(16) u8 at[16];
            ((void* (*)(void*, u8*))pos)(at, o);
            fprintf(f, "%s\t%d\t%s\t%.1f\t%.1f\t%.1f\n", f_handler_level(o), r16(o + 0x46), rp(o + 0x54) ? (char*)rp(o + 0x54) : "-", rf(at), rf(at + 4), rf(at + 8));
        }
    }
    fclose(f);
}
static std::string g_code;
static bool g_answered; static u64 g_asked;                       // the friend's answer code came; when the search began
static void session_frame() {
    static char test[MAX_PATH]; static int testing = -1;         // tests: GOWC_COOP_HOST / GOWC_COOP_JOIN = a file for the code
    if (testing < 0) { testing = GetEnvironmentVariableA("GOWC_COOP_HOST", test, MAX_PATH) ? 1 : GetEnvironmentVariableA("GOWC_COOP_JOIN", test, MAX_PATH) ? 2 : 0; }
    int c = ui_choice();
    static char cmd[MAX_PATH]; static bool has = GetEnvironmentVariableA("GOWC_COOP_CMD", cmd, MAX_PATH) != 0;      // tests: a file with a key's number
    if (has) if (FILE* f = fopen(cmd, "r")) { fscanf(f, "%d", &c); fclose(f); remove(cmd); clog("test key %d", c); }
    if (c == 5) { handlers_list(cmd); c = 0; }
    if (c == 6) { testing = 2; c = 0; }
    if (c == 7) { int n = 0; for (auto& p : g_foes) if (n < 2 && rf(p.second.creature + 0x164) > 0) f_hurt(p.second.ai, 10000), n++; c = 0; }      // two enemies die (tests)
    if (testing == 1) { testing = 0; c = UI_HOST; }
    if (testing == 2 && (flow() == 3 || flow() == 11)) if (FILE* f = fopen(test, "r")) { char b[200] = {}; fread(b, 1, 199, f); fclose(f); if (g_net.begin_join(b)) g_joining = true, g_joined = std::string(b).substr(0, 39), g_asked = now_ms(), testing = 0, clog("joining by the test's code"); }
    // A friend's code in the clipboard is noticed by itself.
    static unsigned clip; static u64 looked; static std::string found;
    if (!*test && now_ms() - looked > 300) {
        looked = now_ms();
        if (unsigned n = clip_count(); n != clip) {
            clip = n; found.clear();
            std::string t = clip_get(); u64 key; Addr p, l;
            if (code_read(t, &key, &p, &l)) {
                if (g_net.open && key == g_net.key) {            // our own code, or the friend's answer to it
                    if (g_net.host && !g_net.linked && t.find(g_code) == std::string::npos && g_net.begin_join(t)) g_answered = true, ui_open(true), clog("the friend's answer code");
                    else if (!g_net.host && !g_net.linked && (g_code.empty() || t.find(g_code) == std::string::npos) && t.find(g_joined) == std::string::npos && g_net.begin_join(t))
                        g_joined = t.substr(t.find("GOW1-"), 39), g_joining = true, g_code.clear(), g_asked = now_ms();      // (the host has a new address)
                } else if (!g_net.linked) found = t, ui_open(true);
            }
        }
    }
    if (c == UI_HOST && g_net.open) { c = 0; if (!g_net.linked && !g_code.empty()) clip_set(g_code); }      // "Copy it again"
    int was_host = 0; char old[64]; Addr at;
    bool known = !g_net.open && friend_known(&was_host, old, &at);
    if (c == UI_GO && known) {                                   // together again: both games knock where the other one was
        u64 key; Addr p, l; bool ok = code_read(old, &key, &p, &l);
        if (ok && was_host) ok = g_net.begin_host(key), g_joined.clear();
        else if (ok) { ok = g_net.begin_join(old); g_joined = old; g_joining = true; }
        if (ok && at.ip) g_net.try_at.push_back(at);
        g_code.clear(); g_answered = false; g_asked = now_ms(); c = 0; ui_open(true);
        if (!ok) ui_note(L"Could not open a network port", 6);
        clog("together again, as the %s", was_host ? "host" : "guest");
    }
    if (c == UI_HOST) { g_code.clear(); g_answered = false; g_asked = now_ms(); if (!g_net.begin_host()) ui_note(L"Could not open a network port", 6); }
    if (c == UI_PASTE && !g_net.linked) {
        std::string t = found.empty() ? clip_get() : found; found.clear();
        bool answer = g_net.host && g_net.open; u64 key = g_net.key;
        if (g_net.begin_join(t)) { if (answer && g_net.host && g_net.key == key) g_answered = true; else g_joining = true, g_joined = t.substr(t.find("GOW1-"), 39), g_code.clear(), g_asked = now_ms(); }
        else ui_note(L"There is no co-op code in the clipboard. Copy the code your friend sent first.", 6);
    }
    if (c == UI_LEAVE) { g_net.close(); g_code.clear(); ui_note(L"Co-op ended. You play on alone.", 5); }
    if (c == UI_GO) g_want = true;
    bool guest = g_net.open && !g_net.host, slow = guest && !g_net.linked && now_ms() - g_asked > 10000;
    if (g_net.open && g_code.empty() && (!guest || slow)) {
        g_code = g_net.code();
        if (*test) { if (!g_code.empty() && !guest) if (FILE* f = fopen(test, "w")) { fputs(g_code.c_str(), f); fclose(f); } }
        else if (!g_code.empty() && !g_net.linked) { clip_set(g_code); clip = clip_count(); if (guest) ui_open(true); }
    }
    static u64 next;
    if (now_ms() < next) return;
    next = now_ms() + 250;
    std::wstring t = L"CO-OP\n\n", code(g_code.begin(), g_code.end());
    if (g_net.other_version && !g_net.linked) t += L"Your friend has another version of this mod. Both of you need the same one.\n\n";
    if (!g_net.open) {
        t += found.empty() ? L"1   Host: a friend joins your campaign\n2   Join: copy the code your friend sent you, then come back to the game\n"
                           : L"Your friend's code is here.\n\n2   Join your friend now\n1   Host a game of your own instead\n";
        if (known) t += L"3   Play with your last friend again (your friend presses 3 too)\n";
        t += L"\nF10   close";
    } else if (g_net.linked) {
        wchar_t b[300];
        std::wstring lv(level_name(g_flev), level_name(g_flev) + strlen(level_name(g_flev)));
        if (now_ms() - g_net.heard > 5000) t += L"Your friend's game is silent: a film, a loading screen or a lost line.\n\n";
        swprintf(b, 300, L"Playing together. Ping %d ms\nYour friend: %ls, health %.0f of %.0f\n\n3   Go to your friend\n4   Leave co-op\nF10   close", g_net.ping, lv.empty() ? L"in the menu" : lv.c_str(), g_fhp, g_fhpmax);
        t += b;
    } else {
        if (!guest && g_answered) t += L"Connecting to your friend...";
        else if (!guest) t += g_code.empty() ? L"Getting your code ready..." : L"Your code is copied. Paste it to your friend in a chat (Ctrl+V):\n\n" + code + L"\n\nYour friend copies it and goes back to the game. You can play on meanwhile.\nIf your friend sends a code back, just copy it. The rest happens by itself.";
        else if (!slow || g_code.empty()) t += L"Connecting to your friend...";
        else t += L"One more step: your friend's router wants to know you first.\nA code for your friend is copied. Paste it in the chat (Ctrl+V). Your friend copies it, and you are in.\n\n" + code;
        if (now_ms() - g_asked > 90000 && (guest || g_answered)) t += L"\n\nStill nothing? Check that both games are running and both codes are new. If so, the host can open UDP port 27960 in the router.";
        t += g_code.empty() ? L"\n\n4   Stop\nF10   close" : L"\n\n1   Copy the code again\n4   Stop\nF10   close";
    }
    ui_panel(t);
    static std::wstring last; static bool tell = getenv("GOWC_COOP_CLIP") != NULL;      // tests
    if (tell && t.substr(0, 60) != last) last = t.substr(0, 60), clog("panel: %s", std::string(t.begin() + 7, t.begin() + std::min<size_t>(t.size(), 150)).c_str());
}
static void friend_frame() {
    if (!g_net.linked) return;
    int fl = flow();
    u8* c = hero_creature();
    if (fl == 14 || (fl == 11 && c && rf(c + 0x164) < 1)) {      // dead: back beside the friend, if the friend lives
        if (!g_dead_at) g_dead_at = now_ms();
        if (now_ms() - g_dead_at > 3000 && g_fflow == 11 && g_fhp >= 1 && fl == 14) g_want = true;
    } else g_dead_at = 0;
    bool there = now_ms() - g_fseen < 2000 && g_fflow == 11 && g_fhp >= 1;
    if (g_want && there && (fl == 3 || fl == 11 || fl == 12 || fl == 14)) { ask(); if (g_image.size() && g_image.size() == g_image_total) g_want = false; }
    image_use();
    image_send();
    static u64 apart; static bool told;
    if (there && fl == 11 && *level_name(g_flev) && !share_level(g_flev, levels_here())) {
        if (!apart) apart = now_ms();
        if (!told && now_ms() - apart > 5000) { told = true; ui_note(L"Your friend is in another level. F10, then 3: go there", 8); }
    } else apart = 0, told = false;
}
static void h_frame() {
    o_frame();
    session_frame();
    g_net.tick();
    static int was;
    int fl = flow();
    if (fl != was) { if (fl != 11 && !paused(fl)) marks_clear(), fx_forget(); was = fl; }
    friend_frame();
    if (g_net.linked) body_send();
    puppet_frame();
    if (g_net.linked || !g_foes.empty()) foes_frame();
    if (fl == 11) fx_frame();
    static int n;
    if (++n % 600 == 0 && g_net.linked) clog("ping %d, friend in %s flow %d, waiting %zu, enemies %zu", g_net.ping, level_name(g_flev), g_fflow, g_net.waiting(), g_foes.size());
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    InitializeCriticalSection(&g_log_lock);
    DisableThreadLibraryCalls(inst);
    wchar_t p[1024];
    GetModuleFileNameW(inst, p, 1024);
    g_dir = p;
    g_dir.resize(g_dir.find_last_of(L'\\'));
    if (!GetEnvironmentVariableW(L"GOWC_COOP_LOG", p, 1024)) DeleteFileW((g_dir + L"\\coop.log").c_str());      // one game's log at a time
    g_base = (u8*)GetModuleHandleW(NULL);
    if (!names_load()) { clog("no names in this exe, off"); return FALSE; }
#define S(v, n) *(void**)&v = sym(n)
    S(v_classes, "g_006cffd0"); S(v_player, "g_player_obj"); S(v_stamp, "_ZN4gowc6engine13g_xform_stampE");
    S(v_flow, "g_0053b060"); S(v_state, "g_0053b080"); S(v_levels, "_ZN4gowc4game14g_level_systemE");
    S(v_records, "_ZN4gowc4game17g_visited_recordsE"); S(v_save, "_ZN4gowc4game18g_save_data_bufferE"); S(v_statics, "_ZN4gowc4game14g_game_staticsE");
    S(v_fade_keys, "g_0069e5f4"); S(v_lists, "_ZN4gowc4game21g_script_entity_listsE");
    S(v_heroes, "_ZN4gowc4game14g_hero_staticsE"); S(v_movie, "_ZN4gowc5media7g_movieE"); v_movie += 0x614;          // its stage, 0: none
    S(f_lset, "_ZN4gowc6engine4lsetEPNS0_8ObjClassE"); S(f_sub_at, "_ZN4gowc6engine6sub_atEPNS0_8ClassSetEj");
    S(f_level_find, "_ZN4gowc6engine16level_class_findEPNS0_10LevelClassEPKc"); S(f_name_hash, "_ZN4gowc6engine9name_hashEPKcj");
    S(f_spawn, "_ZN4gowc4game12script_spawnEPvPKNS_6engine4Mat4EjijiiPKNS0_14SpawnBehaviourE");
    S(f_movie_stop, "_ZN4gowc5media10movie_stopEv"); S(f_uses_heap, "_ZN4gowc6engine21anim_player_uses_heapEPhPKh"); S(f_anims_off, "_ZN4gowc6engine25instance_deactivate_animsEPNS0_8InstanceE");
    S(f_class_off, "_ZN4gowc6engine25instance_deactivate_classEPNS0_8InstanceEj"); S(f_find_named, "_ZN4gowc6engine10find_namedEPKc"); S(f_cache_free, "_ZN4gowc6engine25instance_cache_free_namedEPKc");
    S(f_attach, "_ZN4gowc6engine15instance_attachEPNS0_8InstanceEPNS0_4NodeEs"); S(f_actor_xform, "_ZN4gowc6engine15actor_set_xformEPNS0_5ActorEPKNS0_4Mat4E");
    S(f_hurt, "_ZN4gowc3foe20enemy_ai_take_damageEPNS0_7EnemyAiEi"); S(f_die, "_ZN4gowc3foe12enemy_ai_dieEPNS0_7EnemyAiE");
    S(f_handler_of, "_ZN4gowc4game23script_instance_handlerEPNS_6engine8InstanceE"); S(f_handler_level, "_ZN4gowc4game18handler_level_nameEPNS0_14LevelScriptObjE"); S(f_entity_of, "_ZN4gowc4game16script_entity_ofEPv");
    S(f_save_to, "_ZN4gowc4game12game_save_toEPhj"); S(f_snapshot, "_ZN4gowc4game21player_state_snapshotEPh"); S(f_continue, "_ZN4gowc4game18game_flow_continueEv");
    S(f_death_clear, "_ZN4gowc4game17death_timer_clearEv"); S(f_fade_out, "_ZN4gowc6render11fade_outputEv");
    S(f_music, "_ZN4gowc4game12music_playerEv"); S(f_music_mix, "_ZN4gowc4game20music_player_set_mixEfPNS0_11MusicPlayerEj");
    S(f_ctl_stop, "_ZN4gowc4game15combat_ctl_stopEPNS0_9CombatCtlE"); S(f_spawner, "_ZN4gowc3foe19spawn_handler_spawnEPNS_4game14LevelScriptObjEPNS_2beItEEPKNS_6engine4Mat4E");
    S(f_spawn_params, "_ZN4gowc3foe20spawn_handler_paramsEPNS_4game14LevelScriptObjEPNS_2beItEE");
    S(f_act_spawn, "_ZN4gowc4game12_GLOBAL__N_112_GLOBAL__N_115act_spawn_enemyEPNS0_14LevelScriptObjEPNS_6engine8InstanceEPNS0_12ScriptEntityE");
    S(v_kid_slot, "g_00698648"); S(v_items, "g_0053aaa4"); v_items += 0x78;
    S(f_set_weapon, "_ZN4gowc3foe15aura_set_weaponEPNS_4game12CreatureAuraEi"); S(f_arm_show, "_ZN4gowc4game9aura_showEPNS0_12CreatureAuraEi"); S(f_arm_hide, "_ZN4gowc4game9aura_hideEPNS0_12CreatureAuraEi");
    S(f_aura_frame, "_ZN4gowc3foe10aura_frameEPNS_4game12CreatureAuraE"); S(f_class_on, "_ZN4gowc6engine23instance_activate_classEPNS0_8InstanceEj");
    S(f_detach, "_ZN4gowc6engine15instance_detachEPNS0_8InstanceEPNS0_4NodeE"); S(f_seek, "_ZN4gowc6engine16anim_player_seekEPNS0_3ObjEf");
    S(f_heap_create, "_ZN4gowc3mem11heap_createEPvjPKcj"); S(f_block, "_ZN4gowc5arena11alloc_blockEjj"); S(v_handles, "g_0053a6b4"); S(v_material_fx, "g_00539c60");
    S(f_enabled_counted, "_ZN4gowc4game15enabled_countedEPNS0_14LevelScriptObjE");
    if (!names_ok()) return FALSE;
#define H(o, n, f) *(void**)&o = hook(n, (void*)f)
    H(o_prefill, "_ZN4gowc6engine28instance_cache_prefill_namedEPKci", h_prefill);
    H(o_hero_spawn, "_ZN4gowc4game10hero_spawnEv", h_hero_spawn);
    H(o_heap_alloc, "_ZN4gowc3mem10heap_allocEPNS0_4HeapEjj", h_heap_alloc);
    H(o_aura_release, "_ZN4gowc4game12aura_releaseEPNS0_12CreatureAuraE", h_aura_release);
    H(o_set_look, "_ZN4gowc3foe15blades_set_lookEPhPKcS3_S3_S3_", h_set_look);
    H(o_from_def, "_ZN4gowc6engine17instance_from_defEPKNS0_6ObjDefE", h_from_def);
    H(o_clip, "_ZN4gowc6engine14anim_play_clipEPNS0_3ObjEjPNS_3bepIS1_EEjii", h_clip);
    H(o_events, "_ZN4gowc3foe20combat_events_updateEPNS0_9CombatCtlE", h_events);
    H(o_items, "_ZN4gowc4game18player_items_frameEPNS0_9PlayerCtlE", h_items);
    H(o_release, "_ZN4gowc6engine20instance_def_releaseEPv", h_release);
    H(o_frame, "_ZN4gowc4boot16game_frame_startEv", h_frame);
    H(o_model_update, "_ZN4gowc6engine12model_updateEPNS0_5ModelEy", h_model_update);
    H(o_think, "_ZN4gowc3foe14enemy_ai_thinkEPNS0_7EnemyAiE", h_think);
    H(o_fire, "_ZN4gowc4game12trigger_fireEPNS0_14LevelScriptObjEPNS0_12ScriptEntityE", h_fire);
    H(o_links, "_ZN4gowc4game18handler_links_fireEPNS0_14LevelScriptObjEPNS0_12ScriptEntityE", h_links);
    H(o_place, "_ZN4gowc4game15player_place_atEPNS0_14LevelScriptObjEPKc", h_place);
    H(o_load_pair, "_ZN4gowc4game15level_load_pairEPKcS2_i", h_load_pair);
    H(o_play_link, "_ZN4gowc3foe16combat_play_linkEPNS0_9CombatCtlEPKNS0_10CombatLinkE", h_play_link);
    H(o_deal, "_ZN4gowc3foe15combat_deal_hitEiPNS_6engine8InstanceEPNS0_9CombatCtlEtS3_PNS1_5ActorES5_jtPNS1_7CollHitEPKNS0_14CombatHitEventE", h_deal);
    H(o_react, "_ZN4gowc3foe12combat_reactEPNS0_9CombatCtlEjiiiPKNS0_14CombatHitEventENS_6engine4Vec4E", h_react);
    H(o_contact, "_ZN4gowc3foe14combat_contactEPNS_6engine8InstanceEjtS3_itPNS1_7CollHitE", h_contact);
    H(o_combat_hit, "_ZN4gowc3foe10combat_hitEPNS0_9CombatCtlEfiiiNS_6engine4Vec4Eii", h_combat_hit);
    clog("co-op loaded, hooks %s", names_ok() ? "ok" : "FAILED");
    if (!names_ok()) return FALSE;
    g_net.on_sure = on_sure; g_net.on_now = on_now; g_net.on_link = on_link;
    ui_start();
    return TRUE;
}
