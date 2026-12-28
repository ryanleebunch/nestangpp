// Save states of the FCEUX emulator, see fcs.h. This is tools/fcs.py and tools/fcs_mappers.py in C, in the same order and with the
// same names: change both together, and run verilator/tests/fcs_test.py --firmware, which compares them.
#include <stddef.h>
#include <string.h>
#include "fcs.h"

#define VERSION 20604                   // of FCEUX, in the file
#define NMI_LATE 11                     // dots. FCEUX starts the vertical blank this much later than a NES, counted from line 240

static const char *error;               // the first one
static void fail(const char *text) { if (!error) error = text; }

// ---- The registers in the scan chain, by name. Those of the mapper begin with a dot

#define LENGTH(n) " " n "halt:1 " n "len," n "len_next:8 " n "on_1," n "clear," n "on:1"
#define ENV(n)    " " n "env_div:4 " n "env_reload," n "env_loop," n "env_off:1 " n "vol," n "env:4"
#define SQUARE(n) LENGTH(n) ENV(n) " " n "duty:2 " n "sw_on," n "sw_neg," n "sw_reset:1 " n "sw_period," n "sw_div," n "sw_shift:3 " \
                  n "period:11 " n "timer:12 " n "seq:3"

static const char fields[] =
    "pad1,pad2:8 pad_clock:2 odd:1 dma_dmc:1 dma_spr:2 dma_last:8 dma_addr:16 "
    "PC:16 IR,S:8 bcd:1 ops:11 wrn,nmi_cycle,irq_cycle,rdy_mod:1 A,X,Y,P,BusA,BusB,BusB2,AD:8 BAL:9 BAH,DL:8 "
    "nmi_entered:1 mcycle:3 rst_cycle,nmi_act,irq_req,nmi_req,nmi_n,irq_n:1 enabled,enabled_1:5"
    SQUARE("q0_") SQUARE("q1_") LENGTH("t_")
    " t_period,t_applied,t_timer:11 t_seq:5 t_lin_period,t_lin_period_1,t_lin:7 t_ctrl,t_reload:1 t_latch:4" LENGTH("n_") ENV("n_")
    " n_short:1 n_shift:15 n_period:4 n_timer:11 n_clock:1 "
    "d_irq_on,d_loop:1 d_freq:4 d_start,d_length:8 d_left:12 d_buffer:8 d_timer:9 d_vol,d_vol_next:7 d_silence,d_full:1 d_shift:8 "
    "d_bits:3 d_on,d_on_1,d_on_2,d_on_3:1 d_addr:15 d_irq,d_clock:1 "
    "f_irq,f_irq_buf,f_mode_2,f_mode,f_irq_off,f_reset_2,f_w1,f_w2:1 f_pos:15 "
    "cycle:9 vblank:1 line:9 prerender,even:1 incr:1 v,t:15 x:3 toggle:1 oam_ptr:8 spr_p:3 spr_state:2 oam_data:8 "
    "spr0_curr,overflow,spr_overflow,spr0,rendering,spr0_hit,obj_patt,bg_patt,obj_size,nmi_on,gray,bg_clip,obj_clip,bg_on,obj_on:1 "
    "emphasis:3 nmi_flag:1 vram_latch:8 vram_delayed:1 ppu_bus:8 joy_out:3 open_bus:8";

#define CHR8 ".chr0,.chr1,.chr2,.chr3,.chr4,.chr5,.chr6,.chr7"
#define VRC_IRQ " .irq_mode,.irq_after:1 .latch,.counter:8 .scalar:7 .line:2 .irq_enable,.timeout:1"
#define MMC3_FIELDS ".irq_reg:5 .select:3 .prg_mode,.chr_mode,.mirroring,.irq_enable,.irq_reload:1 .latch,.counter:8 .ram_enable,.ram_protect:4 " \
                    ".chr0,.chr1,.chr2,.chr3,.chr4,.chr5:8 .prg0,.prg1,.prg2:6 .a12_ctr:4 .last_a12:1"
#define N163_FIELDS ".chr_en:2 .prg0,.prg1,.prg2:6 " CHR8 ",.chr8,.chr9,.chr10,.chr11:8 .mirroring:2 .timeout:1 .counter:16"

enum { NONE, NOTHING, MAPPER28, MMC1, MMC2, MMC3, MMC3_BLOCK, MMC6, RAMBO1, MAPPER13, MAPPER34, MAPPER66, MAPPER71, MAPPER79, MAPPER225,
       MAPPER228, MAPPER91, MAPPER68, MAPPER69, VRC1, VRC24, VRC6, MAPPER18, MAPPER16, N163, N163_210, MMC5, JYCOMPANY };

static const char *const chip_fields[] = {
    [NOTHING] = "",
    [MAPPER28] = ".a53chr:2 .inner:4 .mode,.outer:6 .selreg:3 .security:4",
    [MMC1] = ".shift,.control,.chr0,.chr1,.prg:5 .delay:1",
    [MMC2] = ".prg:4 .c0a,.c0b,.c1a,.c1b:5 .mirroring,.latch0,.latch1:1",
    [MMC3] = MMC3_FIELDS,
    [MMC3_BLOCK] = MMC3_FIELDS " .block47:1 .block:3",
    [MMC6] = MMC3_FIELDS " .block47:1 .block:3 .ram6_enabled:1 .ram6:2",
    [RAMBO1] = ".a12_edge:1 .a12_ctr:2 .select:4 .prg_mode,.chr_k,.chr_mode,.mirroring,.irq_enable,.irq_reload:1 .latch,.counter:8 "
               ".irq_delay:2 .chr0,.chr1,.chr2,.chr3,.chr4,.chr5,.chr8,.chr9:8 .prg0,.prg1,.prg2:6 .cycle_mode,.next_cycle_mode:1 .cycles:2 .irq:1",
    [MAPPER13] = ".chr:2",
    [MAPPER34] = ".prg:6 .chr0,.chr1:4",
    [MAPPER66] = ".prg:5 .chr:7",
    [MAPPER71] = ".prg:4 .screen:1",
    [MAPPER79] = ".prg:3 .chr:4 .mirroring:1",
    [MAPPER225] = ".bank_mode:15 .ram3,.ram2,.ram1,.ram0:4",
    [MAPPER228] = ".address:9 .chr:6",
    [MAPPER91] = ".chr0,.chr1,.chr2,.chr3:8 .prg0,.prg1:4 .outer_chr:1 .outer_prg:2 .irq_enable,.irq:1 .count,.last_count:6 .last_a12:1",
    [MAPPER68] = ".chr0,.chr1,.chr2,.chr3,.nt0,.nt1:7 .prg:4 .ram_enable,.chr_rom:1 .mirroring:2",
    [MAPPER69] = CHR8 ":8 .prg0,.prg1,.prg2,.prg3:5 .mirroring:2 .countdown,.trigger:1 .counter:16 .address:4 .ram_enable,.ram_select,.irq:1",
    [VRC1] = ".prg0,.prg1,.prg2:4 .chr0,.chr1:5 .mirroring:1",
    [VRC24] = ".prg0,.prg1:5 " CHR8 ":9 .mirroring:2 .prg_mode:1" VRC_IRQ,
    [VRC6] = ".prg8:5 .prgC:6 .mirroring:2 " CHR8 ":8" VRC_IRQ " .mode0,.mode1:1 .vol0,.vol1:4 .vol2:6 .duty0,.duty1:3 "
             ".freq0,.freq1,.freq2,.div0,.div1:12 .div2:13 .on0,.on1,.on2:1 .pos0,.pos1:4 .pos2:3 .acc:8",
    [MAPPER18] = ".prg0,.prg1,.prg2," CHR8 ":8 .mirroring:2 .irq_ack:1 .irq_enable:4 .latch,.counter:16 .ram_enable:2 .irq:1",
    [MAPPER16] = ".outer:1 .prg:4 " CHR8 ":8 .mirroring:2 .counter,.latch:16 .irq_up,.irq_enable,.irq,.scl,.sda:1 "
                 ".e_state:3 .e_found,.e_24c01:1 .e_command:10 .e_address:8 .e_data:9 .e_scl,.e_sda,.e_out,.e_read,.e_write:1",
    [N163] = N163_FIELDS " .disabled,.do_inc,.autoinc:1 .ram_address:7",
    [N163_210] = N163_FIELDS,
    [MMC5] = ".prg_mode,.chr_mode:2 .protect1,.protect2:1 .ram_mode:2 .mirroring,.fill_tile:8 .fill_attr:2 .ram_bank:3 .prg0,.prg1,.prg2:8 .prg3:7 "
             CHR8 ",.chr8,.chr9,.chr10,.chr11:10 .chr_hi:2 .chr_last:1 .split_tile:5 .split_on,.split_side:1 .split_scroll,.split_bank,.irq_line:8 "
             ".irq_enable:1 .mul0,.mul1:8 .sprite16:1 .last_line,.irq:1 .last_in_split:1 .tile:6 .vscroll:8 .last_attr,.last_vram:8 .last_read:1 "
             ".s_enabled,.s_enabled_1:5" LENGTH(".s0_") LENGTH(".s1_")
             " .s_f_irq,.s_f_irq_buf,.s_f_mode_2,.s_f_mode,.s_f_irq_off,.s_f_reset_2,.s_f_w1,.s_f_w2:1 .s_f_pos:15 .s_odd:1",
    [JYCOMPANY] = ".prg0,.prg1,.prg2,.prg3:7 " CHR8 ",.nt0,.nt1,.nt2,.nt3:13 .outer:8 .ppu_conf:2 .bank_mode:8 .mirroring:4 .mul_start:1 "
                  ".mul0,.mul1,.accum,.test:8 .old_a12,.irq_enable,.irq,.irq_en,.irq_dis:1 .prescaler,.counter,.xor,.irq_mode:8 "
                  ".p_shift,.p_product:16 .p_bit:9 .latch1,.latch0:1",
};

static const uint8_t chips[256] = {
    [0] = NOTHING, [5] = MMC5, [13] = MAPPER13, [18] = MAPPER18, [34] = MAPPER34, [64] = RAMBO1, [68] = MAPPER68, [69] = MAPPER69, [75] = VRC1,
    [91] = MAPPER91, [228] = MAPPER228, [2] = MAPPER28, [3] = MAPPER28, [7] = MAPPER28, [94] = MAPPER28, [97] = MAPPER28, [180] = MAPPER28,
    [185] = MAPPER28, [1] = MMC1, [155] = MMC1, [171] = MMC1, [9] = MMC2, [10] = MMC2, [37] = MMC3_BLOCK, [47] = MMC3_BLOCK, [205] = MMC3_BLOCK,
    [4] = MMC3, [33] = MMC3, [48] = MMC3, [74] = MMC3, [76] = MMC3, [80] = MMC3, [82] = MMC3, [88] = MMC3, [95] = MMC3, [112] = MMC3, [118] = MMC3,
    [119] = MMC3, [154] = MMC3, [191] = MMC3, [192] = MMC3, [194] = MMC3, [195] = MMC3, [206] = MMC3, [207] = MMC3,
    [11] = MAPPER66, [38] = MAPPER66, [46] = MAPPER66, [66] = MAPPER66, [86] = MAPPER66, [87] = MAPPER66, [101] = MAPPER66, [140] = MAPPER66,
    [145] = MAPPER66, [149] = MAPPER66, [71] = MAPPER71, [232] = MAPPER71, [79] = MAPPER79, [113] = MAPPER79, [133] = MAPPER79, [146] = MAPPER79,
    [148] = MAPPER79, [225] = MAPPER225, [255] = MAPPER225, [21] = VRC24, [22] = VRC24, [23] = VRC24, [25] = VRC24, [24] = VRC6, [26] = VRC6,
    [16] = MAPPER16, [153] = MAPPER16, [159] = MAPPER16, [19] = N163, [210] = N163_210, [90] = JYCOMPANY, [209] = JYCOMPANY, [211] = JYCOMPANY
};

#define MAX_REGS 320
static struct { char name[18]; uint8_t bits; uint32_t value; } regs[MAX_REGS];
static int reg_count, reg_bits;
static uint16_t reg_hash[1024];         // number in regs, plus 1

static unsigned hash(const char *n) {
    unsigned h = 0;
    while (*n) h = (h << 5) - h + (uint8_t)*n++;
    return (h ^ h >> 10) & 1023;
}

static void add_regs(const char *s) {   // "a:3 b,c:8"
    int first = reg_count;
    while (*s) {
        while (*s == ' ') s++;
        int n = 0;
        if (!*s || reg_count == MAX_REGS) break;
        while (*s != ',' && *s != ':' && n < 17) regs[reg_count].name[n++] = *s++;
        regs[reg_count].name[n] = 0; regs[reg_count].value = 0;
        unsigned h = hash(regs[reg_count].name);
        while (reg_hash[h]) h = (h + 1) & 1023;
        reg_hash[h] = ++reg_count;
        if (*s++ == ':') {
            int bits = 0;
            while (*s >= '0' && *s <= '9') bits = bits * 10 + *s++ - '0';
            for (; first < reg_count; first++) { regs[first].bits = bits; reg_bits += bits; }
        }
    }
}

static int find(const char *n) {
    for (unsigned h = hash(n); reg_hash[h]; h = (h + 1) & 1023)
        if (!strcmp(regs[reg_hash[h] - 1].name, n)) return reg_hash[h] - 1;
    return -1;
}

static uint32_t G(const char *n) {      // get
    int i = find(n);
    if (i < 0) { fail("Error in fcs.c: no such register"); return 0; }
    return regs[i].value;
}

static void S(const char *n, uint32_t v) {      // set
    int i = find(n);
    if (i < 0) { fail("Error in fcs.c: no such register"); return; }
    if (v >> regs[i].bits) { fail("A value does not fit"); return; }
    regs[i].value = v;
}

// names with a number: before, number, after
static const char *join(const char *a, int i, const char *b) {
    static char s[32];
    char *p = s;
    while (*a) *p++ = *a++;
    if (i > 9) *p++ = '0' + i / 10;
    if (i >= 0) *p++ = '0' + i % 10;
    while (*b) *p++ = *b++;
    *p = 0;
    return s;
}
#define GI(a, i) G(join(a, i, ""))
#define SI(a, i, v) S(join(a, i, ""), v)
static uint32_t G2(const char *a, const char *b) { return G(join(a, -1, b)); }
static void S2(const char *a, const char *b, uint32_t v) { S(join(a, -1, b), v); }

static const fcs_state *st;
static int chip;
static bool irq;                        // the chip of the cartridge asks for an interrupt
static const uint8_t *hdr;
#define VERTICAL    (hdr[6] & 1)
#define FOUR_SCREEN (hdr[6] >> 3 & 1)
#define SUBMAPPER   ((hdr[7] & 0xc) == 8 ? hdr[8] >> 4 : 0)

static void begin(const fcs_state *s) {
    st = s; hdr = s->header; irq = false; error = 0;
    chip = (unsigned)s->mapper < 256 ? chips[s->mapper] : NONE;
    if (s->mapper == 4 && (hdr[7] & 0xc) == 8 && hdr[8] >> 4 == 1) chip = MMC6;
    reg_count = reg_bits = 0;
    memset(reg_hash, 0, sizeof reg_hash);
    add_regs(fields);
    if (chip) add_regs(chip_fields[chip]);
}

int fcs_chain_bits(const fcs_state *s) { begin(s); return chip ? reg_bits : 0; }

static uint32_t *chain_word(int bit) { return bit < 1024 ? &st->chain[bit / 32] : &st->chain2[(bit - 1024) / 32]; }

static void decode() {                  // the last register is in the lowest bits
    int pos = 0;
    for (int i = reg_count - 1; i >= 0; i--) {
        uint32_t v = 0;
        for (int k = 0; k < regs[i].bits; k++, pos++) v |= (*chain_word(pos) >> (pos & 31) & 1) << k;
        regs[i].value = v;
    }
}

static void encode() {
    int pos = 0;
    for (int i = 0; i < 32; i++) st->chain[i] = 0;
    for (int i = 1024; i < reg_bits; i += 32) *chain_word(i) = 0;
    for (int i = reg_count - 1; i >= 0; i--)
        for (int k = 0; k < regs[i].bits; k++, pos++) *chain_word(pos) |= (regs[i].value >> k & 1) << (pos & 31);
}

static bool converted() { return G("mcycle") == 0 && G("IR") == 0xea && G("ops") == 256; }     // made by fcs_import()
static bool ready() { return G("line") == 240 && ((G("mcycle") == 1 && G("IR") != 0) || converted()); }

bool fcs_ready(const fcs_state *s) {
    begin(s);
    if (!chip) return false;
    decode();
    return ready();
}

// ---- Sound timers that count with shift registers. The steps are counted from the value with only ones
static uint32_t lfsr_next(uint32_t v, int bits, int tap) { return (v << 1 & ((1 << bits) - 1)) | ((v >> (bits - 1) ^ v >> tap) & 1); }
static uint32_t lfsr(int bits, int tap, int step) {
    uint32_t v = (1 << bits) - 1;
    while (step--) v = lfsr_next(v, bits, tap);
    return v;
}
static int lfsr_at(int bits, int tap, uint32_t value) {
    uint32_t v = (1 << bits) - 1;
    for (int i = 0; i < (1 << bits) - 1; i++) {
        if (v == value) return i;
        v = lfsr_next(v, bits, tap);
    }
    return 0;
}
static const uint16_t frame_events[5] = {3728, 7456, 11185, 14914, 18640};      // quarters 1 to 4, and the end of the long sequence
#define DMC_END 129
#define DMC_LEN 511
static const uint16_t noise[16] = {0x200, 0x280, 0x2A8, 0x6EA, 0x4E4, 0x674, 0x630, 0x730, 0x4AC, 0x304, 0x722, 0x230, 0x213, 0x782, 0x006, 0x014};

// ---- Writing: chunks of named values
static uint8_t *out;
static int out_size, out_pos, chunk_at;
static bool have_wram, have_chrr;

static void byte(uint32_t v) { if (out_pos < out_size) out[out_pos] = v; out_pos++; }
static void le(uint32_t v, int size) { while (size--) { byte(v); v >>= 8; } }
static void chunk_begin(int kind) { byte(kind); chunk_at = out_pos; le(0, 4); }
static void chunk_end() {
    int n = out_pos - chunk_at - 4;
    if (out_pos <= out_size) for (int i = 0; i < 4; i++) out[chunk_at + i] = n >> i * 8;
}
static void name(const char *n, int size) {
    if (!strcmp(n, "WRAM")) have_wram = true;
    if (!strcmp(n, "CHRR")) have_chrr = true;
    for (int i = 0, end = 0; i < 4; i++) { if (!n[i]) end = 1; byte(end ? 0 : n[i]); if (end) n--; }
    le(size, 4);
}
static void bytes(const uint8_t *p, int n) { if (out_pos + n <= out_size) memcpy(out + out_pos, p, n); out_pos += n; }
static void put(const char *n, const uint8_t *p, int size) { name(n, size); bytes(p, size); }
static void value(const char *n, uint32_t v, int size) { name(n, size); le(v, size); }
static void put1(const char *n, uint32_t v) { value(n, v, 1); }
static void zeros(const char *n, int size) { name(n, size); while (size--) byte(0); }
static void many(const char *prefix, int from, int n) { for (int i = 0; i < n; i++) byte(GI(prefix, from + i)); }

// ---- Reading
static const uint8_t *in;
static int in_size;
static const uint8_t *nothing;          // some memory for what is missing

static uint32_t word(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static const uint8_t *lookup(int kind, const char *n, int *size) {
    const uint8_t *found = 0;
    for (int pos = 0; pos + 5 <= in_size;) {
        int k = in[pos], len = word(in + pos + 1);
        pos += 5;
        if (len < 0 || len > in_size - pos) break;
        if (k == kind) for (int p = pos, end = pos + len; p + 8 <= end;) {
            int s = word(in + p + 4);
            if (s < 0 || s > end - p - 8) break;
            int i = 0;
            while (i < 4 && n[i] && in[p + i] == n[i]) i++;
            if (i == 4 || (!n[i] && !in[p + i])) { found = in + p + 8; *size = s; }     // the last one counts
            p += 8 + s;
        }
        pos += len;
    }
    return found;
}

static const uint8_t *get(int kind, const char *n, int size) {
    int s;
    const uint8_t *p = lookup(kind, n, &s);
    if (p && s == size) return p;
    fail("Not the right values\nfor this game");
    return nothing;
}
static uint32_t num(int kind, const char *n, int size) {
    const uint8_t *p = get(kind, n, size);
    uint32_t v = 0;
    while (size--) v = v << 8 | p[size];
    return v;
}
static const uint8_t *F(const char *n, int size) { return get(16, n, size); }
static uint32_t F1(const char *n) { return num(16, n, 1); }
static uint32_t FN(const char *n, int size) { return num(16, n, size); }
static bool has(const char *n) { int s; return lookup(16, n, &s) != 0; }
static void set_many(const char *prefix, const uint8_t *v, int n, int mask) { for (int i = 0; i < n; i++) SI(prefix, i, v[i] & mask); }
static uint32_t a12() { return G("v") >> 12 & 1; }

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

// Copies as much as there is, and fills the rest
static void fit(uint8_t *to, int size, const uint8_t *from, int n, int fill) {
    if (n > size) n = size;
    if (n) memcpy(to, from, n);
    memset(to + n, fill, size - n);
}

// ---- The mappers. "put" functions write chunk 16, "take" functions read it

static bool chr_ram(int m, int *at, int *size) {        // in region
    switch (m) {
    case 74: case 191: case 194: *at = 6144; *size = 2048; return true;
    case 192: case 195:          *at = 4096; *size = 4096; return true;
    case 119:                    *at = 0;    *size = 8192; return true;
    }
    return false;
}

static void mmc3_raw() {                // the first two are for 2 KB, without their lowest bit
    byte(G(".chr0") << 1); byte(G(".chr1") << 1); many(".chr", 2, 4);
}
static void regs206(const char *n) {
    name(n, 8);
    for (int i = 0; i < 6; i++) byte(GI(".chr", i) & (i < 2 ? 31 : 63));
    byte(G(".prg0") & 15); byte(G(".prg1") & 15);
}
static void nametable(int bit) {
    name("MCCH", 8);
    for (int i = 0; i < 4; i++) byte((GI(".chr", i / 2) << 1) >> bit & 1);
    for (int i = 2; i < 6; i++) byte(GI(".chr", i) >> bit & 1);
}

static void put_mmc3(int m) {
    irq = m == 48 ? G(".irq_reg") >> 4 : G(".irq_reg") & 1;
    switch (m) {
    case 112:
        put1("CMD", G(".select")); put1("MIRR", G(".mirroring") ^ 1); put1("BANK", 0);
        name("REGS", 8); many(".prg", 0, 2); mmc3_raw(); return;
    case 206:
        put1("CMD", G(".select")); regs206("DREG"); return;
    case 88: case 154:
        put1("CMD", G(".select")); put1("MIRR", G(".mirroring") ^ 1); name("REGS", 8); mmc3_raw(); many(".prg", 0, 2); return;
    case 33: case 48:
        name("PREG", 8); many(".prg", 0, 2); many(".chr", 0, 6); put1("MIRR", G(".mirroring")); put1("IRQA", G(".irq_enable") && !irq);
        value("IRQC", G(".irq_reload") ? G(".latch") ^ 255 : 256 - G(".counter"), 2); value("IRQL", G(".latch") ^ 255, 2); return;
    case 80: case 207:
        name("PREG", 3); many(".prg", 0, 3); name("CREG", 6); mmc3_raw(); put1("MIRR", G(".mirroring"));
        put1("WRME", G(".ram_enable") & 8 ? 0xa3 : 0xff); name("WRAM", 256); bytes(st->cartram, 128); bytes(st->cartram, 128);
        nametable(7); zeros("LPPU", 4); return;
    case 95:
        put1("CMDR", G(".select")); name("PREG", 3); many(".prg", 0, 2); byte(0xfe);
        name("CREG", 6); for (int i = 0; i < 6; i++) byte((i < 2 ? GI(".chr", i) << 1 : GI(".chr", i)) & 31);
        nametable(5); zeros("LPPU", 4); return;
    case 82:
        name("REGS", 9); mmc3_raw(); many(".prg", 0, 3); put1("CTRL", G(".chr_mode") << 1 | G(".mirroring")); return;
    }
    int ram6 = chip == MMC6 ? G(".ram6_enabled") : 0, at, size;
    name("REGS", 8); mmc3_raw(); many(".prg", 0, 2);
    put1("CMD", G(".select") | ram6 << 5 | G(".prg_mode") << 6 | G(".chr_mode") << 7); put1("A000", G(".mirroring") ^ 1);
    put1("A001", (G(".ram_enable") >> 3) << 7 | (G(".ram_protect") >> 3) << 6 | (ram6 ? G(".ram6") << 4 : 0));
    put1("IRQR", G(".irq_reload")); put1("IRQC", G(".counter")); put1("IRQL", G(".latch")); put1("IRQA", G(".irq_enable")); put1("KTEX", 0);
    if (m == 4) regs206("DREG");        // some files say 4 for a game of mapper 206, and FCEUX knows better
    if (m == 118) put1("PPUC", 0);
    if (m == 37) put1("EXPR", G(".block") >> 1);
    if (m == 47) put1("EXPR", G(".block47"));
    if (m == 205) put1("EXPR", (G(".block") & 3) << 4);
    if (chr_ram(m, &at, &size)) put("CHRR", st->region + at, size);
}

static void take_raw(const uint8_t *v) {
    S(".chr0", v[0] >> 1); S(".chr1", v[1] >> 1);
    for (int i = 2; i < 6; i++) SI(".chr", i, v[i]);
}
static void take_mmc3(int m) {
    static const uint8_t block37[4] = {0, 3, 4, 7}, nt95[6] = {0, 2, 4, 5, 6, 7};
    const uint8_t *v;
    S(".prg2", 62); S(".mirroring", VERTICAL); S(".last_a12", a12()); S(".a12_ctr", 15 * a12());
    if (SUBMAPPER == 3) S(".a12_ctr", 7);
    if (m == 112) {
        v = F("REGS", 8); set_many(".prg", v, 2, 63); take_raw(v + 2); S(".select", F1("CMD") & 7); S(".mirroring", (F1("MIRR") & 1) ^ 1); S(".ram_enable", 15);
    } else if (m == 206 || (m == 4 && !has("REGS") && has("DREG"))) {
        v = F("DREG", 8); set_many(".chr", v, 6, 255); set_many(".prg", v + 6, 2, 63); S(".select", F1("CMD") & 7);
    } else if (m == 88 || m == 154) {
        v = F("REGS", 8); take_raw(v); set_many(".prg", v + 6, 2, 63); S(".select", F1("CMD") & 7);
        if (m == 154) S(".mirroring", (F1("MIRR") & 1) ^ 1);
    } else if (m == 33 || m == 48) {
        v = F("PREG", 8); set_many(".prg", v, 2, 63); set_many(".chr", v + 2, 6, 255); S(".mirroring", F1("MIRR") & 1);
        if (m == 48) {
            int n = FN("IRQC", 2), latch = F("IRQL", 2)[0];
            S(".latch", latch ^ 255); S(".irq_enable", (F1("IRQA") & 1) | irq);
            if (n == latch) S(".irq_reload", 1);
            else S(".counter", (256 - (n < 256 ? n : 256)) & 255);
        }
    } else if (m == 80 || m == 207) {
        set_many(".prg", F("PREG", 3), 3, 63); take_raw(F("CREG", 6));
        if (m == 80) {
            int on = F1("WRME") == 0xa3;
            S(".mirroring", F1("MIRR") & 1); S(".ram_enable", 8 * on); S(".ram_protect", 8 * !on); fit(st->cartram, 8192, F("WRAM", 256), 128, 0);
        }
    } else if (m == 95) {
        const uint8_t *nt = F("MCCH", 8);
        uint8_t x[6];
        v = F("CREG", 6); set_many(".prg", F("PREG", 3), 2, 63); S(".select", F1("CMDR") & 7);
        for (int i = 0; i < 6; i++) x[i] = (v[i] & 31) | (nt[nt95[i]] & 1) << 5;
        take_raw(x);
    } else if (m == 82) {
        v = F("REGS", 9); take_raw(v); set_many(".prg", v + 6, 3, 63); S(".chr_mode", F1("CTRL") >> 1 & 1); S(".mirroring", F1("CTRL") & 1); S(".ram_enable", 7);
    } else {
        int cmd = F1("CMD"), wram = F1("A001"), at, size;
        v = F("REGS", 8); take_raw(v); set_many(".prg", v + 6, 2, 63);
        S(".select", cmd & 7); S(".prg_mode", cmd >> 6 & 1); S(".chr_mode", cmd >> 7); S(".mirroring", (F1("A000") & 1) ^ 1);
        S(".ram_enable", 15 * (wram >> 7)); S(".ram_protect", 15 * (wram >> 6 & 1));
        S(".irq_reload", F1("IRQR") & 1); S(".counter", F1("IRQC")); S(".latch", F1("IRQL")); S(".irq_enable", F1("IRQA") & 1);
        if (chip == MMC6) { S(".ram6_enabled", cmd >> 5 & 1); S(".ram6", wram >> 4 & 3); }
        if (m == 37 || m == 47 || m == 205) {
            int e = F1("EXPR");
            S(".block47", e & 1); S(".block", m == 37 ? block37[e & 3] : m == 47 ? e & 1 : e >> 4 & 3);
        }
        if (chr_ram(m, &at, &size)) { memset(st->region, 0, 8192); memcpy(st->region + at, F("CHRR", size), size); }
    }
    if (irq) S(".irq_reg", 31);
}

static int put_vrc_irq() {              // the dots in the scanline that the counter waits for
    irq = G(".timeout") && G(".irq_enable");
    int dots = 341 - 3 * (int)(G(".scalar") + 1);
    return G(".irq_mode") || dots < 0 ? 0 : dots;
}
static void take_vrc_irq(int dots) {
    int n = 341 - dots;
    n = n >= 0 ? n / 3 : -((2 - n) / 3);        // rounded down
    S(".irq_enable", F1("IRQA") ? 1 : 0); S(".irq_mode", F1("IRQM") ? 1 : 0); S(".latch", F1("IRQL")); S(".timeout", irq); S(".scalar", clamp(n - 1, 0, 113));
    if (irq) S(".irq_enable", 1);
}

static bool big16(int m) { return m == 153 || hdr[4] == 32; }           // with RAM instead of the EEPROM

static void put_mmc5() {
    uint8_t *ram = st->region + 1024;
    irq = G(".irq") && G(".irq_enable");
    name("PRGB", 4); many(".prg", 0, 3); byte(G(".prg3") | 128);
    name("CHRA", 16); for (int i = 0; i < 8; i++) le(GI(".chr", i), 2);
    name("CHRB", 8); for (int i = 8; i < 12; i++) le(GI(".chr", i), 2);
    name("WRME", 2); byte(G(".protect1") * 2); byte(G(".protect2")); name("MUL2", 2); many(".mul", 0, 2);
    put("ERAM", st->region, 1024); put1("5130", G(".chr_hi"));
    // FCEUX knows how much RAM each game has, and takes the one with the right size
    put("WRAM", ram, 8192); name("WRAM", 16384); bytes(ram, 8192); bytes(ram + 32768, 8192); put("WRAM", ram, 32768); put("WRAM", ram, 65536);
    zeros("SDW0", 2); zeros("SDW1", 2); zeros("SDEV", 2);
    put1("WRMP", G(".ram_bank")); put1("ABMD", G(".chr_last")); put1("IRQS", G(".irq_line")); put1("IRQE", G(".irq_enable") << 7); put1("CHRM", G(".ram_mode"));
    put1("NTAM", G(".mirroring")); put1("NTFL", G(".fill_tile")); put1("ATFL", G(".fill_attr")); put1("IRQR", G(".irq") << 7); put1("LCTR", 0);
    put1("PSIZ", G(".prg_mode")); put1("VSIZ", G(".chr_mode")); put1("SPLM", G(".split_on") << 7 | G(".split_side") << 6 | G(".split_tile"));
    put1("SPLS", G(".split_scroll") >> 3); put1("SPLP", G(".split_bank") & 63); put1("SDEN", G(".s_enabled") & 3);
    put1("SDRU", G(".s0_on") | G(".s1_on") << 1); put1("SDRW", 0); put1("SDRC", 0);
}
static void take_mmc5() {
    const uint8_t *p = F("PRGB", 4), *e = F("WRME", 2), *m = F("MUL2", 2), *a = F("CHRA", 16), *b = F("CHRB", 8), *ram;
    uint8_t *to = st->region + 1024;
    int s = F1("SPLM"), on = F1("SDRU"), k = 0;
    S(".prg0", p[0]); S(".prg1", p[1]); S(".prg2", p[2]); S(".prg3", p[3] & 127);
    for (int i = 0; i < 12; i++) { const uint8_t *x = i < 8 ? a + i * 2 : b + (i - 8) * 2; SI(".chr", i, (x[0] | x[1] << 8) & 1023); }
    S(".protect1", (e[0] & 3) == 2); S(".protect2", (e[1] & 3) == 1); S(".mul0", m[0]); S(".mul1", m[1]); S(".chr_hi", F1("5130") & 3);
    S(".ram_bank", F1("WRMP") & 7); S(".chr_last", F1("ABMD") & 1); S(".irq_line", F1("IRQS")); S(".irq_enable", F1("IRQE") >> 7);
    S(".ram_mode", F1("CHRM") & 3); S(".mirroring", F1("NTAM")); S(".fill_tile", F1("NTFL")); S(".fill_attr", F1("ATFL") & 3);
    S(".prg_mode", F1("PSIZ") & 3); S(".chr_mode", F1("VSIZ") & 3); S(".irq", F1("IRQR") >> 7); S(".sprite16", G("obj_size"));
    S(".split_on", s >> 7); S(".split_side", s >> 6 & 1); S(".split_tile", s & 31); S(".split_scroll", F1("SPLS") << 3 & 255); S(".vscroll", F1("SPLS") << 3 & 255);
    S(".split_bank", F1("SPLP")); S(".s_enabled", F1("SDEN") & 3); S(".s_enabled_1", F1("SDEN") & 3); S(".s_f_pos", 32767);
    for (int i = 0; i < 2; i++) if (on >> i & 1) {
        const char *q = i ? ".s1_" : ".s0_";
        S2(q, "halt", 1); S2(q, "on", 1); S2(q, "on_1", 1); S2(q, "len", 1); S2(q, "len_next", 1);
    }
    memcpy(st->region, F("ERAM", 1024), 1024);
    ram = lookup(16, "WRAM", &k);
    if (!ram || (k != 8192 && k != 16384 && k != 32768 && k != 65536)) k = 0;
    memset(to, 0, 65536);
    if (k == 8192) for (int i = 0; i < 4; i++) memcpy(to + i * 8192, ram, 8192);
    else if (k == 16384) for (int i = 0; i < 8; i++) memcpy(to + i * 8192, ram + i / 4 * 8192, 8192);
    else if (k) memcpy(to, ram, k);
    memcpy(st->cartram, to, 8192);
}

static void put_chip() {
    int m = st->mapper, p, x, v;
    switch (chip) {
    case MAPPER28:
        v = G(".inner"); x = G(".mode");
        if (m == 185) { p = G(".security"); put1("DREG", (p & 3) | (p >> 2) << 4); break; }
        put1("LATC", m == 2 ? v | (G(".outer") >> 3) << 4 : m == 3 ? G(".a53chr") : m == 7 ? v | (x & 1) << 4 : m == 94 ? v << 2 : m == 180 ? v :
                     v | (x & 1) << 6 | ((x >> 1 ^ x) & 1) << 7);
        break;
    case MMC1:
        v = G(".shift"); if (!v) v = 16;
        for (p = 4; v >> (4 - p) & 1 ? 0 : p; p--) {}   // number of bits written, below them a 1
        name("DREG", 4); byte(G(".control")); byte(G(".chr0")); byte(G(".chr1")); byte(G(".prg"));
        zeros("LRST", 8); put1("BFFR", v >> (5 - p)); put1("BFRS", p);
        break;
    case MMC2:
        name("CREG", 4); byte(G(".c0a")); byte(G(".c0b")); byte(G(".c1a")); byte(G(".c1b"));
        put1("PREG", G(".prg")); put1("MIRR", G(".mirroring") ^ 1); put1("LAT0", G(".latch0")); put1("LAT1", G(".latch1"));
        break;
    case MMC3: case MMC3_BLOCK: case MMC6: put_mmc3(m); break;
    case RAMBO1:
        irq = G(".irq");
        name("REGS", 11); many(".chr", 0, 6); byte(G(".prg0")); byte(G(".prg1")); byte(G(".chr8")); byte(G(".chr9")); byte(G(".prg2"));
        put1("CMDR", G(".select") | G(".chr_k") << 5 | G(".prg_mode") << 6 | G(".chr_mode") << 7); put1("MIRR", G(".mirroring") ^ 1);
        put1("RMOD", G(".irq_reload")); put1("IRQM", G(".next_cycle_mode")); put1("IRQC", G(".irq_reload") ? G(".latch") : G(".counter") - 2);
        put1("IRQA", G(".irq_enable")); put1("IRQL", G(".latch"));
        break;
    case MAPPER13: put1("LATC", G(".chr")); put("CHRR", st->region, 16384); break;
    case MAPPER34: name("REGS", 3); byte(G(".prg")); byte(G(".chr0")); byte(G(".chr1")); break;
    case MAPPER66:
        p = G(".prg"); x = G(".chr");
        if (m == 46) { put1("REG0", p >> 1 | (x >> 3) << 4); put1("REG1", (p & 1) | (x & 7) << 4); break; }
        put1("LATC", m == 66 || m == 140 ? p << 4 | x : m == 11 ? x << 4 | p : m == 38 ? x << 2 | p : m == 86 ? (x >> 2) << 6 | p << 4 | (x & 3) :
                     m == 87 ? (x >> 1 & 1) | (x & 1) << 1 : m == 101 ? x : x << 7);
        break;
    case MAPPER71:
        p = G(".prg");
        if (m == 232) { put1("BANK", (p >> 3) << 4 | (p >> 2 & 1) << 3); put1("PREG", p & 3); }
        else { put1("PREG", p); put1("MIRR", VERTICAL ? 0 : 2 + G(".screen")); }
        break;
    case MAPPER79:
        p = G(".prg"); x = G(".chr");
        if (m == 79) { put1("CREG", x & 7); put1("PREG", p & 1); }      // some files say 79 for a game of mapper 113
        put1("LATC", m == 133 ? p << 2 | (x & 3) : G(".mirroring") << 7 | (x >> 3) << 6 | p << 3 | (x & 7));
        break;
    case MAPPER225:
        v = G(".bank_mode"); p = (v >> 14) << 6;
        name("PROT", 4); many(".ram", 0, 4); put1("PRG", (v >> 6 & 63) | p); put1("CHR", (v & 63) | p); put1("MODE", v >> 12 & 1); put1("MIRR", v >> 13 & 1);
        break;
    case MAPPER228: zeros("MRAM", 4); value("AREG", 0x8000 | G(".address") << 5 | G(".chr") >> 2, 2); put1("VREG", G(".chr") & 3); break;
    case MAPPER91:
        irq = G(".irq");
        name("CREG", 4); many(".chr", 0, 4); name("PREG", 2); many(".prg", 0, 2); put1("IRQA", G(".irq_enable")); put1("IRQC", irq ? 8 : G(".count") >> 3);
        break;
    case MAPPER68:
        put1("NT1", G(".nt0")); put1("NT2", G(".nt1")); put1("MIRR", G(".chr_rom") << 4 | G(".mirroring")); put1("PRG", G(".prg") & 7);
        put1("KGME", G(".prg") >> 3 ^ 1); zeros("CNT", 4); name("CHR", 4); many(".chr", 0, 4);
        break;
    case MAPPER69:
        irq = G(".irq");
        // FCEUX counts and asks for the interrupt with one register, and switches it off afterwards
        put1("CMDR", G(".address")); name("PREG", 4); many(".prg", 1, 3); byte(G(".prg0") | G(".ram_select") << 6 | G(".ram_enable") << 7);
        name("CREG", 8); many(".chr", 0, 8); put1("MIRR", G(".mirroring")); put1("IRQA", G(".trigger") && !irq ? 0x81 : 0); value("IRQC", G(".counter"), 4);
        put1("SCMD", 0); name("SREG", 14); for (int i = 0; i < 14; i++) byte(i == 7 ? 0x3f : 0);        // NESTang does not have its sound
        break;
    case VRC1:
        x = G(".chr0"); v = G(".chr1");
        put1("MODE", G(".mirroring") | (x >> 4) << 1 | (v >> 4) << 2); name("CREG", 2); byte(x & 15); byte(v & 15); name("PREG", 3); many(".prg", 0, 3);
        break;
    case VRC24:
        v = put_vrc_irq();
        name("PREG", 2); many(".prg", 0, 2); name("CREG", 8); many(".chr", 0, 8);
        name("CRGH", 16); for (int i = 0; i < 8; i++) le(GI(".chr", i) & 256, 2);
        value("ACNT", v, 2); put1("CMDR", G(".prg_mode") << 1); put1("CMDI", G(".irq_after")); put1("MIRR", G(".mirroring")); put1("BIGB", 0x20);
        value("IRQC", G(".counter"), 2); put1("IRQL", G(".latch")); put1("IRQA", G(".irq_enable") << 1); put1("IRQM", G(".irq_mode") << 2);
        break;
    case VRC6:
        v = put_vrc_irq();
        name("PRG", 2); byte(G(".prg8")); byte(G(".prgC")); name("CHR", 8); many(".chr", 0, 8); put1("MIRR", G(".mirroring")); put1("IRQA", G(".irq_enable") << 1);
        put1("IRQD", G(".irq_after")); put1("IRQL", G(".latch")); value("IRQC", G(".counter"), 4); value("CYCC", v, 4); put1("IRQM", G(".irq_mode") << 2);
        name("PSG1", 8);
        for (int i = 0; i < 2; i++) {
            byte(GI(".mode", i) << 7 | GI(".duty", i) << 4 | GI(".vol", i)); byte(GI(".freq", i)); byte(GI(".on", i) << 7 | GI(".freq", i) >> 8); byte(0);
        }
        name("PSG2", 4); byte(G(".vol2")); byte(G(".freq2")); byte(G(".on2") << 7 | G(".freq2") >> 8); byte(0);
        break;
    case MAPPER18:
        irq = G(".irq"); v = G(".irq_enable"); x = G(".counter");
        if (v & 14 && v & 1) x &= v & 8 ? 15 : v & 4 ? 255 : 4095;      // FCEUX has no shorter counters
        name("PREG", 4); many(".prg", 0, 3); byte(0xff); name("CREG", 8); many(".chr", 0, 8); put1("MIRR", G(".mirroring")); put1("IRQA", v & 1);
        value("IRQC", x, 4); value("IRQL", G(".latch"), 4);
        break;
    case MAPPER16: {
        bool big = big16(m), reload = m == 159 || big || SUBMAPPER == 5;
        irq = G(".irq");
        name("REGS", 16);
        if (big) for (int i = 0; i < 8; i++) byte(G(".outer"));
        else many(".chr", 0, 8);
        byte(G(".prg")); byte(G(".mirroring")); byte(0); byte(0); byte(0); byte(G(".sda") << 6 | G(".scl") << 5); byte(0); byte(0);
        put1("IRQA", G(".irq_enable")); value("IRQC", G(".counter"), 2); value("IRQL", reload ? G(".latch") : G(".counter"), 2);
        if (big) break;
        put("DATA", st->cartram, m == 159 ? 128 : 256);
        put1("ADDR", 0); put1("WORD", 0); put1("LATC", 0); put1("BITC", 0); put1("SDA", G(".sda")); put1("SCL", G(".scl")); put1("OUT", G(".e_out")); put1("STAT", 0);
        break;
    }
    case N163: case N163_210:
        irq = G(".timeout");
        name("PRG", 3); many(".prg", 0, 3); name("CHR", 8); many(".chr", 0, 8); name("NTA", 4); many(".chr", 8, 4); put1("GORF", G(".chr_en") << 6);
        put1("GORK", chip == N163_210 ? G(".mirroring") : 0);
        if (chip == N163_210) { put1("DOPO", 0); break; }
        put1("DOPO", G(".autoinc") << 7 | G(".ram_address")); put("IRAM", st->region, 128);
        break;
    case MMC5: put_mmc5(); break;
    case JYCOMPANY:
        irq = G(".irq") && G(".irq_enable");
        put1("IRQM", G(".irq_mode")); put1("IRQP", G(".prescaler")); put1("IRQR", 0); put1("IRQC", G(".counter")); put1("IRQX", G(".xor"));
        put1("IRQA", G(".irq_enable")); name("MUL", 2); many(".mul", 0, 2); put1("REGI", G(".test"));
        name("TKCO", 4); byte(G(".bank_mode")); byte(G(".mirroring") | (G(".ppu_conf") >> 1) << 7); byte(G(".ppu_conf") << 6); byte(G(".outer"));
        name("PRGB", 4); many(".prg", 0, 4); name("CLTC", 2); byte(G(".latch0") << 1); byte(4 | G(".latch1") << 1);
        name("CHRL", 4); many(".chr", 0, 4); name("CHRH", 8); for (int i = 0; i < 8; i++) byte(GI(".chr", i) >> 8);
        value("NMS0", G(".nt0"), 2); value("NMS1", G(".nt1"), 2); value("NMS2", G(".nt2"), 2); value("NMS3", G(".nt3"), 2); put1("TEKR", 0);
        break;
    }
}

static void take_chip() {
    static const uint8_t mode28[] = {15, 0, 12, 0, 15, 14, 14}, sel28[] = {1, 0, 1, 4, 7, 6, 1};        // 2, 3, 7, 185, 94, 97, 180
    int m = st->mapper, x, y, v;
    const uint8_t *p, *q;
    switch (chip) {
    case MAPPER28:
        v = F1(m == 185 ? "DREG" : "LATC"); x = VERTICAL ? 2 : 3;
        y = m == 2 ? 0 : m == 3 ? 1 : m == 7 ? 2 : m == 185 ? 3 : m == 94 ? 4 : m == 97 ? 5 : 6;
        if (m == 7) x = v >> 4 & 1;
        if (m == 97) x = (v >> 6 & 1) | ((v >> 6 ^ v >> 7) & 1) << 1;
        S(".mode", mode28[y] << 2 | x); S(".selreg", sel28[y]);
        S(".outer", m == 7 || m == 180 ? 0 : m == 2 ? (v >> 4 & 7) << 3 | 7 : 63);
        if (m == 3) S(".a53chr", v & 3);
        else if (m == 185) S(".security", (v & 3) | (v >> 4 & 3) << 2);
        else S(".inner", m == 94 ? v >> 2 & 15 : v & 15);
        break;
    case MMC1:
        p = F("DREG", 4); S(".control", p[0] & 31); S(".chr0", p[1] & 31); S(".chr1", p[2] & 31); S(".prg", p[3] & 31);
        x = F1("BFRS"); if (x > 4) x = 4;
        S(".shift", (F1("BFFR") << (5 - x) | 1 << (4 - x)) & 31);
        break;
    case MMC2:
        p = F("CREG", 4); S(".c0a", p[0] & 31); S(".c0b", p[1] & 31); S(".c1a", p[2] & 31); S(".c1b", p[3] & 31);
        S(".prg", F1("PREG") & 15); S(".mirroring", (F1("MIRR") & 1) ^ 1); S(".latch0", F1("LAT0") & 1); S(".latch1", F1("LAT1") & 1);
        break;
    case MMC3: case MMC3_BLOCK: case MMC6: take_mmc3(m); break;
    case RAMBO1:
        p = F("REGS", 11); v = F1("CMDR"); x = F1("IRQC");
        set_many(".chr", p, 6, 255); S(".prg0", p[6] & 63); S(".prg1", p[7] & 63); S(".prg2", p[10] & 63); S(".chr8", p[8]); S(".chr9", p[9]);
        S(".select", v & 15); S(".chr_k", v >> 5 & 1); S(".prg_mode", v >> 6 & 1); S(".chr_mode", v >> 7); S(".mirroring", (F1("MIRR") & 1) ^ 1);
        S(".latch", F1("IRQL")); S(".irq_enable", F1("IRQA") & 1); S(".cycle_mode", F1("IRQM") & 1); S(".next_cycle_mode", F1("IRQM") & 1);
        if (F1("RMOD") && x == G(".latch")) S(".irq_reload", 1);
        else S(".counter", (x + 2) & 255);
        S(".a12_ctr", 3 * a12()); S(".irq", irq);
        break;
    case MAPPER13: S(".chr", F1("LATC") & 3); memcpy(st->region, F("CHRR", 16384), 16384); break;
    case MAPPER34: p = F("REGS", 3); S(".prg", p[0] & 63); S(".chr0", p[1] & 15); S(".chr1", p[2] & 15); break;
    case MAPPER66:
        if (m == 46) { x = F1("REG0"); y = F1("REG1"); S(".prg", (x & 15) << 1 | (y & 1)); S(".chr", (x >> 4) << 3 | (y >> 4 & 7)); break; }
        v = F1("LATC");
        S(".prg", m == 66 || m == 140 || m == 86 ? v >> 4 & 3 : m == 11 || m == 38 ? v & 3 : 0);
        S(".chr", m == 66 ? v & 3 : m == 140 || m == 101 ? v & 15 : m == 11 ? v >> 4 : m == 38 ? v >> 2 & 3 : m == 86 ? (v >> 6 & 1) << 2 | (v & 3) :
                  m == 87 ? (v >> 1 & 1) | (v & 1) << 1 : v >> 7);
        break;
    case MAPPER71:
        if (m == 232) { v = F1("BANK"); S(".prg", (v >> 4 & 1) << 3 | (v >> 3 & 1) << 2 | (F1("PREG") & 3)); S(".screen", v >> 4 & 1); }
        else { S(".prg", F1("PREG") & 15); S(".screen", F1("MIRR") & 1); }
        break;
    case MAPPER79:
        if (m == 79 && !has("LATC")) { S(".prg", F1("PREG") & 1); S(".chr", F1("CREG") & 7); break; }
        v = F1("LATC");
        if (m == 133) { S(".prg", v >> 2 & 1); S(".chr", v & 3); }
        else { S(".prg", v >> 3 & 7); S(".chr", (v & 7) | (v >> 6 & 1) << 3); S(".mirroring", v >> 7); }
        break;
    case MAPPER225:
        x = F1("PRG"); y = F1("CHR"); set_many(".ram", F("PROT", 4), 4, 15);
        S(".bank_mode", (x >> 6 & 1) << 14 | (F1("MIRR") & 1) << 13 | (F1("MODE") & 1) << 12 | (x & 63) << 6 | (y & 63));
        break;
    case MAPPER228: v = FN("AREG", 2); S(".address", v >> 5 & 511); S(".chr", (v & 15) << 2 | (F1("VREG") & 3)); break;
    case MAPPER91:
        set_many(".chr", F("CREG", 4), 4, 255); set_many(".prg", F("PREG", 2), 2, 15); S(".irq_enable", F1("IRQA") & 1); S(".irq", irq);
        v = F1("IRQC") * 8 & 63; S(".count", v); S(".last_count", v); S(".last_a12", a12());
        break;
    case MAPPER68:
        set_many(".chr", F("CHR", 4), 4, 127); S(".nt0", F1("NT1") & 127); S(".nt1", F1("NT2") & 127); v = F1("MIRR");
        S(".mirroring", v & 3); S(".chr_rom", v >> 4 & 1); S(".prg", (F1("PRG") & 7) | ((F1("KGME") & 1) ^ 1) << 3); S(".ram_enable", 1);
        break;
    case MAPPER69:
        p = F("PREG", 4); v = F1("IRQA"); S(".prg0", p[3] & 31); S(".prg1", p[0] & 31); S(".prg2", p[1] & 31); S(".prg3", p[2] & 31);
        set_many(".chr", F("CREG", 8), 8, 255);
        S(".ram_select", p[3] >> 6 & 1); S(".ram_enable", p[3] >> 7); S(".mirroring", F1("MIRR") & 3); S(".address", F1("CMDR") & 15);
        S(".counter", FN("IRQC", 4) & 0xffff); S(".countdown", irq ? 1 : v >> 7); S(".trigger", irq ? 1 : v & 1); S(".irq", irq);
        break;
    case VRC1:
        v = F1("MODE"); q = F("CREG", 2); set_many(".prg", F("PREG", 3), 3, 15);
        S(".mirroring", v & 1); S(".chr0", (q[0] & 15) | (v >> 1 & 1) << 4); S(".chr1", (q[1] & 15) | (v >> 2 & 1) << 4);
        break;
    case VRC24:
        p = F("CREG", 8); q = F("CRGH", 16); set_many(".prg", F("PREG", 2), 2, 31);
        for (int i = 0; i < 8; i++) SI(".chr", i, p[i] | (q[i * 2 + 1] & 1) << 8);
        S(".mirroring", F1("MIRR") & 3); S(".prg_mode", F1("CMDR") >> 1 & 1); S(".irq_after", F1("CMDI") & 1); S(".counter", FN("IRQC", 2) & 255);
        take_vrc_irq((int16_t)FN("ACNT", 2));
        break;
    case VRC6:
        p = F("PRG", 2); S(".prg8", p[0] & 31); S(".prgC", p[1] & 63); set_many(".chr", F("CHR", 8), 8, 255);
        S(".mirroring", F1("MIRR") & 3); S(".irq_after", F1("IRQD") & 1); S(".counter", FN("IRQC", 4) & 255); take_vrc_irq((int32_t)FN("CYCC", 4));
        for (int i = 0; i < 3; i++) {
            q = i < 2 ? F("PSG1", 8) + i * 4 : F("PSG2", 4);
            SI(".freq", i, q[1] | (q[2] & 15) << 8); SI(".on", i, q[2] >> 7);
            if (i < 2) { SI(".mode", i, q[0] >> 7); SI(".duty", i, q[0] >> 4 & 7); SI(".vol", i, q[0] & 15); }
            else S(".vol2", q[0] & 63);
        }
        break;
    case MAPPER18:
        set_many(".prg", F("PREG", 4), 3, 255); set_many(".chr", F("CREG", 8), 8, 255); S(".mirroring", F1("MIRR") & 3); S(".irq_enable", F1("IRQA") & 1);
        S(".counter", FN("IRQC", 4) & 0xffff); S(".latch", FN("IRQL", 4) & 0xffff); S(".ram_enable", 3); S(".irq", irq);
        break;
    case MAPPER16: {
        bool big = big16(m);
        p = F("REGS", 16);
        if (big) S(".outer", p[0] & 1);
        else set_many(".chr", p, 8, 255);
        S(".prg", p[8] & 15); S(".mirroring", p[9] & 3); S(".irq_enable", F1("IRQA") & 1); S(".irq", irq);
        S(".latch", FN("IRQL", 2)); S(".counter", FN(G(".irq_enable") || m == 159 || big ? "IRQC" : "IRQL", 2));
        if (big) { S(".sda", p[13] >> 6 & 1); S(".scl", 1); break; }
        x = F1("SCL") & 1; y = F1("SDA") & 1; S(".scl", x); S(".e_scl", x); S(".sda", y); S(".e_sda", y); S(".e_out", F1("OUT") & 1); F1("STAT");
        x = m == 159 ? 128 : 256; fit(st->cartram, 8192, F("DATA", x), x, 0xff);
        break;
    }
    case N163: case N163_210:
        set_many(".prg", F("PRG", 3), 3, 63); p = F("CHR", 8); q = F("NTA", 4);
        for (int i = 0; i < 12; i++) SI(".chr", i, i < 8 ? p[i] : q[i - 8]);
        S(".chr_en", F1("GORF") >> 6); S(".timeout", irq); S(".mirroring", chip == N163_210 ? F1("GORK") & 3 : VERTICAL ? 1 : 2);
        if (chip == N163_210) break;
        v = F1("DOPO"); S(".autoinc", v >> 7); S(".ram_address", v & 127); memcpy(st->region, F("IRAM", 128), 128);
        break;
    case MMC5: take_mmc5(); break;
    case JYCOMPANY: {
        const uint8_t *lo = F("CHRL", 4), *hi = F("CHRH", 8), *t = F("TKCO", 4), *l = F("CLTC", 2);
        for (int i = 0; i < 8; i++) SI(".chr", i, ((i < 4 ? lo[i] : 0) | hi[i] << 8) & 8191);
        set_many(".prg", F("PRGB", 4), 4, 127);
        S(".nt0", FN("NMS0", 2) & 8191); S(".nt1", FN("NMS1", 2) & 8191); S(".nt2", FN("NMS2", 2) & 8191); S(".nt3", FN("NMS3", 2) & 8191);
        S(".bank_mode", t[0]); S(".mirroring", t[1] & 15); S(".ppu_conf", t[2] >> 6); S(".outer", t[3]);
        S(".irq_mode", F1("IRQM")); S(".prescaler", F1("IRQP")); S(".counter", F1("IRQC")); S(".xor", F1("IRQX")); S(".irq_enable", F1("IRQA") & 1);
        p = F("MUL", 2); S(".mul0", p[0]); S(".mul1", p[1]);
        v = 0; for (int i = 0; i < 8; i++) if (p[1] >> i & 1) v += p[0] << i;           // the RISC-V cannot multiply
        S(".p_product", v); S(".p_bit", 256); S(".test", F1("REGI")); S(".irq", irq);
        S(".latch0", l[0] >> 1 & 1); S(".latch1", l[1] >> 1 & 1); S(".old_a12", a12());
        break;
    }
    }
}

// ---- The whole state

const char *fcs_export(const fcs_state *s, bool mark, uint8_t *file, int size, int *used) {
    static const char *const env[3] = {"q0_", "q1_", "n_"}, *const len[4] = {"q0_", "q1_", "t_", "n_"};
    static const char *const env_names[3][4] = {{"E0SP", "E0MO", "E0D1", "E0DV"}, {"E1SP", "E1MO", "E1D1", "E1DV"}, {"E2SP", "E2MO", "E2D1", "E2DV"}};
    static const char *const len_names[4] = {"LEN0", "LEN1", "LEN2", "LEN3"};
    uint8_t psg[16] = {0}, pal[32];
    begin(s);
    if (!chip) return "FCEUX cannot use states\nof this mapper";
    decode();
    if (!ready()) return "This state is too old\nfor FCEUX";
    out = file; out_size = 0; out_pos = 0;
    put_chip();                         // only for the interrupt: nothing is written
    out_size = size; out_pos = 16; have_wram = have_chrr = false;

    int begun = converted() ? 0 : 1;    // cycles since the start of the instruction
    int dots = G("cycle") - 3 * begun, p = (G("P") & 0xcf) | 0x20;
    chunk_begin(1);
    if (mark) value("NEST", 1, 4);      // FCEUX does not know this name, and skips it
    value("PC", G("PC") - begun, 2); put1("A", G("A")); put1("X", G("X")); put1("Y", G("Y")); put1("S", G("S")); put1("P", p); put1("DB", G("open_bus"));
    put("RAM", s->ram, 2048);
    chunk_end();
    chunk_begin(2);
    put1("JAMM", 0); value("IQLB", (G("f_irq") ? 0x200 : 0) | (G("d_irq") ? 0x100 : 0) | (irq ? 1 : 0), 4); value("ICoa", 0, 4);
    value("ICou", -((dots + NMI_LATE) * 16), 4); zeros("TSBS", 8); put1("MooP", p);
    chunk_end();
    chunk_begin(3);
    for (int i = 0; i < 32; i++) pal[i] = s->palette[i] & 63;
    pal[4] = pal[8] = pal[12] = pal[0];                 // FCEUX draws with these copies
    put("NTAR", FOUR_SCREEN && s->region_size == 8192 ? s->region + 4096 : s->vram, 2048); put("PRAM", pal, 32); put("SPRA", s->oam, 256);
    name("PPUR", 4);
    byte((G("t") >> 10 & 3) | G("incr") << 2 | G("obj_patt") << 3 | G("bg_patt") << 4 | G("obj_size") << 5 | G("nmi_on") << 7);
    byte(G("gray") | G("bg_clip") << 1 | G("obj_clip") << 2 | G("bg_on") << 3 | G("obj_on") << 4 | G("emphasis") << 5);
    byte(G("nmi_flag") << 7 | G("spr0_hit") << 6 | G("spr_overflow") << 5); byte(G("oam_ptr"));
    put1("KOOK", G("even")); put1("DEAD", 0); put1("PSPL", G("oam_ptr")); put1("XOFF", G("x")); put1("VTGL", G("toggle")); value("RADD", G("v"), 2);
    value("TADD", G("t"), 2); put1("VBUF", G("vram_latch")); put1("PGEN", G("ppu_bus"));
    chunk_end();
    chunk_begin(4);
    value("JYRB", 0x0808, 2); zeros("JOYS", 4); put1("LSTS", G("joy_out") & 1);
    chunk_end();
    chunk_begin(5);
    for (int i = 0; i < 2; i++) {
        const char *q = env[i];
        psg[i * 4] = G2(q, "duty") << 6 | G2(q, "env_loop") << 5 | G2(q, "env_off") << 4 | G2(q, "vol");
        psg[i * 4 + 1] = G2(q, "sw_on") << 7 | G2(q, "sw_period") << 4 | G2(q, "sw_neg") << 3 | G2(q, "sw_shift");
        psg[i * 4 + 2] = G2(q, "period"); psg[i * 4 + 3] = G2(q, "period") >> 8;
        value(i ? "CRF2" : "CRF1", G2(q, "period"), 4);
    }
    psg[8] = G("t_ctrl") << 7 | G("t_lin_period"); psg[10] = G("t_period"); psg[11] = G("t_period") >> 8;
    psg[12] = G("n_env_loop") << 5 | G("n_env_off") << 4 | G("n_vol"); psg[14] = G("n_short") << 7 | G("n_period");
    for (int i = 0; i < 3; i++) {
        const char *q = env[i];
        int reload = G2(q, "env_reload");
        put1(env_names[i][0], G2(q, "vol")); put1(env_names[i][1], G2(q, "env_loop") << 1 | G2(q, "env_off"));
        put1(env_names[i][2], (reload ? G2(q, "vol") : G2(q, "env_div")) + 1); put1(env_names[i][3], reload ? 15 : G2(q, "env"));
    }
    for (int i = 0; i < 4; i++) value(len_names[i], G2(len[i], "on") ? G2(len[i], "len") + 1 : 0, 4);
    int pos = lfsr_at(15, 13, G("f_pos")), k, event = 0;
    for (k = 0; k < 4; k++) {
        event = frame_events[k == 3 && G("f_mode") ? 4 : k];
        if (event > pos) break;
    }
    if (k == 4) { k = 0; event = frame_events[0]; }
    int left = event - pos < 1 ? 1 : event - pos;
    value("FHCN", (left << 6) + (left << 5), 4);        // * 2 * 48
    put1("FCNT", (k + 1) & 3); put("PSG", psg, 16); put1("ENCH", G("enabled")); put1("IQFM", G("f_mode") << 1 | G("f_irq_off"));
    value("NREG", G("n_shift"), 2); put1("TRIM", G("t_reload")); put1("TRIC", G("t_lin"));
    value("SWEE", G("q0_sw_on") << 7 | G("q1_sw_on") << 15, 2); value("SWCT", (G("q0_sw_div") + 1) | (G("q1_sw_div") + 1) << 8, 2);
    put1("SIRQ", G("d_irq") << 7 | G("f_irq") << 6);
    int acc = DMC_END - lfsr_at(9, 4, G("d_timer"));
    if (acc < 0) acc += DMC_LEN;
    value("5ACC", acc * 2 < 1 ? 1 : acc * 2, 4); put1("5BIT", G("d_bits")); value("5ADD", G("d_addr"), 4);
    value("5SIZ", G("d_on") ? G("d_left") + 1 : 0, 4); put1("5SHF", G("d_shift")); put1("5HVD", G("d_full")); put1("5HVS", 1 - G("d_silence"));
    put1("5SZL", G("d_length")); put1("5ADL", G("d_start")); put1("5FMT", G("d_irq_on") << 7 | G("d_loop") << 6 | G("d_freq")); put1("RWDA", G("d_vol"));
    chunk_end();
    chunk_begin(16);
    put_chip();
    // FCEUX takes only the values with the names and sizes that it has for the game, and skips the others
    bool wram = have_wram, chrr = have_chrr;
    if (!wram) for (int n = 1; n <= 4; n *= 2) {
        name("WRAM", 8192 * n);
        for (int i = 0; i < n; i++) bytes(s->cartram, 8192);
    }
    if (!chrr) put("CHRR", s->chr, 8192);
    if (FOUR_SCREEN && s->region_size == 8192) put("EXNR", s->region + 6144, 2048);
    chunk_end();
    *used = out_pos;
    if (out_pos > size) fail("Out of memory");
    if (error) return error;
    int end = out_pos;
    out_pos = 0;
    bytes((const uint8_t *)"FCSX", 4); le(end - 16, 4); le(VERSION, 4); le(0xffffffff, 4);      // not compressed
    return 0;
}

bool fcs_is_ours(const uint8_t *file) { return !memcmp(file, "FCSX", 4) && word(file + 12) == 0xffffffff && !memcmp(file + 21, "NEST", 4); }

// ---- Unpacks what zlib has packed (RFC 1950 and 1951)
static struct {
    const uint8_t *in;
    uint8_t *out;
    int in_size, in_pos, out_size, out_pos, count;
    uint32_t bits;
    bool bad;
} z;

static uint32_t z_bits(int n) {
    while (z.count < n) {
        if (z.in_pos >= z.in_size) { z.bad = true; return 0; }
        z.bits |= (uint32_t)z.in[z.in_pos++] << z.count;
        z.count += 8;
    }
    uint32_t v = z.bits & ((1u << n) - 1);
    z.bits >>= n; z.count -= n;
    return v;
}

typedef struct { uint16_t count[16], symbol[288]; } huffman;

static bool z_table(huffman *h, const uint8_t *length, int n) {
    uint16_t offset[16];
    int left = 1;
    memset(h->count, 0, sizeof h->count);
    for (int i = 0; i < n; i++) h->count[length[i]]++;
    for (int i = 1; i < 16; i++) { left = left * 2 - h->count[i]; if (left < 0) return false; }
    offset[1] = 0;
    for (int i = 1; i < 15; i++) offset[i + 1] = offset[i] + h->count[i];
    for (int i = 0; i < n; i++) if (length[i]) h->symbol[offset[length[i]]++] = i;
    return true;
}

static int z_symbol(const huffman *h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; len++) {
        if (!z.count) { z.bits = z_bits(8); z.count = 8; if (z.bad) return -1; }
        code |= z.bits & 1; z.bits >>= 1; z.count--;
        int count = h->count[len];
        if (code - count < first) return h->symbol[index + code - first];
        index += count; first = (first + count) << 1; code <<= 1;
    }
    z.bad = true;
    return -1;
}

static void z_codes(const huffman *lit, const huffman *dist) {
    static const uint16_t len_base[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const uint8_t len_extra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const uint16_t dist_base[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097,
                                           6145, 8193, 12289, 16385, 24577};
    while (!z.bad) {
        int s = z_symbol(lit);
        if (s < 0 || s == 256) return;
        if (s < 256) {
            if (z.out_pos >= z.out_size) { z.bad = true; return; }
            z.out[z.out_pos++] = s;
            continue;
        }
        s -= 257;
        if (s > 28) { z.bad = true; return; }
        int len = len_base[s] + z_bits(len_extra[s]);
        s = z_symbol(dist);
        if (s < 0 || s > 29) { z.bad = true; return; }
        int d = dist_base[s] + z_bits(s < 4 ? 0 : s / 2 - 1);
        if (z.bad || d > z.out_pos || len > z.out_size - z.out_pos) { z.bad = true; return; }
        uint8_t *to = z.out + z.out_pos;
        z.out_pos += len;
        while (len--) { *to = to[-d]; to++; }
    }
}

static int inflate(const uint8_t *from, int size, uint8_t *to, int to_size) {   // returns the number of bytes, or -1
    static huffman lit, dist;
    static uint8_t length[320];
    static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    memset(&z, 0, sizeof z);
    z.in = from; z.in_size = size; z.out = to; z.out_size = to_size;
    if ((z_bits(8) & 15) != 8 || z_bits(8) & 0x20) return -1;
    for (int last = 0; !last && !z.bad;) {
        last = z_bits(1);
        int type = z_bits(2);
        if (type == 0) {                // stored
            z_bits(z.count & 7);
            int n = z_bits(8); n |= z_bits(8) << 8;
            z_bits(8); z_bits(8);
            while (z.count) z.in_pos--, z.count -= 8;   // whole bytes that were read too early
            z.bits = 0;
            if (n > z.in_size - z.in_pos || n > z.out_size - z.out_pos) return -1;
            memcpy(z.out + z.out_pos, z.in + z.in_pos, n);
            z.in_pos += n; z.out_pos += n;
        } else if (type == 1) {
            memset(length, 8, 144); memset(length + 144, 9, 112); memset(length + 256, 7, 24); memset(length + 280, 8, 8);
            z_table(&lit, length, 288);
            memset(length, 5, 30); z_table(&dist, length, 30);
            z_codes(&lit, &dist);
        } else if (type == 2) {
            int nlen = z_bits(5) + 257, ndist = z_bits(5) + 1, ncode = z_bits(4) + 4, i = 0;
            if (nlen > 286 || ndist > 30) return -1;
            memset(length, 0, 19);
            for (; i < ncode; i++) length[order[i]] = z_bits(3);
            if (!z_table(&lit, length, 19)) return -1;
            for (i = 0; i < nlen + ndist && !z.bad;) {
                int s = z_symbol(&lit), n = 1, v = s;
                if (s < 0) return -1;
                if (s >= 16) {
                    if (s == 16 && !i) return -1;
                    v = s == 16 ? length[i - 1] : 0;
                    n = s == 16 ? 3 + z_bits(2) : s == 17 ? 3 + z_bits(3) : 11 + z_bits(7);
                }
                if (i + n > nlen + ndist) return -1;
                while (n--) length[i++] = v;
            }
            if (z.bad || !z_table(&lit, length, nlen) || !z_table(&dist, length + nlen, ndist)) return -1;
            z_codes(&lit, &dist);
        } else return -1;
    }
    if (z.bad) return -1;
    // Adler-32. % is slow on the RISC-V, so only every 3000 bytes
    uint32_t a = 1, b = 0;
    for (int i = 0; i < z.out_pos;) {
        int end = i + 3000 < z.out_pos ? i + 3000 : z.out_pos;
        for (; i < end; i++) { a += to[i]; b += a; }
        a %= 65521; b %= 65521;
    }
    z_bits(z.count & 7);
    uint32_t sum = 0;
    for (int i = 0; i < 4; i++) sum = sum << 8 | z_bits(8);
    return z.bad || sum != (b << 16 | a) ? -1 : z.out_pos;
}

const char *fcs_unpack(const uint8_t *file, int size, uint8_t *buf, int buf_size, const uint8_t **data, int *used) {
    if (size < 16 || memcmp(file, "FCSX", 4)) return "Not a save state of FCEUX";
    int full = word(file + 4), packed = word(file + 12);
    if (packed == -1) { packed = size - 16; *data = file + 16; if (full > packed) return "FCEUX file is damaged"; }
    else {
        if (packed < 0 || packed > size - 16) return "FCEUX file is damaged";
        packed = inflate(file + 16, packed, buf, buf_size);
        *data = buf;
    }
    if (packed < 0 || full < 0 || full > packed || full > buf_size) return "FCEUX file is damaged";
    *used = full;
    return 0;
}

const uint8_t *fcs_picture(const uint8_t *data, int size) {
    for (int pos = 0; pos + 5 <= size;) {
        int n = word(data + pos + 1);
        if (n < 0 || n > size - pos - 5) break;
        if (data[pos] == 8 && n >= 256 * 240) return data + pos + 5;
        pos += 5 + n;
    }
    return 0;
}

const char *fcs_import(fcs_state *s, const uint8_t *file, int size, uint8_t *buf, int buf_size) {
    static const char *const env[3] = {"q0_", "q1_", "n_"}, *const len[4] = {"q0_", "q1_", "t_", "n_"};
    static const char *const env_names[3][4] = {{"E0SP", "E0MO", "E0D1", "E0DV"}, {"E1SP", "E1MO", "E1D1", "E1DV"}, {"E2SP", "E2MO", "E2D1", "E2DV"}};
    static const char *const len_names[4] = {"LEN0", "LEN1", "LEN2", "LEN3"};
    begin(s);
    if (!chip) return "FCEUX states do not work\nwith this mapper";
    if (buf_size < 80000) return "Out of memory";
    nothing = buf;
    const char *r = fcs_unpack(file, size, buf, buf_size, &in, &in_size);
    if (r) return r;

    int count = num(2, "ICou", 4);
    if (count > 48) fail("FCEUX state was not saved\nat the start of a frame");
    if (num(2, "JAMM", 1)) fail("The game in this state\nhas crashed");
    uint32_t iq = num(2, "IQLB", 4);
    const uint8_t *ppur = get(3, "PPUR", 4), *psg = get(5, "PSG", 16), *swct = get(5, "SWCT", 2);
    int ctrl = ppur[0], mask = ppur[1], status = ppur[2], sirq = num(5, "SIRQ", 1), v;
    irq = iq & 1;
    S("pad1", 255); S("pad2", 255); S("odd", 1); S("PC", num(1, "PC", 2)); S("IR", 0xea); S("S", num(1, "S", 1)); S("ops", 256); S("wrn", 1);
    S("A", num(1, "A", 1)); S("X", num(1, "X", 1)); S("Y", num(1, "Y", 1)); S("P", num(1, "P", 1) | 0x30); S("irq_n", iq & 0x301 ? 0 : 1); S("nmi_n", 1);
    S("open_bus", num(1, "DB", 1)); S("joy_out", num(4, "LSTS", 1) & 1);
    v = -count; v = v >= 0 ? v / 16 : -((15 - v) / 16);         // rounded down
    S("cycle", clamp(v - NMI_LATE, 0, 330)); S("line", 240); S("even", num(3, "KOOK", 1)); S("incr", ctrl >> 2 & 1);
    S("v", num(3, "RADD", 2) & 0x7fff); S("t", num(3, "TADD", 2) & 0x7fff); S("x", num(3, "XOFF", 1) & 7); S("toggle", num(3, "VTGL", 1) & 1);
    S("oam_ptr", ppur[3]); S("spr_overflow", status >> 5 & 1); S("spr0_hit", status >> 6 & 1); S("obj_patt", ctrl >> 3 & 1); S("bg_patt", ctrl >> 4 & 1);
    S("obj_size", ctrl >> 5 & 1); S("nmi_on", ctrl >> 7); S("gray", mask & 1); S("bg_clip", mask >> 1 & 1); S("obj_clip", mask >> 2 & 1);
    S("bg_on", mask >> 3 & 1); S("obj_on", mask >> 4 & 1); S("emphasis", mask >> 5); S("rendering", mask & 0x18 ? 1 : 0);
    S("vram_latch", num(3, "VBUF", 1)); S("ppu_bus", num(3, "PGEN", 1));
    S("enabled", num(5, "ENCH", 1) & 31); S("enabled_1", num(5, "ENCH", 1) & 31);
    for (int i = 0; i < 4; i++) {
        uint32_t c = num(5, len_names[i], 4);
        int halt = i == 2 ? psg[8] >> 7 : psg[i * 4] >> 5 & 1, left;
        if (c > 255) c = 255;
        left = c ? c - 1 : 0;
        S2(len[i], "halt", halt); S2(len[i], "len", left); S2(len[i], "len_next", halt || !left ? left : left - 1);
        S2(len[i], "on", c ? 1 : 0); S2(len[i], "on_1", c ? 1 : 0); S2(len[i], "clear", !halt && !left);
    }
    for (int i = 0; i < 3; i++) {
        int mode = num(5, env_names[i][1], 1);
        S2(env[i], "env_div", clamp((int)num(5, env_names[i][2], 1) - 1, 0, 15)); S2(env[i], "env_loop", mode >> 1 & 1); S2(env[i], "env_off", mode & 1);
        S2(env[i], "vol", num(5, env_names[i][0], 1) & 15); S2(env[i], "env", num(5, env_names[i][3], 1) & 15);
    }
    for (int i = 0; i < 2; i++) {
        int sw = psg[i * 4 + 1], period = num(5, i ? "CRF2" : "CRF1", 4) & 0x7ff;
        const char *q = env[i];
        S2(q, "duty", psg[i * 4] >> 6); S2(q, "sw_on", sw >> 7); S2(q, "sw_neg", sw >> 3 & 1); S2(q, "sw_period", sw >> 4 & 7);
        S2(q, "sw_div", clamp(swct[i] - 1, 0, 7)); S2(q, "sw_shift", sw & 7); S2(q, "period", period); S2(q, "timer", period);
    }
    v = psg[10] | (psg[11] & 7) << 8;
    S("t_period", v); S("t_applied", v); S("t_timer", v); S("t_lin_period", psg[8] & 127); S("t_lin_period_1", psg[8] & 127); S("t_lin", num(5, "TRIC", 1) & 127);
    S("t_ctrl", psg[8] >> 7); S("t_reload", num(5, "TRIM", 1) & 1); S("t_latch", 15);
    S("n_short", psg[14] >> 7); S("n_period", psg[14] & 15); S("n_shift", num(5, "NREG", 2) & 0x7fff); S("n_timer", noise[psg[14] & 15]);
    int fmt = num(5, "5FMT", 1), left = num(5, "5SIZ", 4), addr = num(5, "5ADD", 4) & 0x7fff, full = num(5, "5HVD", 1) ? 1 : 0, on = left ? 1 : 0;
    uint32_t prg = (hdr[4] ? hdr[4] : 256) * 16384;
    int acc = (int)num(5, "5ACC", 4);
    acc = clamp(acc >= 0 ? acc / 2 : -((1 - acc) / 2), 1, DMC_LEN - 1);
    S("d_irq_on", fmt >> 7); S("d_loop", fmt >> 6 & 1); S("d_freq", fmt & 15); S("d_start", num(5, "5ADL", 1)); S("d_length", num(5, "5SZL", 1));
    S("d_left", (left > 1 ? left - 1 : 0) & 0xfff);
    S("d_buffer", full ? s->prg(addr ? (addr - 1) % prg : prg - 1) : 0);        // FCEUX does not store it
    acc = DMC_END - acc; if (acc < 0) acc += DMC_LEN;
    S("d_timer", lfsr(9, 4, acc)); S("d_vol", num(5, "RWDA", 1) & 127); S("d_vol_next", num(5, "RWDA", 1) & 127);
    S("d_silence", num(5, "5HVS", 1) ? 0 : 1); S("d_full", full); S("d_shift", num(5, "5SHF", 1)); S("d_bits", num(5, "5BIT", 1) & 7);
    S("d_on", on); S("d_on_1", on); S("d_on_2", on); S("d_on_3", on); S("d_addr", addr); S("d_irq", sirq >> 7);
    int fm = num(5, "IQFM", 1), k = (num(5, "FCNT", 1) - 1) & 3, pos = (int)num(5, "FHCN", 4);
    pos = pos >= 0 ? pos / 96 : -((95 - pos) / 96);
    pos = clamp(frame_events[k == 3 && fm & 2 ? 4 : k] - pos, 0, 32766);
    S("f_irq", sirq >> 6 & 1); S("f_irq_buf", sirq >> 6 & 1); S("f_mode", fm >> 1 & 1); S("f_mode_2", fm >> 1 & 1); S("f_irq_off", fm & 1);
    S("f_pos", lfsr(15, 13, pos));

    // the memories. chr stays as it is if the game has CHR ROM: NESTang keeps it in memory that it saves too
    const uint8_t *q;
    int n = 0;
    memcpy(s->palette, get(3, "PRAM", 32), 32); s->palette[16] = s->palette[0];
    q = get(3, "SPRA", 256);
    for (int i = 0; i < 256; i++) s->oam[i] = (i & 3) == 2 ? q[i] & 0xe3 : q[i];
    memcpy(s->ram, get(1, "RAM", 2048), 2048); memcpy(s->vram, get(3, "NTAR", 2048), 2048);
    if (!hdr[5]) { q = lookup(16, "CHRR", &n); fit(s->chr, 8192, q, q ? n : 0, 0); }
    q = lookup(16, "WRAM", &n); fit(s->cartram, 8192, q, q ? n : 0, 0);
    memset(s->region, 0, s->region_size);
    take_chip();
    if (FOUR_SCREEN && s->region_size == 8192) {
        memset(s->region, 0, 4096); memcpy(s->region + 4096, get(3, "NTAR", 2048), 2048);
        q = lookup(16, "EXNR", &n); fit(s->region + 6144, 2048, q, q ? n : 0, 0);
    }
    if (error) return error;
    encode();
    return 0;
}
