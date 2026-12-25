<p align="center"><img src="docs/images/banner.jpg" alt="TwinSpartans: mod loader, online co-op and ray tracing for God of War 1 and 2"></p>

<h1 align="center">TwinSpartans</h1>

<p align="center"><b>Kratos never had help. Now he has you and a friend.</b><br>
Online story co-op, ray tracing and a full mod loader for the PC port of God of War 1 and 2.</p>

<p align="center"><a href="../../releases/latest"><b>Download</b></a> · <a href="#install">Install</a> · <a href="docs/CO-OP.md">Play co-op</a> · <a href="GoW1-ModEngine/GUIDE.md">Write a mod</a></p>

TwinSpartans works on top of [God of War Collection PC](https://github.com/Supermedo/gowc-pc). It never changes your game files,
and no game files are in this repository or its downloads. You need the port and your own copy of the game.

## Two Kratoses, one story

![Two players against Ares, and on the ship at the start](docs/images/coop.jpg)

Go through the story of God of War 1 together over the internet, each on your own PC. Press **F10**, send your friend the code,
and they appear beside you. You fight the same enemies and bosses, with the same health, and both of you deal real damage.

- No account and no server to rent: the two games talk directly to each other
- Your own camera, health, orbs, upgrades and saves
- Join in the middle of the game, and play with the same friend again without a new code

Co-op is **experimental**. [How it works, what is shared and what is not](docs/CO-OP.md)

## The old world in a new light

| The game's own light | TwinSpartans |
|---|---|
| ![The bridge to the temple in the original light](docs/images/before.jpg) | ![The same bridge with ray tracing](docs/images/after.jpg) |

<p align="center"><img src="docs/images/day.gif" alt="A whole day passes over the same place"></p>

- **Ray traced light (experimental)** from sun, moon, sky, torches, fires and magic, with shadows, bounced light and reflections
- **Day and night:** stop the clock at any hour or let it run, with an eclipse and a red moon
- **Hundreds of areas, each with its own light.** Press F5 to change the place you stand in and keep it
- Both games. F6 switches between old and new while you play

> [!IMPORTANT]
> **Turn on an upscaler: FSR or DLSS.** The ray tracing mod needs one to work well. Without it the new graphics may not show at all.
> Press **F1** in the game and set **Upscaler** to DLSS (NVIDIA RTX cards) or FSR (any card).

## Everything else in the box

![The loader window with its mods](docs/images/loader.jpg)

| | God of War 1 | God of War 2 |
|---|:---:|:---:|
| Load your own file mods, without touching the game | ✔ | ✔ |
| Ray tracing, day and night | ✔ | ✔ |
| Level select | ✔ | ✔ |
| Enemy spawner | ✔ | ✔ |
| Give weapons, magic and items | ✔ | ✔ |
| Skip any cutscene | ✔ | ✔ |
| Load HD textures (bring your own) | ✔ | ✔ |
| Online story co-op | ✔ | |
| JavaScript mods, reloaded while you play | ✔ | |
| Choose Kratos' costume | | ✔ |

## Install

1. Get [God of War Collection PC](https://github.com/Supermedo/gowc-pc) **v0.1.17 or v0.1.10** and start it once with your own game copy.
2. Download the zip from [Releases](../../releases/latest) and unpack it into a folder of its own, not into the game's folder.
3. Start `GoW-ModLoader.exe`, pick your game and choose `gow1.exe` or `gow2.exe` in the port's folder.
4. Tick what you want and press **Play**.
5. For the new graphics, press **F1** in the game and set **Upscaler** to FSR or DLSS.

You need Windows 10 or 11 (64 bit). Ray tracing needs an RTX 2000, RX 6000 or newer; other cards get simpler light.
It was tested on an RTX 4060 laptop only: about 60 frames a second in most places, under 40 in the heaviest.

The files are not signed, so Windows may warn you. The loader works by putting a DLL into the game it starts, which some
antivirus programs dislike. The full source is here, so you can [build it yourself](#build-it-yourself).

> [!WARNING]
> **Flashing lights.** Two places have lightning by default: the ship in God of War 1 and the fight with Zeus in God of War 2.
> Turn it off with "Lightning" in the F5 menu, or before you start with `storm=0` in both `graphics.ini` files.

### Keys

| Key | Pad | |
|---|---|---|
| F5 | hold L3 + R3 | Graphics menu |
| F6 | | New graphics on or off |
| F7 | | Photo |
| F10 | | Online co-op (God of War 1) |
| F4 | | Script mods (God of War 1) |
| **In the pause menu** | | |
| F8 | hold L3 + R3 | Level select |
| F9 | hold L1 + R1 | Enemy spawner |
| F7 | hold L2 + R2 | Give item |

Items you give yourself are saved with your game and can unlock trophies. Use another save slot to keep your normal progress.
The [full manual](docs/README.txt) has every setting.

## Make your own mods

**Replace files.** Put them in `mods\YourMod\`, tick the mod and play. If two mods bring the same file, the lower one in the list wins.
`tools\psarc.py` takes files out of your own game copy.

**Write scripts for God of War 1.** A mod is one JavaScript file. Save it while the game runs, and it starts again at once.
This is a whole mod, health bars above every enemy:

```js
on('frame', () => {
    for (const enemy of game.enemies()) {
        const [x, y, z] = enemy.pos, at = game.toScreen([x, y + 40, z]);
        if (at) ui.bar(at[0] - 40, at[1], 80, 6, enemy.health / enemy.maxHealth, 0xc82814);
    }
});
```

You can spawn enemies, slow time, change damage, draw on the screen, and call or replace about 12,000 of the game's own functions
by name. Start with the [guide](GoW1-ModEngine/GUIDE.md) and the [examples](GoW1-ModEngine/mods).

**Change TwinSpartans itself.** Where things are:

| Folder | What |
|---|---|
| `src/` | Loader window (C#) and the DLL with menus, graphics and file mods (C, C++) |
| `coop/src/` | Online co-op: connection, shared enemies, the second Kratos |
| `engine/` | JavaScript engine |
| `GoW1-ModLoader/*.hlsl` | Shaders. The game compiles `graphics.hlsl` itself when it starts |
| `GoW?-ModLoader/areas.ini` | The light of every area, plain text. An easy first contribution |

### Build it yourself

You need Visual Studio with C++ and `dxc` from the DirectX Shader Compiler on your PATH. Then:

```
build.bat
python tools\release.py
```

The finished zip is in `release\`.

## Help wanted

- **Co-op testers.** Most bosses, and connections between many different routers, are still untried
- **Other graphics cards**, above all AMD and Intel
- **Lighting in God of War 2.** It is a first automatic version, so some places are too dark or too bright
- **Script mods.** Made one? Open an issue or pull request to show it

Found a bug? [Open an issue](../../issues) and add `modloader.log` or `coop.log`. Look through them first: `modloader.log` can
contain your Windows user name.

## Credits

- [Supermedo](https://github.com/Supermedo/gowc-pc) for the PC port that makes all of this possible
- AgX film colours by Troy Sobotka, after the short version by Benjamin Wrensch ([licence](LICENSES.txt))
- Sharpening after the idea of AMD FidelityFX CAS, noise removal after SVGF (Schied and others, 2017)
- Made with the help of AI (Claude by Anthropic)

A fan project, not made by or connected to Sony, Santa Monica Studio, Bluepoint Games or the makers of the port.
God of War is a trademark of Sony Interactive Entertainment. Please support the official games.
