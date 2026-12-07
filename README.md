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
  - [ ] 3b – BIOS (dumps or emulated calls), IPC between the CPUs, cartridge reads
- [ ] Step 4 – 2D graphics engines, input, touchscreen
- [ ] Step 5 – Cartridge, saves, timers, DMA, interrupts
- [ ] Step 6 – 3D engine, sound
- [ ] Step 7 – Steam Deck packaging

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

`tools/homebrew/hello.nds` is our own tiny test program (source in
`tools/homebrew/hello/`, rebuilt with `python tools/homebrew/build.py`, needs LLVM):
move the square with the D-pad, change its colour with A/B/L/R/Start/Select;
the bar at the top is driven by the ARM7.

## Controls
| DS | Keyboard | Controller (by position) |
|---|---|---|
| D-pad | arrow keys | D-pad / left stick |
| A / B / X / Y | X / Z / S / A | right / bottom / top / left face button |
| L / R | Q / W | shoulder buttons |
| Start / Select | Enter / Right Shift or Backspace | Start / Back |

Tab = stacked / side-by-side · F11 = fullscreen · Esc = quit

Game files, BIOS and firmware dumps are never committed (see `.gitignore`).
