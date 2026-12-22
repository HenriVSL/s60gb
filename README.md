# S60GB

A Game Boy and Game Boy Color emulator for Symbian S60 3rd Edition phones,
made for the **Nokia E72** (S60 3rd Edition FP2, 320×240, QWERTY).

- Full-speed DMG and GBC emulation (MBC1/2/3 with real-time clock/5),
  passes Blargg's cpu_instrs and instr_timing and both acid2 tests.
- Tear-free display at an even 30 fps (or 60 fps with tearing), scaling
  modes, sound.
- Loads `.gb`, `.gbc` and `.zip` ROMs; battery saves (VBA-compatible) and
  5 save-state slots.
- Remappable keys, fast forward at 2×/3×/4×/max.

No ROMs are included. Use dumps of games you own.

## Install

Download `s60gb.sisx` from the [latest release](../../releases/latest),
copy it to the phone and open it. It is self-signed, so the phone must allow
it: App. manager → Settings → Software installation: All. On a hacked
phone the unsigned `s60gb.sis` works too.

Put ROMs in `E:\GB\` (memory card). Keys, menus and settings are described in
[gbemu/README.md](gbemu/README.md).

## Build

Everything builds on Linux. The Symbian toolchain runs in a Docker sandbox.

```
cd gbemu && make && sh tests/fetch_test_roms.sh && make test    # desktop build + tests
docker build -t s60-toolchain toolchain/docker                  # phone toolchain (once)
toolchain/dock.sh sh toolchain/setup.sh                         # needs the SDK downloads, see below
cd gbemu/symbian && ../../toolchain/dock.sh sh build.sh         # -> sis/s60gb.sis(x)
```

[DEVELOPMENT.md](DEVELOPMENT.md) covers the whole environment, including where
to get the compiler and SDK. [LESSONS.md](LESSONS.md) collects what was
learned building it: Symbian quirks and E72 display behaviour.

## Credits

- Toolchain: [gnupoc-package](https://github.com/mstorsjo/gnupoc-package),
  CodeSourcery GCCE, Nokia S60 3rd Edition FP2 SDK.
- Test ROMs (downloaded, not included): Blargg's GB tests, Matt Currie's
  dmg-acid2 and cgb-acid2, and µCity by AntonioND.

Not affiliated with Nintendo or Nokia. Released under the [MIT License](LICENSE).
