# GoW1 Mod Engine

Runs JavaScript mods inside God of War 1 (the PC port, gow1.exe). A mod is one text file. Save it while the game
runs and it starts again at once. A mod can read and change the game's memory, call the game's own functions (about
12,000, by name), run code in place of them, change the buttons, draw on the screen and add options to a panel.

It is separate from the mod loader and changes none of its files, nor the game's.

## Start

1. Open `GoW1-ModEngine.exe` and press **Start game**. If the game already runs (from the mod loader too), the button
   says **Add to running game**.
2. In the game, **F4** opens the mods: on/off and their options. Arrow keys or the d-pad, Enter or cross.
3. **New mod** makes a file in the `mods` folder and opens it. Mistakes are shown in the window with their line.

The **Command** line runs one line of code at once and shows the result: `kratos.pos`, `game.spawn('Minotaur 1')`.

A mod is `mods\name.js` or `mods\name\main.js`. A mod that fails 20 times is stopped; a loop that never ends is stopped
after 8 seconds. Neither ends the game. Writing to a wrong address or calling a function with wrong values can.

## A first mod

```js
const amount = mod.option('Health', { value: 10, min: 1, max: 100, step: 1 });

on('frame', dt => {
    if (input.pressed('H')) {
        kratos.heal(amount.value);
        ui.message('Healed ' + amount.value);
    }
});
```

## Kratos and the enemies

| | |
|---|---|
| `kratos.health`, `.maxHealth`, `.magic`, `.maxMagic`, `.rage`, `.orbs` | read or set (`maxMagic` only read) |
| `kratos.pos`, `.velocity`, `.forward`, `.scale` | `[x, height, z]`. Kratos is about 36 high |
| `kratos.teleport(x, y, z)`, `.heal(n)`, `.hurt(n)`, `.kill()`, `.distanceTo(enemy)` | `heal()` alone: full |
| `kratos.give('zeus', 3)` | `blades`, `poseidon`, `medusa`, `zeus`, `hades`, `artemis` with a level; `trident`, `gorgonEye`, `phoenixFeather` |
| `game.enemies()` | the living ones near enough to act. Each has the same things as Kratos except magic, rage, orbs, give |
| `enemy.valid` | false once it is gone; ask before using one kept from an earlier frame |

## The game

| | |
|---|---|
| `game.spawn('Minotaur 1', {distance: 60, side: 0, pos: [x, y, z], done: ok => {}})` | in front of Kratos, or at `pos`. `game.enemyTypes` has the names. A level holds four kinds of enemy files at a time; a fifth is refused, and the log says which are there |
| `game.timeScale = 0.3` | slow motion; 1 is normal |
| `game.state`, `game.playing`, `game.level` | `'playing'`, `'paused'`, `'other'`; the level's file name |
| `game.toScreen([x, y, z])` | the place on the screen for `ui`, or null |
| `game.frame`, `game.dt`, `game.cost` | frame number, seconds since the last, milliseconds the mods take |

## When things happen

```js
on('damage', hit => { if (hit.target === kratos) hit.amount /= 2; });     // also hit.cancel = true
on('pad', p => { p.lx = -p.lx; });                                        // change the buttons before the game sees them
wait(2, () => ui.message('two seconds later'));
every(10, () => kratos.heal(5));
```

Events: `frame` (only in play), `draw` (always), `level` (name), `state` (new, old), `enemy` (one begins to act),
`damage`, `kill` (target), `pad`, `stop` (the mod ends: put back what you changed). Hooks, timers, events and messages
of a mod are taken away for you. Timers count only in play. `on`, `wait`, `every` and `hook` give back a function that ends them.

## Keys, pad, screen

- `input.down('H')`, `input.pressed('H')` (only the first frame): letters, digits, `F1`-`F12`, `NUM0`-`NUM9`, `SPACE`,
  `ENTER`, `SHIFT`, `CTRL`, `ALT`, `TAB`, `LEFT`, `UP`... Taken: F1-F3 the port, F4 this panel, F5-F9 mod loader, F11 full screen.
- `input.pad('cross')`, `input.padPressed('cross')`: `cross circle square triangle l1 r1 l2 r2 l3 r3 up down left right
  start select`; sticks `lx ly rx ry` from -1 to 1. `on('pad', ...)` gets the same names.
- `ui.text(x, y, 'text', {size: 22, color: 0xffffff, center: true})`, `ui.box(x, y, w, h, color)`,
  `ui.bar(x, y, w, h, part, color)`: each frame again, on a picture of 1280 x 720. `ui.message('text', seconds)`: once.

## Keeping and choosing

- `mod.data`: an object of your own, kept between runs (numbers, texts, lists).
- `mod.option('Name', {value: 1, min: 0, max: 5, step: 0.5})`, `{value: true}`, `{value: 'a', choices: ['a', 'b']}`,
  `{press: () => {}}`: a line in the F4 panel; read it as `.value`. `change: v => {}` is called when it is changed.
- `log('anything', value)` writes to the window.

## Any function of the game

`functions.txt` lists them: name and what they give back (`p` address, `u` whole number, `f` fraction, `v` nothing). `game.find('orbs')` searches in the command line.

```js
fn('player_give_orbs')(mem.u32(addr('g_player_obj')), 50, 0);             // call it

hook('actor_hurt', (orig, actor, amount) => {                             // run in its place
    log('hurt', amount);
    return orig(actor, amount * 2);                                       // orig() alone: as it was called
});
```

- Two with the same name: use the long one, `fn('engine::name_hash')`. Wrong number of values: the error says how many.
- Letters in errors: `p` address, `u`/`i` whole number, `h`/`s`/`b` short ones, `f` number with a fraction, `v` nothing.
  When the engine can't know them: `hook(name, f, {args: 'pf', ret: 'u'})`.
- A text or a list given for an address is put into memory for the call: `fn('actor_set_xform')(kratos.address, sixteenNumbers)`.
- `addr('g_player_obj')` is where a global variable lies. `mem.u32(address)` reads, `mem.u32(address, 5)` writes; also
  `s32 u16 s16 u8 f32 text vec pointer`. `mem.alloc(bytes)` gives memory the game can use too. The game's numbers are in
  the PS3's byte order; `mem` takes care of it.
- `virtual(object, index, 'pf', 'u')` is a function from an object's table, called with the object first.
- Some very short functions can't be hooked; the error says so. Code of mods runs on the game's own thread only.

## When the port is updated

Functions are found by name, so most mods go on working. If the log says the engine doesn't know the gow1.exe, it
needs a new version.
