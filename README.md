# Valve32

**Play Valve's 32-bit Mac games on Apple Silicon.** One free app installs and starts
Counter-Strike, Half-Life, Portal, Team Fortress 2 and other games whose Mac versions stopped
working when macOS dropped 32-bit programs. It runs the original Mac versions, and makes their
slowest parts much faster.

**Download:** [latest release](https://github.com/vakesz/Valve32-MacOS/releases/latest)

<img src="docs/images/hub.png" alt="Valve32 with the list of games on the left and Counter-Strike 1.6 selected, ready to play" width="900">

> [!WARNING]
> **Play on VAC servers at your own risk.** Valve32 changes the running game's code in memory. It
> does not change the game's files, and it does not hide anything from anti-cheat or change it. VAC
> may still treat this as tampering, and a VAC ban is permanent. Nobody has shown that it is safe.

This is an independent project, not made or endorsed by Valve or Apple. It includes no games:
they come from Steam, which checks that you own them.

## What you need

- A Mac with macOS 15 or newer. It is tested on an M1 Pro with macOS 27. The app also contains
  code for Intel Macs, which is not tested.
- [Steam](https://store.steampowered.com/about/), and the games in your library.
- Rosetta 2, on Apple Silicon. If it is missing, the app offers to install it.

## Quick start

1. **Download** `Valve32-<version>.app.zip` from the
   [latest release](https://github.com/vakesz/Valve32-MacOS/releases/latest) and unzip it.
2. **Move** **Valve32.app** to your **Applications** folder.
3. **Allow it once.** The app is not notarized by Apple, so macOS blocks it after a download. In
   Terminal, run:

   ```sh
   xattr -dr com.apple.quarantine /Applications/Valve32.app
   ```

   Or try to open it, then choose **Open Anyway** in **System Settings > Privacy & Security**.
4. **Open it, pick a game** and click **Install**. Steam downloads it in the background; the app shows how far
   it is. If Steam is not running, the app starts it.
5. **Play.**

## Games

<!-- games: made by scripts/check-games.py --write -->
| Game | Tested | FPS on an M1 Pro |
|---|---|---|
| Counter-Strike 1.6 | Plays online and on your own server | 650 to 960 |
| Counter-Strike: Condition Zero | Every map starts, plays on your own server | 670 |
| Counter-Strike: Condition Zero Deleted Scenes | Every map runs | 385 to 825 |
| Counter-Strike: Source \* | Plays online and on your own server | 85 to 140 |
| Day of Defeat | Every map starts, plays on your own server | 740 |
| Day of Defeat: Source \* | Every map runs on your own server | 115 to 135 |
| Deathmatch Classic | Every map starts, plays on your own server | 1235 |
| Half-Life | The whole single-player game | 760 or more |
| Half-Life: Blue Shift | Every map runs | 505 to 960 |
| Half-Life: Opposing Force | Every map runs | 765 to 910 |
| Half-Life: Source | Every map runs | 365 to 535 |
| Half-Life Deathmatch: Source \* | Every map runs on your own server | 260 to 405 |
| Half-Life 2 | The whole campaign runs | 200 to 560 |
| Half-Life 2: Episode One | The whole campaign runs | 260 to 560 |
| Half-Life 2: Episode Two | The whole campaign runs | 260 to 560 |
| Half-Life 2: Lost Coast | Runs | 355 |
| Half-Life 2: Deathmatch \* | Every map runs on your own server | 225 to 295 |
| Left 4 Dead | Every map runs, joining other servers is not tested | 110 to 275 |
| Left 4 Dead 2 | Every map runs, joining other servers is not tested | 70 to 270 |
| Portal | The whole game runs | 305 to 485 |
| Portal 2 | Every map runs, co-op in replays only | 110 to 280 |
| Ricochet | Every map starts, plays on your own server | 1405 |
| Team Fortress Classic | Every map starts, plays on your own server | 1150 |
| Team Fortress 2 \* | Plays online and on your own server | 85 to 105 |
<!-- /games -->

\* Needs older files than those Steam installs. The app fetches them from Steam when you
click **Get Older Files**: 4.3 GB, once for all of these games.

Measured with V-Sync off, in a window: 1024x768 for the games made with GoldSrc (Counter-Strike 1.6,
Half-Life and the like), 1280x720 for those made with Source. Game controllers and voice chat are not
tested.

![A match on de_nuke in Counter-Strike 1.6, played back at 645 FPS](docs/images/cs16-nuke.jpg)

## What the app does

- **Installs and removes** games through Steam, without its dialogs and extra icons.
- **Shows** whether Steam is running and signed in, what is installed and how far a download is.
- **Options for each game:** full screen or a window size, no intro video, Steam's overlay, and
  arguments of your own.
- **Shortcuts:** the menu with the three dots makes one for the desktop, if you want it.
- **Problem reports:** a zip with the game's log, without your name and Steam number.
- **Updates:** it tells you when a new version is out. You can turn that off in Settings.

## Common questions

**How do I get more FPS?** Turn V-Sync off in the game's video settings. Counter-Strike 1.6,
Half-Life and the other GoldSrc games also limit themselves to 72 or 100 FPS: type
`fps_override 1` and `fps_max 1000` into the console.

**Can I use Steam's overlay?** Yes. Turn on **Steam overlay in the game** in the game's options and
press the overlay key set in Steam (**Settings > In Game**) while you play. It is tested with Counter-Strike 1.6 and
Counter-Strike: Source.

**Which network settings does it use?** The first time you start an online game, the app writes
settings made for it to `valve32_network.cfg` in the game's folder. After that the file is yours, and
lines in your own `autoexec.cfg` or `userconfig.cfg` win. The values and reasons are in
[docs/games.md](docs/games.md#network-settings).

**Counter-Strike: Source says my version is old.** Its servers were updated. Choose **Update Version
Number** in the game's menu.

**Something went wrong.** Choose **Game > Report a Problem…**. The app saves the report, shows it in
Finder and opens an issue form, where you add it.

**How do I remove it?** Move Valve32.app to the Trash. Its options are in
`~/Library/Application Support/Valve32` and its logs in `~/Library/Logs/Valve32`. The games stay in Steam.

## How it works

Valve32 loads the 32-bit game into a 64-bit program and runs its code with Rosetta 2. When the game
calls macOS, Valve32 translates the call for today's system. It also replaces slow code in memory with
faster code. Movement, hits and network code give exactly the same results as the original.

## Development

```sh
git clone https://github.com/vakesz/Valve32-MacOS.git
cd Valve32-MacOS
scripts/get-llvm.sh && scripts/get-ld64.sh   # once: the C++ runtime's sources and a 32-bit linker
make app                                     # build/Valve32.app
make check
```

| Folder | Holds |
|---|---|
| `src/hub` | The app, its library and the developer command |
| `src/engine` | The program that runs 32-bit code |
| `src/patches` | Faster and corrected code for single games |
| `src/guest` | 32-bit libraries the games use |
| `config` | The list of games, and shader lists |
| `tests`, `tools`, `scripts` | Parity tests, generators and benchmarks, build steps |

More in [building](docs/building.md), [the engine](docs/engine.md), [the games](docs/games.md),
[the app](docs/hub-app.md), [testing](docs/testing.md) and
[contributing](.github/CONTRIBUTING.md).

## License and credits

Valve32 is based on [mac32](https://github.com/Shagulka/mac32) by Boris Khesin, and
[Claude](https://claude.com/claude-code) (Anthropic) contributed to it. It is licensed under the
[GNU General Public License, version 3 or later](LICENSE); see [NOTICE](NOTICE). Parts from other
projects and their licenses are listed in [third_party/README.md](third_party/README.md).

Counter-Strike, Half-Life, Left 4 Dead, Portal, Team Fortress and Steam are trademarks of Valve
Corporation. Mac and macOS are trademarks of Apple Inc.
