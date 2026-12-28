# Testing

## Checks

| Command | Checks |
|---|---|
| `make check` | Shell scripts, the list of games, and the hub with its library (SwiftLint, Swift tests). Needs `shellcheck` and `swiftlint`, but no game |
| `make selftest` | The built engine: mode switch, bridges, C++, threads and its OpenGL code |
| `make parity` | The faster code against the code the games ship. Needs Steam's `Half-Life` folder |
| `make -C tests x87-any` | One parity test. `tests/Makefile` lists them |

CI has no games, so run the parity tests on a Mac that has them after a change to
`src/patches/`, `src/guest/fastlibc.c` or the code they use.

`VALVE32_STEAM_TESTS=1 swift test --package-path src/hub --filter RealSteam` downloads the
smaller of the older depots (65 MB) through the running Steam, and removes it again.

## The developer command

`make cli` builds `build/valve32`. It starts the engine of `build/Valve32.app`:

| Command | Does |
|---|---|
| `valve32 list` | Lists every game with its id and state |
| `valve32 run cs16 +map de_dust2` | Starts a game in place of the command |
| `valve32 run --trace glBegin,glEnd cs16` | Prints the calls of these functions |
| `valve32 run --overlay cs16` | Starts it with Steam's overlay |
| `valve32 check cs16` | Lists the functions the game imports that are missing |
| `valve32 logs cs16` | Follows the game's log |
| `valve32 selftest gl` | Runs the engine's self-test |

Logs are in `~/Library/Logs/Valve32`.

## Finding problems

| Setting | Effect |
|---|---|
| `VALVE32_ENGINE=<path>` | `build/valve32` starts this engine instead of the one in `build/Valve32.app` |
| `VALVE32_QUIET=1` | For test runs in the background: silent, behind all windows, never takes the keyboard or the pointer. Alerts are logged and closed |
| `VALVE32_MUTE=1` | Plays no sound, and leaves everything else as it is |
| `VALVE32_PLAYTRACE=<file>` | The time of every finished frame (F), of its way to the screen (S), and of every mouse movement (M, with its age in ms) and network packet (P) |
| `VALVE32_FRAMESTATS=1` | Prints frame times every five seconds, in every OpenGL game |
| `VALVE32_FRAMECSV=<file>` | With `VALVE32_FRAMESTATS=1`: the time of every frame |
| `VALVE32_GL_BATCH_STATS=1` | What was recorded, joined and sent, every two seconds |
| `VALVE32_GUEST_PROFILE=<file>` | Samples of what the main thread runs, 32-bit functions by name with their callers, and counts of its calls to the host. It begins after 10 seconds, or with `VALVE32_GUEST_PROFILE_EARLY=1` after one, to see the start |
| `VALVE32_GUEST_PROFILE_DRAWING=1` | The same for the thread that shows the frames (Source has one of its own) |

A crash report shows the last 32 host calls of the thread and the guest's call
chain. `lldb` works on the host process under Rosetta.

### Measuring Counter-Strike 1.6

Both scripts write results and one CSV file for each run to the output folder. `--engine`
takes the program to test. Close other copies of the game first, and leave the mouse and
keyboard alone while one runs.

- **Live play** on a local server, with movement, jumps, reloads and shots:
  `python3 tools/benchmark-cs16-live.py --output /tmp/cs16-live --seconds 20`. It puts
  `userconfig.cfg` back afterwards, but the game saves the test's keys (W, S, R, Space, mouse 1) and FPS limit
  in `config.cfg`: back that up. Add `--cvar host_limitlocal=1` for realistic numbers, since
  the server otherwise answers a local player every frame. `--turn` also turns evenly, one
  mouse step a millisecond. The runs are muted.
- **A demo** from the `cstrike` folder:
  `python3 tools/benchmark-cs16-replay.py --recording NAME.dem --output /tmp/cs16-demo --offset 10 --seconds 20`.
  With `--frames FIRST LAST` it is a timedemo over exactly those frames, to compare two
  builds. Single runs differ by 3 to 5%.
- An HLTV recording shows a wall until a player is picked. `tools/demo-commands.py` makes a
