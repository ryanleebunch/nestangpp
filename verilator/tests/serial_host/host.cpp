// The serial port code of the firmware as a program on the PC, much faster than the simulator.
//   host IMAGE LINK NOISE     IMAGE: FAT32 image of an SD card. LINK: name for the pseudo terminal. NOISE: damage 1 of so many bytes
// Like the board, it holds one received byte. The bytes come and go at 10 times the speed of the board.
#include "picorv32.h"
#include "ff.h"
#include "diskio.h"
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static const double SPEED = 10, BYTE_US = 1e7 / 115200 / SPEED;
static int fd, image, noise;
static uint32_t rnd = 1;
static double us() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e6 + t.tv_nsec / 1e3; }
static const double t0 = us();
static uint8_t damage(uint8_t c) {
    rnd ^= rnd << 13; rnd ^= rnd >> 17; rnd ^= rnd << 5;
    return noise && rnd % noise == 0 ? c ^ 1 << (rnd >> 24 & 7) : c;
}
extern "C" uint32_t time_millis() { return (us() - t0) / 1000; }
extern "C" void delay(int ms) { uint32_t t = time_millis(); while (time_millis() - t < ms) {} }

Uart reg_uart_data;
static double last_rx, last_tx;
Uart::operator uint32_t() {
    uint8_t c;
    if (us() - last_rx < BYTE_US || read(fd, &c, 1) != 1) return ~0u;
    last_rx = us();
    return damage(c);
}
void Uart::operator=(uint32_t v) {
    uint8_t c = damage(v);
    while (us() - last_tx < BYTE_US) {}
    last_tx = us();
    while (write(fd, &c, 1) != 1) usleep(100);
}

volatile uint32_t reg_state_ctrl = 3, reg_state_run, reg_state_joy, reg_textdisp, reg_joystick, reg_sys_reset;
volatile uint32_t *NES_PICTURE;
int _overlay_status = 1;
bool core_running = true, core_backup_valid = true, nes_test_mode, uart_quiet;
char core_backup_name[] = "InUse.srm";
FATFS fs;
uint32_t CORE_ID = 1;
extern "C" { DWORD get_fattime() { return 46u << 25 | 1 << 21 | 1 << 16; } }
extern const char build_tag[] = "24 test";
struct nes_state { int x; } nes_state;
uint32_t nes_state_ext[1];
int overlay_status() { return _overlay_status; }
void screen_save(char *) {} void screen_restore(const char *) {} void status(char *) {} void nes_pause(int) {}
int nes_backup_save() { return 1; } int nes_state_capture() { return -1; } bool nes_state_possible() { return false; }
uint32_t nes_state_size() { return 0; } int fpga_build() { return 14; }
bool playback_armed; const char *playback_load(const char *, bool) { return "no playback here"; }
int uart_printf(const char *, ...) { return 0; }

extern "C" {
int sd_init() { return 0; }
DSTATUS disk_status(BYTE) { return 0; }
DSTATUS disk_initialize(BYTE) { return 0; }
DRESULT disk_read(BYTE, BYTE *b, LBA_t s, UINT n) { return pread(image, b, n * 512, (off_t)s * 512) == n * 512 ? RES_OK : RES_ERROR; }
DRESULT disk_write(BYTE, const BYTE *b, LBA_t s, UINT n) { return pwrite(image, b, n * 512, (off_t)s * 512) == n * 512 ? RES_OK : RES_ERROR; }
DRESULT disk_ioctl(BYTE, BYTE, void *) { return RES_OK; }
}

void serial_poll();
static char *link_name;
int main(int argc, char **argv) {
    if (argc != 4 || (image = open(argv[1], O_RDWR)) < 0) return 1;
    link_name = argv[2]; noise = atoi(argv[3]);
    fd = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK); grantpt(fd); unlockpt(fd);
    int keep = open(ptsname(fd), O_RDWR | O_NOCTTY);
    termios a; tcgetattr(keep, &a); cfmakeraw(&a); tcsetattr(keep, TCSANOW, &a);
    if (symlink(ptsname(fd), link_name)) return 1;
    signal(SIGTERM, [](int) { unlink(link_name); _exit(0); });
    f_mount(&fs, "", 0);
    for (;;) { serial_poll(); usleep(20); }
}
