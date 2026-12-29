// Verilator simulation of nestang_top (Tang Nano 20K) with the PicoRV32 IO system.
// See README.md.
#include <SDL.h>
#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <string>
#include <vector>

#include "Vnestang_top.h"
#include "Vnestang_top___024root.h"
#include "Vnestang_top_nestang_top.h"
#include "Vnestang_top_NES.h"
#include "verilated.h"
#if VM_TRACE
#include "verilated_fst_c.h"
#endif
#include "models.h"

using std::string;
using std::vector;

// Hierarchical signals. Clocks are in gowin_sim.sv, the rest is made public in public.vlt.
#define FCLK      nes_top->pll_nes__DOT__fclk
#define CLK       nes_top->pll_nes__DOT__clk
#define HCLK      nes_top->pll_hdmi__DOT__hclk
#define HDMI(x)   nes_top->u_hdmi__DOT__##x
#define TOP(x)    nes_top->x

// Clock periods in units of 1/7722Mhz, where all half periods are integers
constexpr uint64_t UNITS_PER_MS = 7722000;
constexpr int FCLK_HALF = 60;       // 64.35Mhz. clk is fclk/3 = 21.45Mhz
constexpr int HCLK_HALF = 52;       // 74.25Mhz
constexpr int SYSCLK_HALF = 143;    // 27Mhz

constexpr int W = 1280, H = 720;
constexpr uint32_t FIRMWARE_ADDR = 0x500000, FIRMWARE_SIZE = 256 * 1024;    // see iosys_picorv32.v

static const char *BUTTONS[12] = {"b", "y", "select", "start", "up", "down", "left", "right", "a", "x", "l", "r"};
static const char *NES_BUTTONS[8] = {"a", "b", "select", "start", "up", "down", "left", "right"};
static const SDL_Keycode KEYS[12] = {SDLK_z, SDLK_a, SDLK_RSHIFT, SDLK_RETURN, SDLK_UP, SDLK_DOWN,
    SDLK_LEFT, SDLK_RIGHT, SDLK_x, SDLK_s, SDLK_q, SDLK_w};

#include "state_test.h"

struct Press { double start, end; string names; uint16_t buttons; };
struct Shot { double ms; string file; };

static volatile bool quit = false;

static void usage() {
    printf(
        "Usage: Vnestang_top [options]      (times are in simulated milliseconds)\n"
        "  --firmware FILE     PicoRV32 firmware, placed at 0x500000 in SPI flash (firmware.bin)\n"
        "  --sd FILE           SD card image (sd.img)\n"
        "  --flash-save FILE   write the flash to FILE at the end (8 MB, firmware at 0x500000)\n"
        "  --flash-fault ADDR  the first write to this flash address fails\n"
        "  --sd-rw             save SD card writes to the image\n"
        "  --sd-busy N         stay busy for N SPI bytes after writing a sector (default 1), like a slow card\n"
        "  --sd-log            print SD card commands\n"
        "  --fast-boot         skip most of the 425 ms firmware copy from flash to SDRAM\n"
        "  --ram-fill SEED     random contents in the NES work RAM when a game is loaded, like the board. Default: zeros\n"
        "  --serial NAME       connect the serial port to a pseudo terminal, for tools/nestang.py --port NAME --port-shared --slow 100\n"
        "  --serial-noise N    damage 1 of N bytes on the serial port, in both directions\n"
        "  --ms T              stop after T ms\n"
        "  --headless          no window\n"
        "  --skip N            simulate the HDMI output for 1 of every N+1 frames (default 3)\n"
        "  --press T:BTNS[:D]  hold buttons, e.g. down or select+right, at T for D ms (default 100)\n"
        "  --pad nes           NES controllers instead of SNES ones. --press then has the NES names: b is B, and there is no x, y, l, r\n"
        "  --shot T:FILE       save the first complete frame after T as a .bmp\n"
        "  --nes-log FILE      write a checksum of everything the NES does, one line per frame\n"
        "  --freeze-test T:N   from T, freeze the NES for N or more clks from time to time\n"
        "  --state-test T:N    save the NES at T, run N frames, restore it, and check that it does the same again\n"
        "  --load-state T:FILE load a save state file (.ss1) of a mapper 0 game at T, without the menu\n"
        "  --save-state N:FILE save one N frames later at the start of vertical blank, for tools/fcs.py. Stops then without --ram-log\n"
        "  --ram-log FILE      write the NES work RAM once per frame, from the start or after --load-state\n"
        "  --trace FILE        write an .fst waveform (needs a TRACE=1 build)\n"
        "  --trace-from T, --trace-to T    limit the waveform to a time window\n");
}

static uint16_t parse_buttons(const string &s, bool nes) {
    const char **names = nes ? NES_BUTTONS : BUTTONS, **end = names + (nes ? 8 : 12);
    uint16_t r = 0;
    for (size_t p = 0; p <= s.size();) {
        size_t e = std::min(s.find('+', p), s.size());
        auto it = std::find(names, end, s.substr(p, e - p));
        if (it == end) { fprintf(stderr, "Unknown button in '%s'\n", s.c_str()); exit(1); }
        r |= 1 << (it - names);
        p = e + 1;
    }
    return r;
}

static void save_bmp(const string &file, vector<uint32_t> &fb) {
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormatFrom(fb.data(), W, H, 32, W * 4, SDL_PIXELFORMAT_ARGB8888);
    if (!s || SDL_SaveBMP(s, file.c_str())) printf("Cannot write %s: %s\n", file.c_str(), SDL_GetError());
    else printf("[sim] Saved %s\n", file.c_str());
    SDL_FreeSurface(s);
}

int main(int argc, char **argv) {
    string firmware = "firmware.bin", sd_file = "sd.img", trace_file;
    bool sd_rw = false, headless = false, fast_boot = false, nes_pad = false;
    double max_ms = 0, trace_from = 0, trace_to = 1e18;
    int skip = 3;
    uint32_t ram_fill = 0;
    string serial_name;
    int serial_noise = 0;
    vector<Press> presses;
    vector<Shot> shots;
    SpiFlash flash;
    string flash_save;
    SdCard sd;
    StateTest state;

    setvbuf(stdout, nullptr, _IOLBF, 0);
    Verilated::commandArgs(argc, argv);
    for (int i = 1; i < argc; i++) {
        string a = argv[i];
        if (a[0] == '+') continue;                      // verilator runtime options
        auto arg = [&]() -> string {
            if (i + 1 >= argc) { usage(); exit(1); }
            return argv[++i];
        };
        if (a == "--firmware") firmware = arg();
        else if (a == "--flash-save") flash_save = arg();
        else if (a == "--flash-fault") flash.fault = strtol(arg().c_str(), nullptr, 0);
        else if (a == "--sd") sd_file = arg();
        else if (a == "--sd-rw") sd_rw = true;
        else if (a == "--sd-busy") sd.busy_bytes = std::max(0, atoi(arg().c_str()));
        else if (a == "--sd-log") sd.verbose = true;
        else if (a == "--fast-boot") fast_boot = true;
        else if (a == "--ram-fill") ram_fill = strtoul(arg().c_str(), nullptr, 0);
        else if (a == "--serial") serial_name = arg();
        else if (a == "--serial-noise") serial_noise = atoi(arg().c_str());
        else if (a == "--ms") max_ms = atof(arg().c_str());
        else if (a == "--headless") headless = true;
        else if (a == "--skip") skip = std::max(0, atoi(arg().c_str()));
        else if (a == "--nes-log") { if (!(state.log = fopen(arg().c_str(), "w"))) { perror("--nes-log"); return 1; } }
        else if (a == "--freeze-test" || a == "--state-test") {
            double t; int n;
            if (sscanf(arg().c_str(), "%lf:%d", &t, &n) != 2) { usage(); return 1; }
            if (a == "--freeze-test") { state.freeze_at = t; state.hold = n; }
            else { state.state_at = t; state.run_frames = n; }
        }
        else if (a == "--load-state" || a == "--save-state") {
            string s = arg(); size_t c = s.find(':');
            if (c == string::npos) { usage(); return 1; }
            if (a == "--load-state") { state.load_at = atof(s.c_str()); state.load_file = s.substr(c + 1); }
            else { state.save_frame = atoi(s.c_str()); state.save_file = s.substr(c + 1); }
        }
        else if (a == "--ram-log") { if (!(state.ram_log = fopen(arg().c_str(), "wb"))) { perror("--ram-log"); return 1; } }
        else if (a == "--pad") {
            string s = arg();
            if (s != "nes" && s != "snes") { usage(); return 1; }
            nes_pad = s == "nes";
        }
        else if (a == "--trace") trace_file = arg();
        else if (a == "--trace-from") trace_from = atof(arg().c_str());
        else if (a == "--trace-to") trace_to = atof(arg().c_str());
        else if (a == "--press" || a == "--shot") {
            string s = arg();
            size_t c = s.find(':');
            if (c == string::npos) { usage(); return 1; }
            double t = atof(s.c_str());
            s = s.substr(c + 1);
            if (a == "--shot") shots.push_back({t, s});
            else {
                double d = 100;
                if ((c = s.find(':')) != string::npos) { d = atof(s.c_str() + c + 1); s = s.substr(0, c); }
                presses.push_back({t, t + d, s, 0});
            }
        } else { usage(); return a == "--help" || a == "-h" ? 0 : 1; }
    }
    for (auto &p : presses) p.buttons = parse_buttons(p.names, nes_pad);        // --pad can come after --press
    std::sort(shots.begin(), shots.end(), [](const Shot &a, const Shot &b) { return a.ms < b.ms; });

    if (!flash.load(firmware, FIRMWARE_ADDR)) { fprintf(stderr, "Cannot read firmware %s\n", firmware.c_str()); return 1; }
    if (!sd.open(sd_file, sd_rw)) { fprintf(stderr, "Cannot open SD card image %s\n", sd_file.c_str()); return 1; }

    SDL_Window *window = nullptr;
    SDL_Renderer *renderer = nullptr;
    SDL_Texture *texture = nullptr;
    if (!headless) {
        if (SDL_Init(SDL_INIT_VIDEO) < 0 ||
            !(window = SDL_CreateWindow("NESTang", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, W, H, SDL_WINDOW_RESIZABLE)) ||
            !(renderer = SDL_CreateRenderer(window, -1, 0)) ||
            !(texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, W, H))) {
            fprintf(stderr, "SDL: %s (use --headless to run without a window)\n", SDL_GetError());
            return 1;
        }
        SDL_RenderSetLogicalSize(renderer, W, H);
    }
    signal(SIGINT, [](int) { quit = true; });

    auto *top = new Vnestang_top;
    auto *nes_top = top->rootp->nestang_top;
#if VM_TRACE
    VerilatedFstC *trace = nullptr;
    if (!trace_file.empty()) {
        Verilated::traceEverOn(true);
        trace = new VerilatedFstC;
        trace->set_time_unit("1ps");
        trace->set_time_resolution("1ps");
        top->trace(trace, 99);
        trace->open(trace_file.c_str());
    }
#else
    if (!trace_file.empty()) { fprintf(stderr, "Tracing needs a build with TRACE=1\n"); return 1; }
#endif

    Sdram sdram;
    Pad pad1, pad2;
    pad1.nes = pad2.nes = nes_pad;
    UartRx uart;
    SerialPort serial;
    if (!serial_name.empty() && !serial.open(serial_name, serial_noise)) { perror("--serial"); return 1; }
    vector<uint32_t> fb(W * H);

    top->s1 = 0;
    top->reset2 = 0;
    top->UART_RXD = 1;
    top->joy1_data = top->joy2_data = 1;
    top->sd_dat0 = top->flash_spi_miso = 1;

    uint64_t now = 0, next_fclk = FCLK_HALF, next_hclk = HCLK_HALF, next_sysclk = SYSCLK_HALF, next_poll = 0;
    int clk_phase = 0;                                  // 0-5: fclk edges within a clk cycle
    bool hdmi_on = true, frame_complete = false, nes_frame_r = false;
    int last_cy = -1, frames = 0;
    uint64_t hdmi_resume = 0;
    uint16_t keys = 0;
    bool loading_r = false, flash_loaded_r = false, fast_booted = false;
    size_t next_shot = 0;
    uint64_t nes_frames = 0;
    string line;
    auto t0 = std::chrono::steady_clock::now(), title_t = t0;
    uint64_t title_now = 0;
    auto ms = [&] { return (double)now / UNITS_PER_MS; };

    while (!quit && (max_ms <= 0 || ms() < max_ms)) {
        if (!hdmi_on && now >= hdmi_resume) { hdmi_on = true; next_hclk = now + HCLK_HALF; }
        now = hdmi_on ? std::min(next_fclk, next_hclk) : next_fclk;
        bool fclk_rise = false, clk_rise = false, hclk_rise = false;
        if (now >= next_sysclk) { top->sys_clk ^= 1; next_sysclk += SYSCLK_HALF; }  // PLL input only
        if (now == next_fclk) {
            next_fclk += FCLK_HALF;
            FCLK = !FCLK;
            fclk_rise = FCLK;
            if (clk_phase == 0) { CLK = 1; clk_rise = true; }
            else if (clk_phase == 3) CLK = 0;
            if (++clk_phase == 6) clk_phase = 0;
        }
        if (hdmi_on && now == next_hclk) {
            next_hclk += HCLK_HALF;
            HCLK = !HCLK;
            hclk_rise = HCLK;
        }
        top->eval();
#if VM_TRACE
        if (trace && ms() >= trace_from && ms() <= trace_to)
            trace->dump(now * 1000000 / 7722);
#endif

        if (fclk_rise) {        // O_sdram_clk rises between two fclk edges
            sdram.clock(top->O_sdram_cs_n, top->O_sdram_ras_n, top->O_sdram_cas_n, top->O_sdram_wen_n,
                        top->O_sdram_ba, top->O_sdram_addr, top->O_sdram_dqm, top->IO_sdram_dq__out);
            top->IO_sdram_dq = sdram.dq;
        }

        if (clk_rise) {
            flash.step(top->flash_spi_cs_n, top->flash_spi_clk, top->flash_spi_mosi);
            top->flash_spi_miso = flash.miso;
            sd.step(top->sd_dat3, top->sd_clk, top->sd_cmd__out);
            top->sd_dat0 = sd.miso;
            pad1.step(top->joy1_strb, top->joy1_clk);
            top->joy1_data = pad1.data;
            pad2.step(top->joy2_strb, top->joy2_clk);
            top->joy2_data = pad2.data;

            serial.step();
            top->UART_RXD = serial.rx;
            int c = uart.step(top->UART_TXD, TOP(iosys__DOT__simpleuart__DOT__cfg_divider));
            if (c >= 0) serial.send(c);
            if (serial.active() && c >= 127) c = '.';       // file transfers are not text
            if (c == '\n') { printf("[%8.1f ms] %s\n", ms(), line.c_str()); line.clear(); }
            else if (c >= 0 && c != '\r') line += (char)c;

            // After the first bytes were copied by the hardware, skip the rest: move its
            // counters close to the end, and write all of it when the hardware has finished. The last bytes are copied by hardware again.
            if (fast_boot && TOP(iosys__DOT__flash__DOT__state) == 2 && TOP(iosys__DOT__flash_addr) == 63 &&
                !TOP(iosys__DOT__flash__DOT__dout_strb) && !TOP(iosys__DOT__flash_wr)) {
                fast_boot = false; fast_booted = true;
                constexpr uint32_t n = FIRMWARE_SIZE - 128;
                TOP(iosys__DOT__flash_addr) += n;
                TOP(iosys__DOT__flash__DOT__cnt) += n;
                flash.skip(n);
            }

            if (bool l = TOP(iosys__DOT__flash_loaded); l != flash_loaded_r) {
                flash_loaded_r = l;
                // Not earlier: a byte that the hardware is still writing would go to the new address
                if (l && fast_booted) for (uint32_t i = 0; i < FIRMWARE_SIZE; i++) sdram.write_rv(i, flash.mem[FIRMWARE_ADDR + i]);
                if (l) printf("[sim] %.1f ms: firmware copied to SDRAM, starting PicoRV32\n", ms());
            }
            if (bool l = TOP(loading); l != loading_r) {
                loading_r = l;
                if (l) printf("[sim] %.1f ms: ROM loading started\n", ms());
                else printf("[sim] %.1f ms: ROM loading finished%s, mapper %d\n", ms(),
                            TOP(loader_fail) ? " (FAILED)" : "", (int)(TOP(mapper_flags) & 0xff));
                if (l && ram_fill) {
                    uint32_t x = ram_fill;
                    for (uint32_t i = 0; i < 2048; i++) {
                        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
                        sdram.write_nes(0x380000 + i, x >> 24);
                    }
                }
            }
            bool f = TOP(scanline) == 240;
            if (!nes_top->state_ctl__DOT__scan_en) {    // the line counter is in the scan chain
                if (f && !nes_frame_r) nes_frames++;
                nes_frame_r = f;
            }
            state.step(nes_top, sdram, ms(), (int)nes_frames);
            if (state.done) quit = true;
        }

        if (hclk_rise) {
            int cx = HDMI(cx), cy = HDMI(cy);
            if (cx < W && cy < H) fb[cy * W + cx] = 0xff000000 | HDMI(rgb);
            if (cy != last_cy) {
                if (cy == 0) frame_complete = true;     // started from the top
                last_cy = cy;
                if (cy == H && frame_complete) {
                    frames++;
                    while (next_shot < shots.size() && ms() >= shots[next_shot].ms)
                        save_bmp(shots[next_shot++].file, fb);
                    if (!headless) {
                        SDL_UpdateTexture(texture, nullptr, fb.data(), W * 4);
                        SDL_RenderClear(renderer);
                        SDL_RenderCopy(renderer, texture, nullptr, nullptr);
                        SDL_RenderPresent(renderer);
                    }
                    if (skip) {                         // stop hclk for whole frames
                        hdmi_on = false;
                        HDMI(hold) = 0;                 // let the NES run. It stays in step, see nes2hdmi.sv
                        hdmi_resume = now + (uint64_t)skip * 1650 * 750 * 2 * HCLK_HALF;
                    }
                }
            }
        }

        if (now >= next_poll) {                         // every simulated ms
            next_poll += UNITS_PER_MS;
            if (!headless) {
                SDL_Event e;
                while (SDL_PollEvent(&e)) {
                    if (e.type == SDL_QUIT) quit = true;
                    if ((e.type == SDL_KEYDOWN || e.type == SDL_KEYUP) && !e.key.repeat) {
                        SDL_Keycode k = e.key.keysym.sym;
                        if (k == SDLK_ESCAPE) quit = true;
                        if (k == SDLK_F12 && e.type == SDL_KEYDOWN)
                            save_bmp("screenshot_" + std::to_string((int)ms()) + "ms.bmp", fb);
                        for (int i = 0; i < 12; i++)
                            if (k == KEYS[i]) keys = e.type == SDL_KEYDOWN ? keys | 1 << i : keys & ~(1 << i);
                    }
                }
                auto t = std::chrono::steady_clock::now();
                double dt = std::chrono::duration<double>(t - title_t).count();
                if (dt > 0.5) {
                    char s[100];
                    snprintf(s, sizeof s, "NESTang - %.2f s simulated, %.1f%% of real time", ms() / 1000,
                             (double)(now - title_now) / UNITS_PER_MS / 10 / dt);
                    SDL_SetWindowTitle(window, s);
                    title_t = t; title_now = now;
                }
            }
            uint16_t b = keys;
            for (auto &p : presses) if (ms() >= p.start && ms() < p.end) b |= p.buttons;
            pad1.buttons = b;
        }
    }

    if (!line.empty()) printf("[%8.1f ms] %s\n", ms(), line.c_str());
    double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    printf("[sim] %.1f ms simulated in %.1f s (%.1f%% of real time). %d HDMI frames, %lu NES frames, "
           "%lu SD sectors read, %lu written\n", ms(), wall, ms() / 10 / wall, frames, (unsigned long)nes_frames,
           (unsigned long)sd.reads, (unsigned long)sd.writes);
#if VM_TRACE
    if (trace) { trace->close(); delete trace; }
#endif
    if (!flash_save.empty()) {
        FILE *f = fopen(flash_save.c_str(), "wb");
        if (!f || fwrite(flash.mem.data(), 1, flash.mem.size(), f) != flash.mem.size()) perror("--flash-save");
        if (f) fclose(f);
    }
    top->final();
    delete top;
    if (!headless) SDL_Quit();
    if (state.log) fclose(state.log);
    if (state.ram_log) fclose(state.ram_log);
    return state.failed ? 1 : 0;
}
