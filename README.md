# NESTang++

An extended version of [NESTang](https://github.com/nand2mario/nestang), the NES for Sipeed Tang FPGA boards by nand2mario.
NESTang++ is developed and tested on the **Tang Nano 20K**, with the loader on a RISC-V processor inside the FPGA (PicoRV32).
It is based on NESTang v0.12 and was changed in December 2026. It is not an official release of NESTang.

New in NESTang++:

- Battery saves on the SD card, for games that can save
- Save states: ten slots per game with pictures, for 60 mappers
- Save states that can be exchanged with the emulator FCEUX, in both directions
- More mappers, and many corrections in the CPU, picture and sound
- The NES stands still while the menu is open
- Screenshots on the SD card
- Record how you play a game, and let the board play it again
- Files to and from the SD card over USB, with Y-modem or `tools/nestang.py`
- Updates of the FPGA design and the firmware from the SD card

**The full description is the [NESTang++ Handbook](https://ryanleebunch.github.io/nestangpp/nestangpp_handbook.html).** It also lists the
mappers and known faults, and explains how everything works and how to build and test it.

## What you need

- A Tang Nano 20K
- One or two NES or SNES controllers, connected through level shifters: see [NES controllers](doc/NESGamepad.md).
  DualShock 2 and USB controllers are not supported
- An HDMI screen
- A microSD card, formatted as **FAT32**. exFAT is not supported
- Your own game files (`.nes`). **No games are included**

## Installing

The FPGA design and the firmware are ready to use in the [release](release/README.md) folder, with the instructions. In short, with
[openFPGALoader](https://github.com/trabucayre/openFPGALoader):

    cd release
    openFPGALoader -b tangnano20k -f nestang_nano20k_picorv32.fs
    openFPGALoader -b tangnano20k -f --offset 0x500000 firmware.bin

This replaces what is in the flash of the board now. Turn the board off and on afterwards.

## Playing

1. Copy your games to the SD card. Folders are fine.
2. Choose "Load ROM from SD card" in the menu.
3. In a game, **Select + Right** opens the menu, with save states, screenshots, recordings and Setup.
4. Games with a battery save by themselves to `/saves` on the card. Open the menu once before you switch off, so that the save is written.

## Building

    git clone https://github.com/ryanleebunch/nestangpp.git

- Firmware: the [xPack RISC-V GCC](https://github.com/xpack-dev-tools/riscv-none-elf-gcc-xpack) with its `bin` folder in the `PATH`, then `make` in `firmware/`
- FPGA design: Gowin IDE with `nestang_nano20k_picorv32.gprj`
- Simulator: `cd verilator`, then `make run ARGS="--fast-boot"`. It needs Verilator, see [its README](verilator/README.md)

Only the Tang Nano 20K is supported. The files for the other boards are in the original NESTang.

## License and thanks

GPL version 3, see [COPYING](COPYING). Parts of the code have their own licenses, which are in the files.
`src/roms/nes15.hex`, the game in the simulator when you have none of your own, is a puzzle by Mathew Brenaman with a [BSD license](src/roms/LICENSE.nes15.txt).

Thanks to nand2mario for [NESTang](doc/README_nestang.md), and to the authors of the projects it is built from. They are listed in the handbook
under "Code origins". Much of NESTang++ was written with the help of Claude.

Not connected with or approved by Nintendo.
