// The menus for God of War II (gow2.exe), part of gowc_modhook.dll: level select, enemy spawner and give item, as
// levelmenu.c, spawner.c and items.c do them for the first game. Lines in active_mods.txt: level_menu, spawner, items.
//
// In the pause menu: L3 + R3 held for a second or F8: levels. L1 + R1 or F9: enemies. L2 + R2 or F7: items.
// Up / Down: one, Left / Right: ten (items: the level), A or Enter: do it, B, Esc or the same key: close.
//
// The menu is a window of its own over the game's, on its own thread. All that touches the game runs on the game's
// thread (gow2_tick, from its pad read: where the port's own test commands run too, src/gow2/harness/harness_gow2.cpp,
// whose level_load and hero_upgrade these follow). Addresses: gow2_addr.h.
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <xinput.h>
#include "port.h"
#include "gow2_addr.h"

void mlog(const char* fmt, ...);

static unsigned char* g_base;
static unsigned char* g_low;      // memory below 4 GB, for what the game keeps 32-bit pointers to
static int g_ok, g_has[3];
static wchar_t g_cmd[1024];
static volatile LONG g_test_keys;      // read_input adds these bits once
static char g_note[128];
static DWORD(WINAPI* real_pad)(DWORD, XINPUT_STATE*);

static uint32_t be32(const void* p) { return _byteswap_ulong(*(const uint32_t*)p); }
static uint16_t be16(const void* p) { return _byteswap_ushort(*(const uint16_t*)p); }
static void wbe32(void* p, uint32_t v) { *(uint32_t*)p = _byteswap_ulong(v); }
static void wbe16(void* p, int v) { *(uint16_t*)p = _byteswap_ushort((uint16_t)v); }
static float bef(const void* p) { uint32_t u = be32(p); float f; memcpy(&f, &u, 4); return f; }
static void wbef(void* p, float f) { uint32_t u; memcpy(&u, &f, 4); wbe32(p, u); }
static unsigned char* gp(uint32_t a) { return (unsigned char*)(uintptr_t)a; }
static uint32_t low(const void* p) { return (uint32_t)(uintptr_t)p; }
#define CALL(ret, rva, ...) ((ret(*)(__VA_ARGS__))(g_base + (rva)))
#define FLOW(off) (g_base + G_FLOW + (off))
enum { PLAYING = 11, PAUSED = 12, POWER_UP = 13 };     // Select opens the pause menu, Start the power up screen
static int flow_state(void) { return (int)be32(FLOW(0x1b8)); }
static unsigned char* game(void) { return gp(be32(g_base + G_GAME)); }

// ---- levels
static const struct { const char *from, *area; } kAreas[] = {
    {"rhod", "Rhodes"}, {"pega", "Pegasus flight"}, {"isle", "Island of Creation"}, {"bog", "Bog of the Forgotten"}, {"atlas", "Atlas"},
    {"spir", "The Great Chasm"}, {"pal", "Palace of the Fates"}, {"zeus", "Zeus"}, {"free", "Arena"}, {"cmbt", "Challenge"}};
static const char* const kLevels[] = {
    "rhod10", "rhod15", "rhod16", "rhod20", "rhod23", "rhod24", "rhod25", "rhod27", "rhod30", "rhod40", "rhod45", "rhod50", "rhod55",
    "pega10", "pega30", "pega35", "pega40", "pega42", "pega45", "pega47", "pega50", "pega52", "pega60", "pega70", "pega79",
    "isle06", "isle08", "isle10", "isle12", "isle13", "isle14", "isle15", "isle16", "isle20", "isle30", "isle40", "isle42", "isle44", "isle45", "isle46", "isle47",
    "bog05", "bog10", "bog20", "bog30", "bog35", "bog40", "bog45", "bog70", "bog75", "bog80", "bog85", "bog87", "bog90", "bog210", "bog215", "bog220", "bog225", "bog245", "bog250",
    "atlas210", "atlas220", "atlas230", "atlas235", "atlas240", "atlas247", "atlas250",
    "spir10", "spir15", "spir20", "spir22", "spir30", "spir35", "spir37", "spir38", "spir40", "spir50",
    "pal05", "pal10", "pal15", "pal17", "pal20", "pal25", "pal30", "pal35", "pal40", "pal43", "pal45", "pal50", "pal55", "pal60", "pal70", "pal80", "pal85", "pal90", "pal95", "pal97",
    "zeus10", "free11", "free12", "free13",
    "cmbt11", "cmbt12", "cmbt13", "cmbt21", "cmbt22", "cmbt23", "cmbt31", "cmbt32", "cmbt33", "cmbt41", "cmbt42", "cmbt43",
    "cmbt51", "cmbt52", "cmbt53", "cmbt61", "cmbt62", "cmbt63", "cmbt71", "cmbt72", "cmbt73"};
#define N_LEVELS ((int)(sizeof kLevels / sizeof kLevels[0]))
static const char* area_of(const char* level) {
    for (int i = 0; i < (int)(sizeof kAreas / sizeof kAreas[0]); i++)
        if (!strncmp(level, kAreas[i].from, strlen(kAreas[i].from))) return kAreas[i].area;
    return "";
}

// the pause menu answered with "back to the game" (game_flow_paused_frame2: +0x390 the choice, +0x398 it is made)
static int stopped(void) { int s = flow_state(); return s == PAUSED || s == POWER_UP; }
static void unpause(void) {
    if (flow_state() == POWER_UP) { wbe32(game() + 0x39c, 1); return; }
    wbe32(game() + 0x390, 0); wbe32(game() + 0x398, 1);
}

static int load_level(const char* name) {   // 1: started, 0: not yet, -1: no
    unsigned char *ls = g_base + G_LEVELS, *start = g_base + G_START + 0x50;
    if (be32(g_base + G_MOVIE + 0x61c) || (int)be32(g_base + G_RELOAD) >= 0 || be32(ls + 0x550) || be32(ls + 0x44) > 28) return 0;   // busy
    if (!be32(ls + 0x454) || !be32(ls + 0x458) || !be32(ls + 0x44c) || !be32(g_base + G_PLAYER)) return -1;
    CALL(void, F_WARP_CLEAR, void)();
    g_base[G_THAW] = 1;                        // a level with no start point for this way in still puts Kratos somewhere
    memset(start, 0, 16);
    strncpy_s((char*)start, 16, name, 15);
    CALL(void, F_HUD_DROP, void)();
    CALL(void, F_LEVEL_RESTART, void)();
    CALL(void, F_SCRIPT_RESET, uint32_t)(0);
    wbe32(FLOW(0x25c), 1);                     // Kratos goes to the start point
    wbe32(FLOW(0x1ec), 0);
    wbe32(FLOW(0x224), 0);
    wbe32(FLOW(0x22c), 0);
    wbe32(FLOW(0x1f8), 0);
    for (int i = 0; i < 3; i++) wbe32(FLOW(0x1dc + 4 * i), 0);
    wbef(FLOW(0x1e8), 1);
    CALL(void, F_FADE_COLOUR, float, float, float, float)(0, 0, 0, 1);
    CALL(void, F_LEVELS_START, const char*, const char*, int)((char*)start, NULL, 0);
    CALL(void, F_LEVEL_START, uint32_t, uint32_t)(1, 1);
    mlog("level select: loading %s\n", name);
    return 1;
}

// ---- items. ITEM: the game's item number `arg`; levels 1..levels are the byte `at` of the hero's state (0: none)
enum { BLADES, ITEM, HEALTH, MAGIC, RAGE, ORBS, STAT };
static const struct { int kind, arg, levels, at; const char* name; } kItems[] = {
    {BLADES, 0, 6, 0x89, "Blades of Athena"},
    {ITEM, 15, 3, 0x90, "Barbarian Hammer"},
    {ITEM, 14, 3, 0x8f, "Spear of Destiny"},
    {ITEM, 17, 3, 0x92, "Blade of Olympus"},
    {ITEM, 3, 3, 0x8e, "Typhon's Bane"},
    {ITEM, 2, 3, 0x8c, "Cronos' Rage"},
    {ITEM, 16, 3, 0x91, "Head of Euryale"},
    {ITEM, 6, 3, 0x8b, "Atlas Quake"},
    {ITEM, 1, 0, 0, "Poseidon's Rage"},
    {ITEM, 11, 0, 0, "Amulet of the Fates"},
    {ITEM, 5, 0, 0, "Golden Fleece"},
    {ITEM, 7, 0, 0, "Icarus Wings"},
    {ITEM, 10, 0, 0, "Rage of the Titans"},
    {RAGE, 0, 0, 0, "Rage: full"},
    {HEALTH, 0, 0, 0, "Health: full"},
    {MAGIC, 0, 0, 0, "Magic: full"},
    {STAT, 8, 0, 0, "Longer health bar (all Gorgon Eyes)"},
    {STAT, 9, 0, 0, "Longer magic bar (all Phoenix Feathers)"},
    {ORBS, 10000, 0, 0, "Red orbs: 10000 more"},
};
#define N_ITEMS ((int)(sizeof kItems / sizeof kItems[0]))
static int g_level[N_ITEMS];

static void give(int i, int level) {
    unsigned char *p = gp(be32(g_base + G_PLAYER)), *h = g_base + G_HERO, *k = p ? gp(be32(p + 4)) : NULL;
    const char* name = kItems[i].name;
    int arg = kItems[i].arg;
    if (!game() || !k) { snprintf(g_note, sizeof g_note, "Kratos is not here."); return; }
    snprintf(g_note, sizeof g_note, "Given: %s", name);
    switch (kItems[i].kind) {
    case ITEM:
        CALL(void, F_ITEM_GIVE, void*, uint32_t, uint32_t, uint32_t)(p, arg, 1, 0);   // nothing when already owned
        if (!kItems[i].levels) break;
        // fall through
    case BLADES: {
        static const unsigned char count_of[] = {0, 0, 1, 2, 3, 4, 5, 6, 7, 8};   // 0x89.. -> the orbs paid towards the next level
        h[kItems[i].at] = (unsigned char)level;
        wbe16(h + 0x74 + 2 * count_of[kItems[i].at - 0x89], 0);
        CALL(void, F_HUD_COUNTS, void*)(p);      // the game loads the level's files itself once it goes on
        snprintf(g_note, sizeof g_note, "Given: %s, level %d", name, level + 1);
        break;
    }
    case HEALTH: CALL(void, F_ITEM_PICKUP, void*, uint32_t, uint32_t)(p, 12, 0); break;
    case MAGIC: CALL(void, F_ITEM_PICKUP, void*, uint32_t, uint32_t)(p, 13, 0); break;
    case RAGE: CALL(void, F_ORBS_GAIN, void*, float, float, float, float)(p, 0, 0, 100, 0); break;
    case ORBS: CALL(void, F_ORBS_GAIN, void*, float, float, float, float)(p, 0, 0, 0, (float)arg); break;
    case STAT: {
        int left = (int)CALL(uint32_t, F_ITEM_MAX, void*, uint32_t)(p, arg) - h[0x96 + arg - 8];
        if (left > 0) CALL(void, F_ITEM_GIVE, void*, uint32_t, uint32_t, uint32_t)(p, arg, left, 0);
        else snprintf(g_note, sizeof g_note, "Already at its longest.");
        break;
    }
    }
    wbe32(h + 0xa0, be32(h + 0xa0) | 0x20);      // the HUD is drawn again
    mlog("items: %s | health %.0f/%.0f magic %.0f rage %.0f orbs %u owned %08x blades %u levels %u %u %u %u %u %u %u %u weapon %u\n",
         g_note, bef(k + 0x170), bef(k + 0x174), bef(h + 0x60), bef(h + 0x68), be32(h + 0x70), be32(h + 0x54),
         h[0x89], h[0x8b], h[0x8c], h[0x8d], h[0x8e], h[0x8f], h[0x90], h[0x91], h[0x92], h[0x94]);
}

// ---- enemies: the pack R_<code> holds the model go<code> and the enemy's record CRT_<code>
static const struct { const char *code, *name; } kEnemies[] = {
    {"Rhsold00", "Rhodes soldier"}, {"Rharch00", "Rhodes archer"}, {"Spsold10", "Spartan soldier"},
    {"Skelly00", "Undead soldier"}, {"Skelly10", "Undead soldier 2"}, {"Captan00", "Undead captain"}, {"Captan10", "Undead captain 2"},
    {"Archer00", "Undead archer"}, {"Archer10", "Undead archer 2"}, {"Bones00", "Bones"}, {"Barbarian", "Barbarian king"},
    {"Orders00", "Fates' soldier"}, {"Orders01", "Fates' soldier 2"}, {"Orders02", "Fates' soldier 3"}, {"Orders03", "Fates' soldier 4"},
    {"Orders05", "Fates' soldier 5"}, {"Orders10", "Fates' soldier 6"}, {"Orderl00", "Fates' juggernaut"}, {"Orderl10", "Fates' juggernaut 2"},
    {"Orderp00", "Fates' guard"}, {"Priest10", "Fates' priest"},
    {"Mintar00", "Minotaur"}, {"Mintar30", "Minotaur 2"}, {"Mintar40", "Minotaur 3"}, {"Mintar41", "Minotaur 4"},
    {"Cyclop00", "Cyclops"}, {"Cyclop01", "Cyclops 2"}, {"Cyclop30", "Cyclops tyrant"},
    {"Rock00", "Rock beast"}, {"Rock01", "Rock beast 2"}, {"Rock10", "Rock beast 3"},
    {"Medusa00", "Gorgon"}, {"Medusa10", "Gorgon 2"}, {"Medusa20", "Gorgon 3"}, {"Fatmed", "Euryale"},
    {"Cerbus00", "Cerberus"}, {"Cerbus10", "Cerberus 2"}, {"Cerbus20", "Cerberus 3"}, {"Cerpup00", "Cerberus pup"},
    {"Rabdog00", "Rabid hound"}, {"Boar00", "Wild boar"}, {"Satyr00", "Satyr"}, {"Satyr10", "Satyr 2"},
    {"Siren00", "Siren"}, {"Siren10", "Siren 2"}, {"Wraith00", "Wraith"}, {"Wraith10", "Wraith 2"},
    {"Harpy00", "Harpy"}, {"Harpy10", "Harpy 2"}, {"Harpy20", "Harpy 3"}, {"Harpy30", "Harpy 4"},
    {"Bug10", "Beetle (acid)"}, {"Bug20", "Beetle (fire)"}, {"Trold00", "Troll"},
    {"Theseus", "Theseus"}, {"Perseus", "Perseus"}, {"Spartan", "The last Spartan"},
};
#define N_ENEMIES ((int)(sizeof kEnemies / sizeof kEnemies[0]))

static unsigned char* level_slot(int i) { return gp(be32(g_base + G_LEVELS + 0x454 + 4 * i)); }
static unsigned char* area_slot(int i) { return gp(be32(g_base + G_LEVELS + 4 * i)); }
static int area_index(int slot, int i) { return slot ? 15 - i : i; }   // level slot 0's areas count up from 0, slot 1's down from 15
static int play_slot(void) {                                           // the level slot the game plays in (flags 2, 4 loaded, 8 started)
    for (int i = 0; i < 2; i++) {
        unsigned char* s = level_slot(i);
        if (s && (be32(s + 0x24) & 14) == 14 && be32(s + 0x14) && _strnicmp((char*)s, "R_", 2)) return i;   // (R_ShellA, the main menu's, stays beside it)
    }
    return -1;
}
static unsigned char* obj_class(int i) { return gp(be32(*(unsigned char**)(g_base + P_CLASSES) + 4 * i)); }
static void* vt_fn(unsigned char* cls, int off) { return *(void**)(gp(be32(cls)) + off); }
static void level_enter(unsigned char* lv) { unsigned char* c = obj_class(be16(lv + 6)); ((void (*)(void*, void*))vt_fn(c, 0x80))(c, lv + 4); }
static void world_leave(void) { unsigned char* w = obj_class(22); ((void (*)(void*))vt_fn(w, 0x88))(w); }

// An enemy looks for a foe, and fights one, only when its AI has a patrol site (a "Site<n>" path of its level). Ours get
// one of their own: one point where they stand, 256 wide, kept in the game's list of sites with uses it never brings to
// 0 (as spawner.c site_for; here the list is G_SITES)
static unsigned char* site_for(const unsigned char* pos) {
    static unsigned next;
    unsigned char *b = g_low + 0x1000 + 0x100 * (next++ % 4), *path = b, *hdr = b + 0x40, *pts = b + 0x90, *rec = b + 0xa8, *site = b + 0xb0;
    unsigned char* list = g_base + G_SITES;
    memset(b, 0, 0x100);
    wbe32(path + 0x20, low(hdr));
    wbe32(path + 0x24, low(pts));
    wbe32(path + 0x30, low(rec));
    wbe16(hdr + 0x2e, 1);
    wbe32(hdr + 0x4c, 4);
    memcpy(pts, pos, 12);
    wbef(rec, 16);
    memcpy(site, pos, 12);
    wbef(site + 0xc, 256);
    wbe32(site + 0x10, low(path));
    int n = (int)be32(list), i = 0;
    while (i < n && be32(list + 8 + 8 * i) != low(site)) i++;
    if (i == n) {
        if (n >= 32) return NULL;
        wbe32(list + 8 + 8 * n, low(site));
        wbe32(list, n + 1);
    }
    wbe32(list + 4 + 8 * i, 1000000);
    memcpy(list + 0x104, *(unsigned char**)(g_base + P_VFRAME), 4);      // changed this frame
    return site;
}

// The parts of a creature (its aura, hit volumes, AI ...) come from pools of a fixed size in the level's own heap, made for the
// level's own enemies: the port crashes where one is missing or used up. So every kind of pool the game knows is there, and may grow
// (dyna_pool.cpp: the tree of their descriptors by name; a node: key, value, then the places of its parent, left and right node).
// Returns the bytes the heap has left
static unsigned pools_ready(unsigned char* lv) {
    uint32_t heap = be32(lv + 0x9c), stack[64];
    unsigned char* nodes = CALL(unsigned char*, F_RB_NODES, void)();
    uint32_t base = be32(nodes + 4), nil = be32(nodes + 8);
    int n = 0;
    stack[n++] = be32(g_base + G_DYNA + 0x104);
    while (n) {
        uint32_t at = stack[--n];
        if (!at || at == nil) continue;
        unsigned char *d = gp(at), *of = CALL(unsigned char*, F_RB_FIND, void*, uint32_t)(gp((be32(d + 4) & 0x7fffffff) + 0xc), heap);
        unsigned char* pool = of && low(of) != nil ? gp(be32(of + 4) & 0x7fffffff) : NULL;
        if (!pool) CALL(void, F_POOL_CREATE, uint32_t, uint32_t, uint32_t, uint16_t)(be32(d), heap, 0, 1);
        else if (!be16(pool + 0x16)) wbe16(pool + 0x16, 1);
        if (n < 62) { stack[n++] = base + 16 * be16(d + 10); stack[n++] = base + 16 * be16(d + 12); }
    }
    return CALL(uint32_t, F_HEAP_FREE, uint32_t, void*)(heap, NULL);
}

static unsigned char* g_last[8];      // test aid: the last ones made
static unsigned g_made;
static unsigned char* hfsm_of(unsigned char* in) {                       // its first behaviour's machine (class 20's children)
    uint32_t link = be32(in + 0xb8 + 4 * be32(*(unsigned char**)(g_base + P_CHILD_SLOTS) + 4 * 20));
    return link && link != 0x14 ? gp(link - 0x18) : NULL;
}

static int spawn(int i, int slot, float dist, float side) {
    unsigned char *k = gp(be32(g_base + G_INSTANCE)), *lv = gp(be32(level_slot(slot) + 0x14)), xf[64], *names = g_low, *d;
    const char* code = strcmp(kEnemies[i].code, "Barbarian") ? kEnemies[i].code : "Barbking";
    char model[32], record[32];
    static unsigned next;
    if (!k) return 0;
    snprintf(model, 32, "go%s", code);
    snprintf(record, 32, "CRT_%s", code);
    // Kratos' matrix (+0x20, rows: 0 right, 2 forward, 3 the place); the enemy turned round, in front of him
    memcpy(xf, k + 0x20, 64);
    for (int c = 0; c < 3; c += 2)
        wbef(xf + 48 + 4 * c, bef(k + 0x50 + 4 * c) + bef(k + 0x40 + 4 * c) * dist + bef(k + 0x20 + 4 * c) * side);
    for (int c = 0; c < 3; c++) {
        wbef(xf + 4 * c, -bef(k + 0x20 + 4 * c));
        wbef(xf + 32 + 4 * c, -bef(k + 0x40 + 4 * c));
    }
    d = g_low + 0x100 + 0x20 * (next++ % 64);                            // what the "Enemy1" behaviour is given (enemy1_2.cpp)
    memset(d, 0, 0x20);
    wbe32(d, CALL(uint32_t, F_NAME_HASH0, const char*)(record));
    wbe16(d + 4, -1);                                                    // no site of the level's
    wbe16(d + 0xe, -1);
    wbe16(d + 0x14, -1);
    d[0x17] = 0xff;
    d[0x18] = 1;
    strcpy_s((char*)names, 16, "Enemy1");
    wbe32(names + 16, low(names));
    wbe32(names + 20, low(d));
    uint32_t hash = CALL(uint32_t, F_NAME_HASH, const char*, uint32_t)(model, 0);
    level_enter(lv);
    void* in = NULL;
    for (int j = 0; j < be16(level_slot(slot) + 0x1c); j++) {            // (bone data is kept in the level its model came with)
        unsigned char* al = gp(be32(area_slot(area_index(slot, j)) + 0x14));
        if (al) pools_ready(al);
    }
    unsigned left = pools_ready(lv);
    if (left < 0x10000) { world_leave(); mlog("spawner: only %u bytes left in the level's heap\n", left); return 0; }
    int there = CALL(void*, F_FIND_HASHED, uint32_t)(hash) != NULL;
    int known = CALL(void*, F_FIND_NAMED, const char*, void*)(record, NULL) != NULL;
    for (int t = 0; there && known && t < 2 && !in; t++) {
        if (t) CALL(void, F_PREFILL, const char*, int)(model, 1);        // none of the model kept ready: one more
        in = CALL(void*, F_SPAWN, void*, const void*, uint32_t, uint32_t, int, int, const void*, uint32_t, int)(NULL, xf, hash, 0, 0, 1, names + 16, 0, 0);
    }
    world_leave();
    unsigned char *m = in ? hfsm_of(in) : NULL, *e = m ? gp(be32(m + 0x30)) : NULL;
    unsigned char* site = e && !be32(e + 0x30) ? site_for(xf + 48) : NULL;
    if (site) {                                                          // its AI (+4): +0x2c the site, its number, the nearest point
        wbe32(e + 0x30, low(site));
        wbe16(e + 4 + 0x30, 999);
        wbe16(e + 4 + 0x32, 0);
    }
    if (in) g_last[g_made++ % 8] = in;
    mlog("spawner: %s: model %d record %d instance %p behaviour %p at %.0f %.0f %.0f, heap %u\n", model, there, known, in, e, bef(xf + 48), bef(xf + 52), bef(xf + 56), left);
    return in != NULL;
}

// the pack of an enemy: 2 loaded and seen by the playing level, 1 on its way, 0 no room. It is loaded as one more of the
// level's own areas (level_queue2.cpp): the game then shows it to the level and drops it with it
static int pack_ready(int slot, const char* code) {
    unsigned char *s = level_slot(slot), *ls = g_base + G_LEVELS;
    int n = be16(s + 0x1c), other = be16(level_slot(1 - slot) + 0x1c);
    char pack[20];
    snprintf(pack, sizeof pack, "R_%s", code);
    for (int i = 0; i < n; i++) {
        unsigned char* a = area_slot(area_index(slot, i));
        if (_stricmp((char*)a, pack)) continue;
        if (!(be32(a + 0x18) & 4) || !be32(a + 0x14) || be32(ls + 0x550)) return 1;
        // the pack was loaded inside the level and looks for names there too; the level will look in the pack, and the two would
        // ask each other for ever (level_find). The level's own packs, loaded before it, have no such link: ours is ended
        unsigned char *lv = gp(be32(s + 0x14)), *al = gp(be32(a + 0x14));
        for (int j = 0, to = 0; j < 16; j++) {
            uint32_t sub = be32(al + 0x50 + 4 * j);
            wbe32(al + 0x50 + 4 * j, 0);
            if (sub && sub != low(lv)) wbe32(al + 0x50 + 4 * to++, sub);
        }
        CALL(void, F_NOTE_AREAS, int)(slot);
        return 2;
    }
    if (n + other >= 15 || n >= 12) return 0;
    if (be32(ls + 0x550) || be32(ls + 0x44)) return 1;                   // the queue works on something else
    unsigned char* a = area_slot(area_index(slot, n));
    if (be32(a + 0x18) & 2) return 0;
    wbe16(s + 0x1c, n + 1);
    strcpy_s((char*)a, 0x14, pack);
    CALL(void, F_LEVEL_POST, uint32_t, int, int, const char*)(10, area_index(slot, n), 0, pack);      // kLvl2LoadArea
    mlog("spawner: loading %s as area %d\n", pack, area_index(slot, n));
    return 1;
}

// ---- requests: made by the menu on its thread, done here on the game's
static volatile LONG g_want_level = -1, g_want_item = -1, g_want_enemy = -1;      // an index; items + 256 * level
static unsigned g_ticks;

static void enemy_step(void) {
    static int now = -1;
    static unsigned since, count;
    if (now < 0) { now = InterlockedExchange(&g_want_enemy, -1); since = g_ticks; }
    if (now < 0) return;
    const char* name = kEnemies[now].name;
    int slot = play_slot(), ready = slot < 0 ? 0 : pack_ready(slot, kEnemies[now].code);
    if (ready == 1 && g_ticks - since < 1200) { snprintf(g_note, sizeof g_note, "Loading %s...", name); return; }
    if (ready == 1) snprintf(g_note, sizeof g_note, "Loading %s took too long.", name);
    else if (!ready) snprintf(g_note, sizeof g_note, "No room for another enemy type in this level.");
    else if (spawn(now, slot, 45, (float)((int)(count++ % 5) - 2) * 18)) snprintf(g_note, sizeof g_note, "Spawned: %s", name);
    else snprintf(g_note, sizeof g_note, "Could not spawn %s here.", name);
    now = -1;
}

static void level_step(void) {
    static int now = -1;
    static unsigned since;
    LONG w = InterlockedExchange(&g_want_level, -1);
    if (w >= 0) { now = w; since = g_ticks; if (stopped()) unpause(); }
    if (now < 0) return;
    int r = flow_state() == PLAYING ? load_level(kLevels[now]) : 0;
    if (!r && g_ticks - since <= 600) return;
    if (r <= 0) mlog("level select: could not load %s (game state %d, movie %x, start %x, queue %x %x)\n", kLevels[now], flow_state(), be32(g_base + G_MOVIE + 0x61c), be32(g_base + G_RELOAD), be32(g_base + G_LEVELS + 0x550), be32(g_base + G_LEVELS + 0x44));
    now = -1;
}

// test aid: lines "level <name>", "item <n> <level>", "spawn <code>", "list", "key <hex bits of read_input>" in gow2_cmd.txt next to the DLL
static void list_things(void) {
    unsigned char *k = gp(be32(g_base + G_INSTANCE)), *p = gp(be32(g_base + G_PLAYER));
    for (int i = 0; i < 2; i++) mlog("list: level slot %d %.16s flags %x areas %u\n", i, (char*)level_slot(i), be32(level_slot(i) + 0x24), be16(level_slot(i) + 0x1c));
    for (int i = 0; i < 16; i++) if (be32(area_slot(i) + 0x18)) mlog("list: area %d %.16s flags %x\n", i, (char*)area_slot(i), be32(area_slot(i) + 0x18));
    if (k && p) mlog("list: state %d, Kratos at %.0f %.0f %.0f, health %.0f\n", flow_state(), bef(k + 0x50), bef(k + 0x54), bef(k + 0x58), bef(gp(be32(p + 4)) + 0x170));
    for (int i = 0; i < 8 && g_last[i]; i++) {
        unsigned char *m = hfsm_of(g_last[i]), *e = m ? gp(be32(m + 0x30)) : NULL;
        if (e) mlog("list: enemy %d at %.0f %.0f %.0f, state +%x, site %08x\n", i, bef(g_last[i] + 0x50), bef(g_last[i] + 0x54), bef(g_last[i] + 0x58), be32(m + 0x34) - low(e), be32(e + 0x30));
    }
}
static void run_cmd_file(void) {
    FILE* f = _wfopen(g_cmd, L"r");
    char line[64], a[32];
    int i, lv;
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        if (sscanf_s(line, "item %d %d", &i, &lv) == 2) { if (i >= 0 && i < N_ITEMS && lv >= 0 && lv <= max(kItems[i].levels - 1, 0)) give(i, lv); }
        else if (sscanf_s(line, "level %31s", a, 32) == 1) { for (i = 0; i < N_LEVELS; i++) if (!_stricmp(a, kLevels[i])) g_want_level = i; }
        else if (sscanf_s(line, "spawn %31s", a, 32) == 1) { for (i = 0; i < N_ENEMIES; i++) if (!_stricmp(a, kEnemies[i].code)) g_want_enemy = i; }
        else if (!strncmp(line, "list", 4)) list_things();
        else if (sscanf_s(line, "key %x", (unsigned*)&i) == 1) InterlockedExchange(&g_test_keys, i);
    }
    fclose(f);
    _wremove(g_cmd);
}

void gow2_tick(void) {
    static DWORD thread;
    if (!g_ok) return;
    if (!thread) thread = GetCurrentThreadId();
    if (thread != GetCurrentThreadId()) return;
    g_ticks++;
    // a bug of the port's (fixed in its later source, "issue #98"): the first Hermes beam takes its node from a pool pointer that is
    // never set, and levels like spir20 crash as they start. It is the 12-byte pool of the heaps' table
    if (!be32(g_base + G_BEAM_POOL)) memcpy(g_base + G_BEAM_POOL, g_base + G_HEAPS + 4, 4);
    level_step();
    int st = flow_state();
    extern volatile LONG g_cmd_waits;          // (levelmenu.c: X is pressed for a waiting command, where Kratos has died)
    if (g_ticks % 20 == 0) g_cmd_waits = st != PLAYING && !stopped() && GetFileAttributesW(g_cmd) != INVALID_FILE_ATTRIBUTES ? 2 : 0;
    if (st != PLAYING && !stopped()) return;
    if (g_ticks % 20 == 0) run_cmd_file();
    LONG w = InterlockedExchange(&g_want_item, -1);
    if (w >= 0) give(w & 255, w >> 8);
    enemy_step();
}

// ---- the menu
enum { LEVELS, ENEMIES, ITEMS };
static const struct { const char *title, *hint; int n; unsigned hold; } kPages[3] = {
    {"LEVEL SELECT", "Up/Down: level    Left/Right: 10    A / Enter: load    B / Esc: close", N_LEVELS, 0xc0},
    {"ENEMY SPAWNER", "Up/Down: enemy    Left/Right: 10    A / Enter: spawn    B / Esc: close", N_ENEMIES, 0x300},
    {"GIVE ITEM", "Up/Down: item    Left/Right: level    A / Enter: give    B / Esc: close", N_ITEMS, 0xc00000}};
#define ROWS 15
static volatile LONG g_open, g_block;
static int g_page, g_cursor[3];
static HWND g_win, g_game;
static int block_on(LONG b) { return b && (LONG)GetTickCount() - b < 0; }
int gow2_hides_input(void) { return g_ok && ((g_open && stopped()) || block_on(g_block)); }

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
    int line = h / (ROWS + 5), n = kPages[g_page].n, cur = g_cursor[g_page], first = max(0, min(cur - ROWS / 2, n - ROWS));
    char s[64];
    fill(dc, 0, 0, w, h, RGB(16, 10, 8));
    fill(dc, 0, 0, w, 4, RGB(150, 40, 25));
    fill(dc, 0, h - 4, w, h, RGB(150, 40, 25));
    SetBkMode(dc, TRANSPARENT);
    text(dc, line * 9 / 10, FW_BOLD, RGB(230, 200, 150), kPages[g_page].title, 0, line / 3, w, line * 3 / 2, DT_CENTER);
    text(dc, line * 45 / 100, FW_NORMAL, RGB(170, 150, 130), kPages[g_page].hint, 0, line * 3 / 2, w, line * 2, DT_CENTER);
    for (int i = first; i < n && i < first + ROWS; i++) {
        int y = line * 5 / 2 + (i - first) * line, x0 = w / 14, x1 = w - w / 14;
        COLORREF c = i == cur ? RGB(255, 235, 200) : RGB(200, 180, 160);
        const char *l, *r;
        if (g_page == LEVELS) { l = kLevels[i]; r = area_of(l); }
        else if (g_page == ENEMIES) { l = kEnemies[i].name; r = kEnemies[i].code; }
        else { l = kItems[i].name; r = s; s[0] = 0; if (kItems[i].levels) snprintf(s, sizeof s, "< level %d >", g_level[i] + 1); }
        if (i == cur) fill(dc, x0, y, x1, y + line, RGB(120, 30, 20));
        text(dc, line * 6 / 10, FW_SEMIBOLD, c, l, x0 + line / 2, y, x1, y + line, DT_LEFT);
        text(dc, line * 6 / 10, FW_SEMIBOLD, c, r, x0, y, x1 - line / 2, y + line, DT_RIGHT);
    }
    snprintf(s, sizeof s, "%d of %d", cur + 1, n);
    text(dc, line * 55 / 100, FW_NORMAL, RGB(230, 200, 150), g_note[0] ? g_note : s, 0, line * 5 / 2 + ROWS * line, w, h - 6, DT_CENTER);
}
static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (m != WM_PAINT) return DefWindowProcW(h, m, wp, lp);
    PAINTSTRUCT ps;
    RECT r;
    HDC dc = BeginPaint(h, &ps), mem = CreateCompatibleDC(dc);
    GetClientRect(h, &r);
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
    if (g_game) { GetClientRect(g_game, &r); MapWindowPoints(g_game, NULL, (POINT*)&r, 2); }
    int gw = r.right - r.left, gh = r.bottom - r.top, w = gw * 45 / 100, h = gh * 80 / 100;
    SetWindowPos(g_win, HWND_TOPMOST, r.left + (gw - w) / 2, r.top + (gh - h) / 2, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(g_win, NULL, FALSE);
}

enum { UP = 1, DOWN = 2, LEFT = 4, RIGHT = 8, YES = 0x1000, NO = 0x2000, KEYS = 0x1000000 };      // the pad's bits; KEYS << page: F8, F9, F7
static unsigned read_input(void) {
    unsigned b = 0;
    XINPUT_STATE s;
    DWORD pid = 0;
    if (real_pad && real_pad(0, &s) == ERROR_SUCCESS) {
        b = s.Gamepad.wButtons;
        if (s.Gamepad.sThumbLY > 20000) b |= UP;
        if (s.Gamepad.sThumbLY < -20000) b |= DOWN;
        if (s.Gamepad.sThumbLX < -20000) b |= LEFT;
        if (s.Gamepad.sThumbLX > 20000) b |= RIGHT;
        if (s.Gamepad.bLeftTrigger > 100) b |= 0x400000;
        if (s.Gamepad.bRightTrigger > 100) b |= 0x800000;
    }
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    if (pid == GetCurrentProcessId()) {
        static const struct { int vk; unsigned bit; } K[] = {{VK_UP, UP}, {VK_DOWN, DOWN}, {VK_LEFT, LEFT}, {VK_RIGHT, RIGHT}, {VK_ESCAPE, NO}, {VK_RETURN, YES},
                                                             {VK_F8, KEYS}, {VK_F9, KEYS << 1}, {VK_F7, KEYS << 2}};
        for (int i = 0; i < 9; i++) if (GetAsyncKeyState(K[i].vk) & 0x8000) b |= K[i].bit;
    }
    return b | (unsigned)InterlockedExchange(&g_test_keys, 0);
}
static void close_menu(void) { g_open = 0; g_block = (LONG)(GetTickCount() + 1000) | 1; show(0); }

static DWORD WINAPI menu_thread(void* arg) {
    WNDCLASSW wc = {0};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"GoW2ModMenu";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassW(&wc);
    g_win = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT,
                            wc.lpszClassName, L"Mod menu", WS_POPUP, 0, 0, 400, 600, NULL, NULL, wc.hInstance, NULL);
    SetLayeredWindowAttributes(g_win, 0, 248, LWA_ALPHA);
    unsigned prev = 0, held[3] = {0}, repeat = 0;
    char shown[128] = "";
    for (;;) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(16);
        unsigned b = read_input(), pressed = b & ~prev;
        prev = b;
        int st = stopped();
        if (g_block && (!(b & ~(UP | DOWN | LEFT | RIGHT)) || !block_on(g_block))) g_block = 0;   // until the menu's buttons are let go, a second at most
        if (!g_open) {
            for (int p = 0; p < 3 && !g_open; p++) {
                held[p] = st && (b & kPages[p].hold) == kPages[p].hold ? held[p] + 1 : 0;
                if (!st || !g_has[p] || (held[p] != 60 && !(pressed & KEYS << p))) continue;
                g_page = p;
                g_note[0] = 0;
                g_open = 1;
                memset(held, 0, sizeof held);
                show(1);
            }
            continue;
        }
        if (!st) { g_open = 0; show(0); continue; }      // the pause menu went away under it
        unsigned nav = b & (UP | DOWN | LEFT | RIGHT), step = pressed & nav;
        if (nav && !step && ++repeat > 20 && repeat % 4 == 0) step = nav;
        if (!nav) repeat = 0;
        int *c = &g_cursor[g_page], x = !!(step & RIGHT) - !!(step & LEFT), y = *c + !!(step & DOWN) - !!(step & UP);
        *c = max(0, min(y + (g_page == ITEMS ? 0 : 10 * x), kPages[g_page].n - 1));
        if (g_page == ITEMS && kItems[*c].levels) g_level[*c] = max(0, min(g_level[*c] + x, kItems[*c].levels - 1));
        if (step) g_note[0] = 0;
        if (step || strcmp(shown, g_note)) { strcpy_s(shown, sizeof shown, g_note); InvalidateRect(g_win, NULL, FALSE); }
        if (pressed & (NO | KEYS << g_page)) close_menu();
        else if (pressed & YES) {
            if (g_page == LEVELS) { g_want_level = *c; close_menu(); }
            else if (g_page == ENEMIES) g_want_enemy = *c;
            else g_want_item = *c + 256 * g_level[*c];
        }
    }
}

// The levels share a heap of the PS3's size (24 MB), which an enemy pack or two more can fill; a level that gets too little room
// crashes. 32 MB more for it, and for the root heap it is taken from, before the game makes them (level_system_init2, mem/setup.cpp)
#define MORE 0x2000000u
void put(unsigned char* at, const unsigned char* bytes, size_t n);   // heroheap.c
static void more_room(void) {
    unsigned char *code = g_base + F_LEVELS_INIT, *at[4], big[4];
    uint32_t stock = 0x1800300, more = stock + MORE;
    int n = 0;
    for (int i = 0; i < 0x800 && n < 4; i++) if (!memcmp(code + i, &stock, 4)) at[n++] = code + i;
    if (n != 2 || be32(g_base + G_ROOT_SIZE) != 0x3000000) { mlog("memory: the levels' heap is left as it is\n"); return; }
    for (int i = 0; i < 2; i++) put(at[i], (unsigned char*)&more, 4);
    wbe32(big, 0x3000000 + MORE);
    put(g_base + G_ROOT_SIZE, big, 4);
}

// called by DllMain in gow2.exe
void gow2_start(const wchar_t* dir, int levels, int enemies, int items) {
    g_base = (unsigned char*)GetModuleHandleW(NULL);
    if (!port_version()) {
        mlog("menus: not made for this version of the port: off\n");
        return;
    }
    g_has[LEVELS] = levels;
    g_has[ENEMIES] = enemies;
    g_has[ITEMS] = items;
    for (uintptr_t a = 0x7ff00000; a > 0x01000000 && !g_low; a -= 0x10000) g_low = VirtualAlloc((void*)a, 0x2000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!g_low) { mlog("menus: no memory below 4 GB: off\n"); return; }
    _snwprintf_s(g_cmd, 1024, _TRUNCATE, L"%s\\gow2_cmd.txt", dir);
    HMODULE x = LoadLibraryW(L"xinput1_4.dll");
    if (x) real_pad = (DWORD(WINAPI*)(DWORD, XINPUT_STATE*))GetProcAddress(x, "XInputGetState");
    g_ok = 1;
    more_room();
    mlog("menus on: levels %d (F8), enemies %d (F9), items %d (F7), in the pause menu\n", levels, enemies, items);
    CloseHandle(CreateThread(NULL, 0, menu_thread, NULL, 0, NULL));
}
