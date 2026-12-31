//
// NESTang top level
// nand2mario
//

// `timescale 1ns / 100ps

import configPackage::*;

module nestang_top (
    input sys_clk,

    // Button S1 and pin 48 are both resets
    input s1,
    input reset2,

    // UART
    input UART_RXD,
    output UART_TXD,

    // SDRAM - Tang SDRAM pmod 1.2 for primer 25k, on-chip 32-bit 8MB SDRAM for nano 20k
    output O_sdram_clk,
    output O_sdram_cke,
    output O_sdram_cs_n,            // chip select
    output O_sdram_cas_n,           // columns address select
    output O_sdram_ras_n,           // row address select
    output O_sdram_wen_n,           // write enable
    inout [SDRAM_DATA_WIDTH-1:0] IO_sdram_dq,      // bidirectional data bus
    output [SDRAM_ROW_WIDTH-1:0] O_sdram_addr,     // multiplexed address bus
    output [1:0] O_sdram_ba,        // two banks
    output [SDRAM_DATA_WIDTH/8-1:0] O_sdram_dqm,  

`ifdef LED2
    // LEDs
    output [1:0] led,
`else
    // LEDs
    output [7:0] led,
`endif

`ifdef CONTROLLER_SNES
    // snes controllers
    output joy1_strb,
    output joy1_clk,
    input joy1_data,
    output joy2_strb,
    output joy2_clk,
    input joy2_data,
`endif

`ifdef USB1
    // USB1 and USB2
    inout usb1_dp,
    inout usb1_dn,
`endif
`ifdef USB2
    inout usb2_dp,
    inout usb2_dn,
`endif

`ifdef MCU_PICORV32
    // PicoRV32 IO system (iosys_picorv32.v): menu and ROM loading need SD card and SPI flash
    output sd_clk,
    inout  sd_cmd,                  // MOSI
    input  sd_dat0,                 // MISO
    output sd_dat1,                 // 1
    output sd_dat2,                 // 1
    output sd_dat3,                 // 0 for SPI mode

    output flash_spi_cs_n,          // chip select
    input  flash_spi_miso,          // master in slave out
    output flash_spi_mosi,          // master out slave in
    output flash_spi_clk,           // spi clock
    output flash_spi_wp_n,          // write protect
    output flash_spi_hold_n,        // hold operations
`endif

    // HDMI TX
    output       tmds_clk_n,
    output       tmds_clk_p,
    output [2:0] tmds_d_n,
    output [2:0] tmds_d_p
);

// Core settings
wire arm_reset = 0;
wire [1:0] system_type = 2'b0;
wire pal_video = 0;
wire [1:0] scanlines = 2'b0;
wire joy_swap = 0;
wire mirroring_osd = 0;
wire overscan_osd = 0;
wire famicon_kbd = 0;
wire [3:0] palette_osd = 0;
wire [2:0] diskside_osd = 0;
wire blend = 0;
wire bk_save = 0;

// NES signals
reg reset_nes = 1;
reg reset_wait = 0;            // the game is loaded, leave reset at a fixed point of the CPU cycle
reg [2:0] reset_count = 0;
reg clkref;
wire [5:0] color;
wire [15:0] sample;
wire [8:0] scanline;
wire [8:0] cycle;
wire [2:0] joypad_out;
wire joypad_strobe = joypad_out[0];
wire [1:0] joypad_clock;
wire [4:0] joypad1_data, joypad2_data;

wire sdram_busy;
wire [21:0] memory_addr_cpu, memory_addr_ppu;
wire memory_read_cpu, memory_read_ppu;
wire memory_write_cpu, memory_write_ppu;
wire [7:0] memory_din_cpu, memory_din_ppu;
wire [7:0] memory_dout_cpu, memory_dout_ppu;

reg [7:0] joypad_bits, joypad_bits2;
reg [1:0] last_joypad_clock;
wire [31:0] dbgadr;
wire [1:0] dbgctr;

wire [1:0] nes_ce;

wire loading;                 // from iosys
wire [7:0] loader_do;
wire loader_do_valid;

// iosys softcore
wire        rv_valid;
reg         rv_ready;
wire [22:0] rv_addr;
wire [31:0] rv_wdata;
wire [3:0]  rv_wstrb;
reg  [15:0] rv_dout0;
wire [31:0] rv_rdata;
reg         rv_valid_r;
reg         rv_word;           // which word
reg         rv_req;
wire        rv_req_ack;
wire [15:0] rv_dout;
reg [1:0]   rv_ds;
reg         rv_new_req;

// Controller
wire [7:0] joy_rx[0:1], joy_rx2[0:1];     // 6 RX bytes for all button/axis state
wire [7:0] usb_btn, usb_btn2;
wire usb_btn_x, usb_btn_y, usb_btn_x2, usb_btn_y2;
wire usb_conerr, usb_conerr2;
wire auto_a, auto_b, auto_a2, auto_b2;


wire [11:0] joy1_btns, joy2_btns;   // NES or SNES controllers
                                    // SNES layout (R L X A RT LT DN UP START SELECT Y B)
                                    // Lower 8 bits are NES buttons
wire [11:0] joy_usb1, joy_usb2;
wire [11:0] hid1, hid2;             // From BL616
wire [11:0] joy_pc1, joy_pc2;       // From a PC, through the firmware
wire joy_only_pc;                   // the game does not see the real controllers, only what the firmware passes on
wire [11:0] joy1 = (joy_only_pc ? 12'b0 : joy1_btns | hid1 | joy_usb1) | joy_pc1;
wire [11:0] joy2 = (joy_only_pc ? 12'b0 : joy2_btns | hid2 | joy_usb2) | joy_pc2;

// NES gamepad
wire [7:0]NES_gamepad_button_state;
wire NES_gamepad_data_available;
wire [7:0]NES_gamepad_button_state2;
wire NES_gamepad_data_available2;

// Loader
wire [21:0] loader_addr;
wire [7:0] loader_write_data;
reg loading_r;
always @(posedge clk) loading_r <= loading;
wire loader_reset = loading & ~loading_r;
wire loader_write;
wire [63:0] loader_flags;
reg  [63:0] mapper_flags;
reg  flags_ready = 0;
wire loader_done, loader_fail;
wire loader_busy, loaded;
wire type_nes = 1'b1;  // (menu_index == 0) || (menu_index == {2'd0, 6'h1});
wire type_bios = 1'b0; // (menu_index == 2);
wire is_bios = 0;      //type_bios;
wire type_fds = 1'b0;  // (menu_index == {2'd1, 6'h1});
wire type_nsf = 1'b0;  // (menu_index == {2'd2, 6'h1});

wire int_audio;         // for VCR6
wire ext_audio;

///////////////////////////
// Clocks
///////////////////////////

wire clk;       // 21.477Mhz main clock
wire fclk;      // 3x clk SDRAM clock
wire hclk;      // 720p pixel clock: 74.25 Mhz
wire hclk5;     // 5x pixel clock: 371.25 Mhz
wire clk27;     // 27Mhz to generate hclk/hclk5
wire clk_usb;   // 12Mhz USB clock

reg sys_resetn = 0;
reg [7:0] reset_cnt = 255;      // reset for 255 cycles before start everything

// Select + Down on controller 1 resets everything. 8BitDo Home button = Select + Down.
// PicoRV32: the firmware asks for confirmation, then resets through fw_reset. Holding them for 10 seconds resets
// here, for when the firmware does not answer. BL616: reset after 2 seconds.
// The reset is a short pulse, not as long as the buttons are pressed: the controller reader is in reset
// too, and would never see that they are released. Release them before the next reset.
`ifdef MCU_PICORV32
localparam RESET_HOLD = 10 * 21_600_000;
wire fw_reset;
`else
localparam RESET_HOLD = 2 * 21_600_000;
wire fw_reset = 0;
`endif
reg [27:0] reset_hold = 0;
reg reset_done = 0;
always @(posedge clk) begin
    reset_cnt <= reset_cnt == 0 ? 0 : reset_cnt - 1;
    sys_resetn <= reset_cnt == 0;

    if (~(joy1_btns[5] && joy1_btns[2])) begin
        reset_hold <= 0;
        reset_done <= 0;
    end else if (~reset_done) begin
        reset_hold <= reset_hold + 1'd1;
        if (reset_hold == RESET_HOLD - 1) begin
            reset_done <= 1;
            reset_cnt <= 255;
        end
    end
    if (fw_reset)
        reset_cnt <= 255;
end


`ifdef PLL_R
// Nano uses rPLL and 27Mhz crystal
assign clk27 = sys_clk;       // Nano20K: native 27Mhz system clock
wire clk_pll;                 // the NES PLL gets its clock from the HDMI PLL, see gowin_pll_nes.v
wire pll_hdmi_lock;
gowin_pll_nes pll_nes(.clkin(clk_pll), .reset(~pll_hdmi_lock), .clkoutd3(clk), .clkout(fclk), .clkoutp(O_sdram_clk));
`else
// All other boards uses 50Mhz crystal
gowin_pll_27 pll_27 (.clkin(sys_clk), .clkout0(clk27));      // Primer25K: PLL to generate 27Mhz from 50Mhz
gowin_pll_nes pll_nes (.clkin(sys_clk), .clkout0(clk), .clkout1(fclk), .clkout2(O_sdram_clk));
`endif

gowin_pll_hdmi pll_hdmi (
`ifdef PLL_R
    .clkoutd3(clk_pll), .lock(pll_hdmi_lock),
`endif
    .clkin(clk27),
    .clkout(hclk5)
);

CLKDIV #(.DIV_MODE(5)) div5 (
    .CLKOUT(hclk),
    .HCLKIN(hclk5),
    .RESETN(sys_resetn),
    .CALIB(1'b0)
);


wire [31:0] status;


// Save states: freezes the NES, and shifts its registers out and in. scan_en=1 while it is frozen.
localparam FPGA_BUILD = 17;     // shown in the menu. Increase it for every build that goes to a board
localparam SCAN_LENGTH = 751;   // bits in the scan chain without the mapper, checked by --state-test in verilator
wire [8:0] scan_mapper_bits;
wire scan_mapper_ok;
wire scan_en, scan_shift, scan_in, scan_out;
wire hdmi_hold, nes_hold;       // the NES waits for the HDMI picture
wire nes_cpu_ce, nes_cpu_sync;
wire [5:0] picture_dout;        // pixel at rv_addr
wire picture_we;
wire state_we;
wire [7:0] state_dout_map;
wire [17:0] eeprom_addr;       // EEPROM of mappers 16 and 159
wire [7:0] eeprom_din, eeprom_dout;
wire eeprom_write;
wire [7:0] state_dout_oam;
wire [5:0] state_dout_pal;
reg [15:0] sample_held;         // no noise while the registers are shifted
always @(posedge clk) if (~scan_en) sample_held <= sample;

// Main NES machine
NES nes(
    .state_addr(rv_addr[11:2]), .state_din(rv_wdata[7:0]), .state_we_oam(state_we && rv_addr[12:10] == 3'd0),
    .state_we_pal(state_we && rv_addr[12:10] == 3'd1), .state_we_map(state_we && rv_addr[12]), .state_dout_map(state_dout_map),
    .state_dout_oam(state_dout_oam), .state_dout_pal(state_dout_pal),
    .scan_en(scan_en), .scan_shift(scan_shift), .scan_in(last_joypad_clock[0]), .scan_out(scan_out),
    .scan_mapper_bits(scan_mapper_bits), .scan_mapper_ok(scan_mapper_ok),
    .clk(clk), .reset_nes(reset_nes), .cold_reset(1'b0),
    .sys_type(system_type), .nes_div(nes_ce),
    .mapper_flags(mapper_flags),
    .sample(sample), .color(color),
    .joypad_out(joypad_out), .joypad_clock(joypad_clock), 
    .joypad1_data(joypad1_data), .joypad2_data(joypad2_data),

    .fds_busy(), .fds_eject(), .diskside_req(), .diskside(),        // disk system
    .audio_channels(5'b11111),  // enable all channels
    
    .cpumem_addr(memory_addr_cpu),
    .cpumem_read(memory_read_cpu),
    .cpumem_din(memory_din_cpu),
    .cpumem_write(memory_write_cpu),
    .cpumem_dout(memory_dout_cpu),
    .ppumem_addr(memory_addr_ppu),
    .ppumem_read(memory_read_ppu),
    .ppumem_write(memory_write_ppu),
    .ppumem_din(memory_din_ppu),
    .ppumem_dout(memory_dout_ppu),

    .bram_addr(eeprom_addr), .bram_din(eeprom_din), .bram_dout(eeprom_dout), .bram_write(eeprom_write), .bram_override(),

    .cycle(cycle), .scanline(scanline),
    .int_audio(int_audio),    // VRC6
    .ext_audio(ext_audio),

    .apu_ce(nes_cpu_ce), .cpu_sync(nes_cpu_sync), .gg(), .gg_code(), .gg_avail(), .gg_reset(), .emphasis(), .save_written()
);

// loader_write -> clock when data available
reg loader_write_mem;
reg [7:0] loader_write_data_mem;
reg [21:0] loader_addr_mem;
reg loader_write_r;

always @(posedge clk) begin
    loader_write_mem <= 0;
    loader_write_r <= loader_write;

    loader_write_mem <= loader_write || loader_write_r;   // width 2
	if (loader_write) begin
		loader_addr_mem <= loader_addr;
		loader_write_data_mem <= loader_write_data;
	end

    // Mapper registers are only reset when their module is off. Turn all off while a game loads, or a game with the
    // same mapper module as the last one starts with its registers.
    // loader_done stays 1. For its first clock the new header comes with an unused mapper number: all modules are still
    // off, and those that copy the screen layout from the header while they are off get the right one.
    flags_ready <= loader_done && ~loader_reset;
    if (loader_reset)
        mapper_flags <= 0;
    else if (loader_done)
        mapper_flags <= flags_ready ? loader_flags : {loader_flags[63:19], 2'b11, loader_flags[16:8], 8'hff};
end

wire [7:0] memory_din_sdram;

`ifdef MCU_PICORV32

// RISC-V address map above its own 2MB of SDRAM:
//   20_0000-5F_FFFF  NES SDRAM: PRG, CHR (from 40_0000), video RAM, work RAM. Only while the NES is frozen
//   70_0000-70_1FFF  cartridge RAM
//   70_2000-70_201F  savestate registers
//   70_4000-70_43FF  sprite memory (OAM), one byte per word. Only while the NES is frozen
//   70_4400-70_447F  palette, one byte per word. Only while the NES is frozen
//   70_5000-70_5FFF  RAM inside a mapper (MMC5, N163), one byte per word. Only while the NES is frozen
//   74_0000-77_BFFF  picture, one pixel (color 0-63) per word. Only while the NES is frozen

// Cartridge RAM at $6000-$7FFF (NES address 3C_0000-3C_1FFF) is in block RAM, so that the RISC-V can load and
// save it at 0x70_0000 while the game runs. Writes also go to SDRAM, but are not read back from there.
// Not for MMC5 (up to 64KB of banked RAM) and FDS (disk image at the same address), which stay in SDRAM.
wire save_en = mapper_flags[7:0] != 8'd5 && mapper_flags[7:0] != 8'd20;
wire save_sel_cpu = save_en && memory_addr_cpu[21:13] == 9'b11_1100_000;
wire save_sel_rv = rv_addr[22:20] == 3'd7;
// Mappers 16 and 159 have an EEPROM instead of cartridge RAM. It uses the start of the block RAM.
wire eeprom_en = (mapper_flags[7:0] == 8'd16 && mapper_flags[10:8] != 3'd5) || mapper_flags[7:0] == 8'd159;   // 512KB: see Mapper16
wire [12:0] save_addr = eeprom_en ? {5'b0, eeprom_addr[7:0]} : memory_addr_cpu[12:0];
wire save_we_cpu = eeprom_en ? eeprom_write && ~scan_en : save_sel_cpu && memory_write_cpu;
assign eeprom_din = save_dout_cpu[save_lane_r*8 +: 8];
reg save_we_rv;                 // one clk pulse
reg save_sel_cpu_r;
reg [1:0] save_lane_r;
wire [31:0] save_dout_cpu, save_dout_rv;

always @(posedge clk) begin
    save_sel_cpu_r <= save_sel_cpu;
    save_lane_r <= save_addr[1:0];
end

genvar save_i;
generate for (save_i = 0; save_i < 4; save_i = save_i + 1) begin : save_ram
    dpram #(.widthad_a(11)) ram (
        .clock_a(clk), .address_a(save_addr[12:2]), .data_a(eeprom_en ? eeprom_dout : memory_dout_cpu),
        .wren_a(save_we_cpu && ~loading && save_addr[1:0] == save_i), 
        .byteena_a(1'b1), .q_a(save_dout_cpu[save_i*8 +: 8]),

        .clock_b(clk), .address_b(rv_addr[12:2]), .data_b(rv_wdata[save_i*8 +: 8]),
        .wren_b(save_we_rv && ~rv_addr[18] && rv_addr[14:13] == 2'd0 && rv_wstrb[save_i]), 
        .byteena_b(1'b1), .q_b(save_dout_rv[save_i*8 +: 8])
    );
end endgenerate

assign memory_din_cpu = save_sel_cpu_r ? save_dout_cpu[save_lane_r*8 +: 8] : memory_din_sdram;
assign rv_rdata = ~save_sel_rv ? {rv_dout, rv_dout0} :
    rv_addr[18] ? {26'b0, picture_dout} :
    rv_addr[14] ? {24'b0, rv_addr[12] ? state_dout_map : rv_addr[10] ? {2'b0, state_dout_pal} : state_dout_oam} :
    rv_addr[13] ? state_dout : save_dout_rv;
assign state_we = save_we_rv && ~rv_addr[18] && rv_addr[14] && rv_wstrb[0];
assign picture_we = save_we_rv && rv_addr[18] && rv_wstrb[0];

wire [31:0] state_dout;
wire state_busy;
reg [10:0] scan_length;
always @(posedge clk) scan_length <= scan_mapper_ok ? SCAN_LENGTH + scan_mapper_bits : 0;
savestate #(.BUILD(FPGA_BUILD)) state_ctl (
    .length(scan_length),
    .clk(clk), .resetn(sys_resetn),
    .we(save_we_rv && ~rv_addr[18] && rv_addr[14:13] == 2'd1 && rv_wstrb != 0), .addr(rv_addr[4:2]), .wdata(rv_wdata), .rdata(state_dout), .busy(state_busy),
    .cpu_ce(nes_cpu_ce), .cpu_sync(nes_cpu_sync), .joy1(joy_pc1), .joy2(joy_pc2), .joy_only(joy_only_pc), .scanline(scanline), .clkref(clkref),
    .scan_en(scan_en), .scan_shift(scan_shift), .scan_in(scan_in), .scan_out(scan_out),
    .hold(nes_hold)
);

// Keeps the NES in step with the HDMI picture, which needs their clocks to have a fixed ratio
reg [1:0] hdmi_hold_r = 0;      // crossing clock domain
always @(posedge clk) hdmi_hold_r <= {hdmi_hold_r[0], hdmi_hold};
`ifdef PLL_R
assign nes_hold = hdmi_hold_r[1] & ~reset_nes;
`else
assign nes_hold = 0;
`endif

`else
assign memory_din_cpu = memory_din_sdram;
assign rv_rdata = {rv_dout, rv_dout0};
assign eeprom_din = 0;
assign scan_en = 0;             // no save states
assign scan_shift = 0;
assign scan_in = 0;
assign state_we = 0;
assign picture_we = 0;
assign joy_pc1 = 0;
assign joy_pc2 = 0;
`endif

// From sdram_nes.v or sdram_sim.v
sdram_nes sdram (
    .clk(fclk), .clkref(clkref), .resetn(sys_resetn), .busy(sdram_busy),

    .SDRAM_DQ(IO_sdram_dq), .SDRAM_A(O_sdram_addr), .SDRAM_BA(O_sdram_ba), 
    .SDRAM_nCS(O_sdram_cs_n), .SDRAM_nWE(O_sdram_wen_n), .SDRAM_nRAS(O_sdram_ras_n), 
    .SDRAM_nCAS(O_sdram_cas_n), .SDRAM_CKE(O_sdram_cke), .SDRAM_DQM(O_sdram_dqm), 

    // PPU
    .addrA(memory_addr_ppu), .weA(memory_write_ppu), .dinA(memory_dout_ppu),
    .oeA(memory_read_ppu), .doutA(memory_din_ppu),

    // CPU
    .addrB(loading ? loader_addr_mem : memory_addr_cpu), .weB(loader_write_mem || memory_write_cpu),
    .dinB(loading ? loader_write_data_mem : memory_dout_cpu),
    .oeB(~loading & memory_read_cpu), .doutB(memory_din_sdram),

`ifdef MCU_BL616
    // IOSys risc-v softcore
    .rv_bank(2'd2), .rv_addr(), .rv_din(), 
    .rv_ds(), .rv_dout(), .rv_req(), .rv_req_ack(), .rv_we()
`else
    // IOSys risc-v softcore
    .rv_bank(rv_addr[22:21] == 2'b01 ? 2'd0 : rv_addr[22:21] == 2'b10 ? 2'd1 : 2'd2), .rv_addr({rv_addr[20:2], rv_word}), .rv_din(rv_word ? rv_wdata[31:16] : rv_wdata[15:0]), 
    .rv_ds(rv_ds), .rv_dout(rv_dout), .rv_req(rv_req), .rv_req_ack(rv_req_ack), .rv_we(rv_wstrb != 0)
`endif
);

// ROM parser
GameLoader loader(
    .clk(clk), .reset(~sys_resetn | loader_reset), .downloading(loading), 
    .filetype({4'b0000, type_nsf, type_fds, type_nes, type_bios}),
    .is_bios(is_bios), .invert_mirroring(1'b0),
    .indata(loader_do), .indata_clk(loader_do_valid),

    .mem_addr(loader_addr), .mem_data(loader_write_data), .mem_write(loader_write),
    .bios_download(),
    .mapper_flags(loader_flags), .busy(loader_busy), .done(loader_done),
    .error(loader_fail), .rom_loaded()
);

assign int_audio = 1;
assign ext_audio = (mapper_flags[7:0] == 19) | (mapper_flags[7:0] == 24) | (mapper_flags[7:0] == 26);

always @(posedge clk) begin
    clkref <= ~clkref;
    // The clock dividers of the NES also run during reset. Always leave reset at the same point: otherwise a game that waits for
    // vertical blank misses it sometimes, starts one picture later, and a playback of button presses goes wrong.
    // Six clocks after the CPU cycle: at 6 of the 12 possible points, among them 0 to 3, the test ROM sprite_overflow_tests 5 fails.
    if (~loading && loading_r)
        reset_wait <= 1;
    else if (loading && ~loading_r) begin
        reset_nes <= 1;
        reset_wait <= 0;
        reset_count <= 0;
    end else if (reset_wait && reset_count == 6) begin
        reset_nes <= 0;
        reset_wait <= 0;
        reset_count <= 0;
        clkref <= 1;
    end else if (reset_count != 0 || reset_wait && nes_cpu_ce)
        reset_count <= reset_count + 1'd1;
    if (~sys_resetn)
        reset_nes <= 1;
end

///////////////////////////
// Peripherals
///////////////////////////


// For physical board, there's HDMI, iosys, joypads, and USB
wire overlay;                   // iosys controls overlay
wire [7:0] overlay_x;
wire [7:0]  overlay_y;
wire [14:0] overlay_color;      // BGR5
wire overlay_clear;             // the menu is see-through here

// HDMI output
nes2hdmi u_hdmi (     // purple: RGB=440064 (010001000_00000000_01100100), BGR5=01100_00000_01000
    .clk(clk), .resetn(sys_resetn),
    .color(color), .cycle(cycle), 
    .scanline(scanline | {9{scan_en}}), .sample(sample_held >> 1),     // no pixels are written from line 240
    .frozen(scan_en), .raddr(rv_addr[17:2]), .rdata(picture_dout), .pic_we(picture_we), .pic_wdata(rv_wdata[5:0]),
    .overlay(overlay), .overlay_x(overlay_x), .overlay_y(overlay_y),
    .overlay_color(overlay_color), .overlay_clear(overlay_clear),
    .hold(hdmi_hold),
    .clk_pixel(hclk), .clk_5x_pixel(hclk5),
    .tmds_clk_n(tmds_clk_n), .tmds_clk_p(tmds_clk_p),
    .tmds_d_n(tmds_d_n), .tmds_d_p(tmds_d_p)
);


// IO system: selected by which iosys_*.v file is in the project. iosys_picorv32.v defines 
// MCU_PICORV32, iosys_bl616.v defines MCU_BL616. It must be read before this file.
`ifdef MCU_PICORV32

// PicoRV32 softcore
// IOSys for menu, rom loading...
localparam RV_IDLE_REQ0 = 3'd0;
localparam RV_WAIT0_REQ1 = 3'd1;
localparam RV_DATA0 = 3'd2;
localparam RV_WAIT1 = 3'd3;
localparam RV_DATA1 = 3'd4;
localparam RV_SAVE = 3'd5;           // cartridge RAM instead of SDRAM
reg [2:0]   rvst;

always @(posedge clk) begin            // RV
    if (~sys_resetn) begin
        rvst <= RV_IDLE_REQ0;
        rv_ready <= 0;
        save_we_rv <= 0;
    end else begin
        reg write, rv_new_req_t;
        write = rv_wstrb != 0;
        rv_new_req_t = rv_valid & ~rv_valid_r;
        if (rv_new_req_t) rv_new_req <= 1;

        rv_ready <= 0;
        save_we_rv <= 0;
        rv_valid_r <= rv_valid;

        case (rvst)
        RV_IDLE_REQ0: if (rv_new_req || rv_new_req_t) begin
            rv_new_req <= 0;
            if (save_sel_rv && state_busy)
                rv_new_req <= 1;            // wait until the scan chain has stopped
            else if (save_sel_rv) begin
                save_we_rv <= 1;            // rv_wstrb is 0 for reads
                rvst <= RV_SAVE;
            end else begin
            rv_req <= ~rv_req;
            if (write && rv_wstrb[1:0] == 2'b0) begin
                // shortcut for only writing the upper word
                rv_word <= 1;
                rv_ds <= rv_wstrb[3:2];
                rvst <= RV_WAIT1;
            end else begin
                rv_word <= 0;
                if (write)
                    rv_ds <= rv_wstrb[1:0];
                else
                    rv_ds <= 2'b11;
                rvst <= RV_WAIT0_REQ1;
            end
            end
        end

        RV_SAVE: begin
            rv_ready <= 1;
            rvst <= RV_IDLE_REQ0;
        end

        RV_WAIT0_REQ1: begin
            if (rv_req == rv_req_ack) begin
                rv_req <= ~rv_req;      // request 1
                rv_word <= 1;
                if (write) begin
                    rvst <= RV_WAIT1;
                    if (rv_wstrb[3:2] == 2'b0) begin
                        // shortcut for only writing the lower word
                        rv_req <= rv_req;
                        rv_ready <= 1;
                        rvst <= RV_IDLE_REQ0;
                    end
                    rv_ds <= rv_wstrb[3:2];
                end else begin
                    rv_ds <= 2'b11;
                    rvst <= RV_DATA0;
                end
            end
        end

        RV_DATA0: begin
            rv_dout0 <= rv_dout;
            rvst <= RV_WAIT1;
        end
            
        RV_WAIT1: 
            if (rv_req == rv_req_ack) begin
                if (write)  begin
                    rv_ready <= 1;
                    rvst <= RV_IDLE_REQ0;
                end else
                    rvst <= RV_DATA1;
            end

        RV_DATA1: begin
            rv_ready <= 1;
            rvst <= RV_IDLE_REQ0;
        end

        default:;
        endcase
    end
end

iosys_picorv32 #(.COLOR_LOGO(15'b01100_00000_01000), .CORE_ID(1) )     // purple nestang logo
    iosys (
    .clk(clk), .hclk(hclk), .resetn(sys_resetn), .sys_reset(fw_reset),

    .overlay(overlay), .overlay_x(overlay_x), .overlay_y(overlay_y),
    .overlay_color(overlay_color), .overlay_clear(overlay_clear),
    .joy1(joy1_btns | joy_usb1), .joy2(joy2_btns | joy_usb2),

    .rom_loading(loading), .rom_do(loader_do), .rom_do_valid(loader_do_valid), 
    .ram_busy(sdram_busy),

    .rv_valid(rv_valid), .rv_ready(rv_ready), .rv_addr(rv_addr),
    .rv_wdata(rv_wdata), .rv_wstrb(rv_wstrb), .rv_rdata(rv_rdata),

    .flash_spi_cs_n(flash_spi_cs_n), .flash_spi_miso(flash_spi_miso),
    .flash_spi_mosi(flash_spi_mosi), .flash_spi_clk(flash_spi_clk),
    .flash_spi_wp_n(flash_spi_wp_n), .flash_spi_hold_n(flash_spi_hold_n),

    .uart_tx(UART_TXD), .uart_rx(UART_RXD),

    .sd_clk(sd_clk), .sd_cmd(sd_cmd), .sd_dat0(sd_dat0), .sd_dat1(sd_dat1),
    .sd_dat2(sd_dat2), .sd_dat3(sd_dat3)
);

assign hid1 = 12'b0;            // HID input only comes from BL616
assign hid2 = 12'b0;

`else

assign overlay_clear = 0;

// Connect to BL616 companion MCU for sys module for menu, rom loading...
iosys_bl616 #(.COLOR_LOGO(15'b01100_00000_01000), .FREQ(21_492_000), .CORE_ID(1) )     // purple nestang logo
    sys_inst (
    .clk(clk), .hclk(hclk), .resetn(sys_resetn),

    .overlay(overlay), .overlay_x(overlay_x), .overlay_y(overlay_y), .overlay_color(overlay_color),
    .joy1(joy1_btns | joy_usb1), .joy2(joy2_btns | joy_usb2),
    .hid1(hid1), .hid2(hid2),
    .uart_tx(UART_TXD), .uart_rx(UART_RXD),

    .rom_loading(loading), .rom_do(loader_do), .rom_do_valid(loader_do_valid)
);

`endif  // MCU_PICORV32

// Controller input
`ifdef CONTROLLER_SNES
controller_snes joy1_snes (
    .clk(clk), .resetn(sys_resetn), .buttons(joy1_btns),
    .joy_strb(joy1_strb), .joy_clk(joy1_clk), .joy_data(joy1_data)
);
controller_snes joy2_snes (
    .clk(clk), .resetn(sys_resetn), .buttons(joy2_btns),
    .joy_strb(joy2_strb), .joy_clk(joy2_clk), .joy_data(joy2_data)
);
`else
assign joy1_btns = 12'b0;
assign joy2_btns = 12'b0;
`endif

`ifdef USB1
wire clk12;
wire pll_lock_12;
wire usb_conerr;
wire [1:0] usb_type;
pll_12 pll12(.clkin(sys_clk), .clkout0(clk12), .lock(pll_lock_12));
usb_hid_host usb_hid_host (
    .usbclk(clk12), .usbrst_n(pll_lock_12),
    .usb_dm(usb1_dn), .usb_dp(usb1_dp),
    .game_snes(joy_usb1), .typ(usb_type), .conerr(usb_conerr)
);
`else
assign joy_usb1 = 12'b0;
`endif

`ifdef USB2
wire usb_conerr2;
wire [1:0] usb_type2;
usb_hid_host usb_hid_host2 (
    .usbclk(clk12), .usbrst_n(pll_lock_12),
    .usb_dm(usb2_dn), .usb_dp(usb2_dp),
    .game_snes(joy_usb2), .typ(usb_type2), .conerr(usb_conerr2)
);
assign led = ~{joy_usb2[1:0], usb_type2, usb_conerr2, usb_type, usb_conerr};
`else
assign joy_usb2 = 12'b0;
`endif

// Autofire for NES A (right) and B (left) buttons
Autofire af_a (.clk(clk), .resetn(sys_resetn), .btn(joy1[8]), .out(auto_a));
Autofire af_b (.clk(clk), .resetn(sys_resetn), .btn(joy1[9]), .out(auto_b));
Autofire af_a2 (.clk(clk), .resetn(sys_resetn), .btn(joy2[8]), .out(auto_a2));
Autofire af_b2 (.clk(clk), .resetn(sys_resetn), .btn(joy2[9]), .out(auto_b2));

// Joypad handling
always @(posedge clk) if (scan_en) begin
    // start of the scan chain
    if (scan_shift) {joypad_bits, joypad_bits2, last_joypad_clock} <= {scan_in, joypad_bits, joypad_bits2, last_joypad_clock} >> 1;
end else begin
    if (joypad_strobe) begin
        joypad_bits <= {joy1[7:2], joy1[1] | auto_b, joy1[0] | auto_a};;
        joypad_bits2 <= {joy2[7:2], joy2[1] | auto_b2, joy2[0] | auto_a2};
    end
    if (!joypad_clock[0] && last_joypad_clock[0])
        joypad_bits <= {1'b1, joypad_bits[7:1]};
    if (!joypad_clock[1] && last_joypad_clock[1])
        joypad_bits2 <= {1'b1, joypad_bits2[7:1]};
    last_joypad_clock <= joypad_clock;
end
assign joypad1_data[0] = joypad_bits[0];
assign joypad2_data[0] = joypad_bits2[0];


//assign led = ~{~UART_RXD, loader_done};
//assign led = ~{~UART_RXD, usb_conerr, loader_done};

reg [23:0] led_cnt;
always @(posedge clk) led_cnt <= led_cnt + 1;
//assign led = {led_cnt[23], led_cnt[22]};

endmodule