TwinSpartans: mod loader, online co-op and ray tracing for God of War 1 and 2
============================================================================
Version @VERSION@, for God of War Collection PC v0.1.17 and v0.1.10

A mod loader for the PC port of God of War and God of War II, with ray traced light and a set of mods built in.
Your game files are never changed. This download has no game files in it: you need the PC port and your own copy of the game.


What you need
-------------
- Windows 10 or 11, 64 bit.
- God of War Collection PC v0.1.17 or v0.1.10 (https://github.com/Supermedo/gowc-pc). With another version most of the
  mods turn themselves off. If the port offers an update, the mods may stop working until there is a new version of them.
- Your own game copy. File mods need it as a folder, not as an .iso.
- For ray tracing: a card with hardware ray tracing (RTX 2000 or newer, RX 6000 or newer). Tested on an RTX 4060 laptop only.
  Other cards get simpler light effects.


Install
-------
1. Unpack the whole zip into a folder of its own, for example D:\GoW-Mods. Not into the game's folder.
2. Start the port once without mods, so it knows where your game copy is.
3. Start GoW-ModLoader.exe and pick the tab of your game. The first time it asks for gow1.exe or gow2.exe: pick the one in the
   port's folder.
4. Tick what you want and press Play.
5. In the game press F1 and set Upscaler to FSR or DLSS. The new graphics need it.

Windows may warn about an unknown program, because these files are not signed. Some antivirus programs dislike mod loaders:
this one starts the game and loads gowc_modhook.dll into it.

Uninstall: delete the folder. Playing without mods: start the port as usual.


What is in it
-------------
Both games:
- Modern graphics and ray tracing (EXPERIMENTAL): real light from sun, moon, sky, torches, fires and magic, with shadows, bounced light and
  reflections. Each area of the games has its own light, moon or sun, brightness and torch strength.
- Time of day (off at first): any hour, or a running day and night with sun, moon and stars. Outside and in rooms that light from
  outside gets into. Also an eclipse at 17:00 and a red moon at night, every third day of a running clock. See F5.
- Lightning with shadows and thunder, over the ship (God of War 1) and in the fight with Zeus (God of War II).
  WARNING: this is flashing light. If that can harm you, turn "Lightning" off in the F5 menu or set storm=0 in both graphics.ini files.
- Skip cutscenes: cross, circle, square or triangle ends any film.
- Level select, enemy spawner, give item (see Keys).
- Mod loader for your own file mods.
- Loading of HD textures (.dds files in a folder named textures, in GoW1-ModLoader or GoW2-ModLoader). No textures are included.
God of War II:
- Costume: choose what Kratos wears, from the costumes on your own disc.
God of War 1:
- Online co-op (EXPERIMENTAL): two players, each on an own PC, go through the story together. See below.
- Script mods (folder GoW1-ModEngine): enemy health bars, slow motion, damage and healing. You can write your own in
  JavaScript, see GUIDE.md there.


Keys
----
F5                 graphics menu (pad: hold L3 + R3 for one second)
F6                 new graphics off / on, to compare
F10                online co-op (God of War 1, when ticked in the loader)
F7                 photo, saved in the photos folder of the loader (while playing)
In the pause menu:
F8 or L3 + R3      level select
F9 or L1 + R1      enemy spawner
F7 or L2 + R2      give item
Hold the pad buttons for one second. In God of War II these menus also open from the Power Up screen.
Script mods of God of War 1: F4 opens their menu, B is slow motion.

Items you give yourself are saved with your game and can unlock trophies. Use another save slot to keep your normal progress.


Online co-op for God of War 1 (experimental, off by default)
------------------------------------------------------------
Two players go through the story together over the internet. Each needs an own copy of the game, the PC port, this mod
loader in the same version, and "Online co-op" ticked.
1. Player 1 starts the game, loads a save or a new game, presses F10, then 1. A code is copied by itself: paste it to your
   friend in a chat (Ctrl+V). You can play on meanwhile.
2. Player 2 copies that code and goes to the game. The game sees the code and asks: press 2 to join. It then takes player 2 to
   player 1's place with player 2's own health, magic and orbs, or player 1's after a start from the main menu.
3. Only if player 1's router blocks strangers: after ten seconds player 2's game says "One more step" and copies a code for
   player 1. Player 2 pastes it in the chat, player 1 copies it. Nothing to press, the rest happens by itself.
Next time no code is needed: both press F10, then 3 ("Play with your last friend again"). If an internet address has changed
since, do it with a new code.
F10, then 3 also brings you to your friend while you play together, also when one of you is levels ahead. After a death you come
back beside your friend. F10, then 4 leaves; both games go on alone.
- Shared: both Kratoses with their blades and magic, enemies and bosses with their health, all damage, the doors, switches and scenes that Kratos sets off by walking there.
  Your own: camera, health, orbs, upgrades, chests, menus and saves. Pausing stops only your game.
- Not shared yet: things you push or pull. Of the bosses only the last fights of the story were tested. If something looks different for you two, use F10, then 3.
- Both should have the same mods ticked. Turn added levels (Snow Level and others) off for co-op.
- During a story film your friend's Kratos stands still. Going to your friend waits until the film is over.
- Going to your friend changes your place in the story, so save in another slot before if you want to keep your own.
- While co-op is ticked, the game looks whether a co-op code is in the clipboard. It keeps and sends nothing else from it.
- coop_friend.txt in the GoW1-ModLoader folder holds your last friend's internet address for "again". Delete it if you like.
- The join code holds the internet address and the local address of your PC. Give it only to people you trust.
- Hosting asks a Google server (stun.l.google.com) for your internet address and asks your router to open one UDP port
  (27960 to 27969) until you leave. Windows may ask once if gow1.exe may use the network: allow it, or it can't connect.
- coop.log in this folder says what happened.
- Both players may have different versions of the PC port (v0.1.17 and v0.1.10 were tested together). Some routers may block the
  connection.


Script mods (God of War 1)
--------------------------
Start the game with GoW-ModLoader.exe, then open GoW1-ModEngine\GoW1-ModEngine.exe and press "Add to running game". Or press
"Start game" there to play with the script mods alone.


Too slow, too dark, too bright?
-------------------------------
- Press F5 in the game. "Ray tracing quality" has four steps: low is the fastest.
- The rows "This area: ..." change the light of the place you stand in. "Keep for this place" saves it.
- Or change graphics.ini in GoW1-ModLoader or GoW2-ModLoader. Saved changes show at once in the running game:
    quality=2          faster (1 to 4)
    resolution=0.5     faster, less sharp (0.5 to 1)
    preset=1           closer to the original look (1 Faithful, 2 Remaster, 3 Cinematic)
    areas=0            one light for the whole game instead of one per area
    steady=1           fewer light rays while the graphics card falls behind (0 never)
    hour=0             the story's own time of day, else the hour (24 is midnight)
    day_minutes=0      how many minutes a whole day takes (0: the hour stands still)
    omens=1            eclipse and red moon: 0 never, 1 every third day, 2 every day
    storm=1            lightning: 0 none, 1 ship and Zeus, 2 everywhere


Your own file mods
------------------
Press "Open mods folder", make a folder for the mod and put its files in. A file replaces the game file of the same name, for
example mods\MyMod\r_perm.wad_ps3. If two mods have the same file, the lower one in the list wins. Close the game before you
change mods. Files must come from the PS3 version. tools\psarc.py (Python 3) lists and extracts the files of your own copy.


Known limits
------------
- This is an early version. The light was set by a program for all areas and corrected from pictures in most areas of God of
  War 1. In God of War II it is a first version, so some places may be too dark or too bright.
- Some levels are parts of bigger ones and look empty when you start them from the level select.
- Heavy scenes can fall under 40 frames a second on an RTX 4060 laptop.


If something goes wrong
-----------------------
Look at modloader.log in GoW1-ModLoader or GoW2-ModLoader: it says what was loaded and what was turned off, and why.
Send that file along when you report a problem. It can contain your Windows user name in folder names.
No new graphics? Check F1: Upscaler must be FSR or DLSS. Then check the port's version (v0.1.17 or v0.1.10).


Credits
-------
- The PC port: Supermedo, https://github.com/Supermedo/gowc-pc
- Film colours: AgX by Troy Sobotka; the curve follows the short version by Benjamin Wrensch (see LICENSES.txt).
- Sharpening after the idea of AMD FidelityFX CAS. Noise removal after SVGF (Schied and others, 2017).
- Made with the help of AI (Claude by Anthropic).

A fan project. Not made by or connected to Sony, Santa Monica Studio, Bluepoint Games or the makers of the port.
God of War is a trademark of Sony Interactive Entertainment.
