# third_party

- `steam_api_1.65.json`, `steam_api_1.55.json`, `steam_api_1.53.json`: the Steamworks
  SDK interface description (`steam_api.json`) as shipped in Steamworks.NET (master
  at ba71581, SDK 1.65), 20.1.0 and 20.0.0
  (MIT, https://github.com/rlabrecque/Steamworks.NET, CodeGen/steam/). Used only
  to generate the vtable bridge in `src/engine/steam_ifaces.c` (`tools/gen_steam.py`).

  Their MIT license and copyright notice are in `LICENSE-Steamworks.NET.txt`.

- `steam_api_old.json`: the Steam interfaces of 2009 and 2010 that Left 4 Dead uses. Names,
  order and types of the methods, written by `tools/gen_steam_old.py` from the tables in
  [Proton](https://github.com/ValveSoftware/Proton) 9.0 (`lsteamclient`).

- `src/guest/cxxrt/build.sh` and `build-libcxx.sh` build LLVM's libunwind, libc++abi and
  libc++ (llvmorg-17.0.6, Apache-2.0 WITH LLVM-exception) for i386 from the sources
  that `scripts/get-llvm.sh` fetches. None are kept in this repository.

- `scripts/get-ld64.sh` fetches and builds Apple's ld64 957.1 (APSL-2.0) from
  [cctools-port](https://github.com/tpoechtrager/cctools-port) to link the libraries in
  `src/guest/`. It is only a build tool: nothing of it is in this repository or in the app.

- `arm/` holds `pow` of [Arm's optimized-routines](https://github.com/ARM-software/optimized-routines)
  at 6af9c3f (MIT OR Apache-2.0 WITH LLVM-exception), adapted. `src/guest/fastlibc.c`
  uses it for `pow`, `exp`, `log` and `log10` of 32-bit programs.
