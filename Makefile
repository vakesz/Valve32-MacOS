# Valve32. Everything that is built goes into build/, except the 32-bit libraries, which
# stay beside their sources in src/guest/.
.DEFAULT_GOAL := help

VERSION := $(shell cat VERSION)
BUILD = build
APP = $(BUILD)/Valve32.app
ENGINE_APP = $(APP)/Contents/Helpers/Valve32 Engine.app
HUB = src/hub

help:
	@echo 'make app       Build and sign build/Valve32.app, with the engine inside'
	@echo 'make cli       Build the developer command build/valve32'
	@echo 'make install   Put the app into /Applications'
	@echo 'make dist      Zip the app for a release, with how to install it'
	@echo 'make check     Run the checks that need no game (what CI runs)'
	@echo 'make selftest  Check the built engine, with its OpenGL code'
	@echo 'make parity    Compare the faster code with the installed Half-Life games'
	@echo 'make clean     Remove what was built'
	@echo 'Run scripts/get-llvm.sh and scripts/get-ld64.sh once before the first build.'

# One job for each fast core, unless -j is given. `clean` has to finish before a build starts.
ifeq ($(filter -j% --jobserver%,$(MAKEFLAGS))$(filter clean,$(MAKECMDGOALS)),)
MAKEFLAGS += -j$(shell sysctl -n hw.perflevel0.physicalcpu 2>/dev/null || sysctl -n hw.ncpu)
endif

# ---- the engine ------------------------------------------------------------------------------
# An x86_64 program (runs under Rosetta), pinned above 4 GB so the game owns the low 4 GB.
CC = clang
WARN = -Wall -Wextra -Wshadow -Wimplicit-fallthrough -Wconditional-uninitialized -Wcast-qual
CFLAGS = -arch x86_64 -O1 -g $(WARN) -DGL_SILENCE_DEPRECATION
FRAMEWORKS = Foundation AppKit Carbon IOKit OpenGL ApplicationServices ImageIO CFNetwork SystemConfiguration \
             CoreText AudioToolbox CoreAudio OpenAL CoreVideo AVFoundation CoreMedia Security QuartzCore CoreMIDI AudioUnit
LDFLAGS = -arch x86_64 -liconv -lz -lcurl $(FRAMEWORKS:%=-framework %) \
          -Wl,-pagezero_size,0x1000 -Wl,-no_pie -Wl,-image_base,0x200000000 \
          -Wl,-segaddr,__RESERVE,0x1000 -Wl,-segprot,__RESERVE,rwx,---
ENGINE = $(BUILD)/valve32-engine
PRESENT = $(BUILD)/libvalve32present.dylib
SRC = $(filter-out src/engine/present.c,$(wildcard src/engine/*.[cms] src/patches/*.c))
OBJ = $(SRC:src/%=$(BUILD)/obj/%.o)
OBJ_DIRS = $(BUILD)/obj/engine $(BUILD)/obj/patches

# The program has to stay at its fixed address, away from the low 4 GB, and only
# -no_pie does that. The linker calls it deprecated: hide that one line, keep the exit status.
$(ENGINE): $(OBJ) $(PRESENT)
	@echo "$(CC) ... -o $@"
	@$(CC) $(LDFLAGS) $(OBJ) -weak_library $(PRESENT) -o $@ 2> $(BUILD)/link.log; rc=$$?; \
	  grep -v 'no_pie.*deprecated' $(BUILD)/link.log >&2; exit $$rc

# Stands in for two window server calls, which only a library can do (see the source).
$(PRESENT): src/engine/present.c | $(OBJ_DIRS)
	$(CC) -arch x86_64 -O2 $(WARN) -dynamiclib -install_name @executable_path/$(@F) \
	  -F/System/Library/PrivateFrameworks -weak_framework SkyLight $< -o $@
	codesign --force --sign - $@

# -MMD notes the headers each file includes, so a changed header rebuilds only those.
# An object with no note yet is rebuilt once. clang writes the note last, hence the touch.
# The assembly includes nothing.
$(BUILD)/obj/%.s.o: src/%.s | $(OBJ_DIRS)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/obj/%.o: src/% $(BUILD)/obj/%.d | $(OBJ_DIRS)
	$(CC) $(CFLAGS) -MMD -MP -MF $(@:.o=.d) -c $< -o $@
	@touch $@
NOTES = $(patsubst %.o,%.d,$(filter-out %.s.o,$(OBJ)))
$(NOTES): ;
-include $(NOTES)

# The small library functions as 32-bit machine code.
src/engine/fastlibc.h: src/guest/fastlibc.c tools/gen-fastlibc.py src/patches/bone_math.h src/patches/water.h $(wildcard third_party/arm/*.h)
	python3 tools/gen-fastlibc.py > /dev/null
$(BUILD)/obj/engine/fastlibc.c.o: src/engine/fastlibc.h

$(OBJ_DIRS):
	mkdir -p $@

guest:
	$(MAKE) -C src/guest

# ---- the app ---------------------------------------------------------------------------------
app: $(ENGINE) guest hub
	scripts/package-app.sh "$(APP)" "$(VERSION)"

# The hub runs natively on both kinds of Mac.
hub:
	swift build --package-path $(HUB) -c release --arch arm64 --arch x86_64 --product Valve32Hub

cli:
	@mkdir -p $(BUILD)
	swift build --package-path $(HUB) -c release --product valve32
	cp "$$(swift build --package-path $(HUB) -c release --show-bin-path)/valve32" $(BUILD)/valve32

install:
	@[ -d "$(APP)" ] || { echo "run make app first" >&2; exit 1; }
	rm -rf /Applications/Valve32.app
	ditto "$(APP)" /Applications/Valve32.app
	codesign --verify --deep --strict /Applications/Valve32.app

ZIP = Valve32-$(VERSION).app.zip
dist: app
	rm -rf $(BUILD)/dist
	mkdir -p $(BUILD)/dist
	ditto -c -k --norsrc --noextattr --noqtn --keepParent "$(APP)" $(BUILD)/dist/$(ZIP)
	cd $(BUILD)/dist && shasum -a 256 $(ZIP) > $(ZIP).sha256
	scripts/release-notes.sh "$(VERSION)" > $(BUILD)/dist/INSTALL.md
	@cat $(BUILD)/dist/INSTALL.md

# ---- checks ----------------------------------------------------------------------------------
check: check-scripts check-swift

check-scripts:
	shellcheck scripts/*.sh tools/*.sh src/guest/cxxrt/*.sh
	python3 scripts/check-games.py

check-swift:
	swiftlint lint --quiet --strict --config $(HUB)/.swiftlint.yml $(HUB)
	swift test --package-path $(HUB)

selftest:
	"$(ENGINE_APP)/Contents/MacOS/valve32-engine" --selftest-gl --selftest "$(ENGINE_APP)/Contents/MacOS/guest/selftest.dylib"
	"$(ENGINE_APP)/Contents/MacOS/valve32-engine" --selftest-source-gl

parity: src/engine/fastlibc.h
	$(MAKE) -C tests

print-ldflags:
	@echo '$(LDFLAGS)'

clean:
	rm -rf $(BUILD) $(HUB)/.build src/engine/fastlibc.h
	$(MAKE) -C src/guest clean

.PHONY: help guest app hub cli install dist check check-scripts check-swift selftest parity print-ldflags clean
