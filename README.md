# DS Emulator

A Nintendo DS emulator built from scratch in C++ — a Steam Deck surprise.
Warm-up project: [chip8](https://github.com/lukemallen4-bot/chip8).

## Roadmap
- [x] Step 0 – Toolchain, SDL2 window, two DS screens, layouts, touch mapping
- [x] Step 1 – ARM CPU core: registers, flags, modes, condition codes, instruction decoding
- [ ] Step 2 – Executing instructions
  - [x] 2a – execution loop, ALU + barrel shifter, MRS/MSR, branches, SWI/undefined
  - [x] 2b – loads/stores, multiplies, swap, ARM9 DSP extras, CP15
  - [x] 2c – Thumb (16-bit) instructions + ARM/Thumb interworking
  - [ ] 2d – test ROMs (moved into Step 3/4: they need a screen)
- [ ] Step 3 – Turning two CPUs into a DS
  - [x] 3a – memory map, both CPUs running, ROM loading (direct boot), buttons, VRAM display mode
  - [x] 3b – interrupts, timers, DMA, IPC between the CPUs, cartridge reads, BIOS calls in C++ (no BIOS files needed)
- [x] Step 4 – 2D graphics
  - [x] 4a – VRAM bank mapping, both 2D engines: tiled/affine/bitmap backgrounds, sprites, extended palettes, master brightness
  - [x] 4b – windows, blending, mosaic, bitmap/window sprites, large bitmap; touchscreen (ARM7 SPI); save chips (EEPROM/flash, .sav files)
- [ ] Step 5 – cycle timing, remaining DMA modes, real-time clock, keypad IRQ, speed
- [ ] Step 6 – 3D engine, sound
- [ ] Step 7 – Steam Deck packaging
- [ ] Step 8 – Web version (Emscripten/WebAssembly): play in a phone browser, touch = stylus, saves in browser storage

## Build (Windows)
Needs: Visual Studio 2026 (or 2022) with **Desktop development with C++**
(includes CMake and Ninja). SDL2 is downloaded automatically on the first build.
Uses Ninja instead of MSBuild — faster, and what VS Code's CMake Tools uses.

Open **Developer PowerShell for VS**, switch to the 64-bit compiler, then build:
```
& "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\Launch-VsDevShell.ps1" -Arch amd64 -HostArch amd64
cd C:\ds-emulator
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release   # first time only
cmake --build build
.\build\ds_emulator.exe
```
After the first time, only `cmake --build build` is needed to rebuild.

## Build (Linux / Steam Deck)
```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/ds_emulator
```

## Tests
```
.\build\arm_tests.exe          # or: ctest --test-dir build
```

## Checking the CPU against another emulator (optional)
`tools/fuzz/diff.py` runs random instructions on our CPU and on Unicorn's
ARM946 model (QEMU-based) and compares every register and flag:
```
pip install unicorn
python tools/fuzz/diff.py build/cpu_fuzz_harness.exe 20000
```
`tools/testgen/` has the scripts that assembled the test programs (needs LLVM).

## Running
```
.\build\ds_emulator.exe tools\homebrew\hello.nds
```
or start `ds_emulator.exe` and drag a `.nds` file onto the window.

Our own test programs (source in `tools/homebrew/`, rebuilt with
`python tools/homebrew/build.py`, needs LLVM):
- `hello.nds` – move the square with the D-pad, change its colour with
  A/B/L/R/Start/Select; the bar at the top is driven by the ARM7.
- `systest.nds` – 17 checks of interrupts, timers, DMA, the IPC mailbox,
  cartridge reads and BIOS calls; a green square per passing test.
- `gfxtest.nds` – a fixed scene for the 2D engines: tiles, flips, palettes,
  scrolling, priorities, sprites (top); a zoomed, dimmed bitmap (bottom).
- `fxtest.nds` – windows, blending and special sprites (top); mosaic and
  brightening (bottom). Also writes to the save chip and reads the
  touchscreen - check `fxtest.sav` appears next to it.

## Saves
A game saves to a `.sav` file next to the `.nds` (e.g. `C:\roms\Pokemon.nds`
→ `C:\roms\Pokemon.sav`), written within a second of the game saving and
again on exit. It's the raw save chip contents, the same format melonDS uses
(DeSmuME `.dsv` files load too). The save chip type comes from a short list
of known games (`src/ds/nds_spi.cpp`: all Pokémon Gen 4/5) or from the size
of an existing `.sav`; for other games it's a guess, printed in the console.

No BIOS files are needed: the BIOS calls are done in C++ (`src/ds/hle_bios.cpp`),
with a tiny replacement for the BIOS's interrupt code (`tools/hle_bios/stub.s`).

## Controls
| DS | Keyboard | Controller (by position) |
|---|---|---|
| D-pad | arrow keys | D-pad / left stick |
| A / B / X / Y | X / Z / S / A | right / bottom / top / left face button |
| L / R | Q / W | shoulder buttons |
| Start / Select | Enter / Right Shift or Backspace | Start / Back |

Touchscreen: hold the left mouse button on the bottom screen (on the Steam
Deck, just touch the screen).

Tab = stacked / side-by-side · F11 = fullscreen · F12 = debug report in the console · Esc = quit

Game files, BIOS and firmware dumps are never committed (see `.gitignore`).
