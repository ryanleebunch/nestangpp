# Fast test bench for the NES core

The full simulator in `verilator/` runs everything: menu, SD card, HDMI. This one has only the NES core and a simple memory, and
runs several frames per second. It is meant for test ROMs and for trying changes to `nes.v`, `ppu.v` and `apu.v`. It cannot find problems
with the menu, saves, SDRAM, HDMI or the chips of the mappers it leaves out. For those, use `../tests/run_tests.py` and the board.

    ./build.sh obj                           # from ../../src. A second argument names another source folder
    ./build.sh obj ../../src --all-mappers
    ./accuracycoin.py obj/Vtop 14 19.5-6
    ./test_roms.py obj/Vtop --good results/board
    ./mesen_ref.py --out out_mesen --frames 900 game.nes

The ROMs are expected in `nes_test_roms/` in the project folder (`--rom`, `--roms`), or in the folder `NESTANG_CLAUDE` if that is set.
Mesen2 is started as `Mesen` from the `PATH`. `--mesen` gives another place.

| File | Purpose |
| --- | --- |
| `top.sv`, `main.cpp` | The bench. It writes the picture, the work RAM, the video RAM and `$6000`-`$7FFF` |
| `build.sh`, `stub.py` | Build it. `stub.py` makes empty modules for the mapper chips that are left out |
| `accuracycoin.py` | Tests of AccuracyCoin, by page and number. Read its help: a few need the test before them |
| `test_roms.py`, `test_roms.txt` | 80 other test ROMs, compared with known good pictures |
| `mesen_ref.py` | Picture of any ROM from the emulator Mesen2, as a reference |

Build two versions of the source into two folders to see what a change does.

`cpu_interrupts` (80 KB) stays blank here: its size is not a power of two, and only the firmware fills the gap behind the file.

Needs Verilator, Python 3 and Pillow. The ROMs are not in git. They come from https://github.com/christopherpow/nes-test-roms and
https://github.com/100thCoin/AccuracyCoin. `test_roms.txt` expects them as `folder - file.nes`.

The same ROMs run on the real board with `tools/board_tests.py roms`.
