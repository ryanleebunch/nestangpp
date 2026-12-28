// Fast test bench: only the NES core and a simple memory
module top(input clk, input reset, input reset_nes, input [63:0] flags, input [7:0] joy1, input [7:0] joy2,
  output [5:0] color, output [8:0] cycle, output [8:0] scanline, output ce,
  output reg [21:0] dummy);
reg [7:0] mem[0:4194303] /* verilator public_flat_rw */;
wire [21:0] ca, pa; wire cr, cw, pr, pw; wire [7:0] cdo, pdo; reg [7:0] cdi, pdi;
always @(posedge clk) begin
  if (cr) cdi <= mem[ca];
  if (cw) mem[ca] <= cdo;
  if (pr) pdi <= mem[pa];
  if (pw) mem[pa] <= pdo;
end
wire [2:0] jo; wire [1:0] jc; reg [7:0] b1, b2; reg [1:0] lc;
always @(posedge clk) begin
  if (jo[0]) begin b1 <= joy1; b2 <= joy2; end
  if (!jc[0] && lc[0]) b1 <= {1'b1, b1[7:1]};
  if (!jc[1] && lc[1]) b2 <= {1'b1, b2[7:1]};
  lc <= jc;
end
NES nes(.scan_en(1'b0), .scan_shift(1'b0), .scan_in(1'b0), .state_we_oam(1'b0), .state_we_pal(1'b0), .state_we_map(1'b0),
  .clk(clk), .reset_nes(reset_nes), .cold_reset(1'b0), .sys_type(2'b0), .mapper_flags(flags), .color(color),
  .joypad_out(jo), .joypad_clock(jc), .joypad1_data({4'b0, b1[0]}), .joypad2_data({4'b0, b2[0]}),
  .audio_channels(5'b11111),
  .cpumem_addr(ca), .cpumem_read(cr), .cpumem_din(cdi), .cpumem_write(cw), .cpumem_dout(cdo),
  .ppumem_addr(pa), .ppumem_read(pr), .ppumem_write(pw), .ppumem_din(pdi), .ppumem_dout(pdo),
  .bram_din(8'h0), .cycle(cycle), .scanline(scanline), .int_audio(1'b1), .ext_audio(1'b0), .apu_ce(ce));
// Writes of the game to its save memory ($6000-$7FFF), and those that the mapper does not allow
wire save_write /* verilator public_flat_rd */ = nes.prg_write && nes.prg_addr[15:13] == 3'b011;
wire save_allow /* verilator public_flat_rd */ = nes.prg_allow;
wire [15:0] save_addr /* verilator public_flat_rd */ = nes.prg_addr;
wire [7:0] save_data /* verilator public_flat_rd */ = nes.prg_din;
endmodule
