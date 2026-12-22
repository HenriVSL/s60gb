# S60GB — Game Boy / Game Boy Color emulator for Symbian S60 3rd Edition

Target: Nokia E72 (S60 3rd Edition FP2, Symbian 9.3, ARM11 600 MHz,
320×240 landscape, QWERTY). Should run on any S60 3rd/5th Edition phone.

How the build environment works: [../DEVELOPMENT.md](../DEVELOPMENT.md).
Lessons learned: [../LESSONS.md](../LESSONS.md).

## Layout

| Path | What |
|---|---|
| `core/` | Portable C emulator core (CPU, MBC1/2/3+RTC/5, PPU, APU, save states). No libc, no allocation, compiles as C89 or C++. |
| `frontend/scaler.*` | Scales 160×144 onto the phone screen (Fit 267×240, 1.5× sharp, Stretch, 1×), RGB565 or XRGB8888. |
| `symbian/` | S60 app: AVKON UI, full-screen blit, CMdaAudioOutputStream sound, ROM browser, menus. |
| `sdl/` | Desktop build that simulates the E72 screen (320×240) and key layout for development. |
| `tests/` | Headless runner, accuracy test ROMs, reference comparisons. |

## Desktop build (development)

```
make            # build/s60gb-sdl and build/gbrun
sh tests/fetch_test_roms.sh   # once: download the test ROMs
make test       # Blargg cpu_instrs + instr_timing, dmg-acid2, cgb-acid2
build/s60gb-sdl game.gbc [--zoom 3] [--mode 0-3]
```

Current results: all 11 cpu_instrs, instr_timing, dmg-acid2 and cgb-acid2
pass (acid2 pixel-exact). mem_timing fails (timing is per instruction,
not per memory access); this rarely matters for games.

## Phone build

The Symbian toolchain (CodeSourcery GCCE 4.5.1, S60 3rd Ed FP2 SDK,
gnupoc tools) runs inside a Docker sandbox: Ubuntu 14.04, no network,
only the repository folder mounted.

```
docker build -t s60-toolchain ../toolchain/docker      # once
../toolchain/dock.sh sh ../toolchain/setup.sh           # once: compiler, SDK, tools
cd symbian && ../../toolchain/dock.sh sh build.sh       # -> sis/s60gb.sis, sis/s60gb.sisx
```

`s60gb.sis` is unsigned (fine on a hacked/unlocked phone); `s60gb.sisx`
is self-signed and installs on any S60 3rd phone that allows self-signed
apps (App. manager > Settings > Software installation: All).
Copy it to the phone and open it. Put ROMs in `E:\GB\` (`.gb`, `.gbc`,
or `.zip` with the ROM inside).

## Keys (E72)

| Game Boy | E72 |
|---|---|
| D-pad | Navi key |
| A | Navi centre, or B |
| B | N |
| Start | Enter or Space |
| Select | M |
| Fast forward (toggle) | Q, or Menu → Fast forward |
| Pause | P or right softkey |
| Menu | Left softkey |

These are the defaults. Menu → Keys remaps them: pick a button, press a
key. Each button has up to two keys (the newest first); pressing a key the
button already has removes it; a key moved to one button is taken off any
other. "Reset to defaults" restores the table above. A letter bound to a
button loses its Q/P shortcut. Menu → Help lists the current layout.

**Pokémon mode** (first row in Menu → Keys): games like Pokémon Red/Blue
mostly need only A, B and Start, so the two softkeys next to the navi key
become **Start** (left) and **B** (right), and **Space or Enter** opens the
emulator menu instead. Pause is then P only. Other bindings stay as set.

Menu: Resume, Load ROM, Save/Load state (5 slots), Reset, Settings,
Fast forward, Keys, Help, Exit. Settings is a list that stays open: select a row to change it
(scaling, sound volume, frameskip, fast-forward speed 2x/3x/4x/max, DMG
palette, state slot, display mode, FPS/timing overlay), right softkey when done. Battery saves (`.sav`, VBA-compatible
RTC) and states (`.ss0`–`.ss4`) are stored next to the ROM.

The FPS overlay reads `emulated/drawn fps emu A scl B blt C upd D`: ms per
frame spent emulating, scaling into the bitmap, copying to the screen, and
in the LCD update. Display modes:

- **Vsync** (default): scales straight into display memory with
  `CDirectScreenBitmap` (double-buffered, flipped by the display driver at
  refresh). No copy, no tearing where the phone supports it; falls back to
  Direct by itself if not. `upd` is then the wait until the frame is on
  screen. On the E72 a synced frame takes ~33 ms (scale ~9 + display ~24),
  so ~30 frames/s are shown while the game runs at 60; with Frameskip on
  Auto every other frame is drawn so the shown ones are evenly spaced.
- **Direct**: direct screen access, blitting only the game area.
- **System**: through the window server (slowest).
