# Tests of the engine's faster code against the code the games ship. Most need Steam's
# Half-Life folder, all need Rosetta 2. Run them from the root of the repository:
#
#   make parity                      every test below
#   make -C tests goldsrc-light      one of them
#   make -C tests x87-any ARGS="--only a,b -v"

HALF_LIFE = $(HOME)/Library/Application Support/Steam/steamapps/common/Half-Life
ENGINE = ../src/engine
OUT = ../build/tests
ENGINE_LDFLAGS = $(shell $(MAKE) -s --no-print-directory -C .. print-ldflags)
WARN = -Wall -Wextra -Wshadow -Wimplicit-fallthrough -Wconditional-uninitialized -Wcast-qual
CC = xcrun clang -arch x86_64
CFLAGS = -O2 $(WARN) -Werror
LOW = -Wl,-pagezero_size,0x1000		# leaves the low addresses to the 32-bit code
TRAMP = $(ENGINE)/tramp.s
RUN = arch -x86_64

# Not one bit may differ from the game's code, unless the test's head says otherwise.
AGAINST_GAME = goldsrc-copies goldsrc-exact goldsrc-hulls goldsrc-light goldsrc-loading goldsrc-text-pages goldsrc-water goldsrc-weapons goldsrc-x87-exact
TESTS = bone-math goldsrc-voice server-browser studio-mesh x87-exact char-width $(AGAINST_GAME) goldsrc-particles goldsrc-avatar x87sse x87-render x87-any

all: $(TESTS) ats-letters

.PHONY: ats-letters
ats-letters: $(OUT)/ats-letters
	$(RUN) $< $(ARGS)

$(OUT)/ats-letters: test-ats-letters.m $(ENGINE)/ats.m $(ENGINE)/thunks.h $(ENGINE)/valve32.h
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) $< $(LOW) -Wl,-dead_strip -framework Foundation -framework CoreText -framework ApplicationServices -framework Carbon -o $@
	@codesign --force --sign - $@ 2> /dev/null

# The program of each test: tests/test-NAME.c, with the x87 translator and the mode switch
SOURCES = $(ENGINE)/x87sse.c $(TRAMP)
LINK = $(LOW)
BINARIES = $(TESTS:%=$(OUT)/%)
$(OUT)/bone-math $(OUT)/goldsrc-voice $(OUT)/server-browser: SOURCES =
$(OUT)/bone-math $(OUT)/goldsrc-voice $(OUT)/server-browser: LINK =
$(OUT)/studio-mesh: SOURCES =
$(OUT)/studio-mesh: LINK = $(LOW) -Wl,-dead_strip -framework OpenGL
$(OUT)/studio-mesh: CFLAGS = -O1 $(WARN) -DGL_SILENCE_DEPRECATION
$(OUT)/goldsrc-hulls: CFLAGS = -O2 -Wall -Wextra -Werror -Wno-unused-function
$(OUT)/goldsrc-loading: LINK = $(LOW) -lz
$(OUT)/goldsrc-particles $(OUT)/x87-any: SOURCES = $(TRAMP)
$(OUT)/goldsrc-avatar: SOURCES = $(TRAMP) $(ENGINE)/reserve.s
$(OUT)/goldsrc-avatar: LINK = $(ENGINE_LDFLAGS)

$(BINARIES): $(OUT)/%: test-%.c $(wildcard *.h $(ENGINE)/*.[ch] ../src/patches/*.[ch]) $(ENGINE)/fastlibc.h
	@mkdir -p $(OUT)
	@echo "clang ... -o $*"
	@$(CC) $(CFLAGS) $< $(SOURCES) $(LINK) -o $@ 2> $@.log; rc=$$?; grep -v 'no_pie.*deprecated' $@.log >&2; exit $$rc
	@codesign --force --sign - $@ 2> /dev/null

$(ENGINE)/fastlibc.h:
	$(MAKE) -C .. src/engine/fastlibc.h

bone-math goldsrc-voice server-browser studio-mesh x87-exact: %: $(OUT)/%
	$(RUN) $< $(ARGS)

char-width $(AGAINST_GAME): %: $(OUT)/%
	$(RUN) $< "$(HALF_LIFE)" $(ARGS)

goldsrc-particles: $(OUT)/goldsrc-particles
	$(RUN) $< "$(HALF_LIFE)/hw.dylib"

goldsrc-avatar: $(OUT)/goldsrc-avatar
	$(RUN) $< "$(HALF_LIFE)/cstrike/cl_dlls/client.dylib"

# First proves on damaged code that it notices mistakes.
x87sse: $(OUT)/x87sse
	$(RUN) $< --faults "$(HALF_LIFE)"
	$(RUN) $< $(ARGS) "$(HALF_LIFE)"

# Drawing code may drift in the last bits. This measures how far, in six parts at once.
INPUTS = 100000
x87-render: $(OUT)/x87-render
	@fail=0; pids=; for part in 1 2 3 4 5 6; do $(RUN) $< "$(HALF_LIFE)" $(INPUTS) $$part/6 & pids="$$pids $$!"; done; \
	for pid in $$pids; do wait $$pid || fail=1; done; exit $$fail

# Every copy against its original, one function at a time on made-up memory, then those that
# the libraries of the other installed games share. ARGS: --seconds per function (1), --only a,b, -v.
x87-any: $(OUT)/x87-any
	$(RUN) $< "$(HALF_LIFE)" $(ARGS)
	@for game in valve/hl gearbox/opfor bshift/bshift czeror/cz tfc/tfc dod/dod dmc/dmc ricochet/ricochet; do \
	  mod=$$(dirname $$game); library=$$mod/dlls/$$(basename $$game).dylib; \
	  [ -e "$(HALF_LIFE)/$$library" ] || { echo "$$mod: not installed"; continue; }; echo "$$mod"; \
	  $(RUN) $< "$(HALF_LIFE)" --game $$mod/cl_dlls/client.dylib $$library $(ARGS) || exit 1; \
	done

.PHONY: all $(TESTS)
