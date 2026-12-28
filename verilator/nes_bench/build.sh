#!/bin/bash
# build.sh OBJDIR [SRCDIR] [--all-mappers]: builds OBJDIR/Vtop from the NES core in SRCDIR (default: ../../src).
# Without --all-mappers, the mapper chips that the test ROMs do not need are left out. That is faster
D=$(cd "$(dirname "$0")" && pwd); o=$(realpath -m "${1:?build.sh OBJDIR [SRCDIR] [--all-mappers]}"); s=$(realpath "${2:-$D/../../src}"); mkdir -p "$o"
if [ "$3" = --all-mappers ]; then m=("$s"/mappers/*.sv)
else m=("$s"/mappers/{generic,misc,MMC1,MMC2,MMC3}.sv "$o/stubs.sv"); python3 "$D/stub.py" "$s" "$o/stubs.sv" || exit 1; fi
${VERILATOR:-verilator} --cc --exe --build -j 6 --top-module top --Mdir "$o" -I"$s" -O3 --x-assign fast --x-initial fast --no-assert \
  -Wno-fatal -Wno-lint -Wno-style -Wno-MULTIDRIVEN -Wno-TIMESCALEMOD -MAKEFLAGS "OPT_FAST=-O3 OPT_SLOW=-O1 OPT_GLOBAL=-O3" -CFLAGS "-O3 -march=native" \
  "$s/t65/T65_Pack.v" "$D/top.sv" "$s"/{nes,apu,ppu,dpram}.v "$s/cart.sv" "$s/EEPROM_24C0x.sv" "${m[@]}" \
  "$s"/t65/{T65,T65_ALU,T65_MCode}.v "$D/main.cpp" > "$o/build.log" 2>&1 && echo "built $o/Vtop" || { grep -i error "$o/build.log" | head -20; exit 1; }
