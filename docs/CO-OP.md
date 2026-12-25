# Online co-op for God of War 1

Experimental, and off until you tick **Online co-op** in the loader.

Each player needs an own copy of the game, the PC port and the same version of TwinSpartans. The port may be v0.1.17 for one player
and v0.1.10 for the other. Have the same mods ticked.

## Join

1. **Player 1** loads a save or starts a new game, presses **F10**, then **1**. A code is copied: paste it to your friend in a chat.
2. **Player 2** copies the code and goes to the game. The game sees it and asks: press **2** to join.
3. **Only if player 1's router blocks strangers:** after ten seconds player 2's game copies a second code. Player 2 pastes it in the
   chat and player 1 copies it. The rest happens by itself.

Next time both press **F10**, then **3**. No new code is needed unless an internet address has changed.

| F10, then | |
|---|---|
| 1 | Host |
| 2 | Join |
| 3 | Go to your friend, or play with your last friend again |
| 4 | Leave. Both games go on alone |

After a death you come back beside your friend.

## What is shared

| Shared | Your own | Not shared yet |
|---|---|---|
| Both Kratoses, their blades and magic | Camera, health, magic, orbs | Things you push or pull |
| Enemies and bosses with their health | Upgrades and chests | |
| All damage | Menus and saves | |
| Doors, switches and scenes that Kratos sets off by walking there | Pausing stops only your game | |

Of the bosses, only the last fights of the story were tested. If something looks different for the two of you, press F10, then 3.
Going to your friend changes your place in the story, so save in another slot first if you want to keep yours.

## Privacy

- **The code holds your internet address** and your PC's address at home. Give it only to people you trust, never in a public chat.
- Hosting asks a Google server (stun.l.google.com) for your internet address and asks your router to open one UDP port
  (27960 to 27969) until you leave.
- While co-op is ticked, the game looks whether a co-op code is in the clipboard. It keeps and sends nothing else from it.
- `GoW1-ModLoader\coop_friend.txt` holds your last friend's address. Delete it whenever you like.

## It does not connect

- Windows may ask once if `gow1.exe` may use the network. Allow it.
- Both need the same TwinSpartans version.
- Let the other player host.
- `GoW1-ModLoader\coop.log` says what happened.
