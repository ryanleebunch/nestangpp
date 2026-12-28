// Simulation models of the Gowin PLLs and primitives used by nestang_top on Tang Nano 20K.
//
// The PLL modules replace src/pllr/*.v. Their outputs are plain registers that sim_main.cpp
// toggles at the right frequencies, which is much faster than modelling PLLs with delays.

/* verilator lint_off DECLFILENAME */
/* verilator lint_off UNUSEDSIGNAL */
/* verilator lint_off UNDRIVEN */
/* verilator lint_off MULTITOP */

// 123.75Mhz -> 64.35Mhz fclk, 21.45Mhz clk
module gowin_pll_nes (output clkout, output clkoutp, output clkoutd3, input clkin, input reset);
reg fclk /*verilator public_flat_rw*/ = 0;
reg clk  /*verilator public_flat_rw*/ = 0;
assign clkout   = fclk;
assign clkoutd3 = clk;
assign clkoutp  = ~fclk;        // SDRAM clock. Real phase is 225 degrees.
endmodule

// 27Mhz -> 371.25Mhz hclk5. TMDS serialization is not simulated, so this already runs at
// the pixel clock (74.25Mhz) and CLKDIV below passes it through.
module gowin_pll_hdmi (output clkout, output clkoutd3, output lock, input clkin);
reg hclk /*verilator public_flat_rw*/ = 0;
assign clkout = hclk;
assign lock = 1'b1;
assign clkoutd3 = 1'b0;
endmodule

module CLKDIV #(parameter DIV_MODE = "2", parameter GSREN = "false")
    (output CLKOUT, input HCLKIN, input RESETN, input CALIB);
assign CLKOUT = HCLKIN & RESETN;
endmodule

module OSER10 (output Q, input D0, D1, D2, D3, D4, D5, D6, D7, D8, D9, PCLK, FCLK, RESET);
assign Q = 1'b0;                // sim_main.cpp grabs RGB before TMDS encoding
endmodule

module ELVDS_OBUF (input I, output O, output OB);
assign O = I;
assign OB = ~I;
endmodule

// Dual-port 16Kbit block RAM. Only what gowin_dpb_menu.v uses: 2K x 8, bypass read mode,
// normal write mode.
module DPB #(
    parameter READ_MODE0 = 1'b0, parameter READ_MODE1 = 1'b0,
    parameter WRITE_MODE0 = 2'b00, parameter WRITE_MODE1 = 2'b00,
    parameter BIT_WIDTH_0 = 8, parameter BIT_WIDTH_1 = 8,
    parameter BLK_SEL_0 = 3'b000, parameter BLK_SEL_1 = 3'b000,
    parameter RESET_MODE = "SYNC",
    parameter [255:0] INIT_RAM_00 = 256'h0,
    parameter [255:0] INIT_RAM_01 = 256'h0,
    parameter [255:0] INIT_RAM_02 = 256'h0,
    parameter [255:0] INIT_RAM_03 = 256'h0,
    parameter [255:0] INIT_RAM_04 = 256'h0,
    parameter [255:0] INIT_RAM_05 = 256'h0,
    parameter [255:0] INIT_RAM_06 = 256'h0,
    parameter [255:0] INIT_RAM_07 = 256'h0,
    parameter [255:0] INIT_RAM_08 = 256'h0,
    parameter [255:0] INIT_RAM_09 = 256'h0,
    parameter [255:0] INIT_RAM_0A = 256'h0,
    parameter [255:0] INIT_RAM_0B = 256'h0,
    parameter [255:0] INIT_RAM_0C = 256'h0,
    parameter [255:0] INIT_RAM_0D = 256'h0,
    parameter [255:0] INIT_RAM_0E = 256'h0,
    parameter [255:0] INIT_RAM_0F = 256'h0,
    parameter [255:0] INIT_RAM_10 = 256'h0,
    parameter [255:0] INIT_RAM_11 = 256'h0,
    parameter [255:0] INIT_RAM_12 = 256'h0,
    parameter [255:0] INIT_RAM_13 = 256'h0,
    parameter [255:0] INIT_RAM_14 = 256'h0,
    parameter [255:0] INIT_RAM_15 = 256'h0,
    parameter [255:0] INIT_RAM_16 = 256'h0,
    parameter [255:0] INIT_RAM_17 = 256'h0,
    parameter [255:0] INIT_RAM_18 = 256'h0,
    parameter [255:0] INIT_RAM_19 = 256'h0,
    parameter [255:0] INIT_RAM_1A = 256'h0,
    parameter [255:0] INIT_RAM_1B = 256'h0,
    parameter [255:0] INIT_RAM_1C = 256'h0,
    parameter [255:0] INIT_RAM_1D = 256'h0,
    parameter [255:0] INIT_RAM_1E = 256'h0,
    parameter [255:0] INIT_RAM_1F = 256'h0,
    parameter [255:0] INIT_RAM_20 = 256'h0,
    parameter [255:0] INIT_RAM_21 = 256'h0,
    parameter [255:0] INIT_RAM_22 = 256'h0,
    parameter [255:0] INIT_RAM_23 = 256'h0,
    parameter [255:0] INIT_RAM_24 = 256'h0,
    parameter [255:0] INIT_RAM_25 = 256'h0,
    parameter [255:0] INIT_RAM_26 = 256'h0,
    parameter [255:0] INIT_RAM_27 = 256'h0,
    parameter [255:0] INIT_RAM_28 = 256'h0,
    parameter [255:0] INIT_RAM_29 = 256'h0,
    parameter [255:0] INIT_RAM_2A = 256'h0,
    parameter [255:0] INIT_RAM_2B = 256'h0,
    parameter [255:0] INIT_RAM_2C = 256'h0,
    parameter [255:0] INIT_RAM_2D = 256'h0,
    parameter [255:0] INIT_RAM_2E = 256'h0,
    parameter [255:0] INIT_RAM_2F = 256'h0,
    parameter [255:0] INIT_RAM_30 = 256'h0,
    parameter [255:0] INIT_RAM_31 = 256'h0,
    parameter [255:0] INIT_RAM_32 = 256'h0,
    parameter [255:0] INIT_RAM_33 = 256'h0,
    parameter [255:0] INIT_RAM_34 = 256'h0,
    parameter [255:0] INIT_RAM_35 = 256'h0,
    parameter [255:0] INIT_RAM_36 = 256'h0,
    parameter [255:0] INIT_RAM_37 = 256'h0,
    parameter [255:0] INIT_RAM_38 = 256'h0,
    parameter [255:0] INIT_RAM_39 = 256'h0,
    parameter [255:0] INIT_RAM_3A = 256'h0,
    parameter [255:0] INIT_RAM_3B = 256'h0,
    parameter [255:0] INIT_RAM_3C = 256'h0,
    parameter [255:0] INIT_RAM_3D = 256'h0,
    parameter [255:0] INIT_RAM_3E = 256'h0,
    parameter [255:0] INIT_RAM_3F = 256'h0
) (
    output [15:0] DOA, output [15:0] DOB,
    input CLKA, OCEA, CEA, RESETA, WREA,
    input CLKB, OCEB, CEB, RESETB, WREB,
    input [2:0] BLKSELA, BLKSELB,
    input [13:0] ADA, ADB,
    input [15:0] DIA, DIB
);
localparam [16383:0] INIT = {
    INIT_RAM_3F, INIT_RAM_3E, INIT_RAM_3D, INIT_RAM_3C, INIT_RAM_3B, INIT_RAM_3A, INIT_RAM_39, INIT_RAM_38,
    INIT_RAM_37, INIT_RAM_36, INIT_RAM_35, INIT_RAM_34, INIT_RAM_33, INIT_RAM_32, INIT_RAM_31, INIT_RAM_30,
    INIT_RAM_2F, INIT_RAM_2E, INIT_RAM_2D, INIT_RAM_2C, INIT_RAM_2B, INIT_RAM_2A, INIT_RAM_29, INIT_RAM_28,
    INIT_RAM_27, INIT_RAM_26, INIT_RAM_25, INIT_RAM_24, INIT_RAM_23, INIT_RAM_22, INIT_RAM_21, INIT_RAM_20,
    INIT_RAM_1F, INIT_RAM_1E, INIT_RAM_1D, INIT_RAM_1C, INIT_RAM_1B, INIT_RAM_1A, INIT_RAM_19, INIT_RAM_18,
    INIT_RAM_17, INIT_RAM_16, INIT_RAM_15, INIT_RAM_14, INIT_RAM_13, INIT_RAM_12, INIT_RAM_11, INIT_RAM_10,
    INIT_RAM_0F, INIT_RAM_0E, INIT_RAM_0D, INIT_RAM_0C, INIT_RAM_0B, INIT_RAM_0A, INIT_RAM_09, INIT_RAM_08,
    INIT_RAM_07, INIT_RAM_06, INIT_RAM_05, INIT_RAM_04, INIT_RAM_03, INIT_RAM_02, INIT_RAM_01, INIT_RAM_00
};
reg [7:0] mem [0:2047];
initial begin
    for (int i = 0; i < 2048; i++) mem[i] = INIT[i*8 +: 8];
    if (BIT_WIDTH_0 != 8 || BIT_WIDTH_1 != 8 || READ_MODE0 != 0 || READ_MODE1 != 0)
        $fatal(1, "DPB model: unsupported configuration");
end
reg [7:0] qa, qb;
assign DOA = {8'b0, qa};
assign DOB = {8'b0, qb};
always @(posedge CLKA) if (CEA) begin
    if (WREA) mem[ADA[13:3]] <= DIA[7:0];
    if (RESETA) qa <= 0;
    else if (!WREA) qa <= mem[ADA[13:3]];
end
always @(posedge CLKB) if (CEB) begin
    if (RESETB) qb <= 0;
    else qb <= mem[ADB[13:3]];
end
endmodule


// Replaces src/hdmi2/audio_clock_regeneration_packet.sv, whose constant expressions Verilator
// cannot evaluate. Only affects TMDS data, which is not simulated.
module audio_clock_regeneration_packet #(parameter real VIDEO_RATE = 0, parameter int AUDIO_RATE = 0) (
    input logic clk_pixel, input logic clk_audio, output logic clk_audio_counter_wrap,
    output logic [23:0] header, output logic [55:0] sub [3:0]
);
assign clk_audio_counter_wrap = 0;
assign header = 24'd1;
assign sub = '{default: 56'd0};
endmodule
