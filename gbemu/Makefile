# Desktop builds (host). The Symbian build lives in symbian/.
CC ?= gcc
CFLAGS ?= -O2 -g -Wall -Wextra
CORE = core/gb_cpu.c core/gb_mem.c core/gb_ppu.c core/gb_apu.c

all: build/s60gb-sdl build/gbrun

build/s60gb-sdl: sdl/main.c frontend/scaler.c frontend/unzip.c $(CORE) core/gb.h frontend/scaler.h frontend/unzip.h
	@mkdir -p build
	$(CC) $(CFLAGS) $(shell pkg-config --cflags sdl2) -o $@ sdl/main.c frontend/scaler.c frontend/unzip.c $(CORE) $(shell pkg-config --libs sdl2)

build/gbrun: tests/runner.c $(CORE) core/gb.h
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ tests/runner.c $(CORE)

test: build/gbrun
	@sh tests/run_tests.sh

clean:
	rm -rf build

.PHONY: all test clean
