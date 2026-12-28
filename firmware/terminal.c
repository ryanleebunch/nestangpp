// Typed commands and Y-modem over the serial port, for any terminal program (115200 baud, 8N1). Nothing of ours is needed on
// the PC. The Enter key starts it, see serial_poll(). The game stands still until "exit", B on a controller, or 2 minutes
// without a key.
//
// Y-modem (Chuck Forsberg, 1985): blocks of 128 or 1024 bytes with a number and a CRC-16. The first block of each file, number 0,
// has its name and size, and an empty name is the end. The receiver answers each block, and the sender waits for that. So
// nothing arrives while the SD card is busy, which matters because the UART holds only one received byte.

#include <stdbool.h>
#include "picorv32.h"
#include "fatfs/ff.h"
#include "firmware.h"
#include "serial.h"

#define SOH  1
#define STX  2
#define CTRL_C 3
#define EOT  4
#define ACK  6
#define BS   8
#define NAK  0x15
#define CAN  0x18
#define ESC  0x1b

#define IDLE_MS     120000      // without a key
#define START_MS    120000      // for the user to start the transfer in the terminal program
#define TRIES       10

// Results besides those of FatFs and serial.h
#define Y_CANCELLED 200
#define Y_LOST      201
#define Y_NO_SIZE   202
#define Y_NAME      203

static uint8_t block[1024 + 5];
static FIL source;
static DIR folder;
static FILINFO info;

static void out(const char *s) {
    for (; *s; s++) {
        if (*s == '\n') reg_uart_data = '\r';
        reg_uart_data = (uint8_t)*s;
    }
}

static void out_number(uint32_t v, int width) {     // 1,234,567, right-aligned
    char s[16];
    int i = 15, digits = 0;
    s[15] = 0;
    do {
        if (digits && digits % 3 == 0) s[--i] = ',';
        s[--i] = '0' + v % 10;
        digits++;
    } while (v /= 10);
    for (int n = 15 - i; n < width; n++) reg_uart_data = ' ';
    out(s + i);
}

static const char *error_text(int e) {
    switch (e) {
    case 1: case 2: case 3: return "the SD card does not work, or there is none";
    case 4: return "no such file";
    case 5: return "no such folder";
    case 6: return "not a possible name";
    case 7: return "not possible. Is the folder empty, or is the card full?";
    case 8: return "exists already";
    case 10: return "the card is write-protected";
    case 13: return "the card is not formatted as FAT32";
    case ERR_REQUEST: return "not possible";
    case ERR_CHECK: return "the file on the card is damaged, so it was not kept";
    case ERR_IN_USE: return "this belongs to the running game. Load another game first";
    case ERR_EXISTS: return "exists already. \"receive -f\" replaces files";
    case ERR_FULL: return "the card is full";
    case Y_CANCELLED: return "cancelled";
    case Y_LOST: return "no answer from the PC";
    case Y_NO_SIZE: return "the PC did not send the size of the file. Is it set to Y-modem?";
    case Y_NAME: return "the name is too long or empty";
    }
    return "SD card error";
}

static void out_error(const char *path, int e) {
    out(path); out(": "); out(error_text(e)); out("\n");
}

// ---- Y-modem

static uint16_t crc16(const uint8_t *p, int n) {    // polynomial 0x1021
    static const uint16_t t[16] = {
        0x0000, 0x1021, 0x2042, 0x3063, 0x4084, 0x50a5, 0x60c6, 0x70e7, 0x8108, 0x9129, 0xa14a, 0xb16b, 0xc18c, 0xd1ad, 0xe1ce, 0xf1ef };
    uint16_t c = 0;
    while (n--) {
        c = (uint16_t)(c << 4) ^ t[c >> 12 ^ *p >> 4];
        c = (uint16_t)(c << 4) ^ t[c >> 12 ^ (*p++ & 15)];
    }
    return c;
}

static void purge() {           // until the PC is silent
    while (receive_byte(50) >= 0) {}
}

static void cancel() {
    purge();
    for (int i = 0; i < 8; i++) reg_uart_data = CAN;
    for (int i = 0; i < 10; i++) reg_uart_data = BS;    // so that they do not stay on the screen
    purge();
}

// Receive a block. Return the size of its data (it starts at block + 2), 0: end of the file, -1: silence, -2: damaged, -3: cancelled
static int get_block(int ms, bool may_type) {
    int c = receive_byte(ms), size;
    if (c < 0) return -1;
    if (c == EOT) return 0;
    if (c == CAN) return receive_byte(1000) == CAN ? -3 : -2;
    if (c == CTRL_C && may_type) return -3;
    if (c != SOH && c != STX) return -2;
    size = c == SOH ? 128 : 1024;
    for (int i = 0; i < size + 4; i++) {
        if ((c = receive_byte(1000)) < 0) return -2;
        block[i] = c;
    }
    if ((block[0] ^ block[1]) != 0xff || crc16(block + 2, size + 2)) return -2;
    return size;
}

// The next block of the PC with the number `seq`. Before the first block of a file, `ask` is 'C', which also asks for CRCs. Later
// it is NAK. With start_ms the user still has to start the transfer. Return as above
static int next_block(uint8_t seq, int ask, int start_ms) {
    uint32_t t = time_millis();
    for (int errors = 0;;) {
        int n = get_block(ask == 'C' ? 1000 : 10000, start_ms > 0);
        if (n == 0 || n == -3) return n;
        if (n > 0 && block[0] == seq) return n;
        if (n > 0 && block[0] == (uint8_t)(seq - 1)) {      // our answer was lost
            reg_uart_data = ACK;
            if (ask == 'C') reg_uart_data = 'C';
            if (++errors > TRIES) return -1;
            continue;
        }
        if (n != -1) purge();
        if (start_ms ? time_millis() - t > start_ms : ++errors > TRIES) return -1;
        reg_uart_data = ask;
    }
}

static uint32_t number(const char **p, int base) {
    uint32_t v = 0;
    while (**p >= '0' && **p < '0' + base) v = v * base + *(*p)++ - '0';
    return v;
}

// Seconds since 1970 to the date and time of FatFs. 0 (unknown) is January 1 2026
static uint32_t fat_time(uint32_t s) {
    static const uint8_t days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (s < 315532800) s = 1767225600;
    uint32_t d = s / 86400, y = 1970, m = 0, n;
    s %= 86400;
    while (d >= (n = y % 4 ? 365 : 366)) d -= n, y++;
    while (d >= (n = days[m] + (m == 1 && y % 4 == 0))) d -= n, m++;
    return (y - 1980) << 25 | (m + 1) << 21 | (d + 1) << 16 | s / 3600 << 11 | s % 3600 / 60 << 5 | s % 60 / 2;
}

// The path in `to` of a file with the name from a header. The PC may send a path, and characters that FAT does not have
static bool target_path(char *to, const char *dir, const char *name) {
    const char *p = name;
    for (; *p; p++)
        if (*p == '/' || *p == '\\') name = p + 1;
    int n = strlen(dir);
    if (!*name || n + strlen(name) + 2 > 250) return false;
    strcpy(to, dir);
    if (to[n - 1] != '/') to[n++] = '/';
    for (; *name; name++) {
        uint8_t c = *name;
        if (c >= 0x80 && c < 0xc0) continue;        // UTF-8: one "_" for each character
        to[n++] = c < 32 || c >= 0x7f || strchr(":*?\"<>|", c) ? '_' : c;
    }
    to[n] = 0;
    return true;
}

// Receive files until the PC has no more. Return 0 or an error. `path` is the file it is about, or empty
static int y_receive(const char *dir, bool overwrite, char *path, int *files, uint32_t *bytes) {
    path[0] = 0;
    reg_uart_data = 'C';
    for (;;) {
        // The header. The end of the last file comes again if our answer was lost
        int n = next_block(0, 'C', *files ? 0 : START_MS);
        if (n == 0) {
            reg_uart_data = ACK;
            reg_uart_data = 'C';
            continue;
        }
        if (n < 0) return n == -3 ? Y_CANCELLED : Y_LOST;
        block[2 + n] = 0;
        const char *p = (char *)block + 2;
        if (!*p) {
            reg_uart_data = ACK;
            return 0;
        }
        if (!target_path(path, dir, p)) return Y_NAME;
        p += strlen(p) + 1;
        if (p - (char *)block >= n + 2) return Y_NAME;          // sb cuts off everything after about 125 characters
        if (*p < '0' || *p > '9') return Y_NO_SIZE;
        uint32_t size = number(&p, 10), pos = 0, crc = 0;
        if (*p == ' ') p++;
        uint32_t time = fat_time(number(&p, 8));
        int r = upload_open(path, size, overwrite);
        if (r) return r;
        reg_uart_data = ACK;
        reg_uart_data = 'C';

        int ask = 'C';          // until the first block has come
        uint8_t seq = 1;
        for (;;) {
            n = next_block(seq, ask, 0);
            if (n < 0) return n == -3 ? Y_CANCELLED : Y_LOST;
            if (n == 0) {
                if (pos == size) break;
                reg_uart_data = NAK;        // a damaged byte that looks like the end
                if (++r > TRIES) return Y_LOST;
                continue;
            }
            if (n > size - pos) n = size - pos;     // the last block is filled up
            if (n) {
                int e = upload_write(block + 2, n);
                if (e) return e;
            }
            crc = crc32(crc, block + 2, n);
            pos += n;
            seq++;
            ask = NAK;
            reg_uart_data = ACK;
        }
        if ((r = upload_finish(crc, time, overwrite))) return r;
        ++*files;
        *bytes += size;
        path[0] = 0;
        reg_uart_data = ACK;
        reg_uart_data = 'C';
    }
}

// Send a block and wait for the answer. The data is in block + 3 already. The PC has all files before the `last` one, and rb may
// end before we see its answer
static int put_block(uint8_t seq, int size, bool last) {
    block[0] = size == 128 ? SOH : STX;
    block[1] = seq;
    block[2] = ~seq;
    uint16_t c = crc16(block + 3, size);
    uint8_t end[2] = {c >> 8, c};
    for (int i = 0; i < TRIES; i++) {
        for (int j = 0; j < size + 3; j++) reg_uart_data = block[j];
        reg_uart_data = end[0];
        reg_uart_data = end[1];
        uint32_t t = time_millis();
        for (;;) {
            int a = receive_byte(last ? 2000 : 10000);
            if (a == ACK || (a < 0 && last)) return 0;
            if (a == CAN && receive_byte(1000) == CAN) return Y_CANCELLED;
            // A 'C' right after the block was sent before it
            if (a < 0 || a == NAK || (a == 'C' && time_millis() - t > 500)) break;
        }
        purge();
    }
    return Y_LOST;
}

static int wait_start(int ms) {     // until the PC asks for the next file or its first block
    uint32_t t = time_millis();
    while (time_millis() - t < ms) {
        int c = receive_byte(1000);
        if (c == 'C') {
            delay(30);          // rb throws away what comes at once
            return 0;
        }
        if (c == CTRL_C || (c == CAN && receive_byte(1000) == CAN)) return Y_CANCELLED;
    }
    return Y_LOST;
}

static int y_send_file(const char *path, uint32_t size) {
    UINT n;
    int r;
    char s[12], *p = s + 11;
    uint8_t seq = 1;
    const char *name = strrchr(path, '/') + 1;
    memset(block, 0, sizeof block);
    strcpy((char *)block + 3, name);
    *p = 0;
    uint32_t v = size;
    do *--p = '0' + v % 10; while (v /= 10);
    int len = strlen(name) + 1;
    strcpy((char *)block + 3 + len, p);
    if ((r = f_open(&source, path, FA_READ))) return r;
    r = put_block(0, len + strlen(p) < 128 ? 128 : 1024, false);
    if (!r) r = wait_start(10000);
    while (!r && size) {
        if ((r = f_read(&source, block + 3, 1024, &n))) break;
        if (n != 1024 && n != size) { r = 1; break; }
        size -= n;
        int full = n <= 128 ? 128 : 1024;
        memset(block + 3 + n, 0x1a, full - n);
        r = put_block(seq++, full, false);
    }
    f_close(&source);
    for (int i = 0; !r; i++) {
        if (i == TRIES) return Y_LOST;
        reg_uart_data = EOT;
        int a = receive_byte(10000);
        if (a == ACK) break;
        if (a == CAN && receive_byte(1000) == CAN) return Y_CANCELLED;
    }
    return r;
}

static int y_send_end() {
    int r = wait_start(10000);
    if (r) return r;
    memset(block + 3, 0, 128);
    return put_block(0, 128, true);
}

// ---- commands

static bool confirmed(const char *what, const char *path) {
    out(what); out(path); out(" ? (y/n) ");
    int c;
    while ((c = receive_byte(30000)) == '\n') {}       // some terminals send it after Enter
    out(c == 'y' || c == 'Y' ? "y\n" : "n\n");
    return c == 'y' || c == 'Y';
}

static void done(int files, uint32_t bytes) {
    delay(500);                 // the program for the transfer has to end first
    purge();
    out("\n");
    out_number(files, 0); out(files == 1 ? " file, " : " files, "); out_number(bytes, 0); out(" bytes\n");
}

static void cmd_help() {
    out("\nThe game stands still while you type commands here.\n\n"
        "  ls [FOLDER]           list a folder\n"
        "  receive FOLDER        copy files from the PC to a folder of the card.\n"
        "                        Then send them with Y-modem in your terminal program\n"
        "  receive -f FOLDER     the same, and replace files that exist\n"
        "  send FILE             copy a file from the card to the PC. Then receive it\n"
        "                        with Y-modem in your terminal program\n"
        "  send FOLDER           the same with all files in a folder\n"
        "  delete PATH           delete a file or an empty folder. Asks first\n"
        "  rename OLD NEW        rename or move a file or folder\n"
        "  mkdir FOLDER          make a folder\n"
        "  exit                  let the game go on. B on a controller does the same\n\n"
        "Use quotes for rename if there are spaces: rename \"/a b.nes\" /games/ab.nes\n"
        "Games go to /games, saves to /saves. Ctrl-C stops a transfer before it starts.\n");
}

static void cmd_ls(const char *path) {
    int r = f_opendir(&folder, path), files = 0, folders = 0;
    if (r) { out_error(path, r); return; }
    while (!(r = f_readdir(&folder, &info)) && info.fname[0]) {
        if (info.fattrib & (AM_HID | AM_SYS)) continue;
        if (info.fattrib & AM_DIR) folders++; else files++;
        if (info.fattrib & AM_DIR) out("     <folder>");
        else out_number(info.fsize, 13);
        out("  "); out(info.fname); out("\n");
        if (reg_uart_data == CTRL_C) break;
    }
    f_closedir(&folder);
    if (r) out_error(path, r);
    out_number(files, 0); out(" files, "); out_number(folders, 0); out(" folders\n");
}

static bool is_folder(const char *path, int *r) {
    if (!strcmp(path, "/")) return !(*r = 0);
    *r = f_stat(path, &info);
    return !*r && info.fattrib & AM_DIR;
}

static void cmd_receive(const char *dir, bool overwrite) {
    char path[256];
    int r, files = 0;
    uint32_t bytes = 0;
    if (!is_folder(dir, &r)) { out_error(dir, 5); return; }
    out("Now send the files with Y-modem in your terminal program. Ctrl-C to stop\n");
    r = y_receive(dir, overwrite, path, &files, &bytes);
    if (r) {
        upload_cancel();
        cancel();
    }
    done(files, bytes);
    if (r) out_error(path[0] ? path : "Stopped", r);
}

static void cmd_send(const char *path) {
    char name[256];
    int r, files = 0;
    uint32_t bytes = 0;
    bool all = is_folder(path, &r);
    if (r) { out_error(path, r); return; }
    if (all && (r = f_opendir(&folder, path))) { out_error(path, r); return; }
    if (!all) strcpy(name, path);
    out("Now receive with Y-modem in your terminal program. Ctrl-C to stop\n");
    r = wait_start(START_MS);
    while (!r) {
        if (all) {
            do r = f_readdir(&folder, &info);
            while (!r && info.fname[0] && info.fattrib & (AM_HID | AM_SYS | AM_DIR));
            if (r || !info.fname[0]) break;
            int n = strlen(path);
            if (n + strlen(info.fname) + 2 > sizeof name) continue;
            strcpy(name, path);
            if (name[n - 1] != '/') name[n++] = '/';
            strcpy(name + n, info.fname);
            if (files && (r = wait_start(10000))) break;
        }
        uint32_t size = info.fsize;
        if ((r = y_send_file(name, size))) break;
        files++;
        bytes += size;
        if (!all) break;
    }
    if (all) f_closedir(&folder);
    if (!r) r = files ? y_send_end() : 4;
    if (r) cancel();
    done(files, bytes);
    if (r) out_error("Stopped", r);
}

// A word, or something in quotes, or with `rest` everything to the end. A path gets a "/" in front. False: missing or too long
static bool argument(char **p, char *to, bool rest) {
    char *s = *p, *e;
    while (*s == ' ') s++;
    if (*s == '"') {
        for (e = ++s; *e && *e != '"'; e++) {}
        *p = *e ? e + 1 : e;
    } else {
        e = s;
        while (*e && (rest || *e != ' ')) e++;
        *p = e;
        while (e > s && e[-1] == ' ') e--;
    }
    int n = e - s;
    if (n == 0 || n > 250) return false;
    if (*s != '/') *to++ = '/';
    memcpy(to, s, n);
    to[n] = 0;
    if (n > 1 && to[n - 1] == '/') to[n - 1] = 0;
    return true;
}

// Return false for "exit"
static bool command(char *line) {
    char a[256], b[256], *p = line;
    while (*p == ' ') p++;
    char *word = p;
    while (*p && *p != ' ') p++;
    if (*p) *p++ = 0;
    while (*p == ' ') p++;
    int r;
    if (!*word) return true;
    if (!strcasecmp(word, "exit") || !strcasecmp(word, "quit")) return false;
    if (!strcasecmp(word, "help") || !strcmp(word, "?")) { cmd_help(); return true; }
    if (!strcasecmp(word, "ls") || !strcasecmp(word, "dir")) {
        if (!argument(&p, a, true)) strcpy(a, "/");
        cmd_ls(a);
        return true;
    }
    if (!strcasecmp(word, "receive")) {
        bool overwrite = p[0] == '-' && p[1] == 'f' && p[2] == ' ';
        if (overwrite) p += 3;
        if (argument(&p, a, true)) { cmd_receive(a, overwrite); return true; }
    } else if (!strcasecmp(word, "send")) {
        if (argument(&p, a, true)) { cmd_send(a); return true; }
    } else if (!strcasecmp(word, "mkdir")) {
        if (argument(&p, a, true)) {
            if ((r = folder_create(a))) out_error(a, r); else out("Done\n");
            return true;
        }
    } else if (!strcasecmp(word, "delete")) {
        if (argument(&p, a, true)) {
            is_folder(a, &r);           // does it exist?
            if (r) out_error(a, r);
            else if (confirmed("Delete ", a)) {
                if ((r = file_delete(a))) out_error(a, r); else out("Deleted\n");
            }
            return true;
        }
    } else if (!strcasecmp(word, "rename")) {
        if (argument(&p, a, false) && argument(&p, b, false)) {
            while (*p == ' ') p++;
            if (!*p) {
                if ((r = file_move(a, b))) out_error(a, r); else out("Done\n");
                return true;
            }
        }
    } else {
        out("Unknown command. Type help\n");
        return true;
    }
    out("Something is missing or too much. Type help\n");
    return true;
}

// Read a line. Received characters are shown while nothing arrives, one per ms: a pasted text comes without a pause, and writing
// can take as long as the next character. Return its length, -1: B on a controller or no key for a long time, -2: tools/nestang.py
static int read_line(char *line, int size) {
    static char echo[1024];
    int len = 0, from = 0, to = 0, skip = 0;
    uint32_t key = time_millis(), shown = key;
    for (;;) {
        int c = reg_uart_data;
        uint32_t t = time_millis();
        if (c < 0) {
            if (from != to && t != shown && t - key > 1) {
                reg_uart_data = echo[from];
                from = (from + 1) % sizeof echo;
                shown = t;
            }
            if (t - key > IDLE_MS) return -1;
            if (reg_joystick & 0x02020202) {        // the game must not see it
                while (reg_joystick & 0x02020202) {}
                return -1;
            }
            continue;
        }
        key = t;
        if (c == SERIAL_WAKE) return -2;
        if (skip) {                     // cursor keys and the like: ESC [ x
            skip = skip == 2 && (c == '[' || c == 'O');
            continue;
        }
        if (c == ESC) { skip = 2; continue; }
        if (c == '\r') break;
        const char *s = 0;
        char one[2] = {(char)c, 0};
        if (c == BS || c == 0x7f) {
            if (len) len--, s = "\b \b";
        } else if (c == CTRL_C) {
            len = 0;
            break;
        } else if (c >= 32 && len < size - 1) line[len++] = c, s = one;
        for (; s && *s && (to + 1) % (int)sizeof echo != from; s++) {
            echo[to] = *s;
            to = (to + 1) % sizeof echo;
        }
    }
    for (; from != to; from = (from + 1) % sizeof echo) reg_uart_data = echo[from];
    line[len] = 0;
    return len;
}

bool terminal() {
    static char line[600];
    int n;
    out("\n\nNESTang++, firmware build "); out(build_tag); out("\nType help, or exit\n");
    do {
        out("> ");
        n = read_line(line, sizeof line);
        if (n == -2) return true;
        out("\n");
    } while (n >= 0 && command(line));
    out("The game goes on. Enter starts this again\n");
    return false;
}
