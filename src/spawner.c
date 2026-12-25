// Enemy spawner (the "spawner" line in active_mods.txt), part of gowc_modhook.dll.
//
// The game makes its enemies with script_spawn (decompiled source: gow1/game/script_spawn.cpp): an instance of
// the "go<model>" definition from the loaded levels, given the HFSM behaviour "Enemy1" whose 16-byte data
// starts with an AI1 tweak entry. A level's AI1 entries (/TweakTemplates/AI1/<n>) name each enemy's soldier
// record, whose +8 is the model name. Only enemies whose model a loaded level has can be made.
//
// Game memory is mapped 1:1 below 4 GB and holds big-endian values; the game's functions take native
// pointers. Everything here runs on the game's thread, from the pad read (spawner_tick, called by the
// XInputGetState hook).
#include <windows.h>
#include "port.h"
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <xinput.h>

void mlog(const char* fmt, ...);

#define EXE_STAMP 0x6b1aa525u   // gow1.exe of GOWC-PC v0.1.4 (the addresses below)
// functions (rva)
static unsigned F_NAME_HASH =      0x0de810;   // u32 name_hash(const char*, u32)
static unsigned F_FIND_HASHED =    0x0ad900;   // void* find_hashed(u32)
static unsigned F_TEMPLATE_INST =  0x2ad6c0;   // void* template_instance(TweakTemplate*, u16 ref, bool make)
static unsigned F_PREFILL_HASH =   0x0cc7f0;   // void instance_cache_prefill_hash(u32 hash, s32 count): the current world level
static unsigned F_LEVEL_POST =     0x198e70;   // void level_post(u32 kind, u32 slot, s32 arg, const char* name)
static unsigned F_SCRIPT_SPAWN =   0x1c21a0;   // Instance* script_spawn(spawner, Mat4*, hash, no_level, id, make_entity, n, beh)
// pointer slots (rva of a native pointer to the global)
static unsigned P_AI1 =            0x430b40;   // -> be32 TweakTemplate* (the AI1 template)
static unsigned P_LEVELS =         0x430550;   // -> LevelSystem
static unsigned P_ENTITIES =       0x435728;   // -> ScriptEntityLists (+0xb8 the player instance)
static unsigned P_CLASSES =        0x420360;   // -> be32 ObjClass* [] (the object classes)
static unsigned P_FLOW =           0x438b30;   // -> flow (+0x20 state)
static unsigned S_ENEMY1 =         0x443e78;   // "Enemy1" in .rdata (below 4 GB: the image is at 0x10000000)

static unsigned P_VFRAME       = 0x420818;   // -> the video frame count
static unsigned P_CLASS23      = 0x4208c0;   // -> +0x5c the class 23 (HFSM list) child slot
static unsigned G_PLAYER_OBJ   = 0x684c60;   // be32 the player object (the "ai" log only; 0: unknown)

typedef uint32_t (*NameHashFn)(const char*, uint32_t);
typedef void* (*FindHashedFn)(uint32_t);
typedef void* (*TemplateInstFn)(void*, uint16_t, uint8_t);
typedef void* (*ScriptSpawnFn)(void*, const void*, uint32_t, int32_t, uint32_t, int32_t, int32_t, const void*);
typedef void (*PrefillFn)(uint32_t, int32_t);
typedef void (*LevelPostFn)(uint32_t, uint32_t, int32_t, const char*);
typedef void (*ClassFn1)(void*);
typedef void (*ClassFn2)(void*, void*);

static unsigned char* g_base;
static unsigned char* g_low;   // a page below 4 GB for data the game keeps 32-bit pointers to
static int g_ok;
static wchar_t g_cmd[1024];

static uint32_t be32(const void* p) { const unsigned char* b = p; return (uint32_t)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3]; }
static uint16_t be16(const void* p) { const unsigned char* b = p; return (uint16_t)(b[0] << 8 | b[1]); }
static void wbe16(void* p, uint16_t v) { unsigned char* b = p; b[0] = (unsigned char)(v >> 8); b[1] = (unsigned char)v; }
static void wbe32(void* p, uint32_t v) { unsigned char* b = p; b[0] = (unsigned char)(v >> 24); b[1] = (unsigned char)(v >> 16); b[2] = (unsigned char)(v >> 8); b[3] = (unsigned char)v; }
static float bef(const void* p) { uint32_t u = be32(p); float f; memcpy(&f, &u, 4); return f; }
static void wbef(void* p, float f) { uint32_t u; memcpy(&u, &f, 4); wbe32(p, u); }
static unsigned char* gp(uint32_t a) { return (unsigned char*)(uintptr_t)a; }
static unsigned char* slot(unsigned rva) { return *(unsigned char**)(g_base + rva); }
static int flow_state(void) { unsigned char* f = slot(P_FLOW); return f ? (int)be32(f + 0x20) : -1; }

// an object class by index, and its vtable entry (native function pointers, 8 bytes each)
static unsigned char* obj_class(int i) { return gp(be32(slot(P_CLASSES) + 4 * i)); }
static void* vt_fn(unsigned char* cls, int off) { return *(void**)(gp(be32(cls)) + off); }
// a level entered (its class's slot 0x40) / the world's current level left again (class 27's slot 0x44)
static void level_enter(unsigned char* level) {
    unsigned char* cls = obj_class(be16(level + 6));
    ((ClassFn2)vt_fn(cls, 0x80))(cls, level + 4);
}
static void world_leave(void) { unsigned char* w = obj_class(27); ((ClassFn1)vt_fn(w, 0x88))(w); }

// the level slot the game plays in (LevelSystem +0x41c: two slots; +0x5c the level, +0x68 flags)
static unsigned char* level_slot(int i) { return gp(be32(slot(P_LEVELS) + 0x41c + 4 * i)); }

// the level of the slot the game plays in: a slot with a level, flags 7 (in use, loaded, active) first
static unsigned char* play_level(void) {
    unsigned char* best = NULL;
    for (int i = 0; i < 2; i++) {
        unsigned char* s = level_slot(i);
        if (!s || !be32(s + 0x5c)) continue;
        if ((be32(s + 0x68) & 7) == 7) return gp(be32(s + 0x5c));
        if (!best) best = gp(be32(s + 0x5c));
    }
    return best;
}

// Enemy packs the spawner loaded: the playing level gets each one as a level it sees (WorldLevel +0x50, six
// "current level" words, as the game's level start notes the areas a level names: level_slot_note_areas),
// so the model is found and the enemy is made in the playing level. The note is taken back when the pack or
// the level goes.
static unsigned char* g_noted_level;
static int g_pack[4];   // area slots holding a pack the spawner loaded
static uint32_t g_noted[4];

static void notes_check(void) {
    unsigned char* lv = play_level();
    unsigned char* levsys = slot(P_LEVELS);
    for (int k = 0; k < 4; k++) {
        unsigned char* a = gp(be32(levsys + 0x428 + 4 * k));
        if (!a || !(be32(a + 0x10) & 1)) g_pack[k] = 0;
    }
    for (int i = 0; i < 4; i++) {
        if (!g_noted[i]) continue;
        int alive = 0;
        for (int k = 0; k < 4; k++) {
            unsigned char* a = gp(be32(levsys + 0x428 + 4 * k));
            if (a && (be32(a + 0x10) & 2) && be32(a + 0xc) == g_noted[i]) alive = 1;
        }
        if (alive && lv == g_noted_level) continue;
        if (g_noted_level && lv == g_noted_level) {   // the pack went: its word out, the later ones moved up
            unsigned char* w = g_noted_level + 0x50;
            for (int k = 0; k < 6; k++) {
                if (be32(w + 4 * k) != g_noted[i]) continue;
                for (; k < 5; k++) wbe32(w + 4 * k, be32(w + 4 * k + 4));
                wbe32(w + 20, 0);
            }
        }
        g_noted[i] = 0;
    }
}

// the pack whose level has the model `hash` (an area slot's level), or 0
static uint32_t pack_with(uint32_t hash) {
    unsigned char* levsys = slot(P_LEVELS);
    for (int k = 0; k < 4; k++) {
        unsigned char* a = gp(be32(levsys + 0x428 + 4 * k));
        if (!a || !(be32(a + 0x10) & 2) || !g_pack[k] || !be32(a + 0xc)) continue;
        level_enter(gp(be32(a + 0xc)));
        void* def = ((FindHashedFn)(g_base + F_FIND_HASHED))(hash);
        world_leave();
        if (def) return be32(a + 0xc);
    }
    return 0;
}

// the pack level put first among the playing level's current levels: an instance comes from the cache of
// the first level on that chain (+0x50 word 0) that keeps the model (engine instance_from_def)
static void note_pack(unsigned char* lv, uint32_t al) {
    notes_check();
    g_noted_level = lv;
    unsigned char* w = lv + 0x50;
    int at = 5;
    for (int j = 0; j < 6; j++) if (be32(w + 4 * j) == al) { at = j; break; }
    for (int j = at; j > 0; j--) wbe32(w + 4 * j, be32(w + 4 * j - 4));
    wbe32(w, al);
    for (int i = 0; i < 4; i++) if (g_noted[i] == al) return;
    for (int i = 0; i < 4; i++) if (!g_noted[i]) { g_noted[i] = al; return; }
}

static unsigned char* player(void) {
    unsigned char* l = slot(P_ENTITIES);
    return l ? gp(be32(l + 0xb8)) : NULL;
}

// the soldier model an AI1 entry names ("go" + its name), or NULL
static const char* ai1_model(int ref, char* out, size_t n) {
    unsigned char* t = gp(be32(slot(P_AI1)));
    if (!t) return NULL;
    unsigned char* inst = ((TemplateInstFn)(g_base + F_TEMPLATE_INST))(t, (uint16_t)ref, 0);
    if (!inst) return NULL;
    uint32_t rec = be32(inst + 0x14);
    if (!rec || !be32(gp(rec) + 8)) return NULL;
    const char* name = (const char*)gp(be32(gp(rec) + 8));
    snprintf(out, n, "%s%s", _strnicmp(name, "go", 2) ? "go" : "", name);
    return out;
}

typedef unsigned char* (*Slot15Fn)(void*);
static unsigned char* group_link(unsigned char* creature) {   // its slot 15
    return ((Slot15Fn)((void* const*)gp(be32(creature)))[15])(creature);
}

static void cmd_list(void) {
    for (int i = 0; i < 2; i++) {
        unsigned char* s = level_slot(i);
        if (s) mlog("spawner: level slot %d %.10s flags %08x level %08x\n", i, (char*)s, be32(s + 0x68), be32(s + 0x5c));
    }
    unsigned char* levsys = slot(P_LEVELS);
    for (int i = 0; i < 4; i++) {
        unsigned char* a = gp(be32(levsys + 0x428 + 4 * i));
        if (a && a[0]) mlog("spawner: area slot %d %.10s flags %08x\n", i, (char*)a, be32(a + 0x10));
    }
    char m[80];
    unsigned char* lv = play_level();
    if (!lv) return;
    level_enter(lv);
    for (int ref = 1; ref < 1000; ref++) {
        if (!ai1_model(ref, m, sizeof m)) continue;
        uint32_t h = ((NameHashFn)(g_base + F_NAME_HASH))(m, 0);
        void* def = ((FindHashedFn)(g_base + F_FIND_HASHED))(h);
        mlog("spawner: AI1 %03d model %s%s\n", ref, m, def ? " (loaded)" : "");
    }
    world_leave();
}

// ---- enemies

// the enemies the menu offers: their AI1 entry, the enemy pack (area level) that has it, a name
static const struct { int ai1; const char* pack; const char* name; } kEnemies[] = {
    {20, "R_SKS", "Undead legionnaire 1"},   {21, "R_SKS", "Undead legionnaire 1 (C)"},
    {22, "R_SKC", "Undead legionnaire 2"},   {23, "R_SKC", "Undead legionnaire 2 (C)"},
    {24, "R_SKB", "Undead legionnaire 2 (S)"},
    {25, "R_SKF", "Undead legionnaire 3"},   {26, "R_SKF", "Undead legionnaire 3 (C)"},
    {27, "R_SK4", "Undead legionnaire 4"},   {28, "R_SK4", "Undead legionnaire 4 (C)"},
    {29, "R_SK5", "Undead legionnaire 5"},   {30, "R_SK5", "Undead legionnaire 5 (C)"},
    {31, "R_SKA", "Undead archer 1"},        {32, "R_SKA", "Undead archer 1 (P)"},
    {33, "R_SK2", "Undead archer 2"},        {34, "R_SK2", "Undead archer 2 (P)"},
    {35, "R_SK3", "Undead archer 3"},        {36, "R_SK3", "Undead archer 3 (P)"},
    {37, "R_SKD", "Undead diver 1"},         {38, "R_SD2", "Undead diver 2"},
    {40, "R_CYW", "Cyclops 1"},              {41, "R_CY2", "Cyclops 2"},          {42, "R_CY3", "Cyclops 3"},
    {50, "R_MIN", "Minotaur 1"},             {51, "R_MI2", "Minotaur 2"},
    {53, "R_MI4", "Minotaur 4"},             {54, "R_MI5", "Minotaur 5"},         {55, "R_MIF", "Minotaur (Hades)"},
    {60, "R_MEW", "Gorgon 1"},               {61, "R_ME2", "Gorgon 2"},
    {70, "R_HAR", "Harpy 1"},                {71, "R_HA2", "Harpy 2"},            {72, "R_HAF", "Harpy (fire)"},
    {80, "R_CEA", "Cerberus"},               {81, "R_CEA", "Cerberus (vomit)"},
    {85, "R_CEP", "Cerberus pup"},           {86, "R_CEP", "Cerberus pup (grows)"},
    {90, "R_CNM", "Centaur"},                {93, "R_CNM", "Centaur (P)"},
    {100, "R_NYA", "Nyad (eye)"},            {101, "R_NYA", "Nyad (feather)"},
    {120, "R_SIR", "Siren"},                 {122, "R_SID", "Siren (desert)"},
    {130, "R_SAT", "Satyr"},                 {132, "R_SAF", "Satyr (fire)"},
};
#define N_ENEMIES ((int)(sizeof kEnemies / sizeof kEnemies[0]))

static char g_note[128];   // the menu's status line
static unsigned char* g_spawned[16];   // test aid: the last instances spawned
static unsigned g_nspawned;   // test aid: foe messages the patched check saw, and ours let through
static HWND g_win;         // the menu window

// the area slot holding `name` (flags bit 0 in use, bit 1 loaded), or -1
static int area_slot_of(const char* name, uint32_t* flags) {
    unsigned char* levsys = slot(P_LEVELS);
    for (int i = 0; i < 4; i++) {
        unsigned char* a = gp(be32(levsys + 0x428 + 4 * i));
        if (a && (be32(a + 0x10) & 1) && !_stricmp((char*)a, name)) { if (flags) *flags = be32(a + 0x10); return i; }
    }
    return -1;
}

// an enemy pack (an area level "R_<code>": the enemy's model, its tweaks and its AI1 entries) loaded into a
// free area slot (LevelSystem +0x428, four; flags bit 0: in use), as a level does with the areas it names.
// The game drops it again when the playing level changes. 0: no free slot.
static int pack_load(const char* name) {
    if (area_slot_of(name, NULL) >= 0) return 1;
    unsigned char* levsys = slot(P_LEVELS);
    for (int i = 0; i < 4; i++) {
        unsigned char* a = gp(be32(levsys + 0x428 + 4 * i));
        if (!a || (be32(a + 0x10) & 1)) continue;
        ((LevelPostFn)(g_base + F_LEVEL_POST))(9, (uint32_t)i, 0, name);   // kLevelCmdLoadArea
        g_pack[i] = 1;
        mlog("spawner: loading %s into area slot %d\n", name, i);
        return 1;
    }
    return 0;
}

// the enemy of AI1 entry `ref` made `dist` ahead of Kratos (`side` across), facing him. 1: made
// An enemy looks for a foe, and fights one, only when its AI has a patrol site (a "Site%d" waypoint path of
// its level, EnemyAi +0x2c; enemy_ai_think and the patrol state check it). Ours are made without one, so each
// gets a site of its own: a one-point path where it was spawned, kept in the game's site cache
// (g_hero_statics +0x280 the count, +0x284 {uses, site} pairs, 32 at most) with uses the game never brings
// to 0, so it is never freed. Four are reused in turn.
static unsigned P_HERO_STATICS = 0x430958;
#define N_SITES 4
static unsigned char* g_sites;   // N_SITES x 0x100 bytes below 4 GB
static unsigned char* site_for(const unsigned char* pos) {
    static unsigned next;
    unsigned char* b = g_sites + 0x100 * (next++ % N_SITES);
    unsigned char *path = b, *hdr = b + 0x40, *pts = b + 0x90, *rec = b + 0xa8, *site = b + 0xb0;
    memset(b, 0, 0x100);
    wbe32(path + 0x20, (uint32_t)(uintptr_t)hdr);    // +0x18 no instance: the points are world positions
    wbe32(path + 0x24, (uint32_t)(uintptr_t)pts);
    wbe32(path + 0x30, (uint32_t)(uintptr_t)rec);
    wbe16(hdr + 0x2e, 1);                            // one point; +8 0: it does not move
    wbe32(hdr + 0x4c, 4);                            // records of one word: the point's width
    for (int k = 0; k < 3; k++) wbef(pts + 4 * k, bef(pos + 4 * k));
    wbef(rec, 16.0f);                                // x16: the AI may roam 256 units around it
    for (int k = 0; k < 3; k++) wbef(site + 4 * k, bef(pos + 4 * k));
    wbef(site + 0xc, 256.0f);
    wbe32(site + 0x10, (uint32_t)(uintptr_t)path);
    wbe32(site + 0x14, 0);                           // the width is the record's first word
    unsigned char* hs = slot(P_HERO_STATICS);
    int n = (int)be32(hs + 0x280), i;
    for (i = 0; i < n && be32(hs + 0x284 + 8 * i + 4) != (uint32_t)(uintptr_t)site; i++) {}
    if (i == n) {
        if (n >= 32) return NULL;
        wbe32(hs + 0x284 + 8 * n + 4, (uint32_t)(uintptr_t)site);
        wbe32(hs + 0x280, n + 1);
    }
    wbe32(hs + 0x284 + 8 * i, 1000000);
    // the cache changed this frame (+0x384, the video frame count, *0x420818): the fight grids are marked
    // again (a cell is free only near a site's point; the graveyard has no sites of its own)
    memcpy(hs + 0x384, slot(P_VFRAME), 4);
    return site;
}

// the spawned instance's Enemy1 behaviour (its first HFSM: instance +0xb8 children, the class 23 list)
static unsigned char* enemy1_of(unsigned char* in) {
    unsigned slot23 = be32(slot(P_CLASS23) + 0x5c);
    uint32_t link = be32(in + 0xb8 + 4 * slot23);
    if (!link || link == 0x14) return NULL;
    uint32_t b = be32(gp(link - 0x18) + 0x30);
    return b ? gp(b) : NULL;
}

static int spawn(int ref, float dist, float side) {
    unsigned char* p = player();
    char m[80];
    if (!p || !ai1_model(ref, m, sizeof m)) return 0;
    uint32_t h = ((NameHashFn)(g_base + F_NAME_HASH))(m, 0);
    unsigned char* lv = play_level();
    if (!lv) return 0;
    uint32_t pack = pack_with(h);
    if (pack) note_pack(lv, pack);
    level_enter(lv);
    void* def = ((FindHashedFn)(g_base + F_FIND_HASHED))(h);
    world_leave();
    if (!def) { mlog("spawner: %s is not loaded\n", m); return 0; }
    // the player's matrix (+0x20, rows; row 0 right, row 2 forward, row 3 the position; his +0x70 world
    // matrix is not kept); the enemy turned round
    unsigned char xf[64];
    const unsigned char* pm = p + 0x20;
    memcpy(xf, pm, 64);
    wbef(xf + 48, bef(pm + 48) + bef(pm + 32) * dist + bef(pm) * side);
    wbef(xf + 56, bef(pm + 56) + bef(pm + 40) * dist + bef(pm + 8) * side);
    for (int k = 0; k < 3; k++) { wbef(xf + k * 4, -bef(pm + k * 4)); wbef(xf + 32 + k * 4, -bef(pm + 32 + k * 4)); }
    // Enemy1 data: AI1 entry, no site, stance 0, no opening move, patrol kind 0, no path point, the tweak's
    // health, mode 1. Each spawn gets its own 16 bytes of the low page (the behaviour may keep the pointer).
    static unsigned next;
    unsigned char* d = g_low + 16 * (next++ % 256);
    memset(d, 0, 16);
    wbe16(d + 0, (uint16_t)ref); wbe16(d + 2, 0xffff); wbe16(d + 6, 0xffff); wbe16(d + 0xa, 0xffff); wbe16(d + 0xc, 0xffff);
    d[0xe] = 1;
    unsigned char beh[8];
    wbe32(beh, (uint32_t)(uintptr_t)(g_base + S_ENEMY1));
    wbe32(beh + 4, (uint32_t)(uintptr_t)d);
    level_enter(lv);
    void* in = ((ScriptSpawnFn)(g_base + F_SCRIPT_SPAWN))(NULL, xf, h, 1, 0, 0, 1, beh);
    if (!in) {   // no free instance kept for the model (a level keeps only those its own enemies need): one more made
        ((PrefillFn)(g_base + F_PREFILL_HASH))(h, 1);
        in = ((ScriptSpawnFn)(g_base + F_SCRIPT_SPAWN))(NULL, xf, h, 1, 0, 0, 1, beh);
    }
    world_leave();
    unsigned char* e = in ? enemy1_of((unsigned char*)in) : NULL;
    unsigned char* site = e && !be32(e + 0x30) ? site_for(xf + 48) : NULL;
    if (site) {   // as enemy_ai_set_site leaves it: the site, its number, the nearest point (0)
        wbe32(e + 0x30, (uint32_t)(uintptr_t)site);
        wbe16(e + 4 + 0x7c, 999);
        wbe16(e + 4 + 0x6c, 0);
    }
    if (in) g_spawned[g_nspawned++ % 16] = in;
    mlog("spawner: AI1 %03d %s spawned: instance %p at %.1f %.1f %.1f\n", ref, m, in, bef(xf + 48), bef(xf + 52), bef(xf + 56));
    return in != NULL;
}

// a spawn asked for (by the menu, on its thread; done on the game's): kEnemies index, or -1
static volatile LONG g_req = -1;
static int g_req_at;          // the tick it was taken on (for the pack load's time out)
static int g_req_active = -1;
static unsigned g_ticks;
static unsigned g_count;      // spawns so far (for the spread)

static void request_step(void) {
    if (g_req_active < 0) {
        g_req_active = InterlockedExchange(&g_req, -1);
        if (g_req_active < 0) return;
        g_req_at = g_ticks;
    }
    int i = g_req_active;
    char m[80];
    if (ai1_model(kEnemies[i].ai1, m, sizeof m)) {   // its AI1 entry is here (the level's own enemies, or the pack)
        float side = (float)((int)(g_count % 5) - 2) * 18.0f;
        if (spawn(kEnemies[i].ai1, 40.0f, side)) {
            g_count++;
            snprintf(g_note, sizeof g_note, "Spawned: %s", kEnemies[i].name);
        } else {
            snprintf(g_note, sizeof g_note, "Could not spawn %s here.", kEnemies[i].name);
        }
        g_req_active = -1;
        return;
    }
    uint32_t fl = 0;
    if (area_slot_of(kEnemies[i].pack, &fl) < 0) {
        if (!pack_load(kEnemies[i].pack)) {
            snprintf(g_note, sizeof g_note, "No room for another enemy type in this level.");
            g_req_active = -1;
            return;
        }
        snprintf(g_note, sizeof g_note, "Loading %s...", kEnemies[i].name);
    } else if ((fl & 2) && g_ticks - g_req_at > 15) {   // loaded, and still no AI1 entry
        snprintf(g_note, sizeof g_note, "%s is not in its pack.", kEnemies[i].name);
        g_req_active = -1;
    } else if (g_ticks - g_req_at > 900) {   // about 15 s
        snprintf(g_note, sizeof g_note, "Loading %s took too long.", kEnemies[i].name);
        g_req_active = -1;
    }
}

static void cmd_list(void);

// a test aid: commands in spawn_cmd.txt next to the DLL, run once: "list" (the level and area slots and the
// AI1 entries found, in modloader.log), "spawn <AI1 entry>" (as picking it in the menu does)
static void run_cmd_file(void) {
    HANDLE f = CreateFileW(g_cmd, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    char buf[512] = {0};
    DWORD n = 0;
    ReadFile(f, buf, sizeof buf - 1, &n, NULL);
    CloseHandle(f);
    DeleteFileW(g_cmd);
    char* ctx = NULL;
    for (char* line = strtok_s(buf, "\r\n", &ctx); line; line = strtok_s(NULL, "\r\n", &ctx)) {
        int ref;
        if (!strcmp(line, "list")) cmd_list();
        else if (!strcmp(line, "ai")) {   // each spawned enemy's HFSM state (its offset in the Enemy1 behaviour)
            unsigned char* pc = G_PLAYER_OBJ ? gp(be32(g_base + G_PLAYER_OBJ)) : NULL;   // the player object: +4 Kratos's creature (+0x164 health)
            unsigned char* kc = pc ? gp(be32(pc + 4)) : NULL;
            if (kc) {
                unsigned char* kl = group_link(kc);
                if (kl) mlog("spawner: Kratos health %.1f, link grid %08x group %08x counts %04x/%04x %04x/%04x lock %02x\n",
                     bef(kc + 0x164), be32(kl + 8), be32(kl + 0xc), be16(kl + 0x12), be16(kl + 0x16), be16(kl + 0x14),
                     be16(kl + 0x18), kl[0x1a]);
            }
            unsigned slot23 = be32(slot(P_CLASS23) + 0x5c);
            for (unsigned k = 0; k < g_nspawned && k < 16; k++) {
                unsigned char* in = g_spawned[k];
                uint32_t link = be32(in + 0xb8 + 4 * slot23);
                for (int j = 0; link && link != 0x14 && j < 4; j++, link = be32(gp(link))) {
                    unsigned char* h = gp(link - 0x18);
                    uint32_t b = be32(h + 0x30), st = be32(h + 0x34);
                    unsigned char* e = b ? gp(b) : NULL;   // Enemy1: +4 its EnemyAi
                    if (e) {
                        unsigned char* ec = gp(be32(e + 4 + 4));
                        unsigned char* el = ec ? group_link(ec) : NULL;
                        unsigned char* h1 = player();
                        float dx = h1 ? bef(in + 0x50) - bef(h1 + 0x50) : 0, dz = h1 ? bef(in + 0x58) - bef(h1 + 0x58) : 0;
                        mlog("spawner: enemy %u: distance %.0f, cell %02x inside %u ms, since act %u ms\n", k,
                             sqrtf(dx * dx + dz * dz), e[4 + 0x84], be16(e + 4 + 0x72), be16(e + 4 + 0x76));
                        mlog("spawner: enemy %u: dtree %08x pick %08x pause %u, link grid %08x group %08x lock %02x\n", k,
                             be32(e + 4 + 0x24), be32(e + 4 + 0x28), be16(e + 4 + 0x74), el ? be32(el + 8) : 0xdead,
                             el ? be32(el + 0xc) : 0, el ? el[0x1a] : 0);
                    }
                    mlog("spawner: enemy %u hfsm %d: state +%x, site %08x flags %08x mode %04x target %08x team %u think %u, "
                         "instance team %08x f8 %d\n", k, j, e ? st - b : 0, e ? be32(e + 0x30) : 0, e ? be32(e + 0x48) : 0,
                         e ? be16(e + 4 + 0x6e) : 0, e ? be32(e + 4 + 0x30) : 0, e ? be32(e + 4 + 0x34) : 0,
                         e ? e[4 + 0x7e] : 0, be32(in + 0xec), (int)be32(in + 0xf8));
                }
            }
        }
        else if (sscanf_s(line, "spawn %d", &ref) == 1)
            for (int i = 0; i < N_ENEMIES; i++) if (kEnemies[i].ai1 == ref) g_req = i;
    }
}

void spawner_tick(void) {
    if (!g_ok) return;
    g_ticks++;
    int st = flow_state();
    if (g_ticks % 20 == 0) notes_check();
    if (st != 11 && st != 12) return;
    if (g_ticks % 20 == 0) run_cmd_file();
    request_step();
    if (g_note[0] && g_win) InvalidateRect(g_win, NULL, FALSE);
}

// ---- the menu (like the level select, levelmenu.c): in the pause menu hold L1 + R1 for one second, or press
// F9. Up / Down: one enemy, Left / Right: ten, A (cross) or Enter: spawn one (in front of Kratos, seen once
// the game goes on), B (circle), Esc or F9: close. While it is open the game gets an idle pad and no keys.

#define ROWS 13
static volatile LONG g_open, g_block;
static HWND g_game;
static int g_cursor;
static DWORD(WINAPI* real_XInputGetState)(DWORD, XINPUT_STATE*);

static int block_on(LONG b) { return b && (LONG)GetTickCount() - b < 0; }
int spawner_hides_input(void) { return (g_open && flow_state() == 12) || block_on(g_block); }   // as levelmenu.c

static void draw(HDC dc, RECT r) {
    int w = r.right, h = r.bottom;
    HBRUSH bg = CreateSolidBrush(RGB(16, 10, 8));
    FillRect(dc, &r, bg);
    DeleteObject(bg);
    HBRUSH edge = CreateSolidBrush(RGB(150, 40, 25));
    RECT top = {0, 0, w, 4}, bottom = {0, h - 4, w, h};
    FillRect(dc, &top, edge);
    FillRect(dc, &bottom, edge);
    DeleteObject(edge);
    SetBkMode(dc, TRANSPARENT);
    int line = h / (ROWS + 5);
    HFONT title = CreateFontW(-line * 9 / 10, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HFONT body = CreateFontW(-line * 6 / 10, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HFONT fsmall = CreateFontW(-line * 45 / 100, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HGDIOBJ old = SelectObject(dc, title);
    SetTextColor(dc, RGB(230, 200, 150));
    RECT t = {0, line / 3, w, line * 3 / 2};
    DrawTextW(dc, L"ENEMY SPAWNER", -1, &t, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, fsmall);
    SetTextColor(dc, RGB(170, 150, 130));
    RECT hint = {0, line * 3 / 2, w, line * 2};
    DrawTextW(dc, L"Up/Down: enemy    Left/Right: 10    A / Enter: spawn    B / Esc: close", -1, &hint, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    int first = g_cursor - ROWS / 2;
    if (first > N_ENEMIES - ROWS) first = N_ENEMIES - ROWS;
    if (first < 0) first = 0;
    SelectObject(dc, body);
    for (int i = 0; i < ROWS && first + i < N_ENEMIES; i++) {
        int k = first + i, y = line * 5 / 2 + i * line;
        RECT row = {w / 12, y, w - w / 12, y + line};
        if (k == g_cursor) {
            HBRUSH hl = CreateSolidBrush(RGB(120, 30, 20));
            FillRect(dc, &row, hl);
            DeleteObject(hl);
        }
        SetTextColor(dc, k == g_cursor ? RGB(255, 235, 200) : RGB(200, 180, 160));
        wchar_t name[64], pack[32];
        swprintf(name, 64, L"   %hs", kEnemies[k].name);
        swprintf(pack, 32, L"%hs   ", kEnemies[k].pack + 2);
        DrawTextW(dc, name, -1, &row, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        DrawTextW(dc, pack, -1, &row, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }
    SelectObject(dc, fsmall);
    wchar_t foot[160];
    if (g_note[0]) swprintf(foot, 160, L"%hs", g_note);
    else swprintf(foot, 160, L"%d of %d", g_cursor + 1, N_ENEMIES);
    SetTextColor(dc, RGB(150, 130, 115));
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

#define B_UP 0x0001
#define B_DOWN 0x0002
#define B_LEFT 0x0004
#define B_RIGHT 0x0008
#define B_L1 0x0100
#define B_R1 0x0200
#define B_A 0x1000
#define B_B 0x2000
#define K_F9 0x10000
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
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &pid);
    if (pid == GetCurrentProcessId()) {
        static const struct { int vk; unsigned bit; } keys[] = {
            {VK_UP, B_UP}, {VK_DOWN, B_DOWN}, {VK_LEFT, B_LEFT}, {VK_RIGHT, B_RIGHT},
            {VK_F9, K_F9}, {VK_ESCAPE, K_ESC}, {VK_RETURN, K_ENTER}};
        for (int i = 0; i < (int)(sizeof keys / sizeof keys[0]); i++)
            if (GetAsyncKeyState(keys[i].vk) & 0x8000) b |= keys[i].bit;
    }
    return b;
}

int levelmenu_is_open(void);
int items_hides_input(void);

static DWORD WINAPI menu_thread(void* arg) {
    (void)arg;
    WNDCLASSW wc = {0};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"GoW1EnemySpawner";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassW(&wc);
    g_win = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT,
                            wc.lpszClassName, L"Enemy spawner", WS_POPUP, 0, 0, 400, 600, NULL, NULL, wc.hInstance, NULL);
    SetLayeredWindowAttributes(g_win, 0, 248, LWA_ALPHA);
    unsigned prev = 0, combo = 0, repeat = 0;
    for (;;) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(16);
        unsigned b = read_input(), pressed = b & ~prev;
        prev = b;
        int st = flow_state();
        // the block ends once the menu's own buttons are let go (sticks, the d-pad and other keys do not hold it),
        // and after one second at most
        if (g_block && (!(b & (B_A | B_B | B_L1 | B_R1 | K_F9 | K_ESC | K_ENTER)) || !block_on(g_block))) g_block = 0;
        if (!g_open) {
            combo = st == 12 && (b & (B_L1 | B_R1)) == (B_L1 | B_R1) ? combo + 1 : 0;
            if (st == 12 && !levelmenu_is_open() && !items_hides_input() && (combo == 60 || (pressed & K_F9))) {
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
        unsigned nav = b & (B_UP | B_DOWN | B_LEFT | B_RIGHT);
        unsigned step = pressed & nav;
        if (nav && !step && ++repeat > 20 && repeat % 4 == 0) step = nav;
        if (!nav) repeat = 0;
        int old = g_cursor;
        if (step & B_UP) g_cursor--;
        if (step & B_DOWN) g_cursor++;
        if (step & B_LEFT) g_cursor -= 10;
        if (step & B_RIGHT) g_cursor += 10;
        if (g_cursor < 0) g_cursor = 0;
        if (g_cursor >= N_ENEMIES) g_cursor = N_ENEMIES - 1;
        if (old != g_cursor) {
            g_note[0] = 0;
            InvalidateRect(g_win, NULL, FALSE);
        }
        if (pressed & (B_B | K_ESC | K_F9)) {
            g_open = 0;
            g_block = (LONG)(GetTickCount() + 1000) | 1;
            show(0);
        } else if (pressed & (B_A | K_ENTER)) {
            g_req = g_cursor;
            snprintf(g_note, sizeof g_note, "Spawning %s...", kEnemies[g_cursor].name);
            InvalidateRect(g_win, NULL, FALSE);
        }
    }
}

void spawner_start(const wchar_t* dir) {
    g_base = (unsigned char*)GetModuleHandleW(NULL);
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(g_base + ((IMAGE_DOS_HEADER*)g_base)->e_lfanew);
    if (port_version()) {   // matched by code shape, see NOTES.md
        F_NAME_HASH = port_at(0x0e0510); F_FIND_HASHED = port_at(0x0ae030); F_TEMPLATE_INST = port_at(0x2c0fb0); F_PREFILL_HASH = port_at(0x0ce4f0);
        F_LEVEL_POST = port_at(0x19b070); F_SCRIPT_SPAWN = port_at(0x1c4ac0);
        P_AI1 = port_at(0x5bed30); P_LEVELS = port_at(0x5be740); P_ENTITIES = port_at(0x5c3918); P_CLASSES = port_at(0x5ae360); P_FLOW = port_at(0x5c6d18);
        S_ENEMY1 = port_at(0x5c411e); P_HERO_STATICS = port_at(0x5beb48); P_VFRAME = port_at(0x5ae818); P_CLASS23 = port_at(0x5ae8c0); G_PLAYER_OBJ = 0;
    } else if (nt->FileHeader.TimeDateStamp != EXE_STAMP) { mlog("spawner: not a gow1.exe it was made for, off\n"); return; }
    for (uintptr_t a = 0x7ff00000; a > 0x01000000 && !g_low; a -= 0x10000)
        g_low = VirtualAlloc((void*)a, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!g_low) { mlog("spawner: no memory below 4 GB, off\n"); return; }
    for (uintptr_t a = 0x7fe00000; a > 0x01000000 && !g_sites; a -= 0x10000)
        g_sites = VirtualAlloc((void*)a, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!g_sites) { mlog("spawner: no memory below 4 GB, off\n"); return; }
    _snwprintf_s(g_cmd, 1024, _TRUNCATE, L"%s\\spawn_cmd.txt", dir);
    HMODULE x = LoadLibraryW(L"xinput1_4.dll");
    if (x) real_XInputGetState = (DWORD(WINAPI*)(DWORD, XINPUT_STATE*))GetProcAddress(x, "XInputGetState");
    g_ok = 1;
    CloseHandle(CreateThread(NULL, 0, menu_thread, NULL, 0, NULL));
    mlog("spawner on (%d enemies): pause, then hold L1 + R1 or press F9\n", N_ENEMIES);
}
