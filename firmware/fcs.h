#ifndef FCS_H
#define FCS_H
#include <stdint.h>
#include <stdbool.h>

// Save states of the FCEUX emulator (.fc0 to .fc9): the same as tools/fcs.py, which has more comments.
// Does not use anything of the hardware, so that verilator/tests/fcs_test.py --firmware can run it on a PC.

// a state of the board, the parts as in struct nes_state and nes_state_ext
typedef struct {
    const uint8_t *header;          // the first 16 bytes of the .nes file
    int mapper;
    int region_size;                // bytes in region
    uint32_t *chain, *chain2;       // scan chain: the first 1024 bits, and the rest
    uint8_t *oam, *palette, *ram, *vram, *chr, *cartram, *region;
    uint8_t (*prg)(uint32_t addr);  // reads the PRG ROM
} fcs_state;

int fcs_chain_bits(const fcs_state *s);                     // 0: this mapper cannot be converted
bool fcs_ready(const fcs_state *s);                         // saved in line 240, as FPGA builds from 9 do
// Both return 0, or a text why it is not possible
// out: a complete file. With mark it contains a value that only fcs_is_ours() looks for
const char *fcs_export(const fcs_state *s, bool mark, uint8_t *out, int size, int *used);
const char *fcs_import(fcs_state *s, const uint8_t *file, int size, uint8_t *buf, int buf_size);   // buf: to unpack the file
const char *fcs_unpack(const uint8_t *file, int size, uint8_t *buf, int buf_size, const uint8_t **data, int *used);
#define FCS_MARK_SIZE 33
bool fcs_is_ours(const uint8_t *file);                      // from its first 33 bytes: written by fcs_export() with mark
const uint8_t *fcs_picture(const uint8_t *data, int size);  // 256 bytes per line, 240 lines, color in [5:0]. 0 if there is none

#endif
