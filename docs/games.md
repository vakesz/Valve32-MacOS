# The games

What Valve32 changes in each game, and why. The list of games, with their Steam numbers,
folders and arguments, is `config/games.json`. How the engine works is in [engine.md](engine.md).

## Counter-Strike 1.6, Half-Life and the other GoldSrc games

Steam's `Half-Life` folder holds ten games that share one engine (`hw.dylib`): the two
above, Condition Zero and its Deleted Scenes, Opposing Force, Blue Shift, Team Fortress
Classic, Day of Defeat, Deathmatch Classic and Ricochet. Patches in `src/patches/` run only
on the library build whose SHA-256 they name, and those marked `tested_games` only in
the games they name (`goldsrc_game` in `src/engine/main.c` tells which one runs), not in other mods.
`src/engine/patches.c` lists them in the order they must be applied.

- **Video settings** (`src/patches/goldsrc_video.c`): fullscreen is always the
  desktop's own resolution. The engine draws at the chosen one off screen and
  scales the picture. Low video quality turned that scaling off; it now only goes
  without multisampling and anisotropic textures. Vsync is off until the player
  turns it on: the patch changes the default of `gl_vsync`, and `config.cfg` wins.
- **Half-Life menus** (`src/patches/goldsrc_gameui.c`): the Mac dialog still creates
  mouse, joystick, video and microphone controls that the current resource files
  leave in the top left corner. Valve32 positions them when the dialog opens.
  When the original 800×600 background tiles are black and the full HD set is
  installed, the main menu uses Steam's HD layout. Both changes happen in memory.
- **Restart** (`src/patches/goldsrc_restart.c`): new video settings make the game
  restart, for which `hl_osx` closes the engine's library and opens it again. As
  `dlclose` unloads nothing, `restart_program` (`src/engine/main.c`) runs Valve32 again in
  the same process instead, with the command line `hl_osx` made for the next run.
- **Drawing** (`src/engine/gl_batch.c`): immediate-mode calls are recorded by 32-bit
  code and replayed in groups. State changes that change nothing are left out,
  walls that follow each other become one draw, and so do letters and particles.
  The recording is sent before any host call that could depend on it. Apple's
  driver runs on a thread of its own, so asking OpenGL for a value makes the game
  wait for it: answer from what is already known.
- **Water** (`src/patches/goldsrc_water.c`): the engine moves every corner of every
  water, slime and portal surface each frame. `src/guest/fastlibc.c` computes them in
  SSE2, equal to the engine's at double precision, and queues a polygon as one
  command, like a wall.
- **Streamed sounds** (`src/patches/goldsrc_streams.c`): sounds named with `*` are
  read from their file while they play. The engine leaves that file open between
  the words of a sentence and makes the shared cache block too small, which
  crashes Half-Life on map c3a2. The patch closes the file and allocates the
  largest block.
- **Light maps** (`src/engine/gl_lightmaps.c`): a change between two walls makes the GPU
  stop and start over, so changes are sent ahead of the walls. One whose texels an
  earlier wall uses stays in place, and sends only the rectangle that differs.
- **Hit boxes** (`src/patches/goldsrc_hulls.c`): the engine works out a model's
  skeleton for every trace that comes near it. The boxes are remembered for the
  frame, since a shotgun makes up to 20 traces at once. A few models are posed
  while a level loads, so Rosetta has translated that code before the first shot.
- **Textures of models** (`src/patches/goldsrc_model_textures.c`): many models have
  them in a second file, which the engine reads when it first draws the model.
  They are loaded with the level instead, and so are the marks of shots, blood
  and explosions, which the engine reads when the first of each is made, and the
  smoke of Counter-Strike's grenades and the picture of the map from above.
- **Loading** (`src/patches/goldsrc_loading.c`): the colors of a texture are worked out
  once instead of for every pixel, files are checked with the CRC-32 of macOS, and
  Steam is asked once in ten seconds, not for every model, whether the player owns
  Condition Zero.
- **Memory** (`src/patches/goldsrc_memory.c`): the engine takes 40 MB for models and
  sounds, less than a level of Counter-Strike has, and read what did not fit again in
  the middle of a fight. It gets 512 MB of address space.
- **Files that are missing** (`src/patches/goldsrc_files.c`): the engine looks in 12
  places for each and reads whole folders for a name in other capitals. A missing file
  is remembered for ten seconds, or until the game writes a file.
- **Spawning** (`src/patches/goldsrc_spawn.c`): Counter-Strike reads the map's
  description again for every changed line of the scoreboard, and searches all the map's
  entities for a spectator's place whenever a round starts. The first is kept for ten seconds, the second for good. A build with
  `make app CC="clang -DCHECK_PATCHES"` compares the second with the game's own.
- **Scoreboard** (`src/patches/goldsrc_client.c`): the server sends every player's score in
  a message of its own when a round starts. The open scoreboard is updated once, in the next
  frame, not after each message.
- **Voices** (`src/patches/goldsrc_voice.c`): Steam unpacks speech on another thread
  (`steam_speech` in `src/engine/steam.c`), and it is converted in one pass. No news is
  collected from Steam meanwhile, because Steam lets only one of them in at a time.
- **Names in other scripts** (`src/engine/ats.m`): with the letters of a new font, a thread
  also draws one letter of each common script, so that finding a font for it takes no frame.
- **Text pages** (`src/patches/goldsrc_text_pages.c`): a new letter goes into any
  texture with room for it, not only the newest, and `src/engine/gl_upload.c` makes
  empty ones along with the level.
- **Texture names** (`src/engine/gl_upload.c`): asking the driver for a name makes it
  finish its work first, so names are asked for 2048 at a time.
- **Models** (`src/patches/goldsrc_lambert.c`): meshes are lit and drawn from a
  buffer by host code.
- **Floating point:** x87 code is slow under Rosetta. `goldsrc_x87.c` turns
  drawing code into SSE2 that may differ in the last bits. `goldsrc_x87_exact.c`
  does it for everything that movement, prediction, hits, the server or the network
  depend on and for the loading of levels, and the results are identical to the bit.
- **Library functions** (`src/guest/fastlibc.c`): small functions run in 32-bit code,
  without a mode switch. A thread's own values (`pthread_getspecific`,
  `pthread_self`) lie above its 32-bit stack, where that code finds them by the
  stack pointer (`src/engine/cpu.c`).
- **Waiting for the server** (`src/patches/goldsrc_pending.c`): the engine remembers
  64 unconfirmed commands and stops predicting beyond that, so frames are spaced
  out before it gets there. It does nothing while a demo plays.

- **The server's traces** (`src/patches/goldsrc_exact.c`): what monsters, players and thrown
  things run into is found by `SV_RecursiveHullCheck`, a near copy of the one player
  movement uses. `src/guest/fastlibc.c` has both. They differ in three ways: how far they
  step back from a wall, what counts as see-through, and a hull of a single node.
- **Server browser** (`src/engine/server_browser.c`): the Internet tab filters out fake-port
  redirect farms (50+ ports per IP, spoofed `EDF`, rotating names/maps, fake player lists and
  all-bot servers) and supplements Steam's saturated list for Counter-Strike 1.6 with verified
  servers from Tsarvar (including Hungary, KZ, Bhop, Surf, HnS, Mix and nearby EU regions).
  `VALVE32_RAW_SERVERS=1` turns this off.
- **Server-check files** (`src/hub/Sources/Valve32Kit/OlderFiles.swift`): some community servers
  use ReChecker rules that kick clients missing Windows or Linux Half-Life files (`hl.exe`,
  `hl.sh`, `valve/cl_dlls/particleman.dll`, `valve/cl_dlls/particleman.so`), which Steam omits
  from its Mac depot. When installing a GoldSrc game (or via **Get Files** for an existing
  install), the hub fetches those unmodified files from Steam's Half-Life depots (app 70,
  depots 2 and 8) and removes the downloaded depots afterwards.
- **Folders as files** (`t_fopen` in `src/engine/libc.c`): macOS opens a folder like a file.
  Day of Defeat asks for one when a demo starts and stopped with "bad path name", so
  here the folder counts as missing.

Each game has a `client.dylib` of its own, except Condition Zero, whose client and
server are the files of Counter-Strike 1.6 and get all of its patches. The others
share most of their drawing code with Half-Life. `goldsrc_x87.c` finds it by name
(`shared_client`), and `goldsrc_client_math.c` replaces the code that moves the
skeletons of models. The class it belongs to keeps the model's header in another place
in Day of Defeat, so the place is read from the game's code. `goldsrc_x87_exact.c` does
the same with the code for movement, weapons and the server: it looks for the names in
its Counter-Strike lists, then for those of monsters and of Opposing Force's ropes
(`shared_server`). `make -C tests x87-any` compares every copy in every game with its
original.

- **Half-Life's classes** (`src/patches/halflife_classes.c`): the shipped `hl.dylib`
  and `client.dylib` mix code compiled with two class layouts that differ in one
  virtual function, and call the wrong function wherever the two meet. Without
  the patch most maps crash within seconds, so `VALVE32_NOPATCH=1` does not help
  to find other faults there.

Letters of a text cannot be sorted by font texture to join more of them:
neighbors overlap by one pixel.

## Counter-Strike: Source

- The Mac download Steam installs now cannot run on any Mac: its `client.dylib`
  and `server.dylib` are older than the libraries in `bin/` and call
  `ICommandLine` and others through another method order. The game stops in
  `CBaseGameStats_Driver::Init`.
- Valve32 runs a matching older set from Steam's own depots, in a folder of its own:
  `steamapps/common/Counter-Strike Source Mac`. Nothing in it points to Steam's
  install of the game, whose updates would break it. The hub makes it
  (`src/hub/Sources/Valve32Kit/OlderFiles.swift`) for an account that owns the game:
  1. Steam downloads both parts, 4.3 GB: depot 232332 (programs, June 2017) and depot 241
     (data, version 4630212). The manifests are in `config/games.json`. The files land in
     `Steam.AppBundle/Steam/Contents/MacOS/steamapps/content/app_240` of the Steam folder.
  2. The contents of `depot_241` and then of `depot_232332` go into the new folder.
  3. Its `platform` is replaced with the one of the game as Steam installs it.
  4. `steam_appid.txt` gets `240`, and `cstrike/steam.inf` the servers' version number
     (see below).
- The maps are the same as today's.
- Programs and data must be of one time. A shader is chosen by its position in a
  `.vcs` file, and another version of the file has another order: letters get
  black boxes and walls vanish.
- Its font code gives one ATSUI layout each character in turn (`src/engine/ats.m`).
- Source turns angles into matrices with `fsincos`, which Rosetta emulates.
  `src/engine/sincos.c` finds those places in any game's libraries, except in
  GoldSrc games, and jumps to SSE2 code that stores the same floats to the
  last bit.
- Source restarts its sound queue when a frame takes longer than the 93 ms the
  queue holds. The restart takes longer than that, so `src/engine/audio.c` does not let
  the game wait for it.

- Servers compare the version in `cstrike/steam.inf` as text and refuse any other than
  their own, so the older set needs today's number there, in the lines for the patch, client and
  server version. The hub asks Steam's `UpToDateCheck` for it; **Update Version Number** in the
  game's menu does that again after an update.
- They also refuse a client whose network tables have another checksum. Client and server
  each hold a list of the fields sent for every kind of object, and the client takes it
  from its own `server.dylib`. `src/patches/css2017_network.c` brings that list up to date and
  lets the game pass over fields it does not know. After an update of the servers, compare
  the tables again: every demo contains them, also one recorded by today's dedicated
  server (app 232330, which Steam gives to anyone) under Docker. With
  `+net_usesocketsforloopback 1` the game can join that server on the same Mac.
- The launcher adds `-insecure` unless it is started with `-steam`, as Steam does, and then
  cannot join secured servers. So `config/games.json` has `-steam` for it.

- The Internet server browser (`src/engine/server_browser.c`) filters out redirect farms and
  non-Steam v34 servers (`protocol 7`, missing SteamID `EDF` bit), supplements Steam with verified
  Tsarvar lists (Hungary, Bhop, Surf, KZ, Mix and EU), and keeps servers with up to 7 replay or
  SourceTV bots when no humans are connected. `VALVE32_RAW_SERVERS=1` turns this off.
- Maps and sounds of a server come over HTTP through libcurl, which `src/engine/curl.c` passes on
  to the Mac's own. They land in `cstrike/download`. With `cl_downloadfilter "none"` the
  game does not try and stops with "Map is missing".
- Vsync is off until the player turns it on. Source takes the video settings of a first start
  from `bin/dxsupport_mac.cfg`, and `t_fopen` in `src/engine/libc.c` gives it a copy with
  `mat_vsync` at 0. The player's choice is in `videoconfig_mac.cfg`, which wins.
- Source keeps its settings in Steam Cloud as well, in
  `userdata/<account>/<app>/remote/cfg/config.cfg` of the Steam folder, and that copy wins
  over `cfg/config.cfg`. Tests must put both back.

## Half-Life 2 and its episodes

- Half-Life 2, Episode One and Two, Lost Coast and Half-Life: Source share one folder and
  the libraries in `bin/`. The fonts come from `src/engine/srcfont.m`, because this build's
  `vguimatsurface.dylib` cannot make any.
- The own libraries of Lost Coast and Half-Life: Source are older than
  `bin/libtier0.dylib` and have shorter locks, so loading waits forever.
  `src/patches/source_old_locks.c` gives them locks of the layout they know.
- In Half-Life: Source `c4a1y` is an unused map of an older format, which the engine
  refuses. Its `hl1_pak.vpk` holds an old `demoheader.tmp`, which the engine puts into every
  recording, so a new demo does not play until the `demoheader.tmp` that the game wrote to
  `hl1/` takes its place.
- Source draws from a thread of its own and maps a vertex or index buffer
  hundreds of times per frame. Asking OpenGL anything waits for Apple's OpenGL
  thread, so `src/engine/gl_special.c` remembers what is bound, how large it is and how
  written ranges are told, and only maps. Do not send the data with
  `glBufferSubData` instead: that is far slower.
- A buffer that is mapped often gets a second address below 4 GB for its own memory. The
  calls that map it, tell ranges and unmap it are then answered in 32-bit code
  (`gl_map_stub`). That needs a Mac whose processor and graphics share their memory;
  `near_test` tries it out before the first use, and otherwise each mapping is real.
- The calls Source's drawing thread makes most (binding, drawing, uniforms, states) are noted by
  32-bit code and carried out together at the next call that is not one of them
  (`src/engine/gl_source_batch.c`), which also leaves out states that are set already. A crowded
  frame of Counter-Strike: Source then changes to 64-bit code about 200 times instead of 8,800.
  The notes belong to one thread and one context. Values of uniforms are copied when noted. A
  draw whose vertices or indices lie in the game's own memory does not wait, since the game may
  change them right after.
- Changed parts of light maps go to the graphics processor through a buffer
  (`src/engine/gl_upload.c`), so the game does not wait until the texture is no longer drawn with.
- A pair of shaders is linked when it is first drawn with, which takes up to
  tens of milliseconds. At its start Source links the pairs listed in
  `glbaseshaders_osx.cfg` (meant to ship with a game, but these have none) and in
  `glshaders.cfg`, which it writes when it quits. Valve32 hands it
  `config/shaders/half-life-2.cfg` (for Portal `config/shaders/portal.cfg`) as the first one, so a first run is as smooth as
  a later one. The list was collected in all campaign maps. To add pairs, merge a
  `glshaders.cfg` into it with `tools/shader-list.py`.
- For each listed pair Source also compiles all relatives of its two shaders, 7500 in
  all. With Valve32's list a shader is compiled only when it goes into a pair
  (`late_shaders` in `src/engine/gl_special.c`): the list then costs about 3 seconds at
  the start instead of 15. A game that gets no list from Valve32 compiles at once,
  or the wait would move into play.
- `src/patches/source2024_textures.c` makes pages of letters, new textures and the
  search for known drawing states fast. They happen in the middle of play.
- The campaign saves by itself at every checkpoint, in the middle of play.
  `src/patches/source2024_saves.c` writes plain fields itself and knows the usual ways to
  see that a field is empty. `src/engine/steam.c` tells Steam from a thread of its own that a
  batch of files begins or ends. `src/patches/source_ground.c` (in all three games)
  finds the parts of uneven ground that a shadow or mark touches. Built with
  `make app CC="clang -DCHECK_PATCHES"` (after removing their objects), these two and
  `src/patches/source_bones.c` also run the game's code and report any difference in the log.
- Before a game is saved or a map loaded, the main thread has its worker threads stop. A
  worker without work looks for that message only every 100 ms, so each save was a pause.
  `src/patches/source_workers.c` (in all Source games) wakes them up for it.
- The engine looks settings up by name in every frame, through the list of all of them.
  `src/patches/source_cvars.c` remembers the ones it found until settings are removed.
- In a single-player game, and on your own server, the client and the server write their own
  numbers for activities and events into the models, which both share, and look all names up
  again when the other side was there. `src/patches/source_activities.c` (in every Source game but
  Portal 2) remembers what each side found. It matters most in Team Fortress 2 and Day of
  Defeat: Source with bots. The `CHECK_PATCHES` build checks it too.
- On your own server the game runs a tick of the server and then draws, in turn. `config/games.json`
  starts the multiplayer Source games with `+host_thread_mode 2`, an option of the engine that
  runs both at the same time. `+host_thread_mode 0` switches it off. It changes nothing on
  other servers and in demos.
- With that option the engine still waits for the server at the end of the frame that started
  the tick. With many bots a tick takes longer than a frame, so one frame in each tick took
  two or three times as long as the others. With `src/patches/source_server_overlap.c` the server
  may go on while the next frames are drawn. The main thread waits before the next tick, a
  command of the console, a change of map or state and the end of the server. The network code
  is not made for two threads (the packets inside the program come from a list without a
  lock), so the client reads its packets at the start of the first frame after the server is
  done. Counter-Strike: Source with 31 bots: 310 FPS instead of 225, 2 frames in 6,000 above
  10 ms instead of 1 in 14.
- `src/patches/source_bones.c` (also for Counter-Strike: Source and Team Fortress 2) works
  out the poses of characters. The game can do the models it drew in the last frame on
  its other threads, before they are needed; the setting for that is hidden and off, and
  the patch switches it on. Models whose bones the camera's setup needs even earlier are
  done by all threads right before it. The sums for each bone come from
  `src/guest/fastlibc.c`. Half-Life 2, its episodes and Portal note the ground under each walking
  character in one list meanwhile (`CInput::AddIKGroundContactInfo`), which has no lock
  of its own, so the patch puts one around it.
- A 32-bit function returns a float in an x87 register, and Rosetta emulates those. In
  every game but the GoldSrc ones, `src/engine/textfix.c` turns a call of the
  math library whose result is stored at once into a jump to the same sum in SSE2.
- Bullet casings on the floor of Counter-Strike: Source are asked in every frame what they
  hit, although they do not move. The game also takes each out of the map's tree, puts it back
  and works out its bones again. `src/patches/source_casings.c` leaves all of that out for those
  that lie still. The `CHECK_PATCHES` build compares their boxes and bones.
- `src/patches/source_css_fast.c` remembers how the vertices of each format of
  Counter-Strike: Source are laid out and compares shader constants with SSE2;
  `src/patches/source_shaders.c` looks up a model's colour without x87 code.
- Counter-Strike: Source traces in every frame what each other player stands on, for the sound
  of a step that is due a few times per second, and works out again and again where the models
  near each shadow are. `src/patches/source_repeats.c` asks only when a step is due and keeps
  the places while the shadows are gone through. The `CHECK_PATCHES` build compares both with
  the game's own.
- After every frame macOS asks the window server two questions, which kept OpenGL's own thread
  waiting for 13% of its time in Counter-Strike: Source. `src/engine/present.c` leaves them out
  there and in the GoldSrc games. The other Source games have not been tested with it.
- Counter-Strike: Source draws at most 300 frames per second unless `fps_max` says otherwise. It
  can only be changed in the menu or as a spectator; a benchmark needs `+fps_max 0`.
- A demo of SourceTV is drawn with the spectator's overview map, which costs about a tenth of a
  frame on a full server. In play it only shows to those who watch.
- Counter-Strike: Source sets the cursor in every frame. `src/engine/objc.m` leaves it at that
  while the cursor and its rectangle stay the same; making the rectangle anew costs
  1.5 ms.
- Source asks all through a frame how many pixels of each glowing light are
  visible. `src/engine/gl_special.c` fetches these answers together at the start of a
  frame, for the frame before last and older. Until then the game hears "not ready"
  and goes on with the last count.
- A demo loads a model when it is first seen, a real map before it starts. So a
  part of the slow frames in a demo does not exist in play.
- This build runs a script's `wait` commands at once. Steps that need time must
  come from key presses.

- The library Source plays MP3 files with loads its decoder,
  `bin/osx32/mssmp3.asi`, by itself. `src/patches/miles_mp3.c` runs its transforms as
  SSE2.
- Sines, angles, powers and logarithms come from `src/guest/fastlibc.c`. They are rounded more
  exactly than the host's, so the last bit of a float can differ. The GoldSrc
  games get the host's.

## Portal

- Its libraries in `bin/` are the same files as Half-Life 2's, so all patches for those
  apply. Only its `client.dylib` and `server.dylib` are its own.
- Demos of speedruns do not play: they are recorded with older builds, whose
  objects have other fields. The player's way and shots can be read from them.

## Portal 2

- A newer engine than the other games (`bin/osx32`), so none of the other Source patches fit it.
- Valve's Mac build does all drawing on the main thread, although the code for a drawing
  thread is there. `src/patches/source_drawing_thread.c` switches that on, which takes a demo from 123
  to about 200 FPS. `mat_queue_mode 0` in the console switches it off again.
- Its launcher sleeps in every frame unless the program itself is active, so quiet mode
  (`VALVE32_QUIET=1`) reports that too.
- It asks which OpenGL context is current up to 9,500 times a frame. See "Rosetta and the mode
  switch".
- Demos of today's builds play: `timedemo` measures them. A co-op map loaded with `map` waits
  for a second player.

## Left 4 Dead and Left 4 Dead 2

- Left 4 Dead 2 is started with `-steam`. Without it the launcher adds `-insecure` itself, and
  the game shows a warning about that over everything.
- Left 4 Dead draws on the main thread, like Portal 2, and the same file moves that to a
  thread of its own. But it also makes the buffers of a model that comes in during play on
  the main thread, in the OpenGL context the other one is using. So the main thread waits
  for the frame to be drawn before it touches the context.
- `src/patches/left4dead_workers.c`: worker threads slept up to 100 ms beside a job that was
  waiting. Now a new job wakes one.
- Left 4 Dead writes the stored light of doors, pipes and tables into an OpenGL buffer long
  after it has unlocked it. `src/patches/left4dead_lighting.c` tells `src/engine/gl_special.c` where,
  or these models would be black.
- `src/patches/source_bones.c` works for both, client and server.
- Left 4 Dead plays demos of network version 1045 only, Left 4 Dead 2 those of 2100. A demo
  of SourceTV shows a player's view after `spec_mode 4; spec_next`.

## The Source multiplayer games

Day of Defeat: Source, Half-Life 2: Deathmatch and Half-Life Deathmatch: Source.

- Steam delivers the engine of Team Fortress 2 (January 2024) with older `client.dylib` and
  `server.dylib`. The two call each other's methods by position, and Valve has since removed
  some and added others, so the games crash at the start on any Mac.
  `src/patches/source_old_games.c` stands between them and passes each call to the right
  method. Its head lists what moved.
- The engine's libraries are the same files as Team Fortress 2's, so its patches apply. The
  shader files do not fit either, and the hub puts the same older ones into `dod/custom`,
  `hl2mp/custom` or `hl1mp/custom`.
- They were tested on their own server, Day of Defeat with its bots (`bot` in the console).
  Joining other servers is not tested.
- Half-Life Deathmatch: Source records demos with the wrong start, like Half-Life: Source.

## Team Fortress 2

- The Mac programs are from January 2024, but Steam delivers today's data with
  them. The shader files (`.vcs`) no longer fit: letters and panels get black
  boxes. Files of 2018 fit, from depot 241 (see Counter-Strike: Source). They are not part
  of Valve32: the hub unpacks the folder `shaders` of `hl2/hl2_misc_dir.vpk` there, or of
  `Counter-Strike Source Mac`, into `tf/custom/valve32-shaders`.
- It has the names of all players filtered by Steam every frame. `src/engine/steam.c`
  keeps the answers for about ten seconds.
- `src/patches/tf2_client.c` sends the sorting of particles, the search for item
  attributes and the comparison of names to `src/guest/fastlibc.c`.
  `src/patches/source_fonts.c` does the same for the search for each drawn character, also
  in Counter-Strike: Source.
- More worker threads than its own three (`-threads`) make the slowest frames slower.
- `src/patches/source_light_maps.c` (also in Counter-Strike: Source) keeps the copy of a light
  map that changes, which the game would fetch back from OpenGL for each change.
- `src/patches/tf2_textures.c` leaves out clearing the memory of a texture that is
  overwritten right after.
- Its options for more threads (`r_threaded_renderables`, `snd_mix_async` and
  others) do not make it faster, and `cl_threaded_bone_setup` is not available.
- The Internet server browser (`src/engine/server_browser.c`) applies a light Steam-only filter
  (drops 50+ port farms, checks Source `EDF` and rotating names, allows up to 100 slots and up to
  4 replay/SourceTV bots). `VALVE32_RAW_SERVERS=1` turns this off.
- With `-insecure` it starts without contacting VAC-secured servers.
- Source games do not start while the display is asleep: macOS then has no
  renderer for it. They say that OS X 10.6.7 is needed, or crash. Run tests under
  `caffeinate -d -u`.

## Known faults of the games themselves

- Team Fortress Classic ends when a demo is played before a map was: its client uses
  something only set up by playing. Load a map first.
- The message a server shows when you join is a web page in Counter-Strike, Condition
  Zero and Day of Defeat. Valve32 does not run the game's built-in browser, so it is empty.
- While a game connects, it writes the start of a demo to `demoheader.dmf` in its
  folder. When a second copy of the game connects before `record`, the demo is broken.

## Network settings

Starting a game that has no `valve32_network.cfg` writes one from the lists under `network` in
`config/games.json`, and adds a line that runs it at the top of `autoexec.cfg`
(`src/hub/Sources/Valve32Kit/NetworkConfig.swift`). After that both files belong to the player.
GoldSrc runs `config.cfg` after `autoexec.cfg`, and `userconfig.cfg` at the end of that, so there
the line goes into `userconfig.cfg` as well.

| Game | `rate` | `cl_cmdrate`, `cl_updaterate` | Interpolation |
|---|---|---|---|
| Counter-Strike 1.6, Condition Zero | 100000 | 102 | `ex_interp 0.03` |
| Day of Defeat, Team Fortress Classic, Deathmatch Classic, Ricochet | 100000 | 102 | `ex_interp 0.04` |
| Half-Life, Opposing Force | 100000 | 102 | the game's own 0.1 |
| Counter-Strike: Source, Team Fortress 2, Day of Defeat: Source, both Source Deathmatches | 200000 | 66 | `cl_interp 0`, `cl_interp_ratio 2` |
| Left 4 Dead, Left 4 Dead 2 | 100000 | 30 | the same |
| Portal 2 (co-op) | 100000 | 60 | the same |

- GoldSrc takes a `rate` of at most 100000 and a `cl_updaterate` of at most 102. The server
  lowers the update rate to its `sv_maxupdaterate`, which is 30 unless its owner raised it.
- `ex_interp` is how far in the past others are drawn. It has to cover the time between two
  updates, also when one comes late: past the newest update others stand still. Counter-Strike
  servers usually send 100 a second, but in recordings from them 0.01 had run out 13 to 22% of
  the time, 0.02 up to 4% and 0.03 under 2%. The server is told the value with every command,
  so shots still hit what is seen. 0.04 also covers a server with 30 updates. The engine does not let it go below 1 / `cl_updaterate`. Half-Life and Opposing Force
  keep 0.1 because their campaigns use the same files.
- Source servers send at most one update per tick, so the rates are the tick rate: 66, 60 in
  Portal 2 and 30 in Left 4 Dead. The defaults are 30 commands and 20 updates.
- In Source the delay is the larger of `cl_interp` and `cl_interp_ratio / cl_updaterate`. With 0
  and 2 it is two updates, so one lost packet does not show. The default `cl_interp` of 0.1
  is not saved in `config.cfg`, which is why the file runs at every start.
- The other games have no network play and get nothing. A game's own server ignores
  both rates for the local player (`host_limitlocal 0`).
