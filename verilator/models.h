// C++ models of the chips around the FPGA on a Tang Nano 20K board
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

// Embedded 64Mbit SDRAM: 4 banks x 2K rows x 256 columns x 32 bits. CL2, burst length 1.
class Sdram {
    std::vector<uint32_t> mem = std::vector<uint32_t>(4 * 2048 * 256);
    int row[4] = {-1, -1, -1, -1};      // open row, -1: precharged
    int mode = -1;
    bool pending = false;               // CL2 pipeline
    uint32_t pending_data = 0;
    int errors = 0;
    void error(const char *msg, int ba) {
        if (errors++ < 10) printf("SDRAM: %s (bank %d)\n", msg, ba);
    }
public:
    uint32_t dq = 0;                    // data driven by the chip
    uint64_t refreshes = 0;

    // Backdoor write to the RISC-V memory (bank 2), addr is the PicoRV32 byte address
    void write_rv(uint32_t addr, uint8_t d) {
        uint32_t &w = mem[(2 << 19) + (addr >> 2)];
        int sh = (addr & 3) * 8;
        w = (w & ~(0xffu << sh)) | d << sh;
    }

    // Backdoor write to the NES memory, addr is the byte address in banks 0 and 1
    void write_nes(uint32_t addr, uint8_t d) {
        uint32_t &w = mem[addr >> 2];
        int sh = (addr & 3) * 8;
        w = (w & ~(0xffu << sh)) | d << sh;
    }

    // NES memory (banks 0 and 1)
    std::vector<uint32_t> get_nes() const { return {mem.begin(), mem.begin() + (2 << 19)}; }
    void set_nes(const std::vector<uint32_t> &d) { std::copy(d.begin(), d.end(), mem.begin()); }

    // One rising edge of O_sdram_clk
    void clock(bool cs_n, bool ras_n, bool cas_n, bool we_n, int ba, int a, int dqm, uint32_t din) {
        if (pending) { dq = pending_data; pending = false; }    // held until the next read
        if (cs_n) return;
        switch (ras_n << 2 | cas_n << 1 | we_n) {
        case 0b000:                     // mode register set
            mode = a & 0x7f;            // the controller also idles in this command before reset
            break;
        case 0b001:                     // auto refresh
            refreshes++;
            for (int i = 0; i < 4; i++) if (row[i] >= 0) error("refresh with a row open", i);
            break;
        case 0b010:                     // precharge
            for (int i = 0; i < 4; i++) if ((a & 0x400) || i == ba) row[i] = -1;
            break;
        case 0b011:                     // activate
            if (mode != 0x20) error("mode register is not CL2 / BL1", ba);
            if (row[ba] >= 0) error("activate with a row open", ba);
            row[ba] = a & 0x7ff;
            break;
        case 0b100: case 0b101: {       // write, read
            if (row[ba] < 0) { error("read/write without an open row", ba); break; }
            uint32_t &w = mem[(ba << 11 | row[ba]) << 8 | (a & 0xff)];
            if (we_n) {
                pending = true;
                pending_data = w;
            } else {
                for (int i = 0; i < 4; i++)
                    if (!(dqm >> i & 1)) {
                        uint32_t m = 0xffu << (i * 8);
                        w = (w & ~m) | (din & m);
                    }
            }
            if (a & 0x400) row[ba] = -1;    // auto precharge
            break;
        }
        default: break;
        }
    }
};

// SPI mode 0 slave, MSB first
class SpiSlave {
    bool sck_r = false, cs_r = true;
    int bits = 0;
    uint8_t rx = 0, tx = 0xff;
protected:
    virtual uint8_t transfer(uint8_t in) = 0;   // got a byte, returns the next one to send
    virtual void select(bool) {}                // chip select changed
public:
    bool miso = true;
    virtual ~SpiSlave() {}
    void step(bool cs_n, bool sck, bool mosi) {
        if (cs_n != cs_r) {
            cs_r = cs_n;
            bits = 0; tx = 0xff; miso = true;
            select(!cs_n);
        }
        if (!cs_n && sck && !sck_r) {
            rx = rx << 1 | mosi;
            if (++bits == 8) { bits = 0; tx = transfer(rx); }
        } else if (!cs_n && !sck && sck_r)
            miso = tx >> (7 - bits) & 1;
        sck_r = sck;
    }
};

// Winbond W25Q64 (8MB)
class SpiFlash : public SpiSlave {
    int n = 0;                          // byte position in the command
    uint8_t cmd = 0;
    uint32_t addr = 0;
    bool wel = false;
    void erase(uint32_t size) {
        if (wel) memset(&mem[addr & ~(size - 1) & 0x7fffff], 0xff, size);
        wel = false;
    }
    void select(bool on) override {
        if (on) { n = 0; return; }
        if (n >= 4) switch (cmd) {      // erases start when CS# goes high
            case 0x20: erase(4 << 10); break;
            case 0x52: erase(32 << 10); break;
            case 0xd8: erase(64 << 10); break;
            case 0x02: wel = false; break;
        }
    }
    uint8_t transfer(uint8_t in) override {
        static const uint8_t jedec[3] = {0xef, 0x40, 0x17};
        if (n == 0) { cmd = in; addr = 0; }
        else if (n <= 3) addr = (addr << 8 | in) & 0xffffff;
        n++;
        switch (cmd) {
        case 0x03: return n >= 4 ? mem[addr++ & 0x7fffff] : 0xff;
        case 0x0b: return n >= 5 ? mem[addr++ & 0x7fffff] : 0xff;
        case 0x02:
            if (n > 4 && wel) {
                if ((int)addr == fault) fault = -1;     // stays erased, see --flash-fault
                else mem[addr & 0x7fffff] &= in;
                addr = (addr & ~0xffu) | ((addr + 1) & 0xff);
            }
            return 0xff;
        case 0x05: return wel << 1;     // never busy
        case 0x06: wel = true; return 0xff;
        case 0x04: wel = false; return 0xff;
        case 0x9f: return n <= 3 ? jedec[n - 1] : 0xff;
        default: return 0xff;
        }
    }
public:
    std::vector<uint8_t> mem = std::vector<uint8_t>(8 << 20, 0xff);
    int fault = -1;
    void skip(uint32_t bytes) { addr += bytes; }    // for --fast-boot, during a read
    bool load(const std::string &name, uint32_t at) {
        FILE *f = fopen(name.c_str(), "rb");
        if (!f) return false;
        size_t len = fread(&mem[at], 1, mem.size() - at, f);
        fclose(f);
        printf("Flash: %s at 0x%06x, %zu bytes\n", name.c_str(), at, len);
        return len > 0;
    }
};

// SDHC card in SPI mode, backed by an image file. CS# is tied low on this board.
class SdCard : public SpiSlave {
    enum { CMD, WRITE_TOKEN, WRITE_DATA } state = CMD;
    std::vector<uint8_t> out;           // bytes queued for the host
    size_t out_pos = 0;
    uint8_t cmd[6];
    int cmd_len = 0;
    bool app = false, idle = true, multi_read = false, multi_write = false;
    uint32_t lba = 0;
    std::vector<uint8_t> wbuf;
    FILE *f = nullptr;
    bool writable = false;
    uint32_t sectors = 0;
    std::vector<uint8_t> image;

    void send(std::initializer_list<int> l) { for (int b : l) out.push_back(b); }
    void send_block(const uint8_t *p, int len) {
        uint16_t crc = 0;
        send({0xff, 0xfe});
        for (int i = 0; i < len; i++) {
            out.push_back(p[i]);
            crc ^= p[i] << 8;
            for (int k = 0; k < 8; k++) crc = crc & 0x8000 ? crc << 1 ^ 0x1021 : crc << 1;
        }
        send({crc >> 8, crc & 0xff});
    }
    void send_sector() {
        if (lba >= sectors) { send({0x08}); multi_read = false; return; }   // out of range
        send_block(&image[(size_t)lba++ * 512], 512);
        reads++;
    }
    void command() {
        int c = cmd[0] & 0x3f;
        uint32_t arg = cmd[1] << 24 | cmd[2] << 16 | cmd[3] << 8 | cmd[4];
        bool acmd = app;
        app = false;
        out.clear(); out_pos = 0;
        out.push_back(0xff);                            // Ncr
        int r1 = idle ? 1 : 0;
        if (verbose) printf("SD: %sCMD%d %08x\n", acmd ? "A" : "", c, arg);
        if (acmd && c == 41) { idle = false; send({0}); return; }
        if (acmd && c == 13) { send({r1, 0}); uint8_t s[64] = {}; send_block(s, 64); return; }
        switch (c) {
        case 0:  idle = true; multi_read = multi_write = false; send({1}); break;
        case 1:  idle = false; send({0}); break;
        case 8:  send({r1, 0, 0, cmd[3] & 0xf, cmd[4]}); break;
        case 9: {                                       // CSD v2
            uint32_t sz = sectors / 1024 - 1;
            uint8_t s[16] = {0x40, 0x0e, 0, 0x32, 0x5b, 0x59, 0, uint8_t(sz >> 16 & 0x3f),
                uint8_t(sz >> 8), uint8_t(sz), 0x7f, 0x80, 0x0a, 0x40, 0, 1};
            send({r1}); send_block(s, 16); break;
        }
        case 10: { uint8_t s[16] = {1, 'V', 'L', 'S', 'I', 'M', 'S', 'D'}; send({r1}); send_block(s, 16); break; }
        case 12: multi_read = false; send({0xff, r1, 0xff}); break;
        case 13: send({r1, 0}); break;
        case 17: lba = arg; send({r1}); send_sector(); break;
        case 18: lba = arg; send({r1}); multi_read = true; send_sector(); break;
        case 24: case 25: lba = arg; send({r1}); multi_write = c == 25; state = WRITE_TOKEN; break;
        case 55: app = true; send({r1}); break;
        case 58: send({r1, idle ? 0x40 : 0xc0, 0xff, 0x80, 0}); break;  // CCS=1: block addressing
        case 16: case 23: case 59: send({r1}); break;
        default: printf("SD: unsupported CMD%d\n", c); send({r1 | 4}); break;
        }
    }
    void write_sector() {
        if (lba < sectors) {
            memcpy(&image[(size_t)lba * 512], wbuf.data(), 512);
            if (writable) {
                fseek(f, (long)lba * 512, SEEK_SET);
                fwrite(wbuf.data(), 1, 512, f);
                fflush(f);
            }
        }
        lba++;
        writes++;
    }
    uint8_t transfer(uint8_t in) override {
        if (state == WRITE_DATA) {
            wbuf.push_back(in);
            if (wbuf.size() == 514) {                   // with CRC
                write_sector();
                out.clear(); out_pos = 0;
                send({0xe5});                           // accepted, then busy
                out.insert(out.end(), busy_bytes, 0x00);
                state = multi_write ? WRITE_TOKEN : CMD;
            }
        } else if (state == WRITE_TOKEN && out_pos >= out.size() && in != 0xff) {
            if (in == 0xfe || in == 0xfc) { state = WRITE_DATA; wbuf.clear(); }
            else if (in == 0xfd) { state = CMD; multi_write = false; out.clear(); out_pos = 0; send({0xff, 0}); }
        } else if (state == CMD) {
            if (cmd_len == 0 ? (in & 0xc0) == 0x40 : true) {
                cmd[cmd_len++] = in;
                if (cmd_len == 6) { cmd_len = 0; command(); }
            }
        }
        if (out_pos >= out.size() && multi_read) { out.clear(); out_pos = 0; send_sector(); }
        return out_pos < out.size() ? out[out_pos++] : 0xff;
    }
public:
    uint64_t reads = 0, writes = 0;
    int busy_bytes = 1;                 // how long the card is busy after a write
    bool verbose = false;
    bool open(const std::string &name, bool rw) {
        f = fopen(name.c_str(), rw ? "r+b" : "rb");
        if (!f) return false;
        writable = rw;
        fseek(f, 0, SEEK_END);
        sectors = ftell(f) / 512;
        rewind(f);
        image.resize((size_t)sectors * 512);
        if (fread(image.data(), 512, sectors, f) != sectors) return false;
        printf("SD card: %s, %u MB, writes are %s\n", name.c_str(), sectors / 2048,
               rw ? "saved to the image" : "discarded on exit");
        return sectors > 0;
    }
};

// SNES controller. Buttons: bit 0-11 = B Y Select Start Up Down Left Right A X L R, 1 = pressed
// SNES or NES controller. The first 8 buttons are in the same places. After them an NES controller sends 0 ("pressed"),
// which is how controller_snes.v recognizes it.
class Pad {
    uint16_t sr = 0;
    bool clk_r = true;
public:
    bool nes = false;
    uint16_t buttons = 0;
    bool data = true;
    void step(bool strb, bool clk) {
        if (strb) sr = nes ? ~buttons & 0xff : ~buttons;
        else if (clk && !clk_r) sr = sr >> 1 | (nes ? 0 : 0x8000);
        clk_r = clk;
        data = sr & 1;
    }
};

// The PC's end of the serial port, as a pseudo terminal. Programs open the name given with --serial.
class SerialPort {
    int fd = -1, keep = -1, bit = 10, noise = 0;
    double t = 0;
    uint16_t sr = 0x3ff;
    std::string link;
    uint32_t rnd = 1;
    uint8_t damage(uint8_t c) {         // flip one bit in 1 of `noise` bytes
        rnd ^= rnd << 13; rnd ^= rnd >> 17; rnd ^= rnd << 5;
        if (noise && rnd % noise == 0) { damaged++; c ^= 1 << (rnd >> 24 & 7); }
        return c;
    }
public:
    int damaged = 0;
    bool rx = true;
    ~SerialPort() { if (!link.empty()) unlink(link.c_str()); }
    bool open(const std::string &file, int n) {
        fd = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
        if (fd < 0 || grantpt(fd) || unlockpt(fd)) return false;
        const char *name = ptsname(fd);
        keep = ::open(name, O_RDWR | O_NOCTTY);     // or reading fails when no program has it open
        termios a;
        tcgetattr(keep, &a); cfmakeraw(&a); tcsetattr(keep, TCSANOW, &a);
        struct stat st;
        if (!lstat(file.c_str(), &st) && S_ISLNK(st.st_mode)) unlink(file.c_str());
        if (symlink(name, file.c_str())) return false;
        link = file; noise = n;
        return true;
    }
    bool active() const { return fd >= 0; }
    void send(uint8_t c) { if (fd >= 0) { c = damage(c); if (write(fd, &c, 1) < 0) {} } }
    void step() {                       // once per clk
        if (fd < 0 || (t -= 1) > 0) return;
        if (bit == 10) {
            uint8_t c;
            t = 100;
            if (read(fd, &c, 1) != 1) return;
            sr = damage(c) << 1 | 0x200; bit = 0; t = 0;
        }
        rx = sr >> bit++ & 1;
        t += 21450000. / 115200;
    }
};

// Decodes the firmware's UART output. The divider is read from simpleuart.
class UartRx {
    int state = 0, cnt = 0;
    uint8_t sr = 0;
public:
    // Once per clk. Returns a character, or -1
    int step(bool rx, int divider) {
        int period = divider + 2;       // see simpleuart.v
        if (state == 0) {
            if (!rx) { state = 1; cnt = period + period / 2; }
        } else if (--cnt <= 0) {
            cnt = period;
            if (state++ == 9) { state = 0; return sr; }
            sr = sr >> 1 | rx << 7;
        }
        return -1;
    }
};
