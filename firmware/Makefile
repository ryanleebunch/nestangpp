#
# The xPack GNU RISC-V Embedded GCC
# https://github.com/xpack-dev-tools/riscv-none-elf-gcc-xpack
#
TARGET_ELF = firmware.elf
TARGET_BIN = firmware.bin
#RISCV = /opt/xpack-riscv-none-elf-gcc-13.2.0-2/bin/riscv-none-elf
RISCV ?= $(if $(shell command -v riscv-none-elf-gcc),riscv-none-elf,/opt/xPacks/xpack-riscv-none-elf-gcc-13.2.0-2/bin/riscv-none-elf)
CC = $(RISCV)-gcc
OBJCOPY = $(RISCV)-objcopy
OBJDUMP = $(RISCV)-objdump
CFLAGS  = -Wall -O2 -g -mabi=ilp32 -march=rv32i -ffreestanding
LFLAGS = -mabi=ilp32 -march=rv32i -Wl,--build-id=none,-Bstatic,-T,baremetal.ld -nostdlib
LIBS = -lgcc

SRCS := start.S firmware.c playback.c fcs.c picorv32.c serial.c terminal.c spi_sd.c spiflash.c \
	fatfs/diskio.c fatfs/ff.c fatfs/ffunicode.c
OBJS := $(SRCS:.c=.o)
OBJS := $(OBJS:.S=.o)
HDRS := $(wildcard *.h)

ifeq ($(VERBOSE),1)
  Q =
else
  Q = @
endif

default: $(TARGET_BIN)
all: default

# many calls with constants: -O2 makes these files much larger
fcs.o terminal.o: CFLAGS += -Os

%.o: %.c $(HDRS)
ifneq ($(VERBOSE),1)
	@echo CC $@
endif
	$(Q)$(CC) $(CFLAGS) -c $< -o $@

%.o: %.S $(HDRS)
ifneq ($(VERBOSE),1)
	@echo CC $@
endif
	$(Q)$(CC) $(CFLAGS) -c $< -o $@

.PRECIOUS: $(TARGET_BIN) $(TARGET_ELF) $(OBJS)

$(TARGET_ELF): $(OBJS) build.c
ifneq ($(VERBOSE),1)
	@echo CC $@
endif
	$(Q)n=$$(($$(cat build_number.txt) + 1)); \
	c=$$(git rev-parse --short=7 HEAD 2>/dev/null || echo nogit); \
	git diff --quiet HEAD -- . ':!build_number.txt' 2>/dev/null || c=$$c+; \
	$(CC) $(CFLAGS) -DBUILD_TAG="\"$$n $$c\"" -c build.c -o build.o && \
	$(CC) $(LFLAGS) $(OBJS) build.o $(LIBS) -o $@ && \
	echo $$n > build_number.txt && echo "$$n $$c" > build_tag.txt && echo "Build $$n $$c"

$(TARGET_BIN): $(TARGET_ELF) add_check.py
ifneq ($(VERBOSE),1)
	@echo OBJCOPY $@
endif
	$(Q)$(OBJCOPY) $(TARGET_ELF) $(TARGET_BIN) -O binary
	$(Q)python3 add_check.py $(TARGET_BIN) "$$(cat build_tag.txt)"

clean:
	$(Q)rm -f $(OBJS) $(TARGET_ELF) $(TARGET_BIN)

.PHONY: default all clean
