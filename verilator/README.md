# Verilator simulation of nestang_top with the PicoRV32 loader

Simulates `nestang_top` as configured in `../nestang_nano20k_picorv32.gprj`. The unmodified PicoRV32 firmware boots from SPI flash, shows the menu, reads the SD
card, and loads and starts games.

## Usage

Needs Verilator 5, SDL2 (`libsdl2-dev`), mtools and xxd. The firmware is built if there is no `../firmware/firmware.bin`, which needs a RISC-V GCC.

    cd verilator
    make run ARGS="--fast-boot"

Without games of your own, the free puzzle nes15 is on the card. To use yours:

    mkdir -p sdcard; cp some_game.nes sdcard/
    make sdimage                            # or: make sdimage SD_DIR=~/roms SD_MB=256

| Variable   | Default                                    |                                            |
|------------|--------------------------------------------|--------------------------------------------|
| `FIRMWARE` | `../firmware/firmware.bin`       | `firmware.bin` from a NESTang release up to v0.12, or built from `firmware/` in this repository |
| `GPRJ`     | `../nestang_nano20k_picorv32.gprj`         | project to take the file list from         |
| `SD_IMG`   | `sd.img`                                   | SD card image                              |
| `ARGS`     |                                            | simulator options, `ARGS=--help` lists them |
| `TRACE`    | 0                                          | 1 builds with waveform support             |

Keys: arrows, Z = B, X = A, A = Y, S = X, Q/W = L/R, Enter = Start, Right Shift = Select, F12 = screenshot,
Esc = quit. It is a SNES pad: B and Y are the NES A and B buttons. `--pad nes` connects NES pads instead, and `--press` then takes the NES names. Hold keys for a few seconds, as the
simulation runs at about 1/40 of real time.

Runs without a window can be scripted. This loads the first ROM on the card and takes a screenshot:

    make run ARGS="--headless --fast-boot --ms 2900 --press 500:a --press 1150:down:60 --press 1500:a --shot 2800:/tmp/game.bmp"

Waveform of 10 ms around the start of the firmware (view with gtkwave):

    make run TRACE=1 ARGS="--headless --fast-boot --ms 12 --trace /tmp/boot.fst"

## Tests for save states

`../src/savestate.sv` freezes the NES in vertical blank and shifts its registers through a scan chain. These options test it
without the firmware, on the first game on the card:

- `--load-state T:FILE`, `--save-state N:FILE` and `--ram-log FILE` load and save a `.ss1` file without the menu and log the work RAM. For `tools/fcs.py`, mapper 0 only
- `--state-test T:N` saves the NES at T ms, runs N frames, overwrites the registers with random data, restores everything and
  runs the N frames again. Every 6502 access, pixel and sound sample must be the same. It prints PASSED or FAILED.
- `--freeze-test T:N` freezes the NES for N or more clks every frame. `--nes-log FILE` writes one line per frame: frame,
  6502 cycles, checksum since the start, checksum of this frame only, ms. Compare the files (without ms) from a run with and
  without freezing.

SDRAM, sprite memory, the palette, cartridge RAM and the RAM inside MMC5 and N163 are copied by the simulator. `--state-test`
works for mappers whose registers are in the chain, see `scan_ok` in `../src/cart.sv`. Only the waveform position of the N163
sound channels is not in the chain; the game cannot see it.

## What is simulated

- All design files in the project, including the SDRAM controller, OSD and HDMI scaler, at the real clock
  ratios (clk 21.45 Mhz, fclk 64.35 Mhz, hclk 74.25 Mhz).
- `models.h`: SDRAM chip, W25Q64 SPI flash with the firmware at 0x500000, SDHC card in SPI mode, SNES or NES pad
  on port 1. UART output of the firmware is printed.
- `gowin_sim.sv`: Gowin PLLs (clocks come from `sim_main.cpp`) and primitives.

Not simulated: TMDS serialization (the picture is taken from `rgb` in `nes2hdmi.sv`), HDMI audio clock
packets, sound output, setup/hold timing. "Update FPGA Design" in the Setup menu writes the
flash model, but there is no FPGA to reconfigure. `--flash-save FILE` keeps the result, `--flash-fault ADDR` makes the first write to an
address fail.

`--ram-fill SEED` fills the NES work RAM with random data when a game is loaded, as on the board, where it keeps what the last
game left. Without it the RAM starts as zeros, which hides bugs. Each SEED gives other data, 0 turns it off.

`--skip N` stops the HDMI clock for N of every N+1 frames to save time. `--fast-boot` skips most of the
425 ms copy of the firmware from flash to SDRAM.

## NANO

`sdram_nes.v` needs the macro `NANO` for the 32-bit SDRAM of Tang Nano 20K. Upstream commit 178b192 dropped it
from `src/boards/nano20k.v`; it is restored there. Without it the column address is wrong, memory locations
512 bytes apart overlap, and the firmware does not start.
