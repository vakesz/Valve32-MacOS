# The engine

How Valve32 runs 32-bit code, and what someone changing `src/engine/` needs to know.
What it does for single games is in [games.md](games.md).

## Rosetta and the mode switch

- The host is an x86_64 program under Rosetta 2. Rosetta runs 32-bit code once
  the process has a 32-bit code segment in its local descriptor table.
- Set it with an explicit index: `i386_set_ldt(16, &desc, 1)` gives selector
  0x87. `LDT_AUTO_ALLOC` and more than one selector per call are refused, and
  so is the 32-bit selector of the GDT (0x1b).
- Enter 32-bit mode with `iretq` and a frame {rip, cs=0x87, rflags, rsp, ss}.
  `ljmp` does not switch modes. Leave with `push $0x2b; push eip; lret`.
- `%gs`-relative reads of thread data in 64-bit mode still work after a trip
  through 32-bit mode. A nonzero GS selector is refused.
- x87 `st(0)` survives the switch, so a `double` can be returned in it.
- `src/engine/tramp.s` holds the switches and is copied into a low page: `t_call32`
  goes from 64 to 32 bits and can nest, `t_hostcall32` goes back. An import
  stub is `push index; jmp t_hostcall32`, and the host function runs on the
  guest's stack.
- Arguments of a nested guest call go well below the real `rsp`, not below
  `__builtin_frame_address`.
- A host `pthread_exit` inside a 32-bit call hangs Rosetta; the guest's version
  jumps back to the start of its thread.
- 32-bit code knows its thread by its stack pointer (`cpu_stack_words` in
  `src/engine/cpu.c`). With it `src/guest/fastlibc.c` takes and releases mutexes nobody
  waits for, reads thread values, and gives out and takes back small heap blocks
  from a cache each thread has (`src/engine/lowmem.c`), all without a mode switch. A
  mutex lives in the guest's own object (`struct gmutex` in `src/engine/pthread.c`). The
  host does the waiting and everything unusual.
- The same block remembers the current OpenGL context (`CONTEXT_WORD`), so
  `CGLGetCurrentContext` is answered in 32-bit code. Every message to an `NSOpenGLContext`
  forgets it, since that may change the context.
- All threads of a program are interactive for macOS, and priorities it sets are only
  remembered (`t_setschedparam` in `src/engine/pthread.c`). Source would give its main thread the
  priority 2 while it reads a file: the highest on Windows, but behind every other program
  on a Mac. On a busy one the games then hung while loading.
- A write to a page that holds 32-bit code makes Rosetta translate the page
  again. Keep data off such pages.

## Memory below 4 GB

- The host is linked at 0x200000000 with a zero page of 0x1000, and a
  `__RESERVE` segment covers the space below 4 GB from the start of the process.
  Without it the kernel puts the host's own early allocations there.
- `low_pages` (`src/engine/lowmem.c`) hands out page blocks, first fit, and takes freed
  ones back. The guest's `malloc` and thread stacks come from it. Host AppKit
  code runs on guest stacks, so they are at least 8 MB.
- Code pages may be writable and executable at once.
- `gmalloc` keeps up to 64 MB of big blocks that were freed and hands them out
  again. The first use of a new page from the kernel costs ten times as much as
  clearing it.

## Loader

- `src/engine/macho.c` handles classic relocations, indirect symbols, 5-byte
  `__jump_table` stubs and `LC_DYLD_INFO`, binds everything at load, and runs the
  initializers. The addresses in classic relocations count from segment 0.
- Calls to other libraries that go through `jmp *pointer` in `__symbol_stub`
  become plain jumps, since every pointer is bound at load. In every game but the GoldSrc
  ones, `src/engine/textfix.c` lets the call skip that jump too.
- Most functions of 32-bit libraries learn their own address with a `call` to the
  next instruction and a `pop`. Under Rosetta the pair costs about 1 ns, one
  frame of a Source game runs very many of them, and `src/engine/textfix.c` puts
  `mov $address` in their place when a library is loaded.
- Weak imports that do not exist bind to 0. A data import that is an object of
  the host is looked up with `dlsym`.
- A host function whose name starts with `!` wins over every guest library.

## Bridges

- A signature string describes how a plain function's arguments and result are
  converted. Functions whose i386 layout differs, or that take variable
  arguments, have code of their own in `src/engine/`.
- `long`, `size_t` and pointers are 4 bytes and `CGFloat` is a `float`. Some
  layouts to watch: `stat$INODE64` has 108 bytes, an `AudioBufferList` entry 12,
  `ATSLayoutRecord` and `TMTask` are packed to 2 bytes, Steam's callbacks to 4.
- `tools/gen_gl.py`, `tools/gen_api.py` and `tools/gen_steam.py` generate the
  OpenGL, CoreGraphics/CoreFoundation/Carbon and Steam tables. A function
  written by hand wins over a generated one. `tools/wanted.txt` lists the Carbon names
  `gen_api.py` looks for. It leaves out functions newer than macOS 10.14, the last to
  run 32-bit programs.
- `src/engine/libc3.c` answers for parts that are not bridged, such as Carbon events, with an
  ordinary failure instead of stopping the program.

### Objective-C

- Each guest class becomes a real host subclass. Its methods are forwarded to the
  32-bit code, and messages to host objects go through `NSInvocation`.
  A thread keeps the signatures of the methods it calls (`known_message`), and those that
  take and return only words are called directly.
- `NSRect` comes back through `objc_msgSend_stret`, `NSPoint` and `NSSize` in
  `edx:eax`, floating point in `st(0)`.
- Do not wrap a forwarded message in `@autoreleasepool`: what it returns belongs
  to the guest's own pools. Retain the invocation while it runs, since the
  message may release the pool that owns it.
- `.cxx_destruct` and `.cxx_construct` are called without a selector, so they
  need real implementations, not forwarding stubs.
- Nib outlets use setters, which guest instance variables get if they have none.

### Windows

- Window calls from other threads run on the main thread (`run_on_main` in
  `src/engine/objc.m`). It may be waiting for the very thread that asks, so `cond_wait` in
  `src/engine/pthread.c` looks for such work too.
- `NSApp` exists, with a regular activation policy, before the program runs.
  Carbon's `TransformProcessType` and `SetFrontProcess` are answered through
  AppKit: called for real before `NSApp` exists, they leave the process unable to
  show windows.

- The SDL in Source games hides the pointer with a cursor rectangle holding a
  see-through cursor. That does not last when the game keeps moving the pointer
  to the middle of its window, so Valve32 hides the pointer itself while the view
  is active and either holds the pointer (fullscreen, relative mouse mode, or
  recent cursor warps) or has it inside, re-hiding it if macOS reveals it again.
- When Half-Life first enters fullscreen, macOS can hand focus to Finder as
  the animation finishes. Valve32 activates the game once if that happens and
  its fullscreen window is still visible on the active Space. Quiet runs skip this.
- SDL updates its OpenGL context on the thread that draws after the window has
  changed, and AppKit stops a program that does so off the main thread. Valve32
  hands that update to the main thread and waits for it, 50 ms at most, because
  the main thread may be waiting for the drawing thread.
- Portal 2 and Left 4 Dead 2 tell their window at every frame, from the drawing
  thread, that it need not hide with the program. If nothing would change, the
  message ends there: the main thread would answer it only at its next wait, 18 ms
  later in a busy fight.

### Movies

- 64-bit macOS has no QuickTime. `src/engine/movie.m` has the calls that the Left 4 Dead
  games make for their intro and for the picture behind the menu, with an `AVPlayer`
  behind them.

### Clocks and threads

- `mach_absolute_time` is answered in 32-bit code (`clock_code` in `src/engine/fastlibc.c`).
  Under Rosetta `rdtsc` counts the same nanoseconds from another start. It also counts
  while the Mac sleeps, so the real clock is asked again at least once a second.
- `thread_suspend` of the calling thread itself waits on a lock (`src/engine/pthread.c`).
  Under Rosetta a thread that had stopped itself sometimes did not go on after
  `thread_resume`.

### Steam

- The game's own 32-bit `libsteam_api` opens `steamclient.dylib` and gets a
  handle whose functions call the running 64-bit Steam client. Steam makes every
  check itself, ownership included. Never fake an answer.
- An interface reaches the guest as a block with a table of host stubs. The
  position of a method is read from the wrappers in the game's `libsteam_api`,
  because Valve's published description leaves out private methods.
- For an interface older than the tables, the game's own `libsteam_api` gives the
  slots if it was built with that version. Its wrappers can have older names:
  no `_DEPRECATED`, and `GetStat` and `GetStat0` for two overloads. Without such
  a library the old layout is taken to be the start of the next newer one.
- Left 4 Dead uses interfaces of 2009 and 2010 that no published description has.
  `tools/gen_steam_old.py` takes them from Valve's Proton.
- Programs that ask for `SteamGameServer()` without a version get
  `SteamGameServer012`; later versions order their methods differently.
- `src/engine/server_browser.c` sits behind `ISteamMatchmakingServers::RequestInternetServerList`
  for the GoldSrc multiplayer games, Counter-Strike: Source and Team Fortress 2. It drops
  addresses that list 50 or more ports on one IP, supplements Counter-Strike 1.6 and
  Counter-Strike: Source with community lists from Tsarvar (cached ten minutes), and verifies
  every server directly over UDP (`A2S_INFO` twice to catch rotating redirect farms, plus
  `A2S_PLAYER` consistency, protocol/EDF checks and mirror deduplication). `VALVE32_RAW_SERVERS=1`
  leaves Steam's unfiltered list alone.

### C++

- `dlclose` unloads nothing. What a closed library left with `atexit` or
  `__cxa_atexit` does not run at the end either: on a Mac it runs at the close,
  while the libraries it needs still work.
- Exceptions and RTTI are LLVM's libunwind and libc++abi built for i386
  (`src/guest/cxxrt/build.sh`), and `/usr/lib/libc++.1.dylib` is its libc++. `src/guest/rtstring.c` and `src/guest/iostream.cpp` match the
  memory layout of GCC 4's strings and streams, which programs partly inline.
