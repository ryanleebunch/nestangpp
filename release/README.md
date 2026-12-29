# Installing NESTang++ on the Tang Nano 20K

| File | What it is | Build | Place in the flash |
|------|------------|-------|--------------------|
| `nestang_nano20k_picorv32.fs` | FPGA design | FPGA 16 | 0 |
| `firmware.bin` | Firmware: menu, SD card, saves | 27 | 0x500000 |

Both were tested together on a Tang Nano 20K. They only fit this board.

## 1. Install openFPGALoader

- Debian, Ubuntu: `sudo apt install openfpgaloader`
- macOS with Homebrew: `brew install openfpgaloader`
- Others: see the [openFPGALoader](https://github.com/trabucayre/openFPGALoader) project

## 2. Write both files to the board

Connect the board to the PC with a USB-C cable that carries data. Then, in this folder:

    openFPGALoader -b tangnano20k -f nestang_nano20k_picorv32.fs
    openFPGALoader -b tangnano20k -f --offset 0x500000 firmware.bin

**This replaces what is in the flash of the board now.** Do not forget the offset for the firmware: without it, it overwrites the FPGA design.
If that happens, run both commands again.

## 3. Start

1. Put a FAT32 microSD card with your `.nes` files into the board. No games are included.
2. Turn the board off and on.
3. The menu shows `NESTang++`, build 27 and `FPGA: 16`.

## If something does not work

- **The board is not found, or access is denied (Linux):** try the command with `sudo`, or set up the udev rules of openFPGALoader.
- **No picture or no menu:** write both files again, then turn the board off and on.
- **Check the files:** `sha256sum -c SHA256SUMS`

To try the FPGA design without writing it to the flash, leave out `-f`. It is gone when the board is turned off. It needs the firmware in the flash.

How to go on is in the [README](../README.md) and in the [NESTang++ Handbook](https://ryanleebunch.github.io/nestangpp/nestangpp_handbook.html).
