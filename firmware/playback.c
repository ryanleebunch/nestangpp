// Records button presses, and plays them from a file, exactly one picture after the other, while the game runs at normal speed.
//
// The FPGA counts the pictures for save states: reg_state_run goes down by 1 at the start of line 240, right before vertical
// blank. playback_run() watches it and sets the buttons for the next picture. Games read the controllers later than that. The
// NES is never stopped. The game starts from power-on, in test mode, so that every playback begins with the same memory.
//
// Meanwhile the game does not see the real controllers (JOY_ONLY). When recording, the firmware reads them once per picture and
// passes them on, so the file has exactly what the game saw, also if a button changes right before the game looks.
//
// File (made by tools/playback.py):
//   0  "NESTBTN1"
//   8  checksum of the .nes file, as nes_rom_sum
//  12  number of pictures
//  16  number of controllers, 1 or 2
//  17  how it starts: 0 power-on
//  18  0, up to byte 31
//  32  steps of 2 bytes: buttons, number of pictures (0: 256). With two controllers 3 bytes: buttons 1, buttons 2, pictures
// Buttons, bits 0-7: A B Select Start Up Down Left Right (names of the NES)
// The first picture is the time from the end of reset to the first line 240.

#include <stdbool.h>
#include "picorv32.h"
#include "fatfs/ff.h"
#include "firmware.h"
#include "playback.h"

#define FOLDER "/playback"
#define HEADER 32
#define MAX_DATA (128 * 1024)                   // more than an hour of play
#define MAX_FILES 13
#define NAME 100
#define RUN 60000                               // pictures until reg_state_run is set again. It must not reach 0

bool reset_buttons(int joy1);
bool confirm_with_b(int timeout);
extern bool core_running;
extern uint32_t nes_rom_sum;
extern char load_fname[], core_backup_name[];

#define JOY_ONLY 0x80000000                     // reg_state_joy: without the real controllers

bool playback_armed;
static bool recording;

static uint8_t data[MAX_DATA] __attribute__((aligned(4), section(".noinit")));
static uint32_t rom_sum, pictures, players, size;
static uint32_t step, step_left;                // where the playback is
static bool repeat;
static char names[MAX_FILES][NAME];
static uint32_t lengths[MAX_FILES];
static int files;

static bool header_ok(const uint8_t *h, uint32_t file_size) {
    const uint32_t *w = (const uint32_t *)h;
    return !memcmp(h, "NESTBTN1", 8) && w[3] > 0 && (h[16] == 1 || h[16] == 2) && h[17] == 0 &&
           file_size > HEADER && file_size <= HEADER + MAX_DATA && (file_size - HEADER) % (h[16] + 1) == 0;
}

// look for files for the running game
static void scan() {
    static FILINFO info;
    static uint32_t h[HEADER / 4];
    DIR dir;
    FIL f;
    unsigned int br;

    files = 0;
    if (f_opendir(&dir, FOLDER) != FR_OK)
        return;
    while (files < MAX_FILES && f_readdir(&dir, &info) == FR_OK && info.fname[0]) {
        char path[NAME + sizeof FOLDER + 1] = FOLDER "/";
        int len = strlen(info.fname);
        if (len < 5 || len >= NAME || strcasecmp(info.fname + len - 4, ".btn"))
            continue;
        strcat(path, info.fname);
        if (f_open(&f, path, FA_READ) != FR_OK)
            continue;
        bool ok = f_read(&f, h, HEADER, &br) == FR_OK && br == HEADER && header_ok((uint8_t *)h, f_size(&f)) && h[2] == nes_rom_sum;
        f_close(&f);
        if (!ok)
            continue;
        strcpy(names[files], info.fname);
        lengths[files++] = h[3];
    }
    f_closedir(&dir);
}

const char *playback_load(const char *path, bool again) {
    static uint32_t h[HEADER / 4];
    FIL f;
    unsigned int br;

    playback_armed = false;
    recording = false;
    if (fpga_build() < FPGA_PLAYBACK)
        return "The FPGA build is too old";
    if (f_open(&f, path, FA_READ) != FR_OK)
        return "Cannot open the file";
    bool ok = f_read(&f, h, HEADER, &br) == FR_OK && br == HEADER && header_ok((uint8_t *)h, f_size(&f));
    if (ok) {
        rom_sum = h[2];
        pictures = h[3];
        players = ((uint8_t *)h)[16];
        size = f_size(&f) - HEADER;
        ok = f_read(&f, data, size, &br) == FR_OK && br == size;
        uint32_t n = 0;
        for (uint32_t i = players; ok && i < size; i += players + 1)
            n += data[i] ? data[i] : 256;
        ok = ok && n == pictures;
    }
    f_close(&f);
    if (!ok)
        return "The file is damaged";
    repeat = again;
    playback_armed = true;
    return 0;
}

// Ask the main loop to start the running game again, in test mode: nothing is read from /saves or written there
static bool start_game() {
    if (strlen(load_fname) >= 256)
        return false;
    strcpy(serial_load, load_fname);
    serial_test = true;
    return true;
}

static void release() {
    int joy1, joy2;
    do {
        serial_poll();
        joy_get(&joy1, &joy2);
    } while (joy1 || joy2);
    delay(20);
}

static void draw_menu() {
    clear();
    cursor(2, 1);
    print("Record and play button presses");
    cursor(2, 3);
    print("Record a new game");
    for (int i = 0; i < files; i++) {
        char line[24];
        int len = strlen(names[i]) - 4;         // without .btn
        int s = lengths[i] / 60;
        if (len > 22)
            len = 22;
        memcpy(line, names[i], len);
        line[len] = 0;
        cursor(2, 4 + i);
        print(line);
        cursor(26, 4 + i);
        printf("%d:%d%d", s / 60, s % 60 / 10, s % 10);
    }
    cursor(2, 18);
    print("A: choose    START: repeat");
    cursor(2, 19);
    print("B: back      SELECT: delete");
    cursor(2, 21);
    print("The game starts again, and");
    cursor(2, 22);
    print("no saves are used. Any button");
    cursor(2, 23);
    print("ends a playback.");
}

// SELECT alone, pressed and released. With another button it is the menu combination or the reset, see joy_choice()
static bool select_alone() {
    int joy1, joy2;
    do {
        joy_get(&joy1, &joy2);
        if ((joy1 | joy2) & ~4)
            return false;
    } while (joy1 || joy2);
    delay(20);
    return true;
}

static void path_of(int i, char *path) {
    strcpy(path, FOLDER "/");
    strcat(path, names[i]);
}

static void delete_file(int i) {
    char path[NAME + sizeof FOLDER + 1];
    int len = strlen(names[i]) - 4;

    clear();
    cursor(2, 8);
    print("Delete this recording?");
    for (int k = 0; k < len; k++) {             // the whole name, in up to 4 lines
        cursor(2 + k % 28, 10 + k / 28);
        putchar(names[i][k]);
    }
    cursor(2, 16);
    print("B: delete");
    cursor(2, 18);
    print("A: keep");
    bool yes = confirm_with_b(30000);
    release();
    if (!yes)
        return;
    path_of(i, path);
    int r = f_unlink(path);
    uart_printf("Deleted %s: %d\n", path, r);
    if (r != FR_OK)
        message("Cannot delete the file", 1);
}

void playback_menu(int menu_key) {
    int choice = 0, joy1, joy2;

    scan();
    draw_menu();
    release();
    for (;;) {
        int r = joy_choice(3, files + 1, &choice, menu_key);
        if (serial_load[0] || !overlay_status())
            return;
        joy_get(&joy1, &joy2);
        int joy = joy1 | joy2;
        if (r != 1 && joy == 4 && choice > 0 && select_alone()) {
            delete_file(choice - 1);
            if (serial_load[0])
                return;
            scan();
            if (choice > files)
                choice = files;
            draw_menu();
            continue;
        }
        if (r != 1 && !(joy & 0x20a))           // NES B or START
            continue;
        if (joy & 4)                            // together with SELECT: the menu combination
            continue;
        if (r != 1 && joy & 0x202) {
            release();
            return;
        }
        release();
        const char *e = 0;
        if (choice == 0) {
            if (r != 1)                         // START
                continue;
            playback_armed = recording = true;
        } else {
            char path[NAME + sizeof FOLDER + 1];
            path_of(choice - 1, path);
            e = playback_load(path, r != 1);
        }
        if (!e && !start_game())
            e = "The path of the game\nis too long";
        if (!e)
            return;
        playback_armed = false;
        message((char *)e, 1);
        return;
    }
}

// Go n pictures forward, and set the buttons
static void advance(uint32_t n) {
    while (step < size && n >= step_left) {
        n -= step_left;
        step += players + 1;
        if (step < size)
            step_left = data[step + players] ? data[step + players] : 256;
    }
    step_left -= n;
    reg_state_joy = JOY_ONLY | (step >= size ? 0 : players == 1 ? data[step] : data[step] | data[step + 1] << 16);
}

// ---- recording: always with two controllers in memory, 3 bytes for each step

static uint32_t recorded;                       // buttons that the game sees now

// The buttons for the next picture. Autofire (X and A of a SNES controller) is made here, 10 times a second
static uint32_t controllers() {
    uint32_t joy = reg_joystick, fire = joy >> 8 & 0x00030003;
    if (pictures / 3 & 1)
        fire = 0;
    return (joy & 0x00ff00ff) | fire;
}

// The game has seen `recorded` for n pictures. false: the memory is full
static bool record(uint32_t n) {
    uint8_t a = recorded, b = recorded >> 16;
    pictures += n;
    if (b)
        players = 2;
    if (size && data[size - 3] == a && data[size - 2] == b && data[size - 1] + n <= 255) {
        data[size - 1] += n;
        return true;
    }
    for (; n; size += 3) {
        uint32_t k = n > 255 ? 255 : n;
        if (size + 3 > MAX_DATA)
            return false;
        data[size] = a;
        data[size + 1] = b;
        data[size + 2] = k;
        n -= k;
    }
    return true;
}

// Write /playback/<game>-001.btn, or the next free number
static void save_recording() {
    static FILINFO info;
    static uint32_t h[HEADER / 4];
    char path[NAME + sizeof FOLDER + 1] = FOLDER "/";
    char text[] = "Recording 000 saved\nin /playback";
    int start = strlen(path), len = strlen(core_backup_name) - 4, n = 1, r;     // without .srm

    if (len > NAME - 10)
        len = NAME - 10;
    memcpy(path + start, core_backup_name, len);
    char *p = path + start + len;
    f_mkdir(FOLDER);
    for (; n <= 999; n++) {
        p[0] = '-';
        p[1] = '0' + n / 100;
        p[2] = '0' + n / 10 % 10;
        p[3] = '0' + n % 10;
        strcpy(p + 4, ".btn");
        if ((r = f_stat(path, &info)) != FR_OK)
            break;
    }
    if (players == 1) {                         // the second controller was not used
        uint32_t to = 0;
        for (uint32_t i = 0; i < size; i += 3) {
            data[to++] = data[i];
            data[to++] = data[i + 2];
        }
        size = to;
    }
    memset(h, 0, sizeof h);
    memcpy(h, "NESTBTN1", 8);
    h[2] = nes_rom_sum;
    h[3] = pictures;
    ((uint8_t *)h)[16] = players;
    if (n <= 999 && r == FR_NO_FILE)
        r = write_file(path, h, HEADER, data, size);
    else if (n > 999)
        r = FR_EXIST;
    if (r != FR_OK) {
        uart_printf("Cannot write recording: %d\n", r);
        message("Cannot write the recording\nto the SD card", 1);
        return;
    }
    uart_printf("Saved recording: %s, %d pictures, %d bytes\n", path, pictures, HEADER + size);
    memcpy(text + 10, p + 1, 3);
    message(text, 1);
}

// The recording has ended. The game stands still behind the menu
static void ask_to_save(bool full) {
    int joy1, joy2, s = pictures / 60;

    overlay(1);
    clear();
    cursor(2, 9);
    print(full ? "The memory is full" : "Recording ended");
    cursor(2, 11);
    printf("Length: %d:%d%d", s / 60, s % 60 / 10, s % 10);
    cursor(2, 14);
    print("A: save");
    cursor(2, 16);
    print("B: throw away");
    release();
    for (;;) {
        serial_poll();
        if (serial_load[0])
            return;
        joy_get(&joy1, &joy2);
        int joy = joy1 | joy2;
        if (joy & 0x101) {
            release();
            clear();
            save_recording();
            return;
        }
        if (joy & 0x202) {
            release();
            return;
        }
    }
}

void playback_start() {
    if (recording) {
        size = pictures = recorded = 0;
        players = 1;
        rom_sum = nes_rom_sum;
        reg_state_joy = JOY_ONLY;
    } else {
        step = 0;
        step_left = data[players] ? data[players] : 256;
        advance(0);
    }
    reg_state_run = RUN;
}

void playback_run(int menu_key) {
    uint32_t pos = 0, last = RUN, late = 0;
    bool stopped = false, pc = false, full = false;

    playback_armed = false;
    if (!core_running || nes_rom_sum != rom_sum) {
        reg_state_ctrl = 0;
        reg_state_joy = 0;
        if (core_running) {
            overlay(1);
            message("The playback file is for\nanother ROM", 1);
        }
        return;
    }
    uint32_t start = time_millis();
    while (recording || pos < pictures) {
        uint32_t left = reg_state_run & 0xffff;
        if (left != last) {
            uint32_t n = last - left;
            if (left == 0 || n > 1000) {        // a PC has connected and controls the game
                stopped = pc = true;
                break;
            }
            pos += n;
            if (recording) {
                full = !record(n);
                recorded = controllers();
                reg_state_joy = JOY_ONLY | recorded;
            } else
                advance(n);
            if (n > 1 && pos > n)               // the first ones pass while loadnes() ends, without buttons
                late += n - 1;
            last = left;
            if (left < 1000) {
                reg_state_run = RUN;
                last = RUN;
            }
        }
        uint32_t joy = reg_joystick;
        if (recording) {
            uint32_t joy1 = joy & 0xffff, joy2 = joy >> 16;
            if (full || joy1 == menu_key || joy2 == menu_key || reset_buttons(joy1)) {
                stopped = true;
                break;
            }
        } else if (joy) {                       // the player takes over
            stopped = true;
            break;
        }
        serial_poll();
        if (serial_load[0]) {                   // the PC starts another game
            stopped = true;
            break;
        }
    }
    if (!pc)
        reg_state_ctrl = 0;                     // the counter off, the NES goes on
    reg_state_joy = 0;                          // the real controllers again
    uart_printf("%s %s: %d of %d pictures in %d ms, %d late\n", recording ? "Recording" : "Playback", stopped ? "stopped" : "finished",
                pos, pictures, time_millis() - start, late);
    if (recording) {
        recording = false;
        if (!serial_load[0] && pos)
            ask_to_save(full);
    } else if (!stopped && repeat)
        playback_armed = start_game();
}
