# Verilator simulation of nestang_top as configured in nestang_nano20k_picorv32.gprj. See README.md.

VERILATOR ?= $(shell command -v verilator || echo /usr/local/bin/verilator)
ROOT      := $(abspath ..)
GPRJ      ?= $(ROOT)/nestang_nano20k_picorv32.gprj
FIRMWARE  ?= $(ROOT)/firmware/firmware.bin
SD_DIR    ?= sdcard
SD_IMG    ?= sd.img
SD_MB     ?= 64
ARGS      ?=
TRACE     ?= 0

OBJ := obj_dir$(if $(filter 1,$(TRACE)),_trace)
EXE := $(OBJ)/Vnestang_top

# Verilog files enabled in the Gowin project, in project order (iosys and the board file must
# come before nestang_top.sv because of their macros).
GPRJ_SRCS := $(shell sed -n 's/.*<File path="\([^"]*\)" type="file.verilog" enable="1".*/\1/p' $(GPRJ))
# Replaced for simulation: Gowin PLLs and an HDMI packet -> gowin_sim.sv
SRCS := $(filter-out src/pllr/% src/hdmi2/audio_clock_regeneration_packet.sv,$(GPRJ_SRCS))
# The board file and T65_Pack.v hold packages, so they go first
PKGS := $(filter src/boards/%.v src/t65/T65_Pack.v,$(SRCS))
SRCS := $(addprefix $(ROOT)/,$(PKGS) $(filter-out $(PKGS),$(SRCS)))

# -UVERILATOR: use the real output parts in hdmi2/serializer.sv, see gowin_sim.sv
VFLAGS := --cc --exe --build -j 0 --top-module nestang_top --pins-inout-enables --Mdir $(OBJ) \
	-UVERILATOR -I$(ROOT)/src \
	-O3 --x-assign fast --x-initial fast --no-assert \
	-Wno-fatal -Wno-lint -Wno-style -Wno-MULTIDRIVEN -Wno-TIMESCALEMOD -Wno-UNOPTPUBLIC \
	-Wwarn-IMPLICITSTATIC -Wwarn-LATCH \
	$(if $(filter 1,$(TRACE)),--trace-fst) \
	-CFLAGS "-O3 -march=native -std=c++17 $(shell sdl2-config --cflags)" \
	-LDFLAGS "$(shell sdl2-config --libs)"

.PHONY: build run sdimage clean

build: $(EXE)

$(EXE): $(SRCS) $(GPRJ) gowin_sim.sv public.vlt sim_main.cpp models.h state_test.h Makefile
	$(VERILATOR) $(VFLAGS) public.vlt gowin_sim.sv $(SRCS) sim_main.cpp
	@touch $@

# FAT32 SD card image with everything in $(SD_DIR)
sdimage:
	@ls $(SD_DIR)/* > /dev/null 2>&1 || { [ "$(SD_DIR)" = sdcard ] || { echo "No files in $(SD_DIR)"; exit 1; }; \
	    echo "No games in sdcard/, so the free puzzle nes15 goes there"; mkdir -p sdcard && xxd -r -p $(ROOT)/src/roms/nes15.hex > sdcard/nes15.nes; }
	rm -f $(SD_IMG).tmp
	truncate -s $(SD_MB)M $(SD_IMG).tmp
	mformat -i $(SD_IMG).tmp -F -v NESTANG ::
	mcopy -i $(SD_IMG).tmp -s $(SD_DIR)/* ::
	mv $(SD_IMG).tmp $(SD_IMG)
	mdir -i $(SD_IMG) ::

# Only if there is none. After a change in ../firmware, run make there
$(ROOT)/firmware/firmware.bin:
	$(MAKE) -C $(ROOT)/firmware

$(SD_IMG):
	$(MAKE) sdimage

# nes2hdmi.sv reads background.txt from the current directory, so run in src/assets
run: $(EXE) $(SD_IMG) $(FIRMWARE)
	cd $(ROOT)/src/assets && $(abspath $(EXE)) --firmware $(abspath $(FIRMWARE)) --sd $(abspath $(SD_IMG)) $(ARGS)

clean:
	rm -rf obj_dir obj_dir_*
