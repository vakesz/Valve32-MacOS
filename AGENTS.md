# Valve32 agent guide

## Goal and environment

- Deliver faithful CS 1.6 gameplay on macOS with consistently below 10 ms frame times, including firefights. Continue improving further. Small reproducible gains count.
- Preserve gameplay, visuals, effects, input, and networking. Steam server compatibility matters. VAC safety is unproven. Do not bypass anti-cheat.
- Use zsh, Homebrew for dependencies, and `rg` for searches.
- Consult Xash3D (https://github.com/FWGS/xash3d-fwgs, not kept on this Mac: clone it into a temporary folder) before reconstructing engine algorithms from assembly. Record its commit, check licensing, and verify differences against the installed Steam binary.

## Execute independently

1. Identify your deliverable, owned files, and next check. Then inspect, edit, test, and fix failures until the deliverable is complete.
2. An implementation assignment authorizes its necessary edits and focused tests. Choose routine details yourself. Do not ask again or stop at a plan, scaffold, diagnostic, or partial result when implementation was requested.
3. Resolve uncertainty with a targeted source, header, binary, or command check. Avoid repeated task paraphrases, speculative analysis, and rereading unchanged files. Keep brief notes and move to the next executable step.
4. After a failed attempt, diagnose and retry a permitted recovery. An aborted tool dispatch is not a user pause. Retry unless an actual user instruction or permission boundary prevents it.
5. Report a blocker immediately with the exact command/error, attempted recovery, and smallest help needed. Continue independent work. Ask the parent about ownership or dependencies instead of opening routine user questions.
6. Back progress updates with concrete evidence such as a diff, test output, measurement, or specific blocker. Distinguish implemented, tested, and pending work.
7. Finish with verified changes and logical commits, staging only your files. State remaining limitations honestly. Compilation alone does not establish correctness or a performance gain.

## Coordination

- Work directly on small or sequential tasks. Delegate sizeable, independent pieces to subagents or workflows; the parent then coordinates and reviews them. Prefer inexpensive models where the task permits.
- Assign file ownership. The parent assigns shared build and game slots. Standalone compilation and offscreen tests may proceed independently when they do not touch shared artifacts or contaminate performance measurements.
- The parent helps with blockers and narrows or reassigns repeatedly stalled work. Avoid conflicting design changes while an agreed implementation is underway.
- Continue beyond one experiment. Honor an explicit user pause and disable scheduled supervision while paused.

## Correctness and performance

- Preserve rendering and GL state. Texture optimizations must handle identity, overlap, lifetime, context, and transfer state. Hash equality alone proves neither exact bytes nor GPU contents.
- Use normal-speed `tools/benchmark-cs16-replay.py` with the user's `dHb_gg_rec_1.dem`, `_2.dem`, and `_3.dem` in installed `cstrike`, plus live movement, jumping, and repeated firing. Short demos require shorter windows.
- To compare builds, add `--frames FIRST LAST`: a timedemo over exactly the same recorded frames. Cover every demo, repeat, and confirm the result at normal speed.
- An HLTV recording (such as Na'Vi vs SK) shows a wall until a player is picked. Measure a copy made with `tools/demo-commands.py` that picks one.
- Serialize game runs, confirm playback and full measurement coverage, and discard contaminated runs. Back up and restore configs. Leave Godot running.
- Explicitly select and identify the tested engine. Confirm that the candidate path executes. Separate unprofiled comparisons from tracing, capture, and readback diagnostics.
- Report p95, p99, frames above 10 ms, and FPS. Keep reproducible gains automatic. Remove failed experiments and unnecessary final flags.

## Build and install

- Layout: `src/engine` runs 32-bit code, `src/patches` changes single games, `src/guest` holds 32-bit libraries, `src/hub` the app and the developer command `build/valve32`. `config/games.json` is the one list of games.
- Run `scripts/get-llvm.sh` and `scripts/get-ld64.sh` once: Xcode 27 cannot link i386. Then use `make app`, `make check`, `make selftest` on the signed build, and the parity tests that fit the change (`make parity` runs all). `docs/building.md` and `docs/testing.md` have the details. Built libraries and `src/engine/fastlibc.h` are never committed.
- `main` takes changes through pull requests only. A merge that raises `VERSION` publishes that version (`.github/workflows/release.yml`), so merge only tested work and check that the run passes.
- Install only verified work with `make install`. Keep no backup copies of `/Applications/Valve32.app` on this Mac (git can rebuild any version), and verify its signature and that it is the tested build. Never leave a copied executable unsigned.
- Requests to Steam must stay in the background: no dialog, no window, no icons left behind (`src/hub/Sources/Valve32Kit/Steam.swift`).

## Instructions

`docs/engine.md` describes the engine, `docs/games.md` the patches and network settings, `docs/hub-app.md` the app. A new game goes into `config/games.json`; then run `scripts/check-games.py --write`. Documents say how things are now: update them with the change that makes them wrong, and leave history to git.

`AGENTS.md` is canonical. Alternate agent filenames are symlinks. Edit this file only to update the shared guide.
