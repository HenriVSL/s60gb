# Lessons learned

From building S60GB for the Nokia E72 (December 2026). How the environment
works is in [DEVELOPMENT.md](DEVELOPMENT.md).

## Process

- **Measure on the phone before optimising.** The desktop benchmark said
  the core needed work, and it got 1.75× faster, but on the E72 emulation
  was only ~3 ms of each frame. Drawing took ~11 ms. The on-screen
  `emu / scl / blt / upd` overlay found the real bottleneck in one test
  round, and the follow-up split of drawing time showed which part to
  attack. Build that kind of instrumentation in early.
- **Real-device testing finds what tests can't.** The accuracy suite was
  14/14 green while the phone showed a crash, an annoying menu, tearing and
  a 30 Hz display limit. Every round of on-device testing changed priorities.
- **Bump the version on every build** handed to the phone (minor version in
  the `.pkg`). It makes "which build is this?" unambiguous.
- **Version the settings file and migrate it.** Add fields only at the end
  of the struct; recognise older, shorter files by size and version, and
  fill in defaults. Otherwise every update wipes the player's settings.
- **Test against real data in bulk.** The zip reader was checked against
  ~2,000 real-world zip files, verifying each extracted ROM's CRC-32,
  before going on the phone.
- **Keep downloaded tools sandboxed.** Old toolchain binaries from archives
  run only in a Docker container with no network. Commercial ROMs stay
  local and are never committed.

## Toolchain and build

- **`abld` reports success when the build fails.** One build "succeeded",
  but the link had failed and the old `.exe` was packaged; the smaller
  `.sis` was the only clue. `build.sh` now deletes the exe first and greps
  the log for errors. Always check that the binary is fresh.
- **Missing import libraries show up only at link time.** `CFbsBitGc`
  and `CFbsScreenDevice::Update()` need `bitgdi.lib`; `CDirectScreenBitmap`
  needs `scdv.lib`. If you get "undefined reference", look for the class's
  library in the SDK docs or `epoc32/release/armv5/lib`.
- **Resource include order matters.** `avkon.rsg` must be included before
  `avkon.rh`, otherwise rcomp fails with the cryptic "Link name not found"
  (default resource links in `.rh` structs need the `.rsg` ids).
- **The SDK headers mark many convenient APIs private or internal.**
  `CEikAppUi::SetEmphasis` is private in 9.3. Override `ProcessCommandL`
  and poll `MenuBar()->IsDisplayed()` to know when the menu is open.
  `CDirectScreenBitmap` is `@internalComponent`, but it is exported and works.
- **`_LIT` literals don't convert everywhere.** Some setters take
  `const TDesC&` but don't accept a `TLitC` directly: wrap in `TPtrC(...)`
  or use `_L("...")`.
- **The SDK passes `-mapcs`**, which silently overrides
  `-fomit-frame-pointer`; add `-mno-apcs-frame`. After changing MMP
  options, run `abld reallyclean`, because objects are not rebuilt on
  option changes. Check the result in the disassembly or `.map`.
- **Interactive tools hang in a non-TTY container.** `makekeys` asks for a
  passphrase; use `openssl req -new -x509 -nodes -sha1 -newkey rsa:2048 ...`
  instead. Symbian 9 wants RSA and SHA-1.
- **GCC 4.5 + Symbian** needs gnupoc's `fix_csl_gcc_eh`, which merges
  `libgcc_eh.a` into `libgcc.a`. The CodeSourcery compiler is 32-bit, so
  the container needs i386 libraries.
- **`-Wno-ctor-dtor-privacy` warnings on C files** and the SDK's
  `dllimport`/deprecated warnings are noise; filter them so real warnings
  from `/work/gbemu` stand out.
- `offsetof`/`_FOFF` on a class with `TBuf` members warns ("non-static
  data member of NULL object"); use size arithmetic when the layout is
  known.

## Symbian UI (AVKON)

- **A hand-written `DIALOG` resource for `CAknMessageQueryDialog`
  crashed on the phone.** Use the stock `R_AVKON_MESSAGE_QUERY_DIALOG`
  with `NewL(text)` + `SetHeaderTextL`.
- **Menu cascades close after each pick**, which is bad for settings. Use a
  `CAknListQueryDialog` in a loop instead, with "Change/Done" softkeys:
  pick a row, change the value, reopen on the same row with
  `ListBox()->SetCurrentItemIndex()`.
- **Modal key capture:** a small `CCoeControl` with its own window, put on
  the control stack at `ECoeStackPriorityDialog`, waiting on a
  `CActiveSchedulerWait` until it sees `EEventKeyDown`. Act on key-down
  only, so the key-up of the key that opened it is ignored.
- **E72 key codes:** letter keys give scan codes equal to uppercase ASCII.
  Softkeys are `EStdKeyDevice0`/`EStdKeyDevice1`, and the navi centre is
  `EStdKeyDevice3`. Map by scan code for key-down/up (held buttons);
  softkey actions come as `EEventKey` codes `EKeyDevice0/1`.

## Display and performance on the E72

- **Plain direct screen access tears.** `CDirectScreenAccess` + `BitBlt` +
  `Update()` reached 59 fps but tore visibly. Window-server drawing
  ("System") was slower and no better.
- **`CDirectScreenBitmap` with `EDoubleBuffer` removes tearing on the
  E72.** `Create()` succeeds, `BeginUpdate()` gives a pointer into display
  memory, and `EndUpdate(TRequestStatus&)` flips at refresh.
- **The tear-free ceiling is ~30 Hz.** A synced frame takes ~9 ms to fill
  plus ~24 ms until `EndUpdate` completes, so ≈33 ms per frame. The likely
  cause is a "smart" LCD panel with its own memory and a slow transfer
  that only fits every other refresh; this is an inference, not documented
  by Nokia. Drawing every other frame keeps the 30 evenly spaced, which
  plays fine in practice (e.g. Pokémon). Fast forward stays smooth for the same
  reason (emulate N frames, show every 2N-th).
- **Display memory is slow to write and very slow to read.** Scaling
  straight into it took 11 ms instead of 3 ms into a bitmap. Never read
  back from it (the scaler used to duplicate rows by reading them back).
  Build rows in normal memory and `memcpy` them out; the system memcpy
  uses burst writes.
- **Emulation got slower (≈3 → 6–8 ms/frame) while Vsync was active**,
  probably because the display hardware competes for memory.
- **Async requests need an active object.** A completed
  `TRequestStatus` signals the thread; if no active object owns it, the
  active scheduler panics with a stray signal. `CDsbWaiter` owns the
  `EndUpdate` request. Its `Cancel()` simply waits for completion, which
  is fine because the driver always completes.
- **A completion can't be handled while the emulation tick is running.**
  The display looked busy for longer than it was, so frames were dropped.
  The fix: remember the waiting frame and present it from the completion
  handler.
- **Time with `User::FastCounter`** (frequency from `HAL
  EFastCounterFrequency`); the normal tick is too coarse.

## Emulator core

- **Skip idle time instead of stepping through it.** Games spend most of
  each frame in HALT. An event scheduler (run the CPU until the next
  PPU/timer/serial event; jump straight there when halted) cut host time
  from 140 to 100 µs/frame. Hardware state is updated lazily (`gb_sync`)
  before any IO access.
- **The renderer was half the core time.** A 256-entry table that spreads
  the bits of a tile byte, plus a single pass that writes the final colour,
  brought it to 80 µs/frame. Re-run the acid2 tests after renderer changes:
  they are pixel-exact.
- **gprof misattributes static functions** in an -O2 build (render_line
  showed up as `gb_state_load`). Sanity-check profiles against call counts.
- **Skipping the render of frames that won't be shown** (`skip_render`) is
  a free win once the display rate is lower than the emulation rate. At
  2× fast forward the E72 measured 119 emulated / 29 shown fps with emu
  3.2 ms per frame (3 of 4 frames not rendered), scl 4.2 ms: about half
  the CPU. 3× (179 fps) and 4× (239 fps) also held full speed; emu time per
  frame depends heavily on the scene, so compare in the same place. Max
  (uncapped) reached 580 fps (~9.7×) in one scene and ~800 fps (~13×)
  walking around the map; walking turned out to be lighter, not heavier.
