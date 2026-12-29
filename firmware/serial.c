// File transfer with a PC, and control of the game from there, over the serial port (USB cable), 115200 baud. The PC side is tools/nestang.py.
//
// serial_poll() is called from the menu loop and never waits, so nothing changes without a PC. A byte SERIAL_WAKE starts
// a session: the game is frozen, log messages stop, and the PC sends requests until it says goodbye or is silent for 3 s.
//
// The PC sends a request and waits for the reply, so nothing arrives while the SD card is busy. This matters because
// the UART holds only one received byte. Both directions use the same frame:
//   0xa5, type, sequence number, length (2 bytes), data (0 to 1024+8 bytes), CRC-32 of type to data (4 bytes)
// All numbers are little endian. A reply has type 'R' and the sequence number of the request, and starts with a status byte
// (0: OK, 1-19: FatFs error, 100+: below). A damaged request gets a frame of type 'N', and the PC sends it again. A request
// that comes twice, because its reply was lost, is not carried out again: the last reply is repeated.
//
// Control: while the PC is connected the NES is frozen. The PC can let it run for a number of frames with given buttons, and
// read the picture, the memory and the save state. For the menu it sends a list of buttons, which are "pressed" after the
// session has ended, see joy_remote(). A game to start also waits until then: main() finds its name in serial_load.
//
// Received files go to a temporary file, which is read back and checked before it replaces anything.
//
// The Enter key in a terminal program starts typed commands and Y-modem instead, see terminal.c.

#include <stdbool.h>
#include "picorv32.h"
#include "fatfs/ff.h"
#include "firmware.h"
#include "serial.h"
#include "playback.h"

#define SERIAL_VERSION 1
#define BLOCK 1024
#define MAX_DATA (BLOCK + 8)
#define TMP_FILE "/upload.tmp"

#define PIXELS       (256 * 240)

extern FATFS fs;
extern bool core_running, core_backup_valid, nes_test_mode;
extern char core_backup_name[];
extern bool uart_quiet;

bool serial_files_changed;
char serial_load[256];
bool serial_test;

extern int _overlay_status;
static char saved[SCREEN_SIZE];         // the text before the session
static bool played, reset;
static uint8_t script[MAX_DATA];        // buttons for the menu: controller 1 (2 bytes), ms (2 bytes)
static int script_pos, script_len;

static uint8_t rx[MAX_DATA + 8], tx[MAX_DATA + 16];
static int tx_len;              // data bytes in the reply
static FIL file;
static DIR dir;
static FILINFO entry;           // next one to list
static bool reading, writing, listing;
static uint32_t write_size, write_pos;
static char write_path[256];

uint32_t crc32(uint32_t crc, const uint8_t *p, int n) {
    static const uint32_t t[16] = {
        0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
        0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c, 0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c };
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        crc = (crc >> 4) ^ t[crc & 15];
        crc = (crc >> 4) ^ t[crc & 15];
    }
    return ~crc;
}

static uint32_t get(const uint8_t *p, int n) {
    uint32_t v = 0;
    while (n--) v = v << 8 | p[n];
    return v;
}

static void put(uint8_t *p, uint32_t v, int n) {
    for (; n--; v >>= 8) *p++ = v;
}

// ---- frames

static void send(char type, uint8_t seq, int len) {
    tx[0] = 0xa5;
    tx[1] = type;
    tx[2] = seq;
    put(tx + 3, len, 2);
    put(tx + 5 + len, crc32(0, tx + 1, len + 4), 4);
    for (int i = 0; i < len + 9; i++)
        reg_uart_data = tx[i];
}

// Wait for a byte. Return -1 after `ms` of silence
int receive_byte(int ms) {
    int c = reg_uart_data;
    if (c >= 0) return c;
    uint32_t t = time_millis();
    while ((c = reg_uart_data) < 0)
        if (time_millis() - t > ms) return -1;
    return c;
}

// Return the length of the data, -1: silence, -2: damaged, -3: a new program on the PC wants to start
static int receive(int ms) {
    uint32_t t = time_millis();
    int c;
    bool junk = false;          // maybe the first byte of a frame was damaged
    while ((c = receive_byte(junk ? 200 : ms)) != 0xa5) {
        if (c == SERIAL_WAKE && (c = receive_byte(20)) < 0) return -3;
        if (c == 0xa5) break;
        if (c < 0) return junk ? -2 : -1;
        if (time_millis() - t > ms) return -1;
        junk = true;
    }
    int len = 0;
    for (int i = 0; i < len + 8; i++) {
        if ((c = receive_byte(200)) < 0) return -2;
        rx[i] = c;
        if (i == 3 && (len = get(rx + 2, 2)) > MAX_DATA) return -2;
    }
    return crc32(0, rx, len + 4) == get(rx + 4 + len, 4) ? len : -2;
}

// ---- requests

void upload_cancel() {
    if (writing) {              // not finished
        f_close(&file);
        f_unlink(TMP_FILE);
    }
    writing = false;
}

static void close_all() {
    if (reading) f_close(&file);
    upload_cancel();
    if (listing) f_closedir(&dir);
    reading = listing = false;
}

// The firmware writes this file again from the memory of the cartridge, and needs the folder for it
static bool in_use(const char *path) {
    const char *name = strrchr(path, '/');
    return core_running && core_backup_valid &&
           (strcasecmp(name ? name + 1 : path, core_backup_name) == 0 || strcasecmp(path, "/saves") == 0);
}

// Rename or move a file or folder. Nothing is replaced. FatFs does not notice when a folder is moved into itself, and it
// would be lost
int file_move(const char *from, const char *to) {
    static char start[256];
    int n = strlen(from);
    if (from[0] != '/' || to[0] != '/' || n >= sizeof start) return ERR_REQUEST;
    if (strlen(to) > n && to[n] == '/') {
        memcpy(start, to, n);
        start[n] = 0;
        if (strcasecmp(start, from) == 0) return ERR_REQUEST;
    }
    if (in_use(from) || in_use(to)) return ERR_IN_USE;
    int r = f_rename(from, to);
    if (!r) serial_files_changed = true;
    return r;
}

int file_delete(const char *path) {     // or an empty folder
    if (in_use(path)) return ERR_IN_USE;
    int r = f_unlink(path);
    if (!r) serial_files_changed = true;
    return r;
}

int folder_create(const char *path) {
    int r = f_mkdir(path);
    if (!r) serial_files_changed = true;
    return r;
}

static int next_entry() {
    int r;
    do r = f_readdir(&dir, &entry);
    while (r == FR_OK && entry.fname[0] && (entry.fattrib & (AM_HID | AM_SYS)));
    return r;
}

static int check_target(const char *path, bool overwrite) {
    static FILINFO info;
    if (in_use(path)) return ERR_IN_USE;
    int r = f_stat(path, &info);
    if (r == FR_NO_FILE) return 0;
    if (r) return r;
    return (info.fattrib & AM_DIR) || !overwrite ? ERR_EXISTS : 0;
}

int upload_open(const char *path, uint32_t size, bool overwrite) {
    int r;
    close_all();
    if (strlen(path) >= sizeof write_path) return ERR_REQUEST;
    if ((r = check_target(path, overwrite))) return r;
    strcpy(write_path, path);
    write_size = size;
    write_pos = 0;
    if ((r = f_open(&file, TMP_FILE, FA_WRITE | FA_CREATE_ALWAYS))) return r;
    writing = true;
    return 0;
}

int upload_write(const uint8_t *p, int len) {
    UINT n;
    int r = f_write(&file, p, len, &n);
    if (r) return r;
    if (n != len) return ERR_FULL;
    write_pos += n;
    return 0;
}

int upload_finish(uint32_t crc, uint32_t time, bool overwrite) {
    static uint8_t buf[BLOCK];
    static FILINFO info;
    UINT n;
    if (write_pos != write_size) return ERR_REQUEST;
    writing = false;
    int r = f_close(&file);
    if (!r) r = f_open(&file, TMP_FILE, FA_READ);
    if (!r) {                   // what is on the card now?
        uint32_t c = 0, total = 0;
        do {
            if ((r = f_read(&file, buf, BLOCK, &n))) break;
            c = crc32(c, buf, n);
            total += n;
        } while (n == BLOCK);
        f_close(&file);
        if (!r && (c != crc || total != write_size)) r = ERR_CHECK;
    }
    if (!r) r = check_target(write_path, overwrite);
    if (!r && (r = f_unlink(write_path)) == FR_NO_FILE) r = 0;
    if (!r) r = f_rename(TMP_FILE, write_path);
    if (r) {
        f_unlink(TMP_FILE);
        return r;
    }
    info.fdate = time >> 16;
    info.ftime = time;
    f_utime(write_path, &info);
    serial_files_changed = true;
    return 0;
}

// ---- control

// The buttons that the PC presses in the menu. The time of a step starts when somebody looks at it, so that none is lost
// while the firmware is busy, and none counts twice.
uint32_t joy_remote() {
    static uint32_t start;
    static int current = -1;
    if (script_pos == script_len) {
        current = -1;
        return 0;
    }
    if (current != script_pos) {
        current = script_pos;
        start = time_millis();
    } else if (time_millis() - start >= get(script + script_pos + 2, 2)) {
        script_pos += 4;
        return joy_remote();
    }
    return get(script + script_pos, 2);
}

// The text layer off, without letting the game run
static void hide_text() {
    played = true;
    reg_textdisp = 0x02000000;
}

static bool run_frames(int frames) {
    uint32_t t = time_millis();
    if (!frames) return true;
    reg_state_run = frames;
    while (!(reg_state_ctrl & 2))
        if (time_millis() - t > frames * 20 + 200) {
            nes_pause(1);
            return false;
        }
    return true;
}

// The picture from pixel p on: color, or color + 0x40 and the number of repeats - 3
static int picture(int p, uint8_t *d) {
    uint8_t *start = d;
    while (p < PIXELS && d - start < BLOCK - 1) {
        int c = NES_PICTURE[p], n = 1;
        while (n < 258 && p + n < PIXELS && NES_PICTURE[p + n] == c) n++;
        p += n;
        if (n < 3)
            while (n--) *d++ = c;
        else {
            *d++ = c | 0x40;
            *d++ = n - 3;
        }
    }
    return d - start;
}

static int control(char type, uint8_t *p, int len, uint8_t *d) {
    static uint32_t ram[512];
    int n;
    switch (type) {
    case 'T':                   // text on the screen: visible, 28 lines of 32 characters
        d[0] = overlay_status() && !played;
        memcpy(d + 1, saved, SCREEN_SIZE);
        tx_len = 1 + SCREEN_SIZE;
        return 0;
    case 'J':                   // buttons for the menu, pressed after the session
        if (len & 3) return ERR_REQUEST;
        memcpy(script, p, len);
        script_pos = 0;
        script_len = len;
        return 0;
    case 'O':                   // start a game after the session
    case 'o':                   // the same without a save file: nothing is read from /saves or written there
        if (len < 2 || len >= sizeof serial_load || p[0] != '/' || CORE_ID != 1) return ERR_REQUEST;
        if ((n = f_stat((char *)p, &entry))) return n;
        strcpy(serial_load, (char *)p);
        serial_test = type == 'o';
        playback_armed = false;
        return 0;
    case 'B':                   // play a .btn file after the session: 1 = again and again, path of the file, 0, path of the game
        if (len < 6 || CORE_ID != 1) return ERR_REQUEST;
        n = 1 + strlen((char *)p + 1) + 1;
        if (n >= len || p[1] != '/' || p[n] != '/' || len - n >= sizeof serial_load) return ERR_REQUEST;
        if (fpga_build() < FPGA_PLAYBACK) return ERR_FPGA;
        if ((n = f_stat((char *)p + n, &entry))) return n;
        if (playback_load((char *)p + 1, p[0])) return ERR_CHECK;
        strcpy(serial_load, (char *)p + 1 + strlen((char *)p + 1) + 1);
        serial_test = true;
        return 0;
    case 'Z':                   // reset the system after the session
        reset = true;
        return 0;
    }

    if (!fpga_build()) return ERR_FPGA;
    if (!core_running) return ERR_NO_GAME;
    if (!(reg_state_ctrl & 2)) return ERR_CRASHED;
    switch (type) {
    case 'F':                   // picture from a pixel on
        if (len != 4) return ERR_REQUEST;
        tx_len = picture(get(p, 4), d);
        return 0;
    case 'K':                   // run: buttons for both controllers, frames, 1: reply with a CRC of the work RAM for each frame
        if (len != 7 || (p[6] && get(p + 4, 2) > BLOCK / 4)) return ERR_REQUEST;
        hide_text();
        reg_state_joy = get(p, 4);
        n = get(p + 4, 2);
        if (!p[6]) return run_frames(n) ? 0 : ERR_CRASHED;
        for (; n; n--) {
            if (!run_frames(1)) return ERR_CRASHED;
            for (int i = 0; i < 512; i++)
                ram[i] = ((volatile uint32_t *)0x580000)[i];
            put(d + tx_len, crc32(0, (uint8_t *)ram, sizeof ram), 4);
            tx_len += 4;
        }
        return 0;
    case 'D':                   // save state: address and size of both parts, to be read with 'm'
        if (!nes_state_possible()) return ERR_MAPPER;
        if ((n = nes_state_capture()) < 0) return ERR_CRASHED;
        put(d, (uint32_t)&nes_state, 4);
        put(d + 4, nes_state_size(), 4);
        put(d + 8, (uint32_t)nes_state_ext, 4);
        put(d + 12, n, 4);
        tx_len = 16;
        return 0;
    case 'm': {                 // memory: address, size
        uint32_t a = len == 6 ? get(p, 4) : 1;
        n = get(p + 4, 2);
        if ((a | n) & 3 || n > BLOCK || a + n > 0x780000) return ERR_REQUEST;
        for (int i = 0; i < n; i += 4)
            put(d + i, *(volatile uint32_t *)(a + i), 4);
        tx_len = n;
        return 0;
    }
    }
    return ERR_REQUEST;
}

// Carry out the request in rx. Data for the reply goes to d. Return the status
static int request(char type, uint8_t *p, int len, uint8_t *d) {
    UINT n;
    int r;
    p[len] = 0;                 // names are the last thing in a request. The CRC was checked already
    char *name = (char *)p;
    switch (type) {
    case 'I':                   // information: version, core, running game, build tag
        d[0] = SERIAL_VERSION;
        d[1] = CORE_ID;
        d[2] = core_running ? 1 + nes_test_mode : 0;
        strcpy((char *)d + 3, build_tag);
        tx_len = 4 + strlen(build_tag);
        put(d + tx_len, fpga_build(), 2);
        tx_len += 2;
        return 0;
    case 'L':                   // list a folder
        close_all();
        if ((r = f_opendir(&dir, name))) return r;
        listing = true;
        if ((r = next_entry())) return r;
        // fall through
    case 'l':                   // more of it. An empty reply is the end
        if (!listing) return ERR_REQUEST;
        while (entry.fname[0]) {
            int l = strlen(entry.fname) + 1;
            if (tx_len + 9 + l > BLOCK) return 0;
            d = tx + 6 + tx_len;
            d[0] = entry.fattrib;
            put(d + 1, entry.fsize, 4);
            put(d + 5, entry.ftime, 2);
            put(d + 7, entry.fdate, 2);
            strcpy((char *)d + 9, entry.fname);
            tx_len += 9 + l;
            if ((r = next_entry())) return r;
        }
        return 0;
    case 'G':                   // open a file to read. Reply: size, time
        close_all();
        if ((r = f_stat(name, &entry)) || (r = f_open(&file, name, FA_READ))) return r;
        reading = true;
        put(d, entry.fsize, 4);
        put(d + 4, entry.ftime, 2);
        put(d + 6, entry.fdate, 2);
        tx_len = 8;
        return 0;
    case 'g':                   // read a block at an offset
        if (!reading || len != 4) return ERR_REQUEST;
        if ((r = f_lseek(&file, get(p, 4)))) return r;
        r = f_read(&file, d, BLOCK, &n);
        tx_len = r ? 0 : n;
        return r;
    case 'P':                   // open a file to write: size, overwrite, name
        if (len < 6) return ERR_REQUEST;
        return upload_open(name + 5, get(p, 4), p[4]);
    case 'p':                   // write a block: offset, data
        if (!writing || len < 4 || get(p, 4) != write_pos || write_pos + len - 4 > write_size) return ERR_REQUEST;
        return upload_write(p + 4, len - 4);
    case 'C':                   // finish the file: CRC-32, time, overwrite
        if (!writing || len != 9) return ERR_REQUEST;
        return upload_finish(get(p, 4), get(p + 4, 4), p[8]);
    case 'M':                   // create a folder
        return folder_create(name);
    case 'U':                   // delete a file or an empty folder
        close_all();
        return file_delete(name);
    case 'V':                   // rename or move: old path, 0, new path
        close_all();
        n = strlen(name) + 1;
        if (n >= len) return ERR_REQUEST;
        return file_move(name, name + n);
    case 'X':                   // goodbye. Data 1: the NES stays frozen, 2: it runs, without: as before
        return 0;
    }
    return control(type, p, len, d);
}

static void session(bool typed) {
    bool hold = reg_state_ctrl == 3 && !overlay_status() && CORE_ID == 1;    // frozen by the last session
    int last = -1;              // sequence number of the last request
    char type = 0;

    played = reset = false;
    uart_quiet = true;
    nes_pause(1);
    screen_save(saved);
    status("Connected to PC");
    sd_init();                  // the card may have been changed
    f_mount(&fs, "", 0);
    nes_backup_save();          // so that the PC gets the newest save

    if (typed) {                // commands from a terminal program, until "exit" or until tools/nestang.py starts
        hold = false;
        typed = !terminal();
        close_all();
    }
    if (!typed) {
        tx[5] = SERIAL_VERSION;
        send('H', 0, 1);
    }
    while (!typed && type != 'X') {
        int len = receive(3000);
        if (len == -1) {
            hold = false;
            break;
        }
        if (len == -3) {        // the last one was stopped in the middle
            close_all();
            last = -1;
            tx[5] = SERIAL_VERSION;
            send('H', 0, 1);
            continue;
        }
        if (len == -2) {
            while (receive_byte(20) >= 0) {}
            uint8_t t[16];
            memcpy(t, tx, 16);  // keep the last reply
            send('N', 0, 0);
            memcpy(tx, t, 16);
            continue;
        }
        if (rx[1] != last) {
            type = rx[0];
            last = rx[1];
            if (type == 'X' && len == 1) hold = rx[4] == 1;
            tx_len = 0;
            tx[5] = request(type, rx + 4, len, tx + 6);
            if (tx[5]) tx_len = 0;
        }
        send('R', last, tx_len + 1);
    }

    close_all();
    screen_restore(saved);
    if (fpga_build()) reg_state_joy = 0;
    if (played) _overlay_status = 0;
    if (!hold) nes_pause(overlay_status());
    uart_quiet = false;
    uart_printf("PC disconnected\n");
    if (reset) {
        nes_backup_save();
        reg_sys_reset = 1;
        for (;;) {}
    }
}

void serial_poll() {
    static bool text;           // something else was sent before Enter: not a person at a terminal
    if (script_pos != script_len) return;
    int c = reg_uart_data;
    if (c < 0) return;
    if (c == SERIAL_WAKE || (c == '\r' && !text)) session(c == '\r');
    text = c != '\r' && c != '\n' && c != SERIAL_WAKE;
}
