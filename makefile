ZIG ?= zig
CC  := $(ZIG) cc -target x86_64-windows-gnu

CFLAGS  := -std=c11 -g -O2 -MMD -MP -Iinclude -Ivendor/lua -Ivendor/vterm/include
LDFLAGS := -Wl,--subsystem,windows
LIBS    := -L. -lSDL3 -lSDL3_ttf -lshell32 -luser32

DIRS := engine frontend vendor/lua vendor/vterm/src
SRC  := $(foreach dir,$(DIRS),$(wildcard $(dir)/*.c))
OBJ  := $(patsubst %.c,build/%.o,$(notdir $(SRC)))
VPATH := $(DIRS)

ifeq ($(wildcard build),)
$(shell mkdir build)
endif

ge.exe: $(OBJ) build/icon.res
	$(CC) $(LDFLAGS) $^ $(LIBS) -o $@

# Puts ge.ico inside ge.exe, for Explorer, shortcuts and the taskbar.
build/icon.res: ge.rc ge.ico
	$(ZIG) rc /:target x86_64 /fo $@ ge.rc

build/%.o: %.c Makefile
	$(CC) $(CFLAGS) $(if $(findstring vendor/,$<),-w,-Wall -Wextra) -c $< -o $@

-include $(wildcard build/*.d)
