# CrossMix Terminal (native SDL2 replacement for SimpleTerminal / TermSP).
#
#   make            device build with the TrimUI SDK (toolchain_sdk_smartpro 20231018)
#   make native     desktop build for development, with --script/--screenshot support
#
# SDK=<dir> must hold the extracted aarch64-linux-gnu-7.5.0-linaro toolchain and
# SDK_usr_tg5040_a133p sysroot from https://github.com/trimui/toolchain_sdk_smartpro/releases

SDK ?= $(HOME)/sdk
TOOLCHAIN ?= $(if $(wildcard $(SDK)/aarch64-linux-gnu-7.5.0-linaro/aarch64-linux-gnu-7.5.0-linaro/bin/aarch64-linux-gnu-gcc),$(SDK)/aarch64-linux-gnu-7.5.0-linaro/aarch64-linux-gnu-7.5.0-linaro,$(SDK)/aarch64-linux-gnu-7.5.0-linaro)
SYSROOT_USR ?= $(if $(wildcard $(SDK)/SDK_usr_tg5040_a133p/usr/include/SDL2/SDL.h),$(SDK)/SDK_usr_tg5040_a133p/usr,$(SDK)/usr)
CROSS ?= $(TOOLCHAIN)/bin/aarch64-linux-gnu-

SRC := src/main.c src/gfx.c src/input.c src/pty.c src/vt.c src/osk.c
HDR := $(wildcard src/*.h)
CFLAGS_COMMON := -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter
OUT ?= ../../../Apps/Terminal/Terminal

all: device

device: $(OUT)

$(OUT): $(SRC) $(HDR)
	$(CROSS)gcc $(CFLAGS_COMMON) -I$(SYSROOT_USR)/include -D_REENTRANT $(SRC) -o $@ \
		-L$(SYSROOT_USR)/lib -Wl,-rpath-link,$(SYSROOT_USR)/lib -Wl,-rpath,/usr/trimui/lib \
		-lSDL2_ttf -lSDL2_image -lSDL2 -lm -lpthread
	$(CROSS)strip $@

native: build/terminal-native

build/terminal-native: $(SRC) $(HDR)
	mkdir -p build
	gcc $(CFLAGS_COMMON) -g -DTERMINAL_DEV $(shell sdl2-config --cflags) $(SRC) -o $@ \
		$(shell sdl2-config --libs) -lSDL2_ttf -lSDL2_image -lm

clean:
	rm -rf build

.PHONY: all device native clean
