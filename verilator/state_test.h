// Tests for freezing the NES and its scan chain (src/savestate.sv). They act on the registers of savestate.sv
// directly, without the firmware.
#pragma once

#define STATE(x) nes_top->state_ctl__DOT__##x
#define FROZEN (STATE(scan_en) && STATE(freeze_req))    // and not only waiting for HDMI
#define OAM      nes_top->nes->ppu__DOT__sprite_ram__DOT__oam
#define CARTRAM(n) nes_top->save_ram__BRA__##n##__KET____DOT__ram__DOT__mem
#define EXRAM   nes_top->nes->multi_mapper__DOT__mmc5__DOT__expansion_ram    // MMC5
#define N163RAM nes_top->nes->multi_mapper__DOT__snd_n163__DOT__n163__DOT__modtable__DOT__mem
#define PALETTE  nes_top->nes->ppu__DOT__palette_ram__DOT__palette

struct StateTest {
    typedef std::vector<bool> Bits;
    struct Snapshot { Bits chain; vector<uint32_t> mem; vector<uint8_t> oam, palette, cartram, exram; };
    struct Trace { vector<uint64_t> frames; uint64_t hash = 0, cycles = 0, no_sound = 0; };

    double freeze_at = -1, state_at = -1;       // ms
    int hold = 0, run_frames = 0;
    FILE *log = nullptr;
    string load_file, save_file;                // --load-state, --save-state: files like /saves/*.ss1, only for mapper 0
    double load_at = 0; int save_frame = 0;     // save at the start of this frame after loading, where FCEUX saves
    FILE *ram_log = nullptr;                    // the 2 KB work RAM at the start of vertical blank of every frame
    bool done = false, failed = false;

    // Everything the 6502 does, the picture and the sound, once per 6502 cycle
    template <class T> void observe(T *nes_top, double ms, int frame) {
        if (!nes_top->nes_cpu_ce) return;
        auto add = [&](uint64_t v) { trace.hash = (trace.hash ^ v) * 0x100000001b3ull; trace.hash ^= trace.hash >> 29;
                                  frame_hash = (frame_hash ^ v) * 0x100000001b3ull; frame_hash ^= frame_hash >> 29; };
        add(nes_top->memory_addr_cpu | (uint64_t)nes_top->memory_read_cpu << 22 | (uint64_t)nes_top->memory_write_cpu << 23);
        if (nes_top->memory_write_cpu) add(nes_top->memory_dout_cpu);
        add(nes_top->cycle | nes_top->scanline << 9);
        uint64_t h = trace.no_sound ^ nes_top->memory_addr_cpu ^ (uint64_t)nes_top->memory_read_cpu << 22 ^ (uint64_t)nes_top->memory_write_cpu << 23 ^
                     (uint64_t)(nes_top->memory_write_cpu ? nes_top->memory_dout_cpu : 0) << 24 ^
                     (uint64_t)(nes_top->cycle | nes_top->scanline << 9) << 32 ^ (uint64_t)(nes_top->scanline < 240 ? nes_top->color : 0) << 52;
        trace.no_sound = h * 0x100000001b3ull ^ h >> 29;
        add(nes_top->sample);
        if (nes_top->scanline < 240) add(nes_top->color);
        trace.cycles++;
        if (frame != last_frame) {
            last_frame = frame;
            trace.frames.push_back(trace.hash);
            if (log) fprintf(log, "%zu %lu %016lx %016lx %.1f\n", trace.frames.size(), (unsigned long)trace.cycles,
                             (unsigned long)trace.hash, (unsigned long)frame_hash, ms);
            frame_hash = 0;
        }
    }

    // Once per clk
    template <class T> void step(T *nes_top, Sdram &sdram, double ms, int frame) {
        observe(nes_top, ms, frame);
        if (freeze_at >= 0) freeze_test(nes_top, ms);
        if (state_at >= 0) state_test(nes_top, sdram, ms, frame);
        if (!load_file.empty() || !save_file.empty()) file_test(nes_top, sdram, ms, frame);
        if (ram_log && load_file.empty() && save_file.empty()) ram_logging = true;
        if (ram_log && ram_logging && frame != ram_frame) {
            ram_frame = frame;
            auto m = sdram.get_nes();
            fwrite(&m[0x380000 / 4], 1, 2048, ram_log);
        }
    }

private:
    // struct nes_state in firmware.c, in words
    enum { CHAIN = 8, OAMW = 40, PALW = 104, RAMW = 112, VRAMW = 624, CHRW = 1136, CARTW = 3184, SUMW = 5232 };
    vector<uint32_t> file = vector<uint32_t>(SUMW + 1);
    bool ram_logging = false;
    int ram_frame = 0;

    // Load a state file directly, without the firmware, and save one between two instructions in line 240
    template <class T> void file_test(T *nes_top, Sdram &sdram, double ms, int frame) {
        if (phase == 0 && ms < load_at) return;
        size_t n = STATE(length);
        switch (phase) {
        case 0:
            if (!load_file.empty()) {
                FILE *f = fopen(load_file.c_str(), "rb");
                bool ok = f && fread(file.data(), 4, file.size(), f) == file.size() && file[5] == n;
                if (f) fclose(f);
                if (!ok) { printf("[state] cannot use %s\n", load_file.c_str()); done = failed = true; return; }
                STATE(freeze_req) = 1; phase = 1;
            } else { phase = 4; end_frame = frame + save_frame; }
            break;
        case 1:
            if (FROZEN) {
                Bits b;
                for (size_t i = 0; i < n; i++) b.push_back(file[CHAIN + i / 32] >> i % 32 & 1);
                get_mem(nes_top, sdram, saved);
                auto bytes = [&](int w, size_t i) { return (uint8_t)(file[w + i / 4] >> i % 4 * 8); };
                for (int i = 0; i < 256; i++) saved.oam[i] = bytes(OAMW, i);
                for (int i = 0; i < 32; i++) saved.palette[i] = bytes(PALW, i);
                for (int i = 0; i < 8192; i++) saved.cartram[i] = bytes(CARTW, i);
                std::copy(&file[RAMW], &file[VRAMW], &saved.mem[0x380000 / 4]);
                std::copy(&file[VRAMW], &file[CHRW], &saved.mem[0x300000 / 4]);
                std::copy(&file[CHRW], &file[CARTW], &saved.mem[0x200000 / 4]);
                set_mem(nes_top, sdram, saved);
                start(n, false, b); phase++;
            }
            break;
        case 2: if (shift(nes_top)) { STATE(freeze_req) = 0; phase++; } break;
        case 3:
            if (!STATE(scan_en)) {
                printf("[state] %.1f ms: %s loaded, line %d\n", ms, load_file.c_str(), (int)nes_top->scanline);
                phase = save_file.empty() ? 8 : 4; end_frame = frame + save_frame;
                ram_logging = true; ram_frame = frame;
            }
            break;
        case 4: if (frame >= end_frame) { STATE(run_left) = 1; phase++; } break;
        case 5:
            if (!FROZEN) break;
            if (nes_top->scanline != 240 || nes_top->nes->cpu__DOT__MCycle != 1 || nes_top->nes->cpu__DOT__IR == 0) {
                STATE(freeze_req) = 0; phase = 4; break;        // DMA or an interrupt, try the next frame
            }
            get_mem(nes_top, sdram, saved); start(n, true); phase++;
            break;
        case 6:
            if (shift(nes_top)) {
                std::fill(file.begin() + CHAIN, file.end(), 0);
                for (size_t i = 0; i < n; i++) file[CHAIN + i / 32] |= (uint32_t)out[i] << i % 32;
                auto put = [&](int w, size_t i, uint8_t v) { file[w + i / 4] |= (uint32_t)v << i % 4 * 8; };
                for (int i = 0; i < 256; i++) put(OAMW, i, saved.oam[i]);
                for (int i = 0; i < 32; i++) put(PALW, i, saved.palette[i]);
                for (int i = 0; i < 8192; i++) put(CARTW, i, saved.cartram[i]);
                std::copy_n(&saved.mem[0x380000 / 4], 512, &file[RAMW]);
                std::copy_n(&saved.mem[0x300000 / 4], 512, &file[VRAMW]);
                std::copy_n(&saved.mem[0x200000 / 4], 2048, &file[CHRW]);
                if (load_file.empty()) { file[0] = 0x5353454e; file[1] = 1; file[2] = file.size() * 4; file[5] = n; }
                for (int i = 0; i < SUMW; i++) {        // nes_sum() in firmware.c
                    uint32_t s = file[SUMW] + file[i];
                    file[SUMW] = (s << 5 | s >> 27) ^ 0x9e3779b9;
                }
                FILE *f = fopen(save_file.c_str(), "wb");
                if (!f || fwrite(file.data(), 4, file.size(), f) != file.size()) { perror("--save-state"); failed = true; }
                if (f) fclose(f);
                printf("[state] %.1f ms: %s saved in line %d, pixel %d\n", ms, save_file.c_str(), (int)nes_top->scanline, (int)nes_top->cycle);
                STATE(freeze_req) = 0; phase = 8;
                if (!ram_log) done = true;
            }
            break;
        }
    }

    Trace trace, trace_a;
    uint64_t frame_hash = 0;
    int last_frame = 0, phase = 0, wait = 0, end_frame = 0, freezes = 0;
    Snapshot saved, end_a, before;
    // scan chain access
    Bits out, in;
    size_t pos = 0, len = 0;
    bool feedback = false, shifting = false, out_bit = false;

    void check(bool ok, const char *what) {
        printf("[state] %s: %s\n", ok ? "ok  " : "FAIL", what);
        if (!ok) failed = true;
    }
    void start(size_t n, bool fb, Bits data = {}) { pos = 0; len = n; feedback = fb; in = data; out.clear(); shifting = true; }
    // returns true when finished
    template <class T> bool shift(T *nes_top) {
        if (!shifting) return true;
        if (STATE(scan_shift)) return false;
        if (pos) {                                  // 32 bits or less are done
            int n = std::min<size_t>(32, len - (pos - 32));
            for (int i = 0; i < n; i++) out.push_back(STATE(data) >> (32 - n + i) & 1);
        }
        if (pos >= len) { shifting = false; return true; }
        int n = std::min<size_t>(32, len - pos);
        uint32_t w = 0;
        for (int i = 0; i < n && pos + i < in.size(); i++) w |= (uint32_t)in[pos + i] << i;
        STATE(count) = n; STATE(left) = n; STATE(feedback) = feedback; STATE(data) = w; STATE(scan_shift) = 1;
        pos += 32;
        return false;
    }
    template <class T> void get_mem(T *nes_top, Sdram &sdram, Snapshot &s) {
        s.mem = sdram.get_nes();
        s.oam.clear(); s.palette.clear();
        for (int i = 0; i < 256; i++) s.oam.push_back(OAM[i]);
        for (int i = 0; i < 32; i++) s.palette.push_back(PALETTE[i]);
        s.cartram.clear(); s.exram.clear();
        for (int i = 0; i < 1024; i++) s.exram.push_back(EXRAM[i]);
        for (int i = 0; i < 128; i++) s.exram.push_back(N163RAM[i]);
        for (int i = 0; i < 2048; i++) { s.cartram.push_back(CARTRAM(0)[i]); s.cartram.push_back(CARTRAM(1)[i]);
                                         s.cartram.push_back(CARTRAM(2)[i]); s.cartram.push_back(CARTRAM(3)[i]); }
    }
    template <class T> void set_mem(T *nes_top, Sdram &sdram, const Snapshot &s) {
        sdram.set_nes(s.mem);
        for (int i = 0; i < 256; i++) OAM[i] = s.oam[i];
        for (int i = 0; i < 32; i++) PALETTE[i] = s.palette[i];
        for (int i = 0; i < 1024; i++) EXRAM[i] = s.exram[i];
        for (int i = 0; i < 128; i++) N163RAM[i] = s.exram[1024 + i];
        for (int i = 0; i < 2048; i++) { CARTRAM(0)[i] = s.cartram[i*4]; CARTRAM(1)[i] = s.cartram[i*4+1];
                                         CARTRAM(2)[i] = s.cartram[i*4+2]; CARTRAM(3)[i] = s.cartram[i*4+3]; }
    }
    static Bits random_bits(size_t n) { Bits b; for (size_t i = 0; i < n; i++) b.push_back(rand() >> 7 & 1); return b; }

    // Stop for some time every few frames. The log must be the same as without stopping.
    template <class T> void freeze_test(T *nes_top, double ms) {
        if (ms < freeze_at) return;
        if (phase == 0) { STATE(freeze_req) = 1; phase = 1; }
        else if (phase == 1 && FROZEN) { wait = hold + freezes; phase = 2; freezes++; }
        else if (phase == 2 && wait-- <= 0) { STATE(freeze_req) = 0; phase = 3; wait = 1000; }
        else if (phase == 3 && wait-- <= 0) phase = 0;
    }

    template <class T> void state_test(T *nes_top, Sdram &sdram, double ms, int frame) {
        if (phase == 0 && ms < state_at) return;    // the length is 0 for a moment when a game has loaded
        size_t n = STATE(length);
        if (n == 0) {
            printf("[state] no save states for this mapper\n[state] FAILED\n");
            done = failed = true;
            return;
        }
        switch (phase) {
        case 0: if (ms >= state_at) { STATE(run_left) = 1; phase++; } break;
        case 1: if (FROZEN) { get_mem(nes_top, sdram, saved); start(n, true); phase++; } break;
        case 2: if (shift(nes_top)) { saved.chain = out; start(n, true); phase++; } break;
        case 3:
            if (shift(nes_top)) {
                check(out == saved.chain, "a full turn of the chain leaves it unchanged");
                printf("[state] saved at %.1f ms, now running %d frames\n", ms, run_frames);
                STATE(freeze_req) = 0; trace = Trace(); last_frame = frame; end_frame = frame + run_frames; phase++;
            }
            break;
        case 4: if (!STATE(scan_en)) phase++; break;
        case 5: if (frame >= end_frame) { STATE(run_left) = 1; phase++; } break;
        case 6:
            if (FROZEN) { trace_a = trace; get_mem(nes_top, sdram, end_a); start(n, true); phase++; }
            break;
        case 7: if (shift(nes_top)) { end_a.chain = out; start(4096, false); phase++; } break;     // all 0
        case 8: if (shift(nes_top)) { start(4096, false, {true}); phase++; } break;             // find the length with one 1
        case 9:
            if (shift(nes_top)) {
                size_t l = std::find(out.begin(), out.end(), true) - out.begin();
                printf("[state] the chain has %zu bits\n", l);
                check(l == n, "the length in nestang_top.sv and cart.sv is right");
                srand(1); start(20000, false, random_bits(20000)); phase++;
            }
            break;
        case 10:
            if (shift(nes_top)) {
                get_mem(nes_top, sdram, before);
                check(before.mem == end_a.mem && before.oam == end_a.oam && before.palette == end_a.palette &&
                      before.cartram == end_a.cartram && before.exram == end_a.exram,
                      "shifting does not write to memory");
                set_mem(nes_top, sdram, saved);
                start(n, false, saved.chain); phase++;
            }
            break;
        case 11:
            if (shift(nes_top)) {
                printf("[state] restored at %.1f ms\n", ms);
                STATE(freeze_req) = 0; trace = Trace(); last_frame = frame; end_frame = frame + run_frames; phase++;
            }
            break;
        case 12: if (!STATE(scan_en)) phase++; break;
        case 13: if (frame >= end_frame) { STATE(run_left) = 1; phase++; } break;
        case 14: if (FROZEN) { get_mem(nes_top, sdram, before); start(n, true); phase++; } break;
        case 15:
            if (shift(nes_top)) {
                size_t i = 0;
                while (i < trace.frames.size() && i < trace_a.frames.size() && trace.frames[i] == trace_a.frames[i]) i++;
                printf("[state] %zu of %zu frames are the same, %lu and %lu 6502 cycles\n", i, trace_a.frames.size(),
                       (unsigned long)trace_a.cycles, (unsigned long)trace.cycles);
                check(trace.frames == trace_a.frames && trace.hash == trace_a.hash && trace.cycles == trace_a.cycles,
                      "the game runs exactly the same after restoring");
                if (trace.hash != trace_a.hash && trace.no_sound == trace_a.no_sound && trace.cycles == trace_a.cycles)
                    printf("[state] only the sound differs. Expected with N163 music (mapper 19), see src/mappers/Namco.sv\n");
                check(before.mem == end_a.mem, "same SDRAM contents at the end");
                check(before.oam == end_a.oam && before.palette == end_a.palette && before.cartram == end_a.cartram &&
                      before.exram == end_a.exram, "same sprite memory, palette and cartridge RAM at the end");
                check(out == end_a.chain, "same registers at the end");
                for (size_t k = 0; k < n; k++) if (out[k] != end_a.chain[k]) printf("[state] register bit %zu differs\n", k);
                printf("[state] %s\n", failed ? "FAILED" : "PASSED");
                done = true; phase++;
            }
            break;
        }
    }
};
