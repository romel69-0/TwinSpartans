// GoW1 mod engine: what a mod sees. `$` is the native side (engine.cpp). The guide for modders is GUIDE.md.
// The value of this file is the function the engine calls once a frame, on the game's own thread.
(function (world) {
'use strict';

// ================================================================ the game's names and functions
// A mangled C++ name gives a function's full name and the kinds of its arguments (the letters engine.cpp knows).
const KINDS = { v: 'v', w: 'h', b: 'b', c: 'b', a: 'b', h: 'b', s: 's', t: 'h', i: 'i', j: 'u', l: 'i', m: 'u', x: 'l', y: 'l', f: 'f', d: 'd' };
const BY_ADDRESS = { Vec4: 1, V4: 1, Mat4: 1, Mat3x4: 1 };       // more than 8 bytes by value: the caller passes an address

function demangle(m) {
    if (m.slice(0, 2) !== '_Z') return { name: m, args: null };
    let i = 2;
    const subs = [];                                              // what S_, S0_... stand for
    function bad() { throw 0; }
    function source() {                                           // <length><name>
        let n = 0;
        const from = i;
        while (m[i] >= '0' && m[i] <= '9') n = n * 10 + +m[i++];
        if (i === from) bad();
        i += n;
        return m.substr(i - n, n);
    }
    function keep(t) { subs.push(t); return t; }
    function sub() {                                              // after S
        if (m[i] === 't') { i++; return { k: '?', n: 'std::' + source() }; }
        if ('absiod'.indexOf(m[i]) >= 0) { i++; return { k: '?', n: 'std' }; }
        let n = 0;
        if (m[i] !== '_') { const e = m.indexOf('_', i); n = parseInt(m.slice(i, e), 36) + 1; i = e; }
        i++;
        return subs[n] || bad();
    }
    function templ() {                                            // after I
        while (m[i] !== 'E') {
            if (m[i] === 'L') { i = m.indexOf('E', i) + 1; continue; }
            if (m[i] === 'J') { i++; templ(); continue; }
            type();
        }
        i++;
    }
    function nested() {                                           // after N
        let t = null;
        while ('KVr'.indexOf(m[i]) >= 0) i++;
        while (m[i] !== 'E') {
            if (m[i] === 'S') { i++; t = sub(); continue; }
            if (m[i] === 'I') { i++; templ(); t = keep({ k: '?', n: t.n, templ: 1 }); continue; }
            if (m[i] === 'L') i++;
            if (m[i] === 'C' || m[i] === 'D') { i += 2; continue; }
            const s = source();
            t = keep({ k: '?', n: (t ? t.n + '::' : '') + (s.slice(0, 7) === '_GLOBAL' ? '' : s) });
        }
        i++;
        return t;
    }
    function type() {
        const c = m[i++];
        if (c === 'P' || c === 'R' || c === 'O') { type(); return keep({ k: 'p' }); }
        if (c === 'K' || c === 'V' || c === 'r') { const t = type(); return keep({ k: t.k, n: t.n, templ: t.templ }); }
        if (c === 'F') { while (m[i] !== 'E') type(); i++; return keep({ k: 'p' }); }
        if (c === 'A') { i = m.indexOf('_', i) + 1; type(); return keep({ k: 'p' }); }
        if (c === 'N') return nested();
        if (c === 'S') {
            const std = m[i] === 't', t = sub();
            if (std) keep(t);
            if (m[i] === 'I') { i++; templ(); return keep({ k: '?', n: t.n, templ: 1 }); }
            return t;
        }
        if (c === 'D') { i++; return { k: '?', n: 'D' }; }
        if (c >= '0' && c <= '9') {
            i--;
            const t = keep({ k: '?', n: source() });
            if (m[i] === 'I') { i++; templ(); return keep({ k: '?', n: t.n, templ: 1 }); }
            return t;
        }
        return KINDS[c] ? { k: KINDS[c] } : bad();
    }
    try {
        let name;
        if (m[i] === 'N') { i++; name = nested().n; subs.pop(); }    // (the function itself is no substitution)
        else { if (m[i] === 'L') i++; name = source(); }
        name = name.replace(/^gowc::/, '').replace(/::::/g, '::').replace(/^::/, '');
        if (i >= m.length || m[i] === '.') return { name, args: null };
        let args = '';
        try {
            while (i < m.length && m[i] !== '.') {
                const t = type();
                if (t.k === 'v') break;
                args += t.k !== '?' ? t.k : BY_ADDRESS[t.n.split('::').pop()] && !t.templ ? 'p' : 'u';     // a small one by value: its 32 bits
            }
        } catch (e) { args = null; }
        return { name, args };
    } catch (e) { return null; }
}

let names = null;                                                 // last part of a name -> [{raw, at}]
const results = {};
function read_names() {
    names = new Map();
    for (const l of $.symbols().split('\n')) {
        const cut = l.indexOf(' '), raw = l.slice(cut + 1);
        if (cut < 0 || raw[0] === '.' || /^(GCC_|_ZNS|_ZZ|_ZG|_ZT)/.test(raw)) continue;
        // the last part of the name, cheaply: all 30000 are gone through once, in full only when asked for
        let key = raw;
        if (raw.slice(0, 2) === '_Z') {
            let i = raw[2] === 'N' ? 3 : 2;
            for (;;) {
                if (raw[i] === 'L') i++;
                const d = /^\d+/.exec(raw.substr(i, 4));
                if (!d) break;
                i += d[0].length;
                key = raw.substr(i, +d[0]);
                i += +d[0];
            }
        }
        const e = { raw, at: parseInt(l.slice(0, cut), 16) }, list = names.get(key);
        if (list) list.push(e); else names.set(key, [e]);
    }
    for (const l of ($.load('functions.txt') || '').split('\n')) { const p = l.split('|'); if (p[1] && p[1] !== '?') results[p[0]] = p[1]; }
}
function lookup(what) {
    const short = what.split('::').pop(), all = (names.get(short) || []).filter(e => {
        if (!e.name) { const d = demangle(e.raw); e.name = d ? d.name : short; e.args = d ? d.args : null; }
        return e.name === what || e.name.endsWith('::' + what);
    });
    if (!all.length) throw new Error('the game has nothing named ' + what + ' (game.find("part of a name") searches)');
    if (all.length > 1) throw new Error(what + ' is the name of ' + all.length + ' things, say which: ' + all.map(e => e.name + (e.args === null ? '' : '(' + e.args + ')')).join(', '));
    return all[0];
}

const value = k => (a, v) => v === undefined ? $.read(a, k) : $.write(a, k, v);
const mem = {
    u32: value('u'), s32: value('i'), u16: value('h'), s16: value('s'), u8: value('b'), f32: value('f'), text: value('t'),
    pointer: a => $.read(a, 'l', 1),                              // one of the PC's own, 64 bits (a table of functions)
    vec(a, v) {
        if (v === undefined) return [$.read(a, 'f'), $.read(a + 4, 'f'), $.read(a + 8, 'f')];
        for (let i = 0; i < v.length; i++) $.write(a + 4 * i, 'f', v[i]);
    },
    alloc: n => $.alloc(n),
};

// fn('actor_hurt') -> a function to call like any other. opts: {args: 'pf', ret: 'u'} when the engine can't know them
const made = new Map();
function fn(what, opts) {
    if (!opts && made.has(what)) return made.get(what);
    const e = typeof what === 'number' ? { at: what, args: null } : lookup(what), o = opts || {};
    const args = o.args !== undefined ? o.args : e.args, ret = o.ret || results[String(what).split('::').pop()] || 'u';
    const f = Object.assign((...a) => {
        if (args !== null && a.length !== args.length) throw new Error(what + ' takes ' + args.length + ' arguments (' + args + '), not ' + a.length);
        return $.call(e.at, args || '', ret, a);
    }, { address: e.at, args, ret });
    if (!opts) made.set(what, f);
    return f;
}
const addr = what => lookup(what).at;
// a function of an object's table (the C++ virtual ones), by its place
const virtual = (object, index, args, ret) => fn(mem.pointer(mem.u32(object) + 8 * index), { args: 'p' + (args || ''), ret: ret || 'u' });

// ================================================================ the mods
const mods = new Map();                                           // file -> mod
let current = null;                                               // the mod whose code runs (for the log, and to take its things back)
let off = [], frame = 0, now = $.now(), dt = 1 / 60;
const say = (who, text) => $.log('[' + who + '] ' + text);
const show = v => v instanceof Creature ? String(v) : typeof v === 'function' ? 'a function' : v && typeof v === 'object' ? JSON.stringify(v) : String(v);

// runs a mod's code; a mistake is written down, and a mod that makes 20 of them is stopped
function guarded(mod, f, ...a) {
    const was = current;
    current = mod;
    try { return f(...a); } catch (e) {
        say(mod ? mod.name : 'engine', 'ERROR ' + (e && e.stack || e));
        if (mod) {
            mod.error = String(e && e.message || e);
            if (++mod.errors === 20) { say(mod.name, 'stopped after 20 errors; save its file to try again'); stop(mod); }
        }
    } finally { current = was; }
}

const listeners = {};                                             // event -> [{mod, f}]
function on(event, f) {
    if (!(event in EVENTS)) throw new Error('there is no event "' + event + '" (' + Object.keys(EVENTS).join(', ') + ')');
    if (event === 'damage' || event === 'kill') watch_damage();
    const e = { mod: current, f };
    (listeners[event] = listeners[event] || []).push(e);
    return () => { listeners[event] = listeners[event].filter(x => x !== e); };
}
function emit(event, ...a) { for (const e of (listeners[event] || []).slice()) guarded(e.mod, e.f, ...a); }

// hook('actor_hurt', (orig, actor, amount) => orig(actor, amount * 2)): runs in place of the game's function.
// orig() alone passes the arguments on unchanged; a value given back becomes the function's.
const hooks = new Map();                                          // address -> {args, ret, list, set}
function hook(what, f, opts) {
    const t = fn(what, opts);
    if (t.args === null) throw new Error("can't tell the arguments of " + what + ': give them, as hook(name, f, {args: "pf", ret: "u"})');
    let h = hooks.get(t.address);
    if (!h) {
        const run = (id, ...a) => {                               // the newest first; each one's orig is the next, the last one's is the game
            const chain = h.list.slice(), level = (k, args) => {
                if (k < 0) return args ? $.orig(id, args) : $.orig(id);
                let called = false, got;
                const next = (...n) => { called = true; return got = level(k - 1, n.length ? n : args); };
                const m = chain[k].mod, before = m ? m.errors : 0, r = guarded(m, chain[k].f, next, ...(args || a));
                if (r !== undefined) return r;
                return !called && m && m.errors > before ? next() : got;       // (it failed before it got to the game's part)
            };
            return level(chain.length - 1, null);
        };
        h = { list: [], set: () => $.hook(t.address, t.args, t.ret, h.list.length ? run : null) };
    }
    const e = { mod: current, f };
    h.list.push(e);
    if (h.list.length === 1) h.set();                             // (throws when the function can't be hooked)
    hooks.set(t.address, h);
    return () => { h.list = h.list.filter(x => x !== e); if (!h.list.length) h.set(); };
}

let timers = [];
function timer(seconds, f, again) { const t = { mod: current, f, left: seconds, again }; timers.push(t); return () => { t.f = null; }; }
const wait = (seconds, f) => timer(seconds, f, 0), every = (seconds, f) => timer(seconds, f, seconds);
function run_timers() {
    for (const t of timers.slice()) {
        if (!t.f || (t.left -= dt) > 0) continue;
        const f = t.f;
        if (t.again) t.left = t.again; else t.f = null;
        guarded(t.mod, f);
    }
    timers = timers.filter(t => t.f);
}

function stop(mod) {
    if (!mod.on) return;
    mod.on = false;
    for (const e of listeners.stop || []) if (e.mod === mod) guarded(mod, e.f);
    for (const k in listeners) listeners[k] = listeners[k].filter(e => e.mod !== mod);
    for (const t of timers) if (t.mod === mod) t.f = null;
    for (const h of hooks.values()) { const n = h.list.length; h.list = h.list.filter(e => e.mod !== mod); if (n && !h.list.length) h.set(); }
    messages = messages.filter(m => m.mod !== mod);
    keep_data(mod);
}
const NOTHING_KEPT = '{"data":{},"options":{}}';
function keep_data(mod) {
    const text = JSON.stringify({ data: mod.api.data, options: mod.values });
    if (text !== mod.kept && $.save('data\\' + mod.name + '.json', text)) mod.kept = text;
}
function start(mod) {
    const src = $.load('mods\\' + mod.file);
    let saved = {};
    if (src === undefined) return;
    try { saved = JSON.parse($.load('data\\' + mod.name + '.json') || '{}'); } catch (e) { say(mod.name, 'its saved data could not be read, begins anew'); }
    mod.on = true;
    mod.values = saved.options || {};
    mod.api = {
        name: mod.name, data: saved.data || {},                   // data: kept between runs
        // option('Speed', {value: 1, min: 0.5, max: 3, step: 0.1}), ('On', {value: true}), ('Kind', {value: 'a', choices: ['a', 'b']}),
        // ('Do it', {press: () => ...}): a line in the F4 panel. Read it as o.value; it is kept between runs.
        option(label, o) {
            const line = Object.assign({ label }, o), first = o.value, v = mod.values;
            Object.defineProperty(line, 'value', { get: () => label in v ? v[label] : first, set: x => { v[label] = x; if (o.change) guarded(mod, o.change, x); } });
            mod.options.push(line);
            return line;
        },
    };
    mod.kept = JSON.stringify({ data: mod.api.data, options: mod.values });
    guarded(mod, () => {
        let f;
        try { f = $.run('(function(mod, log){' + src + '\n})', mod.file); } catch (e) { if (e.line !== undefined) e.message += ' (line ' + (e.line + 1) + ')'; throw e; }
        f(mod.api, (...a) => say(mod.name, a.map(show).join(' ')));
    });
    say(mod.name, mod.error ? 'did not start right' : 'started');
}
let mods_seen = '';
function look_for_mods() {
    const listing = $.mods(), off_text = $.load('off.txt') || '';
    if (listing + off_text === mods_seen) return;
    mods_seen = listing + off_text;
    off = off_text.split('\n').map(s => s.trim()).filter(s => s);
    const there = new Set();
    for (const l of listing.split('\n').filter(s => s)) {
        const cut = l.indexOf(' '), time = l.slice(0, cut), file = l.slice(cut + 1), name = file.replace(/(\\main)?\.js$/i, ''), was = mods.get(file), want = off.indexOf(name) < 0;
        there.add(file);
        if (was && was.time === time && was.want === want) continue;
        if (was) stop(was);
        const mod = { file, name, time, want, on: false, errors: 0, error: '', options: [], values: {}, api: { data: {} }, kept: NOTHING_KEPT };
        mods.set(file, mod);
        if (want) start(mod);
    }
    for (const [file, mod] of mods) if (!there.has(file)) { stop(mod); mods.delete(file); say(mod.name, 'removed'); }
}
function turn(mod, want) {
    off = off.filter(n => n !== mod.name);
    if (!want) off.push(mod.name);
    $.save('off.txt', off.join('\n') + '\n');
}

// ================================================================ the game
const STATES = { 11: 'playing', 12: 'paused' };
const g = {};                                                     // addresses used often
const block = o => fn('player_block_at')(o);
const player_object = () => mem.u32(g.player);
const game_object = () => mem.u32(g.statics + 0xe8);

class Creature {                                                  // Kratos, or an enemy: an object of the game, by its address
    constructor(address, ai) { this.address = address; this.ai = ai; }
    get valid() { const e = enemies.get(this.ai); return !!e && e.c === this && mem.u32(this.ai + 4) === this.address; }
    get health() { return mem.f32(this.address + 0x164); }
    set health(v) { fn('actor_set_164')(this.address, v); }
    get maxHealth() { return mem.f32(this.address + 0x168); }
    set maxHealth(v) { mem.f32(this.address + 0x168, v); }
    get pos() { return mem.vec(this.address + 0x78); }            // x, height, z
    set pos(p) { this.teleport(p[0], p[1], p[2]); }
    get velocity() { return mem.vec(this.address + 0xd8); }
    set velocity(v) { mem.vec(this.address + 0xd8, v); }
    get forward() { return mem.vec(this.address + 0x68); }
    get scale() { return mem.f32(this.address + 0x154); }
    set scale(v) { mem.f32(this.address + 0x154, v); fn('creature_apply_template')(this.address); }
    teleport(x, y, z) {
        const m = [];
        for (let i = 0; i < 16; i++) m.push(mem.f32(this.address + 0x48 + 4 * i));
        m[12] = x; m[13] = y; m[14] = z; m[15] = 1;
        fn('actor_set_xform')(this.address, m);
    }
    heal(n) { this.health = n === undefined ? this.maxHealth : Math.min(this.maxHealth, this.health + n); }
    hurt(n) { fn('enemy_ai_take_damage')(this.ai, n); }
    kill() { this.hurt(10000); }                                  // (as much as the game's own scripts do for it)
    distanceTo(o) { const a = this.pos, b = o.pos || o; return Math.hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]); }
    toString() { return 'enemy ' + this.address.toString(16) + ' health ' + this.health.toFixed(0) + '/' + this.maxHealth.toFixed(0); }
}

const ITEMS = { poseidon: 3, medusa: 4, zeus: 5, hades: 6, artemis: 7, trident: 9, gorgonEye: 10, phoenixFeather: 11 };
const LEVEL_AT = { poseidon: 0x1ec, medusa: 0x1f0, zeus: 0x1f4, hades: 0x1f8, artemis: 0x1fc, blades: 0x200 };
class Kratos extends Creature {
    get address() { const p = player_object(); return p ? mem.u32(p + 4) : 0; }
    set address(v) {}
    get valid() { return this.address !== 0; }
    get magic() { return mem.f32(block(0x3f0)); }
    set magic(v) { mem.f32(block(0x3f0), v); this.redraw(); }
    get maxMagic() { return mem.f32(block(0x14 + 4 * mem.u8(block(0x40b)))); }
    get rage() { return mem.f32(block(0x3f4)); }
    set rage(v) { mem.f32(block(0x3f4), v); if (v >= 100) mem.u32(player_object() + 0xc, (mem.u32(player_object() + 0xc) | 0x40) >>> 0); this.redraw(); }
    get orbs() { return mem.u16(block(0x3fc)); }
    set orbs(n) { fn('player_set_orbs')(player_object(), n); }
    hurt(n) { fn('actor_hurt')(this.address, n); }
    kill() { this.health = 0; }
    redraw() { mem.u32(player_object() + 0x1b0, 1); }             // the bars on the screen
    // give('zeus', 3), give('blades', 5), give('gorgonEye')
    give(name, level) {
        if (!(name in ITEMS) && name !== 'blades') throw new Error('no item "' + name + '" (blades, ' + Object.keys(ITEMS).join(', ') + ')');
        if (ITEMS[name]) fn('player_item_add')(player_object(), ITEMS[name], 1, 0);
        if (LEVEL_AT[name] && level) mem.u32(game_object() + LEVEL_AT[name], level - 1);
        this.redraw();
    }
    toString() { return 'Kratos health ' + this.health.toFixed(0) + '/' + this.maxHealth.toFixed(0); }
}
const kratos = new Kratos(0, 0);

// ---- the enemies: every one that thinks is seen here
const enemies = new Map();                                        // AI address -> {c, seen}
function watch_enemies() {
    hook('enemy_ai_think', (orig, ai) => {
        const c = mem.u32(ai + 4), e = enemies.get(ai);
        if (c && e && e.c.address === c) e.seen = frame;
        else if (c) { const made = new Creature(c, ai); enemies.set(ai, { c: made, seen: frame }); emit('enemy', made); }
        orig();
    });
    hook('enemy_ai_destruct', (orig, ai) => { enemies.delete(ai); orig(); });
}

// ---- spawning (as the game's scripts do it)
const ENEMIES = [[20, 'R_SKS', 'Undead legionnaire 1'], [21, 'R_SKS', 'Undead legionnaire 1 (C)'], [22, 'R_SKC', 'Undead legionnaire 2'], [23, 'R_SKC', 'Undead legionnaire 2 (C)'],
    [24, 'R_SKB', 'Undead legionnaire 2 (S)'], [25, 'R_SKF', 'Undead legionnaire 3'], [26, 'R_SKF', 'Undead legionnaire 3 (C)'], [27, 'R_SK4', 'Undead legionnaire 4'], [28, 'R_SK4', 'Undead legionnaire 4 (C)'],
    [29, 'R_SK5', 'Undead legionnaire 5'], [30, 'R_SK5', 'Undead legionnaire 5 (C)'], [31, 'R_SKA', 'Undead archer 1'], [32, 'R_SKA', 'Undead archer 1 (P)'], [33, 'R_SK2', 'Undead archer 2'], [34, 'R_SK2', 'Undead archer 2 (P)'],
    [35, 'R_SK3', 'Undead archer 3'], [36, 'R_SK3', 'Undead archer 3 (P)'], [37, 'R_SKD', 'Undead diver 1'], [38, 'R_SD2', 'Undead diver 2'], [40, 'R_CYW', 'Cyclops 1'], [41, 'R_CY2', 'Cyclops 2'], [42, 'R_CY3', 'Cyclops 3'],
    [50, 'R_MIN', 'Minotaur 1'], [51, 'R_MI2', 'Minotaur 2'], [53, 'R_MI4', 'Minotaur 4'], [54, 'R_MI5', 'Minotaur 5'], [55, 'R_MIF', 'Minotaur (Hades)'], [60, 'R_MEW', 'Gorgon 1'], [61, 'R_ME2', 'Gorgon 2'],
    [70, 'R_HAR', 'Harpy 1'], [71, 'R_HA2', 'Harpy 2'], [72, 'R_HAF', 'Harpy (fire)'], [80, 'R_CEA', 'Cerberus'], [81, 'R_CEA', 'Cerberus (vomit)'], [85, 'R_CEP', 'Cerberus pup'], [86, 'R_CEP', 'Cerberus pup (grows)'],
    [90, 'R_CNM', 'Centaur'], [93, 'R_CNM', 'Centaur (P)'], [100, 'R_NYA', 'Nyad (eye)'], [101, 'R_NYA', 'Nyad (feather)'], [120, 'R_SIR', 'Siren'], [122, 'R_SID', 'Siren (desert)'], [130, 'R_SAT', 'Satyr'], [132, 'R_SAF', 'Satyr (fire)']];
const IN_USE = 1, LOADED = 2;                                     // an area slot's flags
const obj_class = i => mem.u32(g.classes + 4 * i);
const table_call = (object, at, args, ...a) => $.call(mem.pointer(mem.u32(object) + at), args, 'v', a);
function level_slot() {                                           // the one of two the game plays in
    let best = 0;
    for (let i = 0; i < 2; i++) {
        const s = mem.u32(g.levels + 0x41c + 4 * i);
        if (!s || !mem.u32(s + 0x5c)) continue;
        if ((mem.u32(s + 0x68) & 7) === 7) return s;
        best = best || s;
    }
    return best;
}
const level_now = () => { const s = level_slot(); return s ? mem.u32(s + 0x5c) : 0; };
function inside_level(lv, f) {                                    // looking things up and making them needs the level entered
    const cls = obj_class(mem.u16(lv + 6)), all = obj_class(27);
    table_call(cls, 0x80, 'pp', cls, lv + 4);
    try { return f(); } finally { table_call(all, 0x88, 'p', all); }
}
// the four places for enemy packs and other areas: {name, level, flags}
const areas = () => [0, 1, 2, 3].map(i => { const a = mem.u32(g.levels + 0x428 + 4 * i); return a ? { name: mem.text(a).toUpperCase(), level: mem.u32(a + 0xc), flags: mem.u32(a + 0x10) } : { name: '', level: 0, flags: IN_USE }; });
const sees = lv => [0, 1, 2, 3, 4, 5].map(k => mem.u32(lv + 0x50 + 4 * k));                   // the levels a level finds things in
const set_sees = (lv, w) => { for (let k = 0; k < 6; k++) mem.u32(lv + 0x50 + 4 * k, w[k] || 0); };
let our_packs = [], noted = [], noted_level = 0;                  // packs loaded here, and those the level was told of
function check_notes() {
    const a = areas(), lv = level_now();
    our_packs = our_packs.filter(n => a.some(x => x.flags & IN_USE && x.name === n));
    noted = noted.filter(p => {
        if (lv === noted_level && a.some(x => x.flags & LOADED && x.level === p)) return true;
        if (lv && lv === noted_level) set_sees(lv, sees(lv).filter(v => v !== p));           // the pack went: its note out
        return false;
    });
}
function note_pack(lv, pack) {
    check_notes();
    noted_level = lv;
    set_sees(lv, [pack].concat(sees(lv).filter(v => v !== pack)));
    if (noted.indexOf(pack) < 0) noted.push(pack);
}
function model_of(ai1) {
    const t = mem.u32(g.ai1), inst = t ? fn('template_instance')(t, ai1, 0) : 0, rec = inst ? mem.u32(inst + 0x14) : 0, name = rec ? mem.u32(rec + 8) : 0;
    if (!name) return null;
    const s = mem.text(name);
    return s.slice(0, 2).toLowerCase() === 'go' ? s : 'go' + s;
}
const SITES = 8;                                                  // an enemy fights only with a patrol site: ours get one of their own
let sites = 0, next_site = 0, spawn_data = 0, next_data = 0;
function site_at(p) {
    sites = sites || mem.alloc(0x100 * SITES);
    const b = sites + 0x100 * (next_site++ % SITES), h = g.hero, site = b + 0xb0;
    for (let i = 0; i < 0x100; i += 4) mem.u32(b + i, 0);
    mem.u32(b + 0x20, b + 0x40); mem.u32(b + 0x24, b + 0x90); mem.u32(b + 0x30, b + 0xa8);
    mem.u16(b + 0x40 + 0x2e, 1); mem.u32(b + 0x40 + 0x4c, 4);     // one point, its width a record of one word
    mem.vec(b + 0x90, p); mem.f32(b + 0xa8, 16);
    mem.vec(site, p); mem.f32(site + 0xc, 256); mem.u32(site + 0x10, b);
    const n = mem.u32(h + 0x280);
    let i = 0;
    while (i < n && mem.u32(h + 0x284 + 8 * i + 4) !== site) i++;
    if (i === n) { if (n >= 32) return 0; mem.u32(h + 0x284 + 8 * n + 4, site); mem.u32(h + 0x280, n + 1); }
    mem.u32(h + 0x284 + 8 * i, 1000000);                          // uses, so that the game never frees it
    mem.u32(h + 0x384, mem.u32(g.video));                         // the sites changed in this frame
    return site;
}
function make_enemy(ai1, o) {
    const model = model_of(ai1), lv = level_now(), me = mem.u32(g.lists + 0xb8);
    if (!model || !lv || !me) return false;
    const h = fn('engine::name_hash')(model, 0);
    const pack = areas().find(a => a.flags & LOADED && a.level && our_packs.indexOf(a.name) >= 0 && inside_level(a.level, () => fn('find_hashed')(h)));
    if (pack) note_pack(lv, pack.level);
    if (!inside_level(lv, () => fn('find_hashed')(h))) return false;
    const m = [];
    for (let i = 0; i < 16; i++) m.push(mem.f32(me + 0x20 + 4 * i));
    const d = o.distance === undefined ? 40 : o.distance, s = o.side || 0;
    const at = o.pos || [m[12] + m[8] * d + m[0] * s, m[13], m[14] + m[10] * d + m[2] * s];
    for (let k = 0; k < 3; k++) { m[k] = -m[k]; m[8 + k] = -m[8 + k]; m[12 + k] = at[k]; }      // turned to face Kratos
    spawn_data = spawn_data || mem.alloc(0x1000);
    const q = spawn_data + 16 * (next_data++ % 240), name = spawn_data + 0xf00, beh = spawn_data + 0xf10;
    for (let i = 0; i < 16; i += 4) mem.u32(q + i, 0);
    mem.u16(q, ai1); for (const i of [2, 6, 10, 12]) mem.u16(q + i, 0xffff);
    mem.u8(q + 14, 1);
    mem.text(name, 'Enemy1'); mem.u32(beh, name); mem.u32(beh + 4, q);
    const make = () => fn('script_spawn')(0, m, h, 1, 0, 0, 1, beh);
    const done = inside_level(lv, () => make() || (fn('instance_cache_prefill_hash')(h, 1), make()));
    if (!done) return false;
    const link = mem.u32(done + 0xb8 + 4 * mem.u32(g.fsm + 0x5c)), e = link && link !== 0x14 ? mem.u32(link - 0x18 + 0x30) : 0;
    const site = e && !mem.u32(e + 0x30) ? site_at(at) : 0;
    if (site) { mem.u32(e + 0x30, site); mem.u16(e + 0x80, 999); mem.u16(e + 0x70, 0); }
    return true;
}
const wanted = [];                                                // spawns waiting for their files
function run_spawns() {
    if (frame % 20 === 0) check_notes();
    const w = wanted[0];
    if (!w) return;
    const done = (ok, why) => { wanted.shift(); if (!ok) say(w.mod ? w.mod.name : 'engine', 'could not spawn ' + w.type[2] + ': ' + (why || 'the game would not make it here')); if (w.o.done) guarded(w.mod, w.o.done, ok); };
    if (model_of(w.type[0]) && make_enemy(w.type[0], w.o)) return done(true);             // (a level may know an enemy and not have its body)
    const a = areas(), its = a.find(x => x.flags & IN_USE && x.name === w.type[1]);
    if (++w.frames > 900 || (its && its.flags & LOADED && w.frames > 60)) return done(false, model_of(w.type[0]) ? '' : 'its files did not load');
    if (its || w.asked) return;
    const free = a.findIndex(x => !(x.flags & IN_USE));
    if (free < 0) return done(false, 'this level has loaded four other kinds (' + a.map(x => x.name) + ') and there is no room for more');
    w.asked = true;
    our_packs.push(w.type[1]);
    fn('level_post')(9, free, 0, w.type[1]);
}

let slow = 1, screen_out = 0, cost = 0;
const game = {
    get frame() { return frame; },
    get dt() { return dt; },
    get cost() { return cost; },                                  // the milliseconds the engine and the mods take of a frame (hooks apart)
    get state() { return STATES[mem.s32(g.flow + 0x20)] || 'other'; },
    get playing() { return this.state === 'playing' && kratos.valid; },
    get level() { const s = level_slot(); return s ? mem.text(s) : ''; },
    get timeScale() { return slow; },                             // 0.3: slow motion, 2: twice as fast
    set timeScale(v) { slow = Math.max(0.05, Math.min(4, +v || 1)); if (slow === 1) mem.f32(g.time + 4, 0); },
    enemies: () => Array.from(enemies.values()).map(e => e.c).filter(c => c.valid && c.health > 0),
    get enemyTypes() { return ENEMIES.map(e => e[2]); },
    // spawn('Minotaur 1', {distance: 60, side: 0, pos: [x, y, z], done: ok => ...})
    spawn(type, o) {
        const t = ENEMIES.find(e => e[0] === type || e[2].toLowerCase() === String(type).toLowerCase());
        if (!t) throw new Error('no enemy "' + type + '" (game.enemyTypes lists them)');
        if (wanted.length < 50) wanted.push({ type: t, o: o || {}, frames: 0, asked: false, mod: current });
    },
    // where a place in the world is on the screen: [x, y] for ui, or null when it is out of view
    toScreen(p) {
        screen_out = screen_out || mem.alloc(0x1000);
        if (!mem.u32(g.camera)) return null;
        fn('player_point_on_screen')(screen_out, [p[0], p[1], p[2], 1]);
        const q = mem.vec(screen_out);
        return Math.abs(q[0]) > 1.2 || Math.abs(q[1]) > 1.2 ? null : [640 + 640 * q[0], 360 + 360 * q[1]];
    },
    find(text) {                                                  // names that hold the text: what can be called, hooked or read
        const r = [], t = text.toLowerCase();
        for (const [k, l] of names) if (k.toLowerCase().indexOf(t) >= 0) for (const e of l) { const d = demangle(e.raw); r.push((d ? d.name : k) + (d && d.args !== null ? '(' + d.args + ')' : '')); }
        return r.sort();
    },
};

// ================================================================ keys and pad
const KEYS = { SPACE: 32, ENTER: 13, ESC: 27, TAB: 9, SHIFT: 16, CTRL: 17, ALT: 18, BACKSPACE: 8, DELETE: 46, INSERT: 45, HOME: 36, END: 35, PAGEUP: 33, PAGEDOWN: 34, LEFT: 37, UP: 38, RIGHT: 39, DOWN: 40 };
for (let i = 1; i <= 12; i++) KEYS['F' + i] = 111 + i;
for (let i = 0; i < 10; i++) KEYS['NUM' + i] = 96 + i;
const key_state = {};                                             // code -> [down, down the frame before]
function key(k) {
    const u = String(k).toUpperCase(), c = KEYS[u] || (/^[A-Z0-9]$/.test(u) ? u.charCodeAt(0) : 0);
    if (!c) throw new Error('no key "' + k + '"');
    return key_state[c] || (key_state[c] = [false, $.key(c)]);
}
const BUTTONS = ['l2', 'r2', 'l1', 'r1', 'triangle', 'circle', 'cross', 'square', 'select', 'l3', 'r3', 'start', 'up', 'right', 'down', 'left'];
const STICKS = ['rx', 'ry', 'lx', 'ly'];
let pad = {}, pad_before = {}, pad_read = {}, sent = '';
const raw = { bits: 0, sticks: [128, 128, 128, 128] };
const input = {
    down: k => key(k)[0],
    pressed: k => { const s = key(k); return s[0] && !s[1]; },
    pad: b => b in pad ? pad[b] : false,
    padPressed: b => !!pad[b] && !pad_before[b],
};
function keys_frame() {
    for (const c in key_state) { const s = key_state[c]; s[1] = s[0]; s[0] = $.key(+c); }
    pad_before = pad;
    pad = pad_read;
}
function watch_pad() {                                            // the pad and the keyboard's game keys both come through here
    hook('cellPadGetData', (orig, port, d) => {
        const r = orig();
        if (port !== 0 || r !== 0) return r;
        if (mem.s32(d) > 0) {
            raw.bits = (mem.u16(d + 8) & 0xff) << 8 | (mem.u16(d + 10) & 0xff);
            raw.sticks = [0, 1, 2, 3].map(i => mem.u16(d + 12 + 2 * i) & 0xff);
        }
        const p = {};
        BUTTONS.forEach((b, i) => { p[b] = !!(raw.bits >> i & 1); });
        STICKS.forEach((s, i) => { p[s] = Math.abs(raw.sticks[i] - 127.5) < 1 ? 0 : (raw.sticks[i] - 127.5) / 127.5; });
        pad_read = Object.assign({}, p);
        if (panel_open) for (const k in p) p[k] = 0; else emit('pad', p);
        let bits = 0;
        BUTTONS.forEach((b, i) => { if (p[b]) bits |= 1 << i; });
        const sticks = STICKS.map((s, i) => p[s] === pad_read[s] ? raw.sticks[i] : Math.max(0, Math.min(255, Math.round(p[s] * 127.5 + 127.5)))), out = bits + ' ' + sticks;
        if (out !== raw.bits + ' ' + raw.sticks || out !== sent) {        // changed by a mod, or back to what it was after it
            mem.s32(d, 24);
            mem.u16(d + 8, bits >> 8); mem.u16(d + 10, bits & 0xff);
            sticks.forEach((v, i) => mem.u16(d + 12 + 2 * i, v));
        }
        sent = out;
        return r;
    }, { args: 'up', ret: 'i' });
}

// ================================================================ drawing (a picture of 1280 x 720, whatever the window)
let items = [], drawn = '', messages = [];
const colour = c => typeof c === 'number' ? c : c ? parseInt(String(c).replace('#', ''), 16) : 0xffebc8;
const ui = {                                                      // text, box and bar: again every frame, in on('frame') or on('draw')
    text(x, y, text, o) { o = o || {}; items.push(o.center ? 2 : 0, x, y, 0, 0, o.size || 22, colour(o.color), String(text)); },
    box(x, y, w, h, color) { items.push(1, x, y, w, h, 0, colour(color), ''); },
    bar(x, y, w, h, part, color) { ui.box(x - 2, y - 2, w + 4, h + 4, 0x100a08); ui.box(x, y, w * Math.max(0, Math.min(1, part)), h, color); },
    message(text, seconds) { messages.push({ mod: current, text: String(text), until: now + (seconds || 3) }); if (messages.length > 6) messages.shift(); },
};

// the F4 panel: the mods and their options
let panel_open = false, row = 0, held = 0;
function panel() {
    const go = (k, b) => input.pressed(k) || (panel_open && input.padPressed(b));
    if (input.pressed('F4') || (panel_open && input.padPressed('circle'))) panel_open = !panel_open;
    const up = go('UP', 'up'), down = go('DOWN', 'down'), left = go('LEFT', 'left'), right = go('RIGHT', 'right'), enter = go('ENTER', 'cross');
    const side = input.down('LEFT') || pad.left ? -1 : input.down('RIGHT') || pad.right ? 1 : 0;
    held = side ? held + 1 : 0;
    if (!panel_open) return;
    const rows = [];
    for (const mod of mods.values()) { rows.push({ mod }); if (mod.on) for (const option of mod.options) rows.push({ mod, option }); }
    row = Math.max(0, Math.min(rows.length - 1, row + (down ? 1 : 0) - (up ? 1 : 0)));
    const r = rows[row], o = r && r.option, step = left ? -1 : right ? 1 : held > 25 && held % 3 === 0 ? side : 0;
    if (r && !o && (left || right || enter)) turn(r.mod, enter ? !r.mod.want : right);
    if (o && o.press) { if (enter) guarded(r.mod, o.press); }
    else if (o && typeof o.value === 'boolean') { if (left || right || enter) o.value = !o.value; }
    else if (o && o.choices) { if (left || right || enter) o.value = o.choices[(o.choices.indexOf(o.value) + (left ? o.choices.length - 1 : 1)) % o.choices.length]; }
    else if (o && step) { const s = o.step || 1, v = +(Math.round(o.value / s + step) * s).toFixed(4); o.value = Math.max(o.min === undefined ? -1e9 : o.min, Math.min(o.max === undefined ? 1e9 : o.max, v)); }
    const shown = 15, first = Math.max(0, Math.min(rows.length - shown, row - 7)), h = 90 + 30 * Math.min(shown, Math.max(1, rows.length));
    ui.box(330, 60, 620, h, 0x100a08); ui.box(330, 60, 620, 3, 0x962819); ui.box(330, 57 + h, 620, 3, 0x962819);
    ui.text(640, 66, 'MODS', { size: 28, center: true, color: 0xe6c896 });
    ui.text(640, 104, 'Up / Down: choose    Left / Right / Enter: change    F4: close', { size: 15, center: true, color: 0xaa9682 });
    if (!rows.length) ui.text(640, 138, 'No mods yet: put .js files into the mods folder', { size: 18, center: true });
    rows.slice(first, first + shown).forEach((x, i) => {
        const y = 134 + 30 * i, q = x.option, sel = first + i === row;
        if (sel) ui.box(345, y, 590, 29, 0x781e14);
        ui.text(q ? 390 : 360, y + 2, q ? q.label : x.mod.name, { size: 18, color: sel ? 0xffebc8 : q ? 0xb4a08c : 0xe6c896 });
        ui.text(790, y + 2, q ? (q.press ? 'Enter' : q.value === true ? 'on' : q.value === false ? 'off' : q.value) : !x.mod.want ? 'off' : x.mod.error ? 'ERROR' : 'on', { size: 18, color: !q && x.mod.error ? 0xff6446 : 0xffebc8 });
    });
    if (r && r.mod.error) ui.text(640, 66 + h, r.mod.error.slice(0, 110), { size: 15, center: true, color: 0xff6446 });
}
function draw_frame() {
    messages = messages.filter(m => m.until > now);
    messages.forEach((m, i) => ui.text(640, 560 - 32 * (messages.length - 1 - i), m.text, { size: 24, center: true }));
    const s = items.join('\u0001');
    if (s !== drawn) { drawn = s; $.draw(items); }
    items = [];
}

// ================================================================ events
const EVENTS = {
    frame: 'every frame of play: (seconds since the last)', draw: 'every frame, in menus too', level: 'another level: (its name)',
    state: 'playing, paused, other: (new, old)', enemy: 'an enemy begins to act: (enemy)', pad: 'the buttons on their way to the game, to be changed: (pad)',
    damage: 'before someone is hurt: ({target, amount, cancel}), amount and cancel can be changed', kill: 'someone died of damage: (target)', stop: 'the mod ends',
};
let damage_watched = false;
function watch_damage() {                                         // the engine's own hook: it stays when the mod goes
    if (damage_watched) return;
    const was = current;
    current = null;
    try {
        hook('actor_hurt', (orig, actor, amount) => {
            let target = actor === kratos.address ? kratos : null;
            if (!target) for (const e of enemies.values()) if (e.c.address === actor) target = e.c;
            if (!target) return orig();
            const e = { target, amount, cancel: false }, before = target.health;
            emit('damage', e);
            if (e.cancel) return 0;
            const r = orig(actor, e.amount);
            if (before > 0 && target.health <= 0) emit('kill', target);
            return r;
        });
        damage_watched = true;
    } finally { current = was; }
}

// ================================================================ the frame
Object.assign(world, { game, kratos, mem, fn, addr, virtual, hook, on, wait, every, input, ui, Creature });
read_names();
for (const [k, n] of Object.entries({ player: 'g_player_obj', statics: 'g_game_statics', flow: 'g_0053b060', levels: 'g_level_system', lists: 'g_script_entity_lists', classes: 'g_006cffd0',
    hero: 'g_hero_statics', video: 'g_video', ai1: 'g_00535134', fsm: 'g_00698648', time: 'g_time_scale', camera: 'g_hero_cam' })) g[k] = addr(n);
watch_enemies();
watch_pad();
$.log('mod engine ready: ' + names.size + ' names of the game known. F4 in the game: the mods');
let state = 'other', level = '';

return function () {
    const t = $.now();
    dt = Math.min(0.1, t - now);
    now = t;
    frame++;
    if (frame % 30 === 1) {
        look_for_mods();
        const c = $.command();
        if (c !== undefined) { try { const r = (0, eval)(c); $.log('> ' + c.trim() + (r === undefined ? '' : '\n' + show(r))); } catch (e) { $.log('> ' + c.trim() + '\nERROR ' + (e && e.message || e)); } }
        for (const m of mods.values()) if (m.on) keep_data(m);
    }
    keys_frame();
    const s = game.state;
    if (s !== state) { const was = state; state = s; emit('state', s, was); }
    if (game.playing) {
        if (frame % 30 === 2) for (const [ai, e] of enemies) if (frame - e.seen > 60) enemies.delete(ai);     // gone, or asleep
        const l = game.level;
        if (l !== level) { level = l; emit('level', l); }
        if (slow !== 1) { mem.f32(g.time, slow); mem.f32(g.time + 4, 1); }
        run_timers();
        run_spawns();
        emit('frame', dt);
    } else for (const e of enemies.values()) e.seen = frame;      // (nobody thinks in a menu)
    emit('draw');
    panel();
    draw_frame();
    cost += (($.now() - t) * 1000 - cost) * 0.03;
};
})(this)
