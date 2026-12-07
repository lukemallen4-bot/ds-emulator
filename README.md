# DS Emulator

A Nintendo DS emulator built from scratch in C++ — a Steam Deck surprise.
Warm-up project: [chip8](https://github.com/lukemallen4-bot/chip8).

## Roadmap
- [x] Step 0 – Toolchain, SDL2 window, two DS screens, layouts, touch mapping
- [ ] Step 1 – ARM CPU core: registers, flags, instruction decoding
- [ ] Step 2 – ARM + Thumb instructions, verified against test ROMs
- [ ] Step 3 – DS memory map, both CPUs (ARM9 + ARM7), BIOS, boot
- [ ] Step 4 – 2D graphics engines, input, touchscreen
- [ ] Step 5 – Cartridge, saves, timers, DMA, interrupts
- [ ] Step 6 – 3D engine, sound
- [ ] Step 7 – Steam Deck packaging

## Build (Windows)
Needs: Visual Studio 2022 Community with **Desktop development with C++**
(includes CMake). SDL2 is downloaded automatically on the first build.

Open **Developer PowerShell for VS 2022**, then:
```
cd C:\ds-emulator
cmake -S . -B build
cmake --build build --config Release
.\build\Release\ds_emulator.exe
```

## Build (Linux / Steam Deck)
```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/ds_emulator
```

## Controls (Step 0)
L = toggle stacked / side-by-side · F11 = fullscreen · C = clear · Esc = quit
Click or drag on the bottom screen = stylus

Game files, BIOS and firmware dumps are never committed (see `.gitignore`).
