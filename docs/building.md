# Building and releasing

## Build

You need Xcode with Swift 6 and Rosetta 2. Nothing compiled is kept in git.

```sh
scripts/get-llvm.sh   # sources of the C++ runtime
scripts/get-ld64.sh   # a linker for 32-bit code
make app              # build/Valve32.app
make cli              # build/valve32, the developer command
```

Both scripts are needed once. They fill `.deps/`, or the folders that `LLVM` and `CCTOOLS` name.
`make install` puts the app into `/Applications`, and `make help` lists the other targets.

## What is built

| Part | From | Notes |
|---|---|---|
| The engine | `src/engine/`, `src/patches/` | An x86_64 program at a fixed address above 4 GB |
| 32-bit libraries | `src/guest/` | i386: the C++ runtime and small support libraries |
| `src/engine/fastlibc.h` | `src/guest/fastlibc.c` | 32-bit machine code as a C array, made by `tools/gen-fastlibc.py` |
| The hub | `src/hub/` | SwiftUI, for Apple Silicon and Intel |

- Xcode 27 compiles i386 code but cannot link it. `scripts/get-ld64.sh` builds Apple's
  older ld64 for that. It reads no `.tbd` files, so `src/guest/Makefile` turns them into
  small stub libraries, and it leaves its output unsigned, so `scripts/package-app.sh` signs
  the libraries before the app.
- The engine is an app inside the app, `Contents/Helpers/Valve32 Engine.app`, so a running
  game has an icon of its own in the Dock.
- A program starts only on the macOS it was built for, or newer:
  `MACOSX_DEPLOYMENT_TARGET`, or else the version of the Mac that builds it. Releases
  are built for macOS 15.
- The app has only an ad-hoc signature and is not notarized, which needs a paid Apple
  developer account.
- `scripts/make-icon.sh` makes `AppIcon.icns` from `assets/branding/AppIcon.svg`.

## Release

`VERSION` holds the version. To release, raise it in a pull request: when it is merged,
`.github/workflows/release.yml` builds the app, runs the self-test without OpenGL and publishes
`v<version>` with the zip and its SHA-256. A push to `main` whose version is already published
releases nothing. The hub compares its version with the newest release.

`make dist` makes the same files in `build/dist`: the zip, its SHA-256 and `INSTALL.md`, which is also
the text of the release's page (`scripts/release-notes.sh`).

For pull requests, and when started by hand, the workflow only builds. The zip is then kept with the run for a week.
