ZIG ?= zig
CC  := $(ZIG) cc -target x86_64-windows-gnu

CFLAGS  := -std=c11 -g -O2 -MMD -MP -Iinclude -Ivendor/lua -Ivendor/vterm/include -Ivendor/cjson
LDFLAGS := -Wl,--subsystem,windows
LIBS    := -L. -lSDL3 -lSDL3_ttf -lshell32 -luser32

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
