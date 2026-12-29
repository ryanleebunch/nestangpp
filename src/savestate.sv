// Freezes the NES and shifts its registers in and out through a scan chain, for save states.
//
// With scan_en=1, the registers in the chain stop working normally. They hold their value, or shift by one bit when
// scan_shift=1. clk keeps running, because the RISC-V, SDRAM and HDMI need it.
//
// The NES stops right after a cpu_ce in vertical blank, and only there. No memory access is in progress, the clock
// dividers have known values, and the sprite and background shifters are not in use.
//
// The NES also stops for a moment in line 242 while |hold| is 1, to stay in step with the HDMI picture. The same happens
// before it runs again. This is not visible in CTRL, and the NES does not notice it.
//
// Registers for the RISC-V:
//   0 CTRL   write: [0] 1 = freeze in vertical blank, 0 = resume.  read: [0] freeze requested, [1] frozen
//   1 DATA   write: shift COUNT bits, bit 0 first.  read: the bits that came out, the last one in bit 31
//   2 MODE   [5:0] COUNT (1-32), [8] 1 = feed the output back to the input. A full turn leaves the state unchanged
//   3 LENGTH read: number of bits in the chain. 0 if the mapper of this game is not in the chain
//   4 RUN    write: run until line 240 has started this many times, then freeze after the first cycle of an instruction.
//            The FCEUX emulator saves its states there too.  read: how many are left
//   5 JOY    [11:0], [27:16] buttons for controllers 1 and 2, together with the real ones. [31] 1 = without the real ones
//   6 ID     read: 0x4e54 and the FPGA build number. Older builds return less than 0x200
module savestate #(parameter [15:0] BUILD = 0) (
    input [10:0] length,
    input clk,
    input resetn,

    input we,                   // do not write while busy
    input [2:0] addr,
    input [31:0] wdata,
    output reg [31:0] rdata,    // one clk after addr
    output busy,

    input cpu_ce,
    input cpu_sync,             // the 6502 reads the first byte of an instruction
    input [8:0] scanline,
    input clkref,               // SDRAM slots repeat every 2 clk
    input hold,                 // wait for HDMI

    output reg scan_en,
    output reg scan_shift,
    output scan_in,
    input scan_out,

    output reg [11:0] joy1, joy2,
    output reg joy_only
);

reg freeze_req;
reg clkref_frozen;
reg [15:0] run_left;
reg run_stop;               // freeze at the next instruction
reg line_240;
reg feedback;
reg [5:0] count, left;
reg [31:0] data;

assign scan_in = feedback ? scan_out : data[0];
assign busy = scan_shift;

always @(posedge clk) begin
    case (addr)
    3'd0: rdata <= {30'b0, scan_en & freeze_req, freeze_req};
    3'd1: rdata <= data;
    3'd2: rdata <= {23'b0, feedback, 2'b0, count};
    3'd3: rdata <= {21'b0, length};
    3'd4: rdata <= {15'b0, run_stop, run_left};
    3'd5: rdata <= {joy_only, 3'b0, joy2, 4'b0, joy1};
    default: rdata <= {16'h4e54, BUILD};
    endcase

    line_240 <= scanline == 9'd240;
    if (~scan_en) begin
        if (run_left != 0 && scanline == 9'd240 && ~line_240) begin
            run_left <= run_left - 16'd1;
            run_stop <= run_left == 16'd1;
        end
        // well inside vertical blank, so that the line counter is stable
        if (cpu_ce && (freeze_req && scanline >= 9'd242 && scanline <= 9'd259 ||
                       run_stop && cpu_sync && scanline >= 9'd240 && scanline <= 9'd259)) begin
            scan_en <= 1;
            freeze_req <= 1;
            run_stop <= 0;
            clkref_frozen <= clkref;
        end else if (cpu_ce && hold && scanline == 9'd242) begin
            scan_en <= 1;
            clkref_frozen <= clkref;
        end
    end else if (~freeze_req && ~scan_shift && ~hold && clkref == clkref_frozen)
        scan_en <= 0;           // after an even number of clks, to stay in step with the SDRAM

    if (scan_shift) begin
        data <= {scan_out, data[31:1]};
        left <= left - 6'd1;
        if (left == 6'd1)
            scan_shift <= 0;
    end

    if (we)
        case (addr)
        3'd0: begin
            freeze_req <= wdata[0];
            run_left <= 0;
            run_stop <= 0;
        end
        3'd1: if (scan_en) begin
            data <= wdata;
            left <= count;
            scan_shift <= count != 0;
        end
        3'd2: {feedback, count} <= {wdata[8], wdata[5:0]};
        3'd4: begin
            freeze_req <= 0;
            run_left <= wdata[15:0];
            run_stop <= 0;
        end
        3'd5: {joy_only, joy2, joy1} <= {wdata[31], wdata[27:16], wdata[11:0]};
        default: ;
        endcase

    if (~resetn) begin
        freeze_req <= 0;
        run_left <= 0;
        run_stop <= 0;
        scan_en <= 0;
        scan_shift <= 0;
        {joy_only, joy2, joy1} <= 0;
    end
end

endmodule
