# Simulator tests

`run_tests.py` starts games in the simulator with the real firmware, presses buttons, and checks the results.

    ./run_tests.py               # quick regression set, 30 minutes on a busy computer
    ./run_tests.py --full        # also EEPROM saves and every game in test_roms/, an hour or more
    ./run_tests.py 016a 024a     # only these games of test_roms/
    ./run_tests.py --shots 4000,8000,12000 016a      # only screenshots, at these ms after loading
    ./run_tests.py --help

It builds the simulator if the source has changed, runs several games at once (`-j N`), prints one line for each test, and
returns 0 only if all of them ran and passed. Logs and pictures go to `out/`, which is not in git.

It needs Python 3, `mtools` and `dosfstools`, and `firmware/firmware.bin` (run `make` in `firmware/`).

| Test | Passes when |
| --- | --- |
| `game` | The game loads. If its mapper has save states: after saving, running 12 frames, scrambling the registers and restoring, the same 12 frames follow, with the same memory and registers at the end |
| `menu` | A state is saved and loaded with the menu, and again after a restart. At least 40 frames after loading repeat those after saving, and the card has no file system errors |
| `slots` | "save": two saves in two slots, the menu shows the picture of each. "overwrite": asks first, and replaces only the chosen slot. "full": no space for the picture, but the state is good. "fceux": a state made by FCEUX is taken from the card, shown and loaded. "own": the board's own file for FCEUX is loaded if the slot has nothing else. The last two need FCEUX |
| `shot` | "5) Save screenshot" twice gives two equal files with the next free numbers, at least 99.5% of the dots are as on the screen, and with a full card there is no broken file. The game must show a still picture |
| `playback` | "6) Record / playback": a recorded game is played twice, and the work RAM is the same in every picture |
| `pad` | The same buttons on an NES controller (`--pad nes`) and on an SNES controller do exactly the same in every frame. Fails if the FPGA does not recognize the NES controller |
| `freeze` | Freezing the NES again and again does not change what it does |
| `update` | "Update FPGA Design" and "Update Loader Firmware" in the Setup menu write a good file to the flash, also after a write error, and refuse incomplete, damaged and wrong files. New firmware must also start |
| `eeprom` | What a test ROM (`make_eeprom_rom.py`) writes to a Bandai EEPROM reaches the save file, and is still there after a restart |

Nothing checks whether the picture or the sound is right. Look at the `.bmp` files in `out/`.

## Typed commands and Y-modem

`serial_test.py` compiles `firmware/serial.c`, `terminal.c` and FatFs as a program for the PC (`serial_host/`) and tests it with `sb` and
`rb`, a minute. Needs `lrzsz`, `mtools` and `g++`. `--port` tests the simulator (`--serial NAME`) or the board instead.

## Reference pictures from FCEUX

`fceux_ref.py` runs a game in the FCEUX emulator without a window, to see how it should look and whether its header is right.

    ./fceux_ref.py --headers                 # games in test_roms/ whose header FCEUX corrects
    ./fceux_ref.py 066b --press 8300:start --shot 5000,10000     # times in ms from the start of the game

The buttons have the same names as in the simulator (`b` is NES A, `y` is NES B). It needs `fceux` 2.6 in the `PATH`, or `--fceux`.
The pictures go to `out/fceux_*.png` and have to be compared by eye. How to use it to find a bug is described under
"Comparing with FCEUX" in `nestangpp_handbook.html`.

## Save states to and from FCEUX

`save_ram_test.py` checks whether games can write to their own save memory (`$6000-$7FFF`, battery saves). FCEUX looks for button presses that
make a game write there, the core plays the same in `nes_bench`, and each write that the mapper refuses is counted. Needs FCEUX.

    ./save_ram_test.py                       # all games with a battery in test_roms/ and nesroms/
    ./save_ram_test.py GAME.nes

`fcs_test.py` tests `tools/fcs.py`, which converts save states. The registers of the cartridge chips are in `tools/fcs_mappers.py`.

    ./fcs_test.py --tables                   # random values in all registers, there and back, 5 s
    ./fcs_c_test.py [DIR ...]                # firmware/fcs.c, the same converter in the firmware, must give the same as tools/fcs.py. 15 s
    ./fcs_test.py --both-ways                # FCEUX to NESTang and back, all games in test_roms/1_with_save_states, about a minute

Two more tests need the board, see `./fcs_test.py --help`. Expected there: 003a, 180a and 205a (board to FCEUX) and 133a and 180a (FCEUX to board) are reported as
different. The reasons are in "Save states for the FCEUX emulator" in `nestangpp_handbook.html`. Run the first three after every change of a scan chain. `tools/fcs.py` with `tools/fcs_mappers.py` and `firmware/fcs.c` must be changed together.

## Games

The games are not in git. They are looked up in `test_roms/`, by number or file name, and then in `nesroms/` (`--roms`). Both are
in the project folder. If `NESTANG_CLAUDE` is set, `nesroms/` is looked for in that folder instead. The quick set
needs `Super Mario Bros. (PC10).nes`, `Super Mario Bros. 3 (PC10).nes`, `Castlevania III - Dracula's Curse (U) [!].nes` and
`023b Crisis Force.nes`. A game that is missing is reported as `SKIPPED`, and the result is then not 0.
