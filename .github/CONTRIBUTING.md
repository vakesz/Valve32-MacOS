# Contributing

Thanks for helping improve Valve32. Please follow the [code of conduct](CODE_OF_CONDUCT.md).

## Before you start

- You need a Mac with Rosetta 2, macOS 15 or newer and Xcode. Changes are tested on an M1 Pro
  with macOS 27 and Xcode 27.
- [docs/building.md](../docs/building.md) tells how to build and release,
  [docs/engine.md](../docs/engine.md) how 32-bit code runs, [docs/games.md](../docs/games.md) what
  is changed in each game, and [docs/hub-app.md](../docs/hub-app.md) how the app works.
- Open an issue before a large change, so that the approach can be agreed first.

## Commands

```sh
scripts/get-llvm.sh && scripts/get-ld64.sh   # once
make app          # build/Valve32.app
make check        # needs shellcheck and swiftlint
make selftest     # the engine
make parity       # needs Steam's Half-Life folder
```

[docs/testing.md](../docs/testing.md) has the other checks and the developer command.

## Guidelines

- Movement, hits, the server and the network must give the same results as the original game, to
  the bit. A faster version of such code needs a parity test.
- Do not touch, bypass or hide from anti-cheat, and never fake an answer of Steam.
- Patches name the SHA-256 of the library they belong to and do nothing to any other.
- Say in the documents how things are now. History belongs in git.
- Never commit game files, or anything that is built.

## Commits and pull requests

- Write commit messages in the imperative mood and say why, not only what.
- Fill in the pull request template: how you tested, which games, on which macOS and Mac.
- Pull requests are squashed or rebased onto `main`.
