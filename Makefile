ifeq ($(OS),Windows_NT)
ZIG ?= zig
CC  := $(ZIG) cc -target x86_64-windows-gnu

CFLAGS  := -std=c11 -g -O2 -MMD -MP -Iinclude -Ivendor/lua -Ivendor/vterm/include -Ivendor/cjson
LDFLAGS := -Wl,--subsystem,windows
LIBS    := -L. -lSDL3 -lSDL3_ttf -lshell32 -luser32 -lws2_32

DIRS := engine frontend vendor/lua vendor/vterm/src vendor/cjson
SRC  := $(foreach dir,$(DIRS),$(wildcard $(dir)/*.c))
OBJ  := $(patsubst %.c,build/%.o,$(notdir $(SRC)))
VPATH := $(DIRS)

ifeq ($(wildcard build),)
$(shell mkdir build)
endif

all: ge.exe compile_commands.json

ge.exe: $(OBJ) build/icon.res
	$(CC) $(LDFLAGS) $^ $(LIBS) -o $@

# clangd reads how each file is built from here: zig records it while compiling (-MJ).
# The last entry is a placeholder, because JSON lists cannot end with a comma.
compile_commands.json: $(OBJ)
	$(file >$@,[)
	$(foreach f,$(OBJ:.o=.json),$(file >>$@,$(file <$(f))))
	$(file >>$@,{"directory": ".", "file": "none.c", "arguments": ["cc"]}])

# Puts ge.ico inside ge.exe, for Explorer, shortcuts and the taskbar.
build/icon.res: ge.rc ge.ico
	$(ZIG) rc /:target x86_64 /fo $@ ge.rc

build/%.o: %.c Makefile
	$(CC) $(CFLAGS) $(if $(findstring vendor/,$<),-w,-Wall -Wextra) -MF $(@:.o=.d) -MJ $(@:.o=.json) -c $< -o $@

-include $(wildcard build/*.d)

else

CC := clang
PKG_CONFIG ?= pkg-config
SDL_PACKAGES := 'sdl3 >= 3.4.0' sdl3-ttf
SDL_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(SDL_PACKAGES) 2>/dev/null)
SDL_LIBS := $(shell $(PKG_CONFIG) --libs $(SDL_PACKAGES) 2>/dev/null)

CPPFLAGS += -Ivendor/lua -Ivendor/vterm/include -Ivendor/cjson -DLUA_USE_LINUX
CFLAGS ?= -O2 -g
DIRS := engine frontend vendor/lua vendor/vterm/src vendor/cjson
SRC := $(foreach dir,$(DIRS),$(wildcard $(dir)/*.c))
BUILD := build/linux
OBJ := $(patsubst %.c,$(BUILD)/%.o,$(SRC))

.PHONY: all check-deps clean
all: ge compile_commands.json

check-deps:
	@$(PKG_CONFIG) --print-errors --exists $(SDL_PACKAGES) || { echo "Install SDL 3.4+ and SDL3_ttf development files, or set PKG_CONFIG_PATH to their pkgconfig directory." >&2; exit 1; }

ge: $(OBJ)
	$(CC) $(LDFLAGS) $^ $(SDL_LIBS) -lutil -ldl -lm $(LDLIBS) -o $@

$(BUILD)/%.o: %.c Makefile | check-deps
	@mkdir -p "$(@D)"
	$(CC) $(CPPFLAGS) $(SDL_CFLAGS) $(CFLAGS) -std=c11 $(if $(filter vendor/%,$<),-w,-Wall -Wextra) -MMD -MP -MJ $(@:.o=.json) -c $< -o $@

compile_commands.json: $(OBJ)
	@{ echo '['; cat $(OBJ:.o=.json) | sed '$$s/,[[:space:]]*$$//'; echo ']'; } > $@.tmp
	@mv $@.tmp $@

clean:
	rm -rf $(BUILD) ge compile_commands.json

-include $(OBJ:.o=.d)
endif
