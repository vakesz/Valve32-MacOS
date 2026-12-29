# The hub

`src/hub` is a Swift package with three parts: `Valve32Kit` does the work and has the tests,
`Valve32Hub` is the app, and `CLI` is the developer command, which uses the same library.

## Games

`config/games.json` is the one list of games. The app carries a copy. To add a game, add it
there, run `scripts/check-games.py --write` for the table in the README, and describe its
patches in [games.md](games.md).

| Field | Meaning |
|---|---|
| `id` | Short name for `--play`, the developer command, logs and settings |
| `appID`, `folder`, `mod` | Its number on Steam, its folder in `steamapps/common` and the folder in that |
| `engine` | `goldsrc` or `source`: which program is started |
| `arguments` | What the game is always started with |
| `online`, `network` | Whether it is played online, and which list of network settings it gets |
| `setup` | Older files it needs: `css-2017` or `older-shaders` |
| `summary`, `note` | What the hub says about it. The README has the summary too |
| `fps` | Its speed, for the README only |

## Steam

The hub reads Steam's files and never changes them: `libraryfolders.vdf` and
`appmanifest_*.acf` for what is installed, and the end of `logs/connection_log.txt` for whether
someone is signed in.

It installs and removes games by handing the running Steam a console command:
`steam_osx -silent +app_install <app> steam://nothing`.

- The command shows no dialog, unlike a `steam://install` link.
- The link at the end does nothing itself. Without one, Steam answers a command by opening its
  window and coming to the front.
- Steam makes icons for each game it installs, on the desktop and in `~/Applications`. They
  start the game without Valve32, which cannot work. `SteamIcons` removes those that came with
  an install from the hub, and no others.
- `download_depot` fetches the older files. Its end is only told in `logs/console_log.txt`.

Steam checks that the account owns the game, for downloads and at every start.

## Starting a game

`GameLaunch` runs the engine in the game's folder, with the arguments from the list, then the
player's options. The first start of an online game writes its
[network settings](games.md#network-settings). Before the first online game the hub shows a
notice about VAC. One game runs at a time.

With the option for Steam's overlay, the engine starts with Steam's `gameoverlayrenderer.dylib` in
`DYLD_INSERT_LIBRARIES`, as Steam does it. The library is 64-bit like the engine, and draws over the
frame when the engine shows it. Steam starts the rest of the overlay by itself, and tells the library which
key opens it.

`Valve32 --play <id>` starts a game without the hub's window. The desktop shortcuts, made only
when asked for in the game's menu, are small apps that do this.

`Valve32 Engine.app` (`src/engine/Resources/Info.plist`) leaves out `LSApplicationCategoryType`
so macOS Game Mode does not engage in fullscreen and throttle background audio apps (browsers,
music players) to background priority.

## Where files go

| Files | Place |
|---|---|
| Options of each game | `~/Library/Application Support/Valve32/games.json` |
| Logs, problem reports | `~/Library/Logs/Valve32` |
| Older shader files, kept for the next game | `~/Library/Application Support/Valve32` |
| Pictures of the games | From Steam's own cache, else from Steam's servers into `~/Library/Caches` |

A problem report is a zip with a summary, the game's log and the newest crash report. The
player's name, home folder, Steam number and passwords are taken out. It is saved on the Mac, and the
player adds it to an issue.

The hub asks GitHub for the newest release when it opens. This can be turned off in Settings.

Settings and the Help menu link to GitHub Sponsors and Ko-fi, the same pages as `.github/FUNDING.yml`.
