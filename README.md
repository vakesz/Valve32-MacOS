# mac32

Play the original 32-bit Mac versions of **Counter-Strike**, **Half-Life** and
**Team Fortress 2** on current macOS, Apple Silicon included.

macOS stopped running 32-bit apps with Catalina in 2019. mac32 runs them again, and
makes the slowest parts of these games much faster.

![A match on de_nuke, played back at 645 FPS](docs/images/cs16-nuke.jpg)

## Supported games

| Game | State | FPS on an M1 Pro |
|---|---|---|
| Counter-Strike 1.6 | Plays online and on your own server | 650 to 960 |
| Counter-Strike: Condition Zero | Every map starts, plays on your own server | 670 |
| Counter-Strike: Condition Zero Deleted Scenes | Every map runs | 385 to 825 |
| Counter-Strike: Source | Plays, needs an [older set of files](docs/internals.md#counter-strike-source) | 85 to 140 |
| Day of Defeat | Every map starts, plays on your own server | 740 |
| Day of Defeat: Source | Every map runs on your own server, needs [older shader files](docs/internals.md#the-source-multiplayer-games) | 115 to 135 |
| Deathmatch Classic | Every map starts, plays on your own server | 1235 |
| Half-Life | The whole single-player game | 760 or more |
| Half-Life: Blue Shift | Every map runs | 505 to 960 |
| Half-Life: Opposing Force | Every map runs | 765 to 910 |
| Half-Life: Source | Every map runs | 365 to 535 |
| Half-Life Deathmatch: Source | Every map runs on your own server, needs [older shader files](docs/internals.md#the-source-multiplayer-games) | 260 to 405 |
| Half-Life 2 | The whole campaign runs | 200 to 560 |
| Half-Life 2: Episode One, Episode Two | The whole campaign runs | 260 to 560 |
| Half-Life 2: Lost Coast | Runs | 355 |
| Half-Life 2: Deathmatch | Every map runs on your own server, needs [older shader files](docs/internals.md#the-source-multiplayer-games) | 225 to 295 |
| Left 4 Dead | Every map runs, joining other servers is not tested | 110 to 275 |
| Left 4 Dead 2 | Every map runs, joining other servers is not tested | 70 to 270 |
| Portal | The whole game runs | 305 to 485 |
| Portal 2 | Every map runs, co-op in replays only | 110 to 280 |
| Ricochet | Every map starts, plays on your own server | 1405 |
| Team Fortress Classic | Every map starts, plays on your own server | 1150 |
| Team Fortress 2 | Plays, needs [older shader files](docs/internals.md#team-fortress-2) | 85 to 105 |

Other 32-bit Mac games may start too, but are not tested.

Measured with V-Sync off, in a window: 1024x768 for the games in Steam's
`Half-Life` folder (see [Play](#play)), 1280x720 for the others.

Game controllers and voice chat input are not tested yet.

## Read this before playing on VAC servers

mac32 changes the running game's code in memory. It does not change the game's files,
and it does not hide anything from anti-cheat or change it. VAC may still treat this
as tampering, and a VAC ban is permanent. Nobody has shown that it is safe, so play on
VAC servers at your own risk.

## Install

You need:

- a Mac with macOS 15 or newer (tested on macOS 27 only)
- Rosetta 2, on Apple Silicon: `softwareupdate --install-rosetta`
- Steam, with the game installed

Then:

1. Download the zip of the [latest build](https://github.com/vakesz/mac32/releases/tag/latest)
   and unzip it.
2. Move `Mac32.app` to Applications.
3. Open it. macOS blocks it the first time, because it is not notarized by Apple:
   choose **Open Anyway** in System Settings > Privacy & Security.
4. Put the `mac32` command on your PATH:

   ```bash
   sudo mkdir -p /usr/local/bin
   sudo ln -sf /Applications/Mac32.app/Contents/Resources/mac32 /usr/local/bin/mac32
   ```

## Play

Start Steam and log in. Then, for Counter-Strike 1.6:

```bash
MOD=cstrike mac32 run Half-Life
```

For Half-Life:

```bash
MOD=valve mac32 run Half-Life
```

Ten games are in Steam's `Half-Life` folder, which is why the name is the same. For the
others, change the value of `MOD`:

| Game | `MOD` |
|---|---|
| Counter-Strike: Condition Zero | `czero` |
| Counter-Strike: Condition Zero Deleted Scenes | `czeror` |
| Day of Defeat | `dod` |
| Deathmatch Classic | `dmc` |
| Half-Life: Blue Shift | `bshift` |
| Half-Life: Opposing Force | `gearbox` |
| Ricochet | `ricochet` |
| Team Fortress Classic | `tfc` |

These games limit themselves to 72 or 100 FPS. To go higher, type `fps_override 1` and
`fps_max 1000` into the console, and turn V-Sync off in the video settings.

For Half-Life 2:

```bash
MOD=hl2 STEAM_APPID=220 mac32 run "Half-Life 2"
```

Its other parts are in the same folder. Change both values: `episodic` and `380` for
Episode One, `ep2` and `420` for Episode Two, `lostcoast` and `340` for Lost Coast, `hl1` and
`280` for Half-Life: Source.

For Portal:

```bash
MOD=portal STEAM_APPID=400 mac32 run Portal
```

For Portal 2:

```bash
MOD=portal2 STEAM_APPID=620 mac32 run "Portal 2"
```

For Left 4 Dead and Left 4 Dead 2:

```bash
mac32 run "left 4 dead"
mac32 run "Left 4 Dead 2"
```

For the multiplayer games made with Source:

```bash
MOD=hl2mp STEAM_APPID=320 mac32 run "Half-Life 2 Deathmatch"
MOD=dod STEAM_APPID=300 mac32 run "Day of Defeat Source"
MOD=hl1mp STEAM_APPID=360 mac32 run "Half-Life 1 Source Deathmatch"
```

For Team Fortress 2:

```bash
mac32 run "Team Fortress 2"
```

### Network settings

The first time you start a game that is played online, Mac32 writes network settings made
for it to `mac32_network.cfg` in the game's folder. After that it leaves the file alone, so
you can change it. Lines of your own in `autoexec.cfg` or `userconfig.cfg` win. The values
and the reasons for them are in [docs/internals.md](docs/internals.md#network-settings).

## Build it yourself

With the Xcode command line tools installed:

```bash
git clone https://github.com/vakesz/mac32.git
cd mac32
tools/get-llvm.sh     # sources of the C++ runtime
tools/get-ld64.sh     # a linker that still knows 32-bit code
make
bin/mac32 selftest gl
```

This makes `Mac32.app` in the same folder.

## How it works

mac32 loads the 32-bit game into a 64-bit program and runs its code with Rosetta 2.
When the game calls macOS, mac32 translates the call for today's 64-bit system. For
games it knows, it also replaces slow code in memory with faster code. Movement, hits
and network code give exactly the same results as the original.

It includes no games and no Apple files, and Steam still checks that you own the game.

[docs/internals.md](docs/internals.md) explains the details.

## Credits and license

mac32 was made by Boris Khesin ([original project](https://github.com/Shagulka/mac32)),
with [Claude](https://claude.com/claude-code) (Anthropic) as a contributor. This version
concentrates on Valve's games.

Licensed under the [GNU General Public License, version 3 or later](COPYING); see
[NOTICE](NOTICE). Parts from other projects and their licenses are listed in
[third_party/README.md](third_party/README.md).

Counter-Strike, Half-Life, Team Fortress and Steam are trademarks of Valve Corporation; Mac and
macOS are trademarks of Apple Inc. This project is not made or endorsed by
either.
