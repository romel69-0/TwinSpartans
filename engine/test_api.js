// Checks api.js outside the game: node test_api.js <gow1.exe>. A pretend `$` with the exe's real names; every name api.js
// uses must exist once and take the arguments it is called with; hooks, timers, mods and errors must behave.
const fs = require('fs'), vm = require('vm'), path = require('path'), assert = require('assert');
const b = fs.readFileSync(process.argv[2]), pe = b.readUInt32LE(60), base = b.readBigUInt64LE(pe + 48), sections = [];
const at = b.readUInt32LE(pe + 12), count = b.readUInt32LE(pe + 16), strings = at + 18 * count;
for (let i = 0, p = pe + 24 + b.readUInt16LE(pe + 20); i < b.readUInt16LE(pe + 6); i++, p += 40) sections.push(b.readUInt32LE(p + 12));
const text = p => b.toString('latin1', p, b.indexOf(0, p));
let symbols = '';
for (let i = 0; i < count; i++) {
    const p = at + 18 * i, sec = b.readInt16LE(p + 12);
    if (sec > 0) symbols += (Number(base) + sections[sec - 1] + b.readUInt32LE(p + 8)).toString(16) + ' ' + (b.readUInt32LE(p) ? b.toString('latin1', p, p + 8).replace(/\0+$/, '') : text(strings + b.readUInt32LE(p + 4))) + '\n';
    i += b[p + 17];
}
const files = { 'functions.txt': fs.readFileSync(path.join(__dirname, '../GoW1-ModEngine/functions.txt'), 'utf8') }, memory = {}, hooked = {}, log = [], calls = [];
let time = 0, listing = '', originals = [];
const world = { $: {
    log: t => log.push(t), symbols: () => symbols, now: () => time, key: () => false, draw() {}, alloc: () => 0x5000, command() {},
    read: (a, k) => k === 't' ? '' : memory[a] || 0, write: (a, k, v) => { memory[a] = v; },
    call: (a, args, ret, list) => { assert.equal(args.length, list.length); calls.push(a); return 0; },
    hook: (a, args, ret, f) => { if (f) hooked[a] = { args, ret, f }; else delete hooked[a]; },
    orig: (id, args) => { originals.push(args); return 7; },
    load: p => files[p], save: (p, t) => { files[p] = t; return true; }, mods: () => listing,
    run: (t, n) => vm.runInContext(t, world, n) } };
vm.createContext(world);
const source = fs.readFileSync(path.join(__dirname, 'api.js'), 'utf8'), tick = vm.runInContext(source, world, 'api.js');
const frames = n => { while (n--) { time += 1 / 60; tick(); } };

// every function api.js calls by name: there, and with as many arguments as the call has
for (const m of source.matchAll(/\bfn\('([\w:]+)'\)\(/g)) {
    let depth = 1, n = 0, some = false, i = m.index + m[0].length;
    for (; depth; i++) { const c = source[i]; if ('([{'.includes(c)) depth++; else if (')]}'.includes(c)) depth--; else if (c === ',' && depth === 1) n++; if (depth && c !== ' ') some = true; }
    const f = world.fn(m[1]);
    assert.equal(f.args.length, some ? n + 1 : 0, m[1] + ' takes (' + f.args + ')');
    console.log(m[1].padEnd(30), (f.args || '-').padEnd(10), f.ret);
}
for (const n of ['actor_hurt', 'enemy_ai_think', 'enemy_ai_destruct']) console.log(n.padEnd(30), world.fn(n).args.padEnd(10), world.fn(n).ret);

// a mod: starts, hooks, makes mistakes and is stopped; everything of it goes
const hurt = world.fn('creature_kill').address;
files['mods\\a.js'] = "hook('creature_kill', (orig, c) => { orig(c + 1); return 5; }); hook('creature_kill', (orig, c) => { if (c === 9) throw new Error('no'); return orig(); }); on('draw', () => { mod.data.n = (mod.data.n || 0) + 1; });";
listing = '1 a.js\n';
frames(31);
assert.equal(hooked[hurt].f(1, 4), 5);
assert.deepEqual(originals.map(a => a && Array.from(a)), [[5]]);
assert.equal(hooked[hurt].f(1, 9), 5);                            // the mistake did not stop the others
assert(log.some(l => l.includes('[a] ERROR') && l.includes('no')));
for (let i = 0; i < 25 && hooked[hurt]; i++) hooked[hurt].f(1, 9);
assert(!hooked[hurt] && log.some(l => l.includes('stopped after 20')));
frames(31);
assert(JSON.parse(files['data\\a.json']).data.n > 5);
files['mods\\a.js'] = 'let x = ;'; listing = '2 a.js\n'; frames(31);
assert(log.some(l => l.includes('SyntaxError')));
assert.throws(() => world.fn('nothing_here'), /nothing named/);
assert.throws(() => world.fn('name_hash'), /is the name of 2/);
console.log('all right');
