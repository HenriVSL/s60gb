# S60 development environment

How the S60 game projects are built, tested and shipped to the phone.
Lessons learned along the way are in [LESSONS.md](LESSONS.md).

## Overview

| What | Where | Runs on |
|---|---|---|
| Symbian toolchain (compiler, SDK, packaging tools) | `toolchain/` | inside Docker only |
| Game Boy emulator "S60GB" | `gbemu/` | phone + desktop |
| Desktop simulator of the phone (SDL2) | `gbemu/sdl/` | host |
| Accuracy tests | `gbemu/tests/` | host |

Target device: **Nokia E72**: S60 3rd Edition Feature Pack 2 (Symbian 9.3),
ARM11 at 600 MHz, 320×240 landscape screen, QWERTY keyboard. The phone is
used here is unlocked, so packages don't need a real signature (a
self-signed `.sisx` is built as well).

Day-to-day loop:

1. Change code. Most emulator work is tested on the desktop first
   (`make test`, `build/s60gb-sdl`).
2. Bump the version in `gbemu/symbian/sis/s60gb.pkg`.
3. Build the phone package in Docker.
4. Copy `s60gb.sisx` (or `.sis`) to the phone, install over the old version,
   test with the on-screen FPS/timing overlay on.

## 1. The toolchain sandbox

All Symbian tools are 2008–2011 era binaries downloaded from archives, so
they **never run directly on the host**. They run in a Docker container with
no network, as your own user ID, with only this folder mounted at `/work`.

### Docker image

`toolchain/docker/Dockerfile`: Ubuntu 14.04 (old enough for the SDK's perl
scripts and the gnupoc tools) plus i386 libraries, because the CodeSourcery
compiler is a 32-bit binary.

```
docker build -t s60-toolchain toolchain/docker      # once (~540 MB image)
```

### `toolchain/dock.sh`

Runs any command in the sandbox:

```
docker run --rm --network none -u UID:GID -e HOME=/tmp \
    -v <repo root>:/work -w /work/<current subfolder> s60-toolchain <command>
```

It keeps the current directory: run it from `gbemu/symbian` and the
command starts in `/work/gbemu/symbian`. Paths inside the container are
`/work/...`, which is why build logs show `/work/gbemu/...`.

### Components (`toolchain/`, ~1.7 GB in total)

| Folder | What | Source |
|---|---|---|
| `downloads/arm-2010.09-54-arm-none-symbianelf-i686-pc-linux-gnu.tar.bz2` | CodeSourcery GCCE 4.5.1 for Symbian (`arm-none-symbianelf-`) | archive.org, "code-sourcery-archive" |
| `downloads/S60_3rd_Edition_SDK_Feature_Pack_2_v1_1_en.zip` | Nokia S60 3rd Ed FP2 SDK v1.1 (477 MB, Windows installer) | archive.org, "nokia_sdks_n_dev_tools" |
| `gnupoc-src/` | git clone of github.com/mstorsjo/gnupoc-package: Linux ports of elf2e32, rcomp, makesis, signsis, SDK patches and build wrappers | GitHub |
| `arm-2010.09/` | unpacked compiler | setup step 1 |
| `build/unshield-svn/` | unshield (unpacks the SDK's InstallShield cabinets), built from gnupoc's bundled source | setup step 2 |
| `eka2-tools/` | native Symbian build tools: elf2e32, rcomp, makesis, signsis, ... | setup step 3 |
| `sdk/s60_32/` | the SDK, patched for Linux. This is `EPOCROOT` | setup step 4 |
| `gnupoc-bin/` | `bldmake`, `abld` and other wrappers | setup step 5 |
| `setup.log` | log of the last setup run | |

### Setting up from scratch

With the two downloads in `toolchain/downloads/` and gnupoc cloned to
`toolchain/gnupoc-src/`:

```
cd <repo root>
docker build -t s60-toolchain toolchain/docker
toolchain/dock.sh sh toolchain/setup.sh > toolchain/setup.log 2>&1
```

`setup.sh` runs five steps and skips each one whose output already exists,
so it can be re-run after a failure:

1. Unpack the compiler, then run gnupoc's `fix_csl_gcc_eh`: GCC 4.5 keeps
   the exception unwinder in `libgcc_eh.a`, but Symbian links only
   `libgcc.a`, so it is merged in.
2. Build unshield from source, replacing gnupoc's 32-bit prebuilt one.
3. Install the native EKA2 tools into `eka2-tools/`.
4. Unpack and patch the SDK into `sdk/s60_32/` (gnupoc
   `install_gnupoc_s60_32`; this is the slow step).
5. Install the build wrappers into `gnupoc-bin/` and point them at
   `eka2-tools/bin` and the compiler.

To check the toolchain on its own, the SDK's `helloworldbasic` example was
built once. That left a `helloworldbasic.exe` in the SDK's release folder,
which is harmless.

## 2. The S60GB project (`gbemu/`)

### Layout

| Path | What |
|---|---|
| `core/` | Portable emulator core in C (CPU, memory/MBCs, PPU, APU, save states). No libc, no allocation; compiles as C89 or C++. Shared by every build. |
| `frontend/scaler.*` | Scales 160×144 onto the screen (Fit 267×240, 1.5×, Stretch, 1×) in RGB565 or XRGB8888. Builds each row in a stack buffer and memcpys it out. |
| `frontend/unzip.*` | ZIP reader with its own DEFLATE decoder (no zlib). Finds the first `.gb/.gbc/.cgb/.sgb` in a zip. |
| `symbian/` | The phone app (see below). |
| `sdl/main.c` | Desktop simulator: 320×240 like the E72, same scaler, same default keys. |
| `tests/` | Headless runner, test ROMs, reference images, zip test. |
| `Makefile` | Host builds and tests. |
| `README.md` | User-facing docs: keys, menus, settings. |

### Desktop builds and tests (host, no Docker needed)

Needs gcc, make, SDL2 (`pkg-config sdl2`) and python3.

```
cd gbemu
make                 # build/s60gb-sdl (simulator) and build/gbrun (headless)
make test            # accuracy suite, prints "N passed, M failed"
```

The test ROMs are not in the repository (licences vary). Download them
once with `sh tests/fetch_test_roms.sh` (needs network; it fetches
Blargg's tests, dmg-acid2, cgb-acid2 with their reference images, and the
µCity homebrew game).

`make test` runs:

- Blargg `cpu_instrs` (11 individual ROMs) and `instr_timing`. These pass by
  printing "Passed" over the serial port, which the runner checks.
- `dmg-acid2` and `cgb-acid2`. The runner saves a PPM after 120 frames and
  `tests/cmp_ref.py` compares it pixel-exactly with the reference PNG.

Current result: **14 passed, 0 failed**. `mem_timing` fails by design: timing
is per instruction, not per memory access. Re-run `make test` after any core
change.

The simulator:

```
build/s60gb-sdl game.gbc|game.zip [--zoom 3] [--mode 0-3] [--frames N --shot out.bmp]
```

- Keys: arrows = D-pad, B or Right Ctrl = A, N = B, Enter/Space = Start,
  M = Select, F1 scaling, F2/F4 save/load state, Tab (hold) fast forward,
  P pause, Esc quit.
- `--frames N --shot file.bmp` runs N frames and saves a screenshot. With
  `SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy` it runs with no window;
  this is how screenshots were checked during development.

Benchmark the core alone:

```
GBRUN_BENCH=1 build/gbrun rom.gb 6000     # prints fps and µs per frame
```

Other tests:

- `tests/unzip_test.c` extracts the ROM from each zip given and checks it
  against the zip's own CRC-32:
  `gcc -O2 -o build/unzip_test tests/unzip_test.c frontend/unzip.c && build/unzip_test path/to/*.zip`
  (tested OK on ~2,000 real-world zips).
- Free test games: `tests/games/ucity.gbc` (µCity, GPLv3 homebrew).
- Commercial ROMs are used for local testing only and are never committed.

### Phone build

```
cd gbemu/symbian
../../toolchain/dock.sh sh build.sh > build.log 2>&1
grep -E 'BUILD FAILED|/work/gbemu.*(error|warning)|undefined' build.log
ls -l sis/
```

`build.sh` does the following:

1. Sets `EPOCROOT=toolchain/sdk/s60_32/` and puts `gnupoc-bin` on `PATH`.
2. `bldmake bldfiles` then `abld build gcce urel` (release, GCCE), with the
   SDK's noisy warnings filtered out.
3. **Checks for errors itself.** `abld` exits 0 even when compiling or
   linking fails, so the script deletes the old `s60gb.exe` first, greps
   `group/abld.log`, and stops with `BUILD FAILED`.
4. `makesis` creates `sis/s60gb.sis` (unsigned). The `.pkg` is first copied
   to `build.pkg` with its `epoc32/` paths rewritten to `EPOCROOT`.
5. Creates a throwaway self-signed certificate once (`selfsigned.cer/.key`,
   RSA 2048 / SHA-1, no passphrase), then `signsis` creates
   `sis/s60gb.sisx`.

Outputs:

| File | Use |
|---|---|
| `sis/s60gb.sis` | unsigned, installs on the unlocked E72 |
| `sis/s60gb.sisx` | self-signed, for any S60 3rd phone with "Software installation: All" |
| `toolchain/sdk/s60_32/epoc32/release/gcce/urel/s60gb.exe` (+ `.map`) | the binary and its link map, handy for checking what got linked |

### Symbian app structure (`gbemu/symbian/`)

| File | What |
|---|---|
| `group/bld.inf`, `group/s60gb.mmp` | Project definition: sources, libraries, UID, heap/stack, compiler options |
| `sis/s60gb.pkg` | Install package: **version number**, files, platform UID |
| `data/s60gb.rss` | Resources: menu, list/settings dialogs, softkeys, app info |
| `data/s60gb_reg.rss` | Registration resource (puts the app in the phone's menu) |
| `inc/s60gb.hrh` | Command IDs shared by resources and code |
| `src/s60gb_app.cpp` | Application, document, AppUi: menu commands, foreground handling |
| `src/s60gb_view.cpp` | Everything else: emulation loop, drawing, keys, ROM browser, settings, keys screen, saves |
| `src/s60gb_audio.cpp` | Sound through `CMdaAudioOutputStream` |

Key facts:

- **UID** `0xE6B0E72A` (test range), so the private folder is
  `C:\private\E6B0E72A\`. **Capabilities**: none.
- **Heap** 1 MB to 64 MB (ROMs up to 8 MB are loaded whole); **stack**
  64 KB.
- **MMP options:** the core is built with `ALWAYS_BUILD_AS_ARM` (ARM, not
  Thumb) and `-O2 -fomit-frame-pointer -mno-apcs-frame -fno-strict-aliasing`.
- **Libraries:** euser apparc cone eikcore avkon eikcoctl eikdlg eikctl
  efsrv fbscli **bitgdi** ws32 gdi bafl hal mediaclientaudiostream **scdv**.
  bitgdi is for `CFbsBitGc` and the screen device; scdv is for
  `CDirectScreenBitmap`.
- **Emulation loop:** a high-resolution `RTimer` (`CFrameTimer`) fires
  once per Game Boy frame (16,743 µs); fast-forward speeds shorten the
  period. The loop catches up to 6 frames when late and resyncs if more
  than 250 ms behind.
- **Display modes** (Settings → Display):
  - **Vsync** (default): `CDirectScreenBitmap`, double-buffered. The scaler
    writes straight into display memory and the driver flips at refresh.
    No tearing. The E72 shows ~30 synced frames/s, so every other frame is
    drawn. A frame that arrives while the display is busy is shown as soon
    as `CDsbWaiter` (an active object) reports the display free.
  - **Direct**: `CDirectScreenAccess`, `BitBlt` of the game area from a
    `CFbsBitmap`, then `ScreenDevice()->Update()`. 60 fps, but tears.
  - **System**: plain window-server `DrawNow()`. Slowest.
  - If Vsync can't start, the app falls back to Direct on its own.
- **FPS overlay** (Settings → Show FPS) is timed with `User::FastCounter`:
  - Vsync: `emulated/shown vsync emu A scl B upd C`.
  - Direct: `emulated/shown emu A scl B blt C upd D`.
  - Values are ms per frame. This overlay is how every performance decision
    on the phone was made.
- **Settings** live in `C:\private\E6B0E72A\settings.dat`: a raw
  `TS60GBSettings` struct with a version number. Add new fields at the
  end and migrate older (shorter) files in `LoadSettings()`.
- **Battery saves** (`.sav`, VBA-M compatible RTC) and **states**
  (`.ss0`–`.ss4`) are written next to the ROM.

### Releasing a build

1. Bump the version in `gbemu/symbian/sis/s60gb.pkg`, line
   `#{"S60GB"},(0xE6B0E72A),0,X,0`. Every build given to the phone gets a
   new minor version.
2. `make test` if the core or scaler changed.
3. Build in Docker (above). Check for no `BUILD FAILED` and no
   `/work/gbemu` errors or warnings, and that the `.sis` timestamp is new.
4. Update `gbemu/README.md` for anything user-visible.
5. Copy `s60gb.sisx` or `s60gb.sis` to the phone and open it to install
   over the old version.

Version history so far: 0.1 first build · 0.2 zip ROMs, settings list,
Keys crash fix, direct screen access · 0.3 new default key layout, Display
setting · 0.4 Vsync (`CDirectScreenBitmap`) · 0.5 faster scaling into
display memory, readable overlay · 0.6 even 30 fps · 0.7 key remapping
screen, Help · 0.8 fixed-speed fast forward (2×/3×/4×/Max) · 0.9 Pokémon mode (softkeys =
Start/B, Space/Enter open the menu).

## 3. Testing on the phone

- Turn on **Settings → Show FPS** and read the numbers. Emulated fps should
  be ~59.7 (or N× in fast forward).
- **If the app exits (crash):** create the folder `C:\resource\ErrRd` on the
  phone, e.g. with a file manager such as X-plore. Symbian then shows the
  panic category and code when an app crashes, which points to the cause.
- **Phone emulation:** not set up. EKA2L1 could run the app on the PC,
  but it needs a firmware ROM/RPKG dump from your own E72. The SDL
  simulator covers the emulator logic, screen size and keys, but not
  Symbian APIs, speed or display behaviour, which were all tested on the
  real phone.

## 4. Repository

Published at github.com/HenriVSL/s60gb (MIT licence). The repository root
is this folder. Not committed (see `.gitignore`):

- `toolchain/` except `setup.sh`, `dock.sh` and `docker/` (1.7 GB,
  re-created by setup).
- Build outputs, logs, and `gbemu/symbian/sis/*.sis*`. Installers are
  attached to GitHub releases instead (`gh release create vX.Y.Z ...`).
- The throwaway signing key `gbemu/symbian/sis/selfsigned.*`. A fresh one
  is generated on the first build.
- Test ROMs (`gbemu/tests/roms/`, `gbemu/tests/games/`), which are
  fetched by `tests/fetch_test_roms.sh`.
