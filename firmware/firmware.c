// Simple firmware for Tang cores
// nand2mario, 2024.1
//
// Needs xpack-gcc risc-v gcc: https://github.com/xpack-dev-tools/riscv-none-elf-gcc-xpack/releases/
// Use build.bat to build. Then burn firmware.bin to SPI flash address 0x500000 with Gowin programmer.

#include <stdbool.h>
#include "fcs.h"
#include "picorv32.h"
#include "fatfs/ff.h"
#include "firmware.h"
#include "playback.h"

uint32_t CORE_ID;
#define CORE_NES 1
#define CORE_SNES 2
#define CORE_GBA 3
#define CORE_MD 4

#define OPTION_FILE "/snestang.ini"
#define OPTION_INVALID 2

#define OPTION_OSD_KEY_SELECT_START 1
#define OPTION_OSD_KEY_SELECT_RIGHT 2

// SNES BSRAM is mapped at address 7MB 
volatile uint8_t *SNES_BSRAM = (volatile uint8_t *)0x07000000;

int option_osd_key = OPTION_OSD_KEY_SELECT_RIGHT;
#define OSD_KEY_CODE (option_osd_key == OPTION_OSD_KEY_SELECT_START ? 0xC : 0x84)
bool option_backup_bsram = true;

bool core_running;

int core_backup_size;
bool core_backup_valid;		// whether it is okay to save
char core_backup_name[256];
uint16_t snes_bsram_crc16;
uint32_t core_backup_time;

// NES battery saves
#define NES_BACKUP_SIZE 8192
#define NES_CARTRAM ((volatile uint32_t *)0x700000)
uint32_t nes_backup_buf[NES_BACKUP_SIZE/4];     // what is in the save file
uint32_t nes_backup_new[NES_BACKUP_SIZE/4];     // what is being written
bool nes_backup_failed;
static int slot_last;           // slot for save states that was used last in this game, or -1
bool nes_test_mode;             // started by a test on the PC: do not use /saves

// NES save states. Change NES_STATE_VERSION when this struct or the order of the scan chain changes.
#define NES_STATE_MAGIC   0x5353454e            // "NESS"
#define NES_STATE_VERSION 1
#define NES_STATE_MAX_BITS 1024                  // in struct nes_state. The rest is in nes_state_ext
// NES memory as seen by the RISC-V. Only while the NES is frozen, except NES_CARTRAM
#define NES_PRGROM  ((volatile uint32_t *)0x200000)
#define NES_CHRRAM  ((volatile uint32_t *)0x400000)     // also CHR ROM
#define NES_VRAM    ((volatile uint32_t *)0x500000)
#define NES_RAM     ((volatile uint32_t *)0x580000)
#define NES_OAM     ((volatile uint32_t *)0x704000)     // one byte per word
#define NES_PALETTE ((volatile uint32_t *)0x704400)     // one byte per word
struct nes_state {
    uint32_t magic, version, size;
    uint32_t rom_sum, mapper;
    uint32_t chain_bits;
    uint32_t reserved[2];
    uint32_t chain[NES_STATE_MAX_BITS/32];
    uint32_t oam[64], palette[8];
    uint32_t ram[512], vram[512], chr[2048], cartram[2048];
    uint32_t sum;                               // of everything above
} nes_state;
// Only for games that need more. In the file it follows nes_state: chain, contents of nes_state_regions(), sum
#define NES_STATE_EXT_CHAIN 32                  // words
uint32_t nes_state_ext[NES_STATE_EXT_CHAIN + (1024 + 65536)/4 + 1];
uint32_t nes_rom_sum;
bool nes_rom_four_screen;
int nes_rom_mapper;
static uint8_t nes_rom_header[16] __attribute__((aligned(4)));     // as the core gets it, see nes_fix_header()

const int GBA_BACKUP_NONE = 0;
const int GBA_BACKUP_FLASH512K = 1;
const int GBA_BACKUP_FLASH1M = 2;
const int GBA_BACKUP_SRAM = 3;
const int GBA_BACKUP_EEPROM = 4;     // EEPROM with size auto-detected
int gba_backup_type;       // 0: none, 1: auto detected from rom content
bool gba_bios_loaded;
bool gba_missing_bios_warned;

// Pictures: 256x240, one byte per pixel (color 0-63)
#define PICTURE_SIZE (256 * 240)
// BMP with 64 colors. The pixels must follow the colors without a gap, or viewers with the GTK library show a black picture.
#define BMP_HEADER (14 + 40 + 64 * 4)
#define BMP_SIZE (BMP_HEADER + PICTURE_SIZE)
static uint32_t bmp_buf[(BMP_SIZE + 3) / 4];      // also for loading games
static uint8_t *const bmp = (uint8_t *)bmp_buf;

// Save states of the FCEUX emulator, see fcs.h. The largest are for MMC5, with 64 KB RAM and a picture
#define FCS_SIZE (160 * 1024)
static uint8_t fcs_file[FCS_SIZE] __attribute__((aligned(4), section(".noinit")));
static uint8_t fcs_buf[FCS_SIZE] __attribute__((aligned(4), section(".noinit")));     // unpacked

char load_fname[1024];
char load_buf[1024];

// return 0: success, 1: no option file found, 2: option file corrupt
int load_option()  {
    FIL f;
    int r = 0;
    char buf[1024];
    char *line, *key, *value;
    if (f_open(&f, OPTION_FILE, FA_READ))
        return 1;
    // XXX: handle escapes and quotes
    while (f_gets(buf, 1024, &f)) {
        line = trimwhitespace(buf);
        if (line[0] == '\0' || line[0] == '[' || line[0] == ';' || line[0] == '#')
            continue;
        // find '='
        char *s = strchr(line, '=');
        if (!s) {
            r = OPTION_INVALID;
            goto load_option_close;
        }
        *s='\0';
        key = trimwhitespace(line);
        value = trimwhitespace(s+1);
        // status("");
        uart_printf("key=%s, value=%s\n", key, value);
        // message("see below",1);

        // now handle all key-value pairs
        if (strcmp(key, "osd_key") == 0) {
            option_osd_key = atoi(value);
            if (option_osd_key <= 0) {
                r = OPTION_INVALID;
                goto load_option_close;
            }
        } else if (strcmp(key, "backup_bsram") == 0) {
            if (strcasecmp(value, "true") == 0)
                option_backup_bsram = true;
            else
                option_backup_bsram = false;
        } else {
            // just ignore unknown keys
        }
    }

load_option_close:
    f_close(&f);
    return r;
}


// return 0: success, 1: cannot save
int save_option() {
    FIL f;
    if (f_open(&f, OPTION_FILE, FA_READ | FA_WRITE | FA_CREATE_ALWAYS)) {
        message("f_open failed",1);
        return 1;
    }
    if (f_puts("osd_key=", &f) < 0) {
        message("f_puts failed",1);
        goto save_options_close;
    }
    if (option_osd_key == OPTION_OSD_KEY_SELECT_START)
        f_puts("1\n", &f);
    else
        f_puts("2\n", &f);
    
    f_puts("backup_bsram=", &f);
    if (option_backup_bsram)
        f_puts("true\n", &f);
    else
        f_puts("false\n", &f);
        
save_options_close:
    f_close(&f);
    // hide snestang.ini in dir list
    f_chmod(OPTION_FILE, AM_HID, AM_HID);
    return 0;
}

void status(char *msg) {
    cursor(0, 27);
    for (int i = 0; i < 32; i++)
        putchar(' ');
    cursor(2, 27);
    print(msg);
}

// show a pop-up message, press any key to discard (caller needs to redraw screen)
// msg: could be multi-line (separate with \n), max 10 lines
// center: whether to center the text
void message(char *msg, int center) {
    // count number of lines and max width
    int w[10], lines=10, maxw = 0;
    int len = strlen(msg);
    char *end = msg + len;
    char *sol = msg;
    for (int i = 0; i < 10; i++) {
        char *eol = strchr(sol, '\n');
        if (eol) { // found \n
            w[i] = min(eol - sol, 26);
            maxw = max(w[i], maxw);
            sol = eol+1;
        } else {
            w[i] = min(end - sol, 26);
            maxw = max(w[i], maxw);
            lines = i+1;
            break;
        }		
    }
    // status("");
    // printf("w=%d, lines=%d", maxw, lines);
    if (overlay_status())
        reg_textdisp = 0x01000000;              // the menu can be see-through, see slot_menu()
    // draw a box 
    int y0 = 14 - ((lines + 2) >> 1);
    int y1 = y0 + lines + 2;
    int x0 = 16 - ((maxw + 2) >> 1);
    int x1 = x0 + maxw + 2;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            cursor(x, y);
            if ((x == x0 || x == x1-1) && (y == y0 || y == y1-1))
                putchar('+');
            else if (x == x0 || x == x1-1)
                putchar('|');
            else if (y == y0 || y == y1-1)
                putchar('-');
            else
                putchar(' ');
        }
    // print text
    char *s = msg;
    for (int i = 0; i < lines; i++) {
        if (center)
            cursor(16-(w[i]>>1), y0+i+1);
        else
            cursor(x0+1, y0+i+1);
        while (*s != '\n' && *s != '\0') {
            putchar(*s);
            s++;
        }
        s++;
    }
    // wait until the buttons are released, and then for any button
    status("Press any button to close");
    delay(300);
    bool released = false;
    for (;;) {
        int joy1, joy2;
        serial_poll();
        joy_get(&joy1, &joy2);
        if (!joy1 && !joy2)
            released = true;
        else if (released)
            break;
    }
    status("");
    delay(300);
}


// Reset of the whole system: press SELECT and DOWN on controller 1, then confirm with B.
// The hardware does the same without asking after 10 seconds, see nestang_top.sv.
int nes_backup_save();

bool reset_buttons(int joy1) {
    return CORE_ID == CORE_NES && (joy1 & 0x24) == 0x24;
}

// Wait for the answer to a question: true for NES B. NES A or no answer for `timeout` ms is no.
// The menu selects with NES A, so a button held a little too long does not count as yes
bool confirm_with_b(int timeout) {
    int joy1, joy2, joy;
    bool released = false;
    int start = time_millis();
    while (time_millis() - start < timeout) {
        serial_poll();
        joy_get(&joy1, &joy2);
        joy = joy1 | joy2;
        if (joy == 0)
            released = true;
        if (released && (joy & 0x101))          // NES A
            return false;
        if (released && (joy & 0x202))          // NES B
            return true;
    }
    return false;
}

static void reset_confirm() {
    static char saved[SCREEN_SIZE];
    int overlay_was = overlay_status();
    int joy1, joy2;

    screen_save(saved);
    clear();
    cursor(7, 10);
    print("Reset the system?");
    cursor(7, 13);
    print("B: confirm reset");
    cursor(7, 15);
    print("A: cancel");
    overlay(1);

    if (confirm_with_b(10000)) {
        clear();
        cursor(3, 12);
        print("The system is being reset");
        int start = time_millis();
        nes_backup_save();                      // a save from the last 10 seconds may not be on the card yet
        while (time_millis() - start < 2000) {}
        reg_sys_reset = 1;
        for (;;) {}
    }

    // back to the game or menu, after the button is released
    do
        joy_get(&joy1, &joy2);
    while (joy1 || joy2);
    delay(20);
    screen_restore(saved);
    overlay(overlay_was);
}

// call often. joy1 is the state of controller 1
void reset_poll(int joy1) {
    if (reset_buttons(joy1))
        reset_confirm();        // returns after all buttons are released
}

FATFS fs;

#define PAGESIZE 22
#define TOPLINE 2
#define PWD_SIZE 1024

char pwd[PWD_SIZE];		// total path length 1023
// one page of file names to display
char file_names[PAGESIZE][256];
int file_dir[PAGESIZE];
int file_sizes[PAGESIZE];
int file_len;		// number of files on this page

// starting from `start`, load `len` file names into file_names, 
// file_dir. 
// *count is set to number of all valid entries and `file_len` is
// set to valid entries on this page.
// return: 0 if successful
int load_dir(char *dir, int start, int len, int *count) {
    DEBUG("load_dir: %s, start=%d, len=%d\n", dir, start, len);
    int cnt = 0;
    DIR d;
    file_len = 0;
    // initiaze sd again to be sure
    int init_ok = 0;
    for (int i = 0; i <= 10; i++)
        if (sd_init() == 0) {
            init_ok = 1;
            break;
        }
    if (!init_ok) return 99;

    if (f_opendir(&d, dir) != 0) {
        return -1;
    }
    // an entry to return to parent dir or main menu 
    int is_root = dir[1] == '\0';
    if (start == 0 && len > 0) {
        if (is_root) {
            strncpy(file_names[0], "<< Return to main menu", 256);
            file_dir[0] = 0;
        } else {
            strncpy(file_names[0], "..", 256);
            file_dir[0] = 1;
        }
        file_len++;
    }
    cnt++;

    // generate all file entries
    FILINFO fno;
    while (f_readdir(&d, &fno) == FR_OK) {
        if (fno.fname[0] == 0)
            break;
        if ((fno.fattrib & AM_HID) || (fno.fattrib & AM_SYS))
             // skip hidden and system files
            continue;
        if (cnt >= start && file_len < len) {
            strncpy(file_names[file_len], fno.fname, 256);
            file_dir[file_len] = fno.fattrib & AM_DIR;
            file_sizes[file_len] = fno.fsize;
            file_len++;
            DEBUG("%s\n", fno.fname);
        }
        cnt++;
    }
    f_closedir(&d);
    *count = cnt;
    DEBUG("load_dir: count=%d\n", cnt);
    return 0;
}

// return 0: user chose a ROM (*choice), 1: no choice made, -1: error
// file chosen: pwd / file_name[*choice]
int menu_loadrom(int *choice) {
    // folder (pwd), page and line are kept, so the list opens again where the last game was chosen
    static int page = 0, active = 0;
    int pages, total;
    if (pwd[0] == '\0')
        strncpy(pwd, "/", PWD_SIZE);
    while (1) {
        clear();
        int r = load_dir(pwd, page*PAGESIZE, PAGESIZE, &total);
        if (r != 0 && strcmp(pwd, "/") != 0) {  // folder is gone, maybe another SD card
            strncpy(pwd, "/", PWD_SIZE);
            page = 0;
            active = 0;
            continue;
        }
        if (r == 0) {
            pages = (total+PAGESIZE-1) / PAGESIZE;
            if (page >= pages) {                // fewer files than before
                page = 0;
                active = 0;
                continue;
            }
            status("Page ");
            printf("%d/%d", page+1, pages);
            if (active > file_len-1)
                active = file_len-1;
            for (int i = 0; i < PAGESIZE; i++) {
                int idx = page*PAGESIZE + i;
                cursor(2, i+TOPLINE);
                if (idx < total) {
                    print(file_names[i]);
                    if (idx != 0 && file_dir[i])
                        print("/");
                }
            }
            delay(300);
            while (1) {
                int r = joy_choice(TOPLINE, file_len, &active, OSD_KEY_CODE);
                if (serial_load[0])
                    return 0;                   // the main menu starts it
                if (r == 0 && serial_files_changed) {   // show what came from the PC
                    serial_files_changed = false;
                    break;
                }
                if (r == 1) {
                    if (strcmp(pwd, "/") == 0 && page == 0 && active == 0) {
                        // return to main menu
                        return 1;
                    } else if (file_dir[active]) {
                        if (file_names[active][0] == '.' && file_names[active][1] == '.') {
                            // return to parent dir
                            // message(file_names[active], 1);
                            char *slash = strrchr(pwd, '/');
                            if (slash)
                                *slash = '\0';
                        } else {								// enter sub dir
                            strncat(pwd, "/", PWD_SIZE);
                            strncat(pwd, file_names[active], PWD_SIZE);
                        }
                        active = 0;
                        page = 0;
                        break;
                    } else {
                        // actually load a ROM
                        *choice = active;
                        int res;
                        switch (CORE_ID) {
                            case CORE_NES:
                                res = loadnes(active);
                                break;
                            case CORE_SNES:
                                res = loadsnes(active);
                                break;
                            case CORE_GBA:
                                res = loadgba(active);
                                break;
                            case CORE_MD:
                                res = loadmd(active);
                                break;
                            default:
                                res = -1;
                        }
                        if (res != 0) {
                            message("Cannot load rom",1);
                            break;
                        }
                        if (CORE_ID == CORE_NES)
                            return 0;           // the main menu has the save states
                    }
                }
                if (r == 2 && page < pages-1) {
                    page++;
                    break;
                } else if (r == 3 && page > 0) {
                    page--;
                    break;
                } else if (r == 4 && page < pages-1) {  // down on the last line
                    page++;
                    active = 0;
                    break;
                } else if (r == 5 && page > 0) {        // up on the first line
                    page--;
                    active = PAGESIZE-1;
                    break;
                }
            }
        } else {
            status("Error opening director");
            printf(" %d", r);
            return -1;
        }
    }
}

// "Update FPGA Design" and "Update Loader Firmware" in the Setup menu write a file from the SD card to the flash.
// Both are read from the flash only when the power is switched on, so this does not disturb the running system.
#define CORE_MAX_SIZE 0x500000          // the firmware follows
#define IDCODE_NANO20K 0x0000081b       // GW2AR-18
#define FIRMWARE_ADDR 0x500000          // see iosys_picorv32.v, also for the size
#define FIRMWARE_MAX_SIZE 0x40000

// The last 32 bytes of firmware.bin, written by add_check.py
typedef struct {
    char magic[8];
    char tag[16];                       // build tag
    uint32_t size;                      // of the whole file
    uint32_t crc;                       // of everything before it
} firmware_end_t;

typedef struct {
    char *folder, *what, *title;
    uint32_t addr;
    char *(*check)(char *fname);        // returns NULL, or what is wrong
} update_t;

static char update_tag[17];             // build tag of the firmware file, for the question

static uint8_t corebuf[256] __attribute__((aligned(4)));
static uint8_t flashbuf[256] __attribute__((aligned(4)));

// ID of the FPGA chip that a design is for, from its first 256 bytes: A5 C3, then command 06 with the ID. 0: not a design
static uint32_t core_idcode(const uint8_t *b) {
    for (int i = 0; i + 10 <= 256; i++) {
        if (b[i] == 0xa5 && b[i+1] == 0xc3 && b[i+2] == 0x06)
            return b[i+6] << 24 | b[i+7] << 16 | b[i+8] << 8 | b[i+9];
        if (b[i] != 0xff && b[i] != 0xde && b[i] != 0xed)
            break;
    }
    return 0;
}

// Is this file a complete FPGA design for this board? Returns NULL, or what is wrong
static char *core_check(char *fname) {
    static const uint8_t tail[14] = {8, 0, 0, 0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    FIL f;
    unsigned int cnt = 0;
    char *error = NULL;
    if (f_open(&f, fname, FA_READ) != FR_OK)
        return "Cannot open the file";
    uint32_t size = f_size(&f);
    if (f_read(&f, corebuf, 256, &cnt) != FR_OK)
        error = "Cannot read the file";
    else if (cnt < 256 || size > CORE_MAX_SIZE || core_idcode(corebuf) == 0)
        error = "Not an FPGA design";
    else {
        // The design in the flash shows which chip this board has. It is damaged if an update has failed
        spiflash_read(0, flashbuf, 256);
        uint32_t id = core_idcode(flashbuf);
        if (core_idcode(corebuf) != (id ? id : IDCODE_NANO20K))
            error = "Design for another board";
        else if (f_lseek(&f, size - sizeof tail) != FR_OK || f_read(&f, corebuf, sizeof tail, &cnt) != FR_OK)
            error = "Cannot read the file";
        else if (cnt != sizeof tail || memcmp(corebuf, tail, sizeof tail) != 0)
            error = "The file is not complete";
    }
    f_close(&f);
    return error;
}

// Is this file a complete firmware?
static char *firmware_check(char *fname) {
    FIL f;
    unsigned int cnt = 0;
    char *error = NULL;
    firmware_end_t end;
    if (f_open(&f, fname, FA_READ) != FR_OK)
        return "Cannot open the file";
    uint32_t size = f_size(&f), crc = 0;
    if (size < 1024 || size > FIRMWARE_MAX_SIZE)
        error = "Not a loader firmware";
    else if (f_lseek(&f, size - sizeof end) != FR_OK || f_read(&f, &end, sizeof end, &cnt) != FR_OK || cnt != sizeof end ||
             f_lseek(&f, 0) != FR_OK)
        error = "Cannot read the file";
    else if (memcmp(end.magic, "NESTANGF", 8) != 0)
        error = "No firmware of build 14\nor later, or incomplete";
    else {
        for (uint32_t left = size - 4; left && !error; left -= cnt) {
            if (f_read(&f, corebuf, min(left, 256), &cnt) != FR_OK || cnt == 0) {
                error = "Cannot read the file";
                break;
            }
            crc = crc32(crc, corebuf, cnt);
        }
        if (!error && (end.size != size || end.crc != crc))
            error = "The file is damaged";
        memcpy(update_tag, end.tag, 16);
        update_tag[16] = 0;
    }
    f_close(&f);
    return error;
}

static const update_t update_fpga = {"/cores/", "FPGA design", "Update FPGA Design", 0, core_check};
static const update_t update_firmware = {"/firmware/", "loader firmware", "Update Loader Firmware", FIRMWARE_ADDR, firmware_check};

// Write the file to the flash, or compare both. Returns true if all went well
static bool flash_transfer(char *fname, uint32_t base, bool write) {
    FIL f;
    unsigned int cnt = 0;
    bool ok = true;
    if (f_open(&f, fname, FA_READ) != FR_OK)
        return false;
    uint32_t size = f_size(&f);
    for (uint32_t addr = 0; ok && addr < size; addr += cnt) {
        if ((addr & 0x3fff) == 0) {
            status(write ? "Writing " : "Checking ");
            printf("%d of %d KB", addr >> 10, size >> 10);
        }
        if (f_read(&f, corebuf, 256, &cnt) != FR_OK || cnt == 0 || (cnt < 256 && addr + cnt < size)) {
            uart_printf("Update: cannot read the file at %x\n", addr);
            ok = false;
        } else if (write) {
            for (int i = cnt; i < 256; i++)     // after the end of the file
                corebuf[i] = 0xff;
            if ((addr & 0xfff) == 0) {          // erase the next 4 KB
                spiflash_sector_erase(base + addr);
                spiflash_ready();
            }
            spiflash_page_program(base + addr, corebuf);
            spiflash_ready();
        } else {
            spiflash_read(base + addr, flashbuf, 256);
            if (memcmp(corebuf, flashbuf, cnt) != 0) {
                uart_printf("Update: flash differs in the 256 bytes at %x\n", base + addr);
                ok = false;
            }
        }
    }
    if (write)
        spiflash_write_disable();
    f_close(&f);
    status("");
    return ok;
}

static void update_from(const update_t *u, char *fname, char *name) {
    update_tag[0] = 0;
    char *error = u->check(fname);
    if (error == NULL) {
        clear();
        cursor(3, 8);
        print("Replace the ");
        print(u->what);
        putchar('?');
        cursor(3, 10);
        for (int i = 0; i < 28 && name[i]; i++)
            putchar(name[i]);
        if (update_tag[0]) {
            cursor(3, 11);
            print("Build: ");
            print(update_tag);
        }
        cursor(3, 13);
        print("B: confirm");
        cursor(3, 15);
        print("A: cancel");
        if (!confirm_with_b(30000)) {
            delay(300);
            return;
        }
        error = u->check(fname);                // a PC may have changed the file in the meantime
    }
    if (error) {
        message(error, 1);
        return;
    }

    for (;;) {
        clear();
        cursor(3, 10);
        print("Updating the ");
        print(u->what);
        cursor(3, 12);
        print("DO NOT SWITCH OFF");
        uart_printf("Writing %s to %x\n", fname, u->addr);
        if (flash_transfer(fname, u->addr, true) && flash_transfer(fname, u->addr, false))
            break;
        uart_printf("Update failed\n");
        clear();
        cursor(3, 8);
        print("The update has failed.");
        cursor(3, 9);
        print("DO NOT SWITCH OFF, or the");
        cursor(3, 10);
        print("board will not start again.");
        cursor(3, 13);
        print("B: try again");
        cursor(3, 15);
        print("A: back to the menu");
        if (!confirm_with_b(0x7fffffff)) {
            delay(300);
            return;
        }
    }
    uart_printf("Update complete\n");
    message("Update complete.\nSwitch the power off and\non to start it.", 1);
}

static void menu_update(const update_t *u) {
    int total, choice = 0;
    char folder[16];
    strncpy(folder, u->folder, 16);
    folder[strlen(folder) - 1] = 0;             // without the "/" at the end
    if (load_dir(folder, 0, PAGESIZE, &total) != 0) {
        message(u->addr ? "Need .bin in /firmware" : "Need .bin in /cores", 1);
        return;
    }
    if (total > PAGESIZE) total = PAGESIZE;
    clear();
    cursor(2, 0);
    print(u->title);
    cursor(2, 2);
    print("<< Return to setup");                // this replaces ".."
    for (int i = 1; i < total; i++) {
        cursor(2, i+2);
        for (int j = 0; j < 29 && file_names[i][j]; j++)
            putchar(file_names[i][j]);
    }
    delay(300);
    while (joy_choice(2, total, &choice, OSD_KEY_CODE) != 1) {}
    if (choice == 0)
        return;
    if (strcasestr(file_names[choice], ".bin") == NULL) {
        message("Only .bin supported", 1);
        return;
    }
    strncpy(load_fname, u->folder, 1024);
    strncat(load_fname, file_names[choice], 1024);
    update_from(u, load_fname, file_names[choice]);
}

void menu_setup() {
    int choice = 0;
    uart_print("setup\n");
    while (1) {
        clear();
        cursor(9, 10);
        print("--- Setup ---");

        cursor(2, 12);
        print("<< Return to main menu");
        cursor(2, 14);
        print("OSD hot key:");
        cursor(16, 14);
        if (option_osd_key == OPTION_OSD_KEY_SELECT_START)
            print("SELECT&START");
        else
            print("SELECT&RIGHT");
        cursor(2, 15);
        print("Save to SD:");
        cursor(16, 15);
        if (option_backup_bsram)
            print("Yes");
        else
            print("No");
        cursor(2, 16);
        print("Update FPGA Design");
        cursor(2, 17);
        print("Update Loader Firmware");

        delay(300);

        for (;;) {
            if (joy_choice(12, 6, &choice, OSD_KEY_CODE) == 1) {
                if (choice == 0) {
                    return;
                } else if (choice == 1) {
                    // nothing
                } else if (choice == 4) {
                    menu_update(&update_fpga);
                    break;
                } else if (choice == 5) {
                    menu_update(&update_firmware);
                    break;
                } else {
                    if (choice == 2) {
                        if (option_osd_key == OPTION_OSD_KEY_SELECT_START)
                            option_osd_key = OPTION_OSD_KEY_SELECT_RIGHT;
                        else
                            option_osd_key = OPTION_OSD_KEY_SELECT_START;
                    } else if (choice == 3) {
                        option_backup_bsram = !option_backup_bsram;
                    }
                    status("Saving options...");
                    if (save_option()) {
                        message("Cannot save options to SD",1);
                        break;
                    }
                    break;	// redraw UI
                }
            }
        }
    }
}

int in_game;

// return 0 if snes header is successfully parsed at off
// typ 0: LoROM, 1: HiROM, 2: ExHiROM
int parse_snes_header(FIL *fp, int pos, int file_size, int typ, char *hdr,
                      int *map_ctrl, int *rom_type_header, int *rom_size,
                      int *ram_size, int *company) {
    unsigned int br;
    if (f_lseek(fp, pos))
        return 1;
    f_read(fp, hdr, 64, &br);
    if (br != 64) return 1;
    int mc = hdr[21];
    int rom = hdr[23];
    int ram = hdr[24];
    int checksum = (hdr[28] << 8) + hdr[29];
    int checksum_compliment = (hdr[30] << 8) + hdr[31];
    int reset = (hdr[61] << 8) + hdr[60];
    int size2 = 1024 << rom;

    status("");
    printf("size=%d", size2);

    // calc heuristics score
    int score = 0;		
    if (size2 >= file_size) score++;
    if (rom == 1) score++;
    if (checksum + checksum_compliment == 0xffff) score++;
    int all_ascii = 1;
    for (int i = 0; i < 21; i++)
        if (hdr[i] < 32 || hdr[i] > 127)
            all_ascii = 0;
    score += all_ascii;

    DEBUG("pos=%x, type=%d, map_ctrl=%d, rom=%d, ram=%d, checksum=%x, checksum_comp=%x, reset=%x, score=%d\n", 
            pos, typ, mc, rom, ram, checksum, checksum_compliment, reset, score);

    if (rom < 14 && ram <= 7 && score >= 1 && 
        reset >= 0x8000 &&				// reset vector position correct
       ((typ == 0 && (mc & 3) == 0) || 	// normal LoROM
        (typ == 0 && mc == 0x53)    ||	// contra 3 has 0x53 and LoROM
        (typ == 1 && (mc & 3) == 1) ||	// HiROM
        (typ == 2 && (mc & 3) == 2))) {	// ExHiROM
        *map_ctrl = mc;
        *rom_type_header = hdr[22];
        *rom_size = rom;
        *ram_size = ram;
        *company = hdr[26];
        return 0;
    }
    return 1;
}

// actually load a rom file. if bsram backup is needed, also loads the backup.
// return 0 if successful
int loadsnes(int rom) {
    FIL f;
    int r = 1;
    strncpy(load_fname, pwd, 1024);
    strncat(load_fname, "/", 1024);
    strncat(load_fname, file_names[rom], 1024);

    // check extension .sfc or .smc
    char *p = strcasestr(file_names[rom], ".sfc");
    if (p == NULL)
        p = strcasestr(file_names[rom], ".smc");
    if (p == NULL) {
        status("Only .smc or .sfc supported");
        goto loadsnes_end;
    }
    // core_backup_name = <base>.srm
    int base_len = p-file_names[rom];
    strncpy(core_backup_name, file_names[rom], base_len);
    strcpy(core_backup_name+base_len, ".srm");

    // initiaze sd again to be sure
    if (sd_init() != 0) return 99;

    r = f_open(&f, load_fname, FA_READ);
    if (r) {
        status("Cannot open file");
        goto loadsnes_end;
    }
    unsigned int br, total = 0;
    int size = file_sizes[rom];
    int map_ctrl, rom_type_header, rom_size, ram_size, company;
    // parse SNES header from ROM file
    int off = size & 0x3ff;		// rom header (0 or 512)
    int header_pos;
    DEBUG("off=%d\n", off);
    
    header_pos = 0x7fc0 + off;
    if (parse_snes_header(&f, header_pos, size-off, 0, load_buf, &map_ctrl, &rom_type_header, &rom_size, &ram_size, &company)) {
        header_pos = 0xffc0 + off;
        if (parse_snes_header(&f, header_pos, size-off, 1, load_buf, &map_ctrl, &rom_type_header, &rom_size, &ram_size, &company)) {
            header_pos = 0x40ffc0 + off;
            if (parse_snes_header(&f, header_pos, size-off, 2, load_buf, &map_ctrl, &rom_type_header, &rom_size, &ram_size, &company)) {
                status("Not a SNES ROM file");
                delay(200);
                goto loadsnes_close_file;
            }
        }
    }

    // load actual ROM
    core_ctrl(1);		// enable game loading, this resets SNES
    core_running = false;

    // Send 64-byte header to snes
    for (int i = 0; i < 64; i += 4) {
        uint32_t *w = (uint32_t *)(load_buf + i);
        core_data(*w);
    }

    // Send rom content to snes
    if ((r = f_lseek(&f, off)) != FR_OK) {
        status("Seek failure");
        goto loadsnes_snes_end;
    }
    do {
        if ((r = f_read(&f, load_buf, 1024, &br)) != FR_OK)
            break;
        for (int i = 0; i < br; i += 4) {
            uint32_t *w = (uint32_t *)(load_buf + i);
            core_data(*w);				// send actual ROM data
        }
        total += br;
        if ((total & 0xffff) == 0) {	// display progress every 64KB
            status("");
            printf("%d/%dK", total >> 10, size >> 10);
            if ((map_ctrl & 3) == 0)
                print(" Lo");
            else if ((map_ctrl & 3) == 1)
                print(" Hi");
            else if ((map_ctrl & 3) == 2)
                print(" ExHi");
            printf(" ROM=%d RAM=%d", 1 << rom_size, ram_size ? (1 << ram_size) : 0);
        }
    } while (br == 1024);

    // load BSRAM backup
    core_backup_size = ram_size == 0 ? 0 : ((1 << ram_size) << 10);
    if (core_backup_size > 0)
        memset((uint8_t *)0x700000, 0, core_backup_size);		// clear BSRAM
    backup_load(core_backup_name, core_backup_size);

    status("Success");
    core_running = true;

    overlay(0);		// turn off OSD

loadsnes_snes_end:
    core_ctrl(0);	// turn off game loading, this starts SNES
loadsnes_close_file:
    f_close(&f);
loadsnes_end:
    return r;
}

// load a NES rom file.
// return 0 if successful
static uint32_t nes_sum(uint32_t sum, uint32_t w) {
    sum += w;
    return ((sum << 5) | (sum >> 27)) ^ 0x9e3779b9;
}

// The NES sees ROM sizes rounded up to a power of 2. Fill the gap by repeating the last part, like the address lines of
// a cartridge do, so that it does not contain the last game. size is in bytes
static void rom_fill_gap(volatile uint32_t *mem, uint32_t size) {
    while (size & (size - 1)) {
        uint32_t part = size & -size;
        for (uint32_t i = 0; i < part / 4; i++)
            mem[size / 4 + i] = mem[(size - part) / 4 + i];
        size += part;
    }
}

static void nes_fix_header(FIL *f, uint8_t *hdr);

int loadnes(int rom) {
    FIL f;
    int r = 1;
    strncpy(load_fname, pwd, 1024);
    strncat(load_fname, "/", 1024);
    strncat(load_fname, file_names[rom], 1024);

    DEBUG("loadnes start\n");

    // check extension .sfc or .smc
    char *p = strcasestr(file_names[rom], ".nes");
    if (p == NULL) {
        status("Only .nes supported");
        goto loadnes_end;
    }

    // initiaze sd again to be sure
    if (sd_init() != 0) return 99;

    r = f_open(&f, load_fname, FA_READ);
    if (r) {
        status("Cannot open file");
        goto loadnes_end;
    }
    unsigned int off = 0, br, total = 0;
    unsigned int size = file_sizes[rom];
    bool has_backup = false;
    int prg_pages = 0, chr_pages = 0;
    nes_rom_sum = 0;
    nes_rom_mapper = -1;

    // save the previous game before core_backup_name changes
    if (nes_backup_save() == 2) {
        message("Cannot save last game\nLoad again to lose it", 1);
        core_backup_valid = false;
        r = 1;
        f_close(&f);
        goto loadnes_end;
    }
    core_backup_valid = false;
    nes_test_mode = serial_test;
    slot_last = -1;
    int base_len = p-file_names[rom];
    strncpy(core_backup_name, file_names[rom], base_len);
    strcpy(core_backup_name+base_len, ".srm");

    // load actual ROM
    core_ctrl(1);		// enable game loading, this resets SNES
    core_running = false;
    reg_state_ctrl = 0;         // it was frozen by the menu, and has to run to be reset

    // Send rom content to snes
    if ((r = f_lseek(&f, off)) != FR_OK) {
        status("Seek failure");
        goto loadnes_snes_end;
    }
    const int chunk = 16384;                    // the SD card is faster with large pieces
    uint32_t load_start = time_millis();
    do {
        if ((r = f_read(&f, bmp_buf, chunk, &br)) != FR_OK)
            break;
        if (total == 0 && br >= 16) {
            memcpy(nes_rom_header, bmp, 16);
            nes_fix_header(&f, nes_rom_header);
            if ((r = f_lseek(&f, br)) != FR_OK)
                break;
            has_backup = nes_has_backup(nes_rom_header);
            nes_rom_mapper = nes_mapper(nes_rom_header);
            nes_rom_four_screen = bmp[6] & 8;
            if (nes_rom_mapper >= 0) {
                prg_pages = bmp[4];
                chr_pages = bmp[5];
            }
        }
        uint32_t *end = bmp_buf + br / 4, sum = nes_rom_sum;
        uint32_t *w = bmp_buf;
        if (total == 0 && br >= 16)             // the header may be corrected. The checksum is that of the file
            for (; w < bmp_buf + 4; w++) {
                reg_romload_data = ((uint32_t *)nes_rom_header)[w - bmp_buf];
                sum = nes_sum(sum, *w);
            }
        for (; w < end; w++) {
            reg_romload_data = *w;				// send actual ROM data
            sum = nes_sum(sum, *w);
        }
        if (br & 3)                             // not in the checksum, like in tools/fcs.py
            reg_romload_data = *end & ((1 << (br & 3) * 8) - 1);
        nes_rom_sum = sum;
        total += br;
        status("");
        printf("%d/%dK", total >> 10, size >> 10);
    } while (br == chunk);

    DEBUG("loadnes: %d bytes, %d ms\n", total, time_millis() - load_start);
    if (r == FR_OK && prg_pages <= 128 && chr_pages <= 128) {       // 2 MB and 1 MB is all there is
        rom_fill_gap(NES_PRGROM, prg_pages * 16384);
        rom_fill_gap(NES_CHRRAM, chr_pages * 8192);
    }
    // Work RAM keeps what the last game left there. Doraemon crashes unless a byte it never sets is 0.
    // The NES is in reset and does not use the SDRAM.
    for (int i = 0; i < 2048 / 4; i++)
        NES_RAM[i] = 0;
    nes_backup_load(has_backup && r == FR_OK && !nes_test_mode);
    status("Success");
    core_running = true;

    overlay(0);		// turn off OSD
    if (playback_armed)
        playback_start();

loadnes_snes_end:
    core_ctrl(0);   // turn off game loading, this starts the core
    f_close(&f);
loadnes_end:
    return r;
}

// check if gba_bios.bin is present in the root directory
// if not, warn user, if present, load it
void gba_load_bios() {
    if (gba_bios_loaded | gba_missing_bios_warned) return;

    DEBUG("gba_load_bios start\n");
    FILINFO fno;
    if (f_stat("/gba_bios.bin", &fno) != FR_OK) {
        message( "Cannot find /gba_bios.bin\n"
                 "Using open source BIOS\n"
                 "Expect low compatibility", 1);
        gba_missing_bios_warned = 1;
        return;
    }

    FIL f;
    int r = 1;
    unsigned br;
    if (f_open(&f, "/gba_bios.bin", FA_READ) != FR_OK) {
        message("Cannot open /gba_bios.bin", 1);
        return;
    }
    core_ctrl(4);
    do {
        if ((r = f_read(&f, load_buf, 1024, &br)) != FR_OK)
            break;
        for (int i = 0; i < br; i += 4) {
            uint32_t w = *(uint32_t *)(load_buf + i);
            core_data(w);
        }
    } while (br == 1024);

    f_close(&f);
    gba_bios_loaded = 1;
    DEBUG("gba_load_bios end\n");
}

// load a GBA rom file.
// return 0 if successful
int loadgba(int rom) {
    FIL f;
    int r = 1;
    strncpy(load_fname, pwd, 1024);
    strncat(load_fname, "/", 1024);
    strncat(load_fname, file_names[rom], 1024);

    DEBUG("loadgba start\n");

    // check extension .gba
    char *p = strcasestr(file_names[rom], ".gba");
    if (p == NULL) {
        status("Only .gba supported");
        goto loadgba_end;
    }
    // core_backup_name = <base>.srm
    int base_len = p-file_names[rom];
    strncpy(core_backup_name, file_names[rom], base_len);
    strcpy(core_backup_name+base_len, ".srm");

    // initiaze sd again to be sure
    if (sd_init() != 0) return 99;

    r = f_open(&f, load_fname, FA_READ);
    if (r) {
        status("Cannot open file");
        goto loadgba_end;
    }
    unsigned int off = 0, br, total = 0;
    unsigned int size = file_sizes[rom];

    // load actual ROM
    core_ctrl(1);		// enable game loading, this resets GBA
    core_running = false;

    // Send rom content to gba
    if ((r = f_lseek(&f, off)) != FR_OK) {
        status("Seek failure");
        goto loadgba_close;
    }
    int detect = 0; // 1: past 'EEPR', 2: past 'FLAS', 3: past 'SRAM'
    gba_backup_type = GBA_BACKUP_NONE;
    do {
        if ((r = f_read(&f, load_buf, 1024, &br)) != FR_OK)
            break;
        for (int i = 0; i < br; i += 4) {
            uint32_t w = *(uint32_t *)(load_buf + i);
            core_data(w);				// send actual ROM data

            // detect backup type
            if (gba_backup_type == GBA_BACKUP_NONE) {
                if (detect == 0) {                                      // fast path
                    switch (w) {
                        case 0x52504545:                                // 'EEPR'
                            detect = 1;
                            break;
                        case 0x53414c46:                                // 'FLAS'
                            detect = 2;
                            break;
                        case 0x4d415253:                                // 'SRAM'
                            detect = 3;
                            break;
                    }
                } else {
                    if (detect == 1 && w == 0x565f4d4f) {                // 'OM_V'
                        gba_backup_type = GBA_BACKUP_EEPROM;
                        detect = 0;
                    //     detect = 4;
                    // } else if (detect == 4) {
                    //     if ((w & 0xffff) == 0x3131)                     // '11'    EEPROM_V11*
                    //         gba_backup_type = GBA_BACKUP_EEPROM_4K;
                    //     else                                            // EEPROM_V12*
                    //         gba_backup_type = GBA_BACKUP_EEPROM_64K;
                    //     detect = 0;
                    } else if (detect == 2) {
                        if ( (  w & 0xffffff) == 0x565f48 ||            // 'H_V'
                                w == 0x32313548 )                       // 'H512'
                            gba_backup_type = GBA_BACKUP_FLASH512K;
                        else if (w == 0x5F4D3148)                       // 'H1M_'
                            gba_backup_type = GBA_BACKUP_FLASH1M;
                        detect = 0;
                    } else if (detect == 3) {
                        if ((w & 0xffff) == 0x565F ||                   // '_V'
                             w == 0x565F465F)                           // '_F_V'
                            gba_backup_type = GBA_BACKUP_SRAM;
                        detect = 0;
                    } else
                        detect = 0;
                }
            }
        }

        total += br;
        if ((total & 0xffff) == 0) {	// display progress every 64KB
            status("");
            printf("%d/%dK %s", total >> 10, size >> 10, 
                gba_backup_type == GBA_BACKUP_SRAM ? "SRAM" : 
                gba_backup_type == GBA_BACKUP_FLASH512K ? "FLASH512K" :
                gba_backup_type == GBA_BACKUP_FLASH1M ? "FLASH1M" :
                gba_backup_type == GBA_BACKUP_EEPROM ? "EEPROM" :
                "");
        }
    } while (br == 1024);

    DEBUG("loadgba: %d bytes rom sent.\n", total); 

    core_ctrl(2);
    int cartrom_data = 0;
    if (gba_backup_type == GBA_BACKUP_SRAM || gba_backup_type == GBA_BACKUP_FLASH512K || gba_backup_type == GBA_BACKUP_FLASH1M)
        cartrom_data = 0xffffffff;
    DEBUG("loadgba: initializaing cartram with loader command 2");
    for (int i = 0; i < 128*1024/4; i++)
        core_data(cartrom_data);

    DEBUG("loadgba: set backup type=%d.\n", gba_backup_type); 
    core_ctrl(3);
    core_data(gba_backup_type);

    if (gba_backup_type != GBA_BACKUP_NONE) {
        if (gba_backup_type == GBA_BACKUP_FLASH1M) 
            core_backup_size = 128*1024;
        else if (gba_backup_type == GBA_BACKUP_EEPROM)
            core_backup_size = 8*1024;
        else
            core_backup_size = 64*1024;    
        // DEBUG("loadgba: fill cartram with 0xff, size=%d\n", core_backup_size);
        // memset((uint8_t *)0x700000, 0xff, core_backup_size);		// clear backup memory
        // if (gba_backup_type != GBA_BACKUP_EEPROM) {     // disable EEPROM persistence for now
        DEBUG("loadgba: calling backup_load: %s %d\n", core_backup_name, core_backup_size);
        backup_load(core_backup_name, core_backup_size);
        // }
    }

    gba_load_bios();

    status("Success");
    core_running = true;

    overlay(0);		// turn off OSD

loadgba_close:
    core_ctrl(0);   // turn off game loading, this starts the core
    f_close(&f);
loadgba_end:
    return r;
}


// load a MD/Genesis rom file.
// return 0 if successful
int loadmd(int rom) {
    FIL f;
    int r = 1;
    strncpy(load_fname, pwd, 1024);
    strncat(load_fname, "/", 1024);
    strncat(load_fname, file_names[rom], 1024);

    DEBUG("loadmd start\n");

    // check extension .sfc or .smc
    char *p = strcasestr(file_names[rom], ".bin");
    if (p == NULL) {
        status("Only .bin supported");
        goto loadmd_end;
    }

    // initiaze sd again to be sure
    if (sd_init() != 0) return 99;

    r = f_open(&f, load_fname, FA_READ);
    if (r) {
        status("Cannot open file");
        goto loadmd_end;
    }
    unsigned int off = 0, br, total = 0;
    unsigned int size = file_sizes[rom];

    // load actual ROM
    core_ctrl(1);		// enable game loading, this resets the core
    core_running = false;

    // Send rom content to core
    if ((r = f_lseek(&f, off)) != FR_OK) {
        status("Seek failure");
        goto loadmd_close_file;
    }
    do {
        if ((r = f_read(&f, load_buf, 1024, &br)) != FR_OK)
            break;
        if (br % 4 != 0) {
            uart_printf("WARNING: file size is not multiple of 4, br=%d\n", br);
            break;
        }
        for (int i = 0; i < br; i += 4) {
            uint32_t *w = (uint32_t *)(load_buf + i);
            core_data(*w);				// send actual ROM data
        }
        total += br;
        if ((total & 0xfff) == 0) {	// display progress every 4KB
            status("");
            printf("%d/%dK", total >> 10, size >> 10);
        }
    } while (br == 1024);

    DEBUG("loadmd: %d bytes\n", total);
    status("Success");
    core_running = true;

    overlay(0);		// turn off OSD

loadmd_close_file:
    core_ctrl(0);   // turn off game loading, this starts the core
    f_close(&f);
loadmd_end:
    return r;
}

// get the mapper number from an iNES header in the same way as game_loader.v. -1: not iNES
int nes_mapper(const uint8_t *hdr) {
    if (memcmp(hdr, "NES\x1a", 4) != 0)
        return -1;
    bool dirty = false;
    if ((hdr[7] & 0xc) != 8) {
        dirty = (hdr[9] & 0xfe) != 0;
        for (int i = 10; i < 16; i++)
            if (hdr[i]) dirty = true;
    }
    return (hdr[6] >> 4) | (dirty ? 0 : (hdr[7] & 0xf0));
}

// whether an iNES header is for a game with battery-backed RAM that we can save
// StarTropics 1 and 2 have the chip MMC6. The usual files only say "mapper 4", which is the MMC3 too. Its write protection
// works in another way, and the games could not save. Both games have the same name at the end of their program.
// Moves the position in the file. tools/fcs_mappers.py does the same in with_mmc6().
static void nes_fix_header(FIL *f, uint8_t *hdr) {
    char name[11];
    unsigned int br;
    bool nes2 = (hdr[7] & 0xc) == 8;
    if (nes_mapper(hdr) != 4 || (nes2 && hdr[8] >> 4) || (hdr[6] & 4) || hdr[4] == 0)
        return;
    if (f_lseek(f, 16 + hdr[4] * 16384 - 27) != FR_OK || f_read(f, name, 11, &br) != FR_OK || br != 11 || memcmp(name, "STARTROPICS", 11) != 0)
        return;
    if (!nes2) {                                // NES 2.0
        memset(hdr + 7, 0, 9);
        hdr[7] = 8;
        hdr[10] = 0x40;                         // 1 KB with a battery
    }
    hdr[8] = 0x10;                              // submapper 1
    hdr[6] |= 2;                                // battery. Missing in many files
    DEBUG("StarTropics: MMC6\n");
}

bool nes_has_backup(const uint8_t *hdr) {
    int mapper = nes_mapper(hdr);
    if (mapper == 16 || mapper == 159)          // EEPROM. Many headers do not have the battery flag
        return true;
    return mapper >= 0 && (hdr[6] & 2) && mapper != 5 && mapper != 20;         // these have their RAM in SDRAM, see nestang_top.sv
}

// get path of save file, or of the temporary file used to write it
void nes_backup_path(char *path, bool tmp) {
    strcpy(path, "/saves/");
    strcat(path, core_backup_name);
    if (tmp)
        strcpy(path + strlen(path) - 4, ".tmp");
}

// Fill cartridge RAM from the save file, or clear it if there is none. The NES must be in reset.
void nes_backup_load(bool has_backup) {
    char path[272], tmp[272];
    FILINFO fno;
    FIL f;
    unsigned int br;
    int r;

    core_backup_valid = false;
    nes_backup_failed = false;
    // An empty EEPROM is all 0xff. Famicom Jump 2 (mapper 153, or 16 in most headers) hangs if its RAM is all 0
    int empty = (nes_rom_mapper == 16 || nes_rom_mapper == 153 || nes_rom_mapper == 159) ? 0xff : 0;
    memset(nes_backup_buf, empty, NES_BACKUP_SIZE);

    if (has_backup && option_backup_bsram) {
        r = f_mkdir("/saves");
        if (r != FR_OK && r != FR_EXIST) {
            message("Cannot create /saves\nGame will not be saved", 1);
            goto nes_backup_load_ram;
        }
        nes_backup_path(path, false);
        nes_backup_path(tmp, true);
        r = f_stat(path, &fno);
        // power was lost between deleting the old file and renaming the new one
        if (r == FR_NO_FILE && f_stat(tmp, &fno) == FR_OK && fno.fsize == NES_BACKUP_SIZE) {
            uart_printf("Recovering save file\n");
            r = f_rename(tmp, path);
        }
        if (r == FR_NO_FILE) {
            uart_printf("New save file: %s\n", path);
            core_backup_valid = true;
        } else {
            if (r == FR_OK && fno.fsize == NES_BACKUP_SIZE && (r = f_open(&f, path, FA_READ)) == FR_OK) {
                r = f_read(&f, nes_backup_buf, NES_BACKUP_SIZE, &br);
                f_close(&f);
                core_backup_valid = r == FR_OK && br == NES_BACKUP_SIZE;
            }
            if (core_backup_valid)
                uart_printf("Loaded save file: %s\n", path);
            else {
                // leave the file alone
                memset(nes_backup_buf, empty, NES_BACKUP_SIZE);
                message("Cannot read save file\nGame will not be saved", 1);
            }
        }
    }

nes_backup_load_ram:
    for (int i = 0; i < NES_BACKUP_SIZE/4; i++)
        NES_CARTRAM[i] = nes_backup_buf[i];
    core_backup_time = time_millis();
}

int nes_backup_save() {
    char path[272], tmp[272];
    FIL f;
    unsigned int bw;
    int r;

    if (CORE_ID != CORE_NES || !core_running || !core_backup_valid || !option_backup_bsram)
        return 1;
    core_backup_time = time_millis();

    // the game may be writing, so work on a copy
    bool changed = false;
    for (int i = 0; i < NES_BACKUP_SIZE/4; i++) {
        uint32_t w = NES_CARTRAM[i];
        nes_backup_new[i] = w;
        if (w != nes_backup_buf[i])
            changed = true;
    }
    if (!changed)
        return 1;

    // write a temporary file first, so that there is always a complete one
    nes_backup_path(path, false);
    nes_backup_path(tmp, true);
    r = f_open(&f, tmp, FA_WRITE | FA_CREATE_ALWAYS);
    if (r == FR_OK) {
        r = f_write(&f, nes_backup_new, NES_BACKUP_SIZE, &bw);
        if (r == FR_OK && bw != NES_BACKUP_SIZE)
            r = FR_DENIED;                      // card full
        int r2 = f_close(&f);
        if (r == FR_OK)
            r = r2;
    }
    if (r == FR_OK) {
        r = f_unlink(path);
        if (r == FR_OK || r == FR_NO_FILE)
            r = f_rename(tmp, path);
    }
    if (r != FR_OK) {
        uart_printf("Cannot write save file: %d\n", r);
        status("Cannot write save file");
        nes_backup_failed = true;               // tried again in 10 seconds
        return 2;
    }
    memcpy(nes_backup_buf, nes_backup_new, NES_BACKUP_SIZE);
    if (nes_backup_failed)
        status("");
    nes_backup_failed = false;
    uart_printf("Saved: %s\n", path);
    return 0;
}

int fpga_build() {
    uint32_t id = CORE_ID == CORE_NES ? reg_state_id : 0;
    return id >> 16 == 0x4e54 ? id & 0xffff : 0;
}

// Stop the NES at the start of the next vertical blank, between two instructions. FCEUX can use states saved there.
// If that does not work, because the 6502 has crashed or the FPGA core is old: anywhere in vertical blank.
static bool nes_freeze() {
    uint32_t t = time_millis();
    if (reg_state_ctrl & 2)
        return true;
    if (fpga_build()) {
        reg_state_run = 1;
        while (time_millis() - t < 100)
            if (reg_state_ctrl & 2)
                return true;
        t = time_millis();
    }
    reg_state_ctrl = 1;
    while (!(reg_state_ctrl & 2))
        if (time_millis() - t > 200) {
            reg_state_ctrl = 0;
            return false;
        }
    return true;
}

// Called by overlay(): the NES is frozen as long as the menu is shown. It works with every mapper.
void nes_pause(int on) {
    if (CORE_ID != CORE_NES)
        return;
    if (!on)
        reg_state_ctrl = 0;
    else if (core_running)
        nes_freeze();
}

bool nes_state_possible() {
    uint32_t bits = reg_state_length;   // 0: not all state of this game is in the scan chain
    // Older cores have no such register, or always return 751 and only work with mapper 0
    return !(bits == 0 || bits > NES_STATE_MAX_BITS + NES_STATE_EXT_CHAIN*32 || (bits == 751 && nes_rom_mapper != 0));
}

// whether save states work for the running game. Shows a message if not.
static bool nes_state_supported() {
    if (!nes_state_possible()) {
        message("No save states yet for\ngames with this mapper", 1);
        return false;
    }
    return true;
}

static uint32_t sum_words(const uint32_t *w, int words) {
    uint32_t sum = 0;
    while (words--)
        sum = nes_sum(sum, *w++);
    return sum;
}

static uint32_t nes_state_sum() {
    return sum_words((uint32_t *)&nes_state, sizeof(nes_state)/4 - 1);
}

static void copy_words(volatile uint32_t *dst, const volatile uint32_t *src, int words) {
    while (words--)
        *dst++ = *src++;
}

// Copy the memories that only some mappers have between the NES and p. The NES must be frozen, except when
// copy is false. Returns the end of the data.
static uint32_t *nes_state_regions(uint32_t *p, bool load, bool copy) {
    volatile uint32_t *mem = 0;
    int words = 0;

    switch (nes_rom_mapper) {
    case 5:                                     // MMC5: 1KB inside the mapper, one byte per word, and up to 64KB RAM
        mem = (volatile uint32_t *)0x705000;
        for (int i = 0; copy && i < 1024; i++)
            if (load)
                mem[i] = ((uint8_t *)p)[i];
            else
                ((uint8_t *)p)[i] = mem[i];
        p += 1024/4;
        mem = (volatile uint32_t *)0x5c0000;
        words = 65536/4;
        break;
    case 19:                                    // sound RAM inside N163, one byte per word
        mem = (volatile uint32_t *)0x705000;
        for (int i = 0; copy && i < 128; i++)
            if (load)
                mem[i] = ((uint8_t *)p)[i];
            else
                ((uint8_t *)p)[i] = mem[i];
        p += 128/4;
        break;
    case 13:                                    // 16KB CHR RAM
        mem = (volatile uint32_t *)0x300000;
        words = 16384/4;
        break;
    case 74: case 119: case 191: case 192: case 194: case 195:  // MMC3 with CHR RAM and CHR ROM
        words = 8192/4;
        break;
    case 4: case 118: case 206:
    case 33: case 37: case 47: case 48: case 76: case 80: case 82: case 88: case 95: case 112: case 154: case 207:
        if (nes_rom_four_screen)
            words = 8192/4;
        break;
    }
    if (!mem)
        mem = (volatile uint32_t *)0x5fe000;    // end of cartridge RAM, used for both
    if (copy) {
        if (load)
            copy_words(mem, p, words);
        else
            copy_words(p, mem, words);
    }
    return p + words;
}

// number of bytes used in nes_state_ext
static int nes_state_ext_size() {
    uint32_t *p = nes_state_ext + NES_STATE_EXT_CHAIN;
    uint32_t *end = nes_state_regions(p, false, false);
    if (end == p && reg_state_length <= NES_STATE_MAX_BITS)
        return 0;
    return (end + 1 - nes_state_ext) * 4;
}

static uint32_t *nes_state_chain(int bit) {
    return bit < NES_STATE_MAX_BITS ? &nes_state.chain[bit/32] : &nes_state_ext[(bit - NES_STATE_MAX_BITS)/32];
}

// Files of a saved game, each game has 10 slots (0-9) like in the FCEUX emulator:
//   <game>.ss1       the state in slot 1
//   <game>.st1       the same while it is written. It is only used if power was lost before it got its final name
//   <game>.ss1.bmp   the picture
//   <game>.fc1       the same state for FCEUX. If FCEUX or tools/fcs.py wrote this file, it is loaded instead of the .ss1
static void nes_slot_path(char *path, const char *ending, int slot, const char *ending2) {
    nes_backup_path(path, false);
    char *p = path + strlen(path) - 4;          // instead of .srm
    strcpy(p, ending);
    p += strlen(p);
    *p++ = '0' + slot;
    strcpy(p, ending2);
}

uint32_t nes_state_size() {
    return sizeof(nes_state);
}

int nes_state_capture() {
    int bits = reg_state_length;
    int ext_size = nes_state_ext_size();
    memset(&nes_state, 0, sizeof(nes_state));
    memset(nes_state_ext, 0, NES_STATE_EXT_CHAIN*4);
    nes_state.magic = NES_STATE_MAGIC;
    nes_state.version = NES_STATE_VERSION;
    nes_state.size = sizeof(nes_state) + ext_size;
    nes_state.rom_sum = nes_rom_sum;
    nes_state.mapper = nes_rom_mapper;
    nes_state.chain_bits = bits;

    if (!nes_freeze())
        return -1;
    for (int i = 0; i < bits; i += 32) {        // a full turn leaves the registers unchanged
        int n = min(bits - i, 32);
        reg_state_mode = 0x100 | n;
        reg_state_data = 0;
        *nes_state_chain(i) = reg_state_data >> (32 - n);
    }
    for (int i = 0; i < 256; i++)
        ((uint8_t *)nes_state.oam)[i] = NES_OAM[i];
    for (int i = 0; i < 32; i++)
        ((uint8_t *)nes_state.palette)[i] = NES_PALETTE[i];
    copy_words(nes_state.ram, NES_RAM, 512);
    copy_words(nes_state.vram, NES_VRAM, 512);
    copy_words(nes_state.chr, NES_CHRRAM, 2048);
    copy_words(nes_state.cartram, NES_CARTRAM, 2048);
    nes_state_regions(nes_state_ext + NES_STATE_EXT_CHAIN, false, true);
    nes_state.sum = nes_state_sum();
    if (ext_size)
        nes_state_ext[ext_size/4 - 1] = sum_words(nes_state_ext, ext_size/4 - 1);
    return ext_size;
}

// Colors of the NES as in src/nes2hdmi.sv, red << 16 | green << 8 | blue
static const uint32_t screenshot_colors[64] = {
    0x545454, 0x001e74, 0x081090, 0x300088, 0x440064, 0x5c0030, 0x540400, 0x3c1800,
    0x202a00, 0x083a00, 0x004000, 0x003c00, 0x00323c, 0x000000, 0x000000, 0x000000,
    0x989698, 0x084cc4, 0x3032ec, 0x5c1ee4, 0x8814b0, 0xa01464, 0x982220, 0x783c00,
    0x545a00, 0x287200, 0x087c00, 0x007628, 0x006678, 0x000000, 0x000000, 0x000000,
    0xeceeec, 0x4c9aec, 0x787cec, 0xb062ec, 0xe454ec, 0xec58b4, 0xec6a64, 0xd48820,
    0xa0aa00, 0x74c400, 0x4cd020, 0x38cc6c, 0x38b4cc, 0x3c3c3c, 0x000000, 0x000000,
    0xeceeec, 0xa8ccec, 0xbcbcec, 0xd4b2ec, 0xecaeec, 0xecaed4, 0xecb4b0, 0xe4c490,
    0xccd278, 0xb4de78, 0xa8e290, 0x98e2b4, 0xa0d6e4, 0xa0a2a0, 0x000000, 0x000000
};

static uint8_t picture_now[PICTURE_SIZE] __attribute__((aligned(4)));       // of the running game, while the pictures of saved games are shown

// The picture of the running game. The NES must be frozen, as it is behind the menu
static void picture_get(uint8_t *p) {
    volatile uint32_t *w = NES_PICTURE;
    for (int i = 0; i < PICTURE_SIZE; i += 8, p += 8, w += 8) {
        p[0] = w[0]; p[1] = w[1]; p[2] = w[2]; p[3] = w[3];
        p[4] = w[4]; p[5] = w[5]; p[6] = w[6]; p[7] = w[7];
    }
}

// Show another picture until the NES runs again. Needs FPGA_SEE_THROUGH
static void picture_put(const uint8_t *p) {
    volatile uint32_t *w = NES_PICTURE;
    for (int i = 0; i < PICTURE_SIZE; i += 8, p += 8, w += 8) {
        w[0] = p[0]; w[1] = p[1]; w[2] = p[2]; w[3] = p[3];
        w[4] = p[4]; w[5] = p[5]; w[6] = p[6]; w[7] = p[7];
    }
}

static void bmp_header(uint8_t *b) {
    memset(b, 0, BMP_HEADER);
    b[0] = 'B'; b[1] = 'M';
    b[2] = BMP_SIZE & 255; b[3] = BMP_SIZE >> 8;
    b[10] = BMP_HEADER & 255; b[11] = BMP_HEADER >> 8;      // start of the pixels
    b[14] = 40;                                 // size of the second header
    b[19] = 1;                                  // width 256
    b[22] = 240;                                // height, the last line comes first
    b[26] = 1;
    b[28] = 8;                                  // bits per pixel
    b[36] = 240;                                // size of the pixels, 240 * 256
    b[46] = 64;                                 // colors
    for (int i = 0; i < 64; i++) {
        b[54 + i*4] = screenshot_colors[i];
        b[55 + i*4] = screenshot_colors[i] >> 8;
        b[56 + i*4] = screenshot_colors[i] >> 16;
    }
}

static void picture_to_bmp(const uint8_t *p) {
    bmp_header(bmp);
    // The header is not a multiple of 4 bytes long. Whole words are much faster than bytes
    for (int y = 0; y < 240; y++) {
        const uint32_t *from = (const uint32_t *)(p + y * 256), *end = from + 64;
        uint32_t *to = (uint32_t *)(bmp + BMP_HEADER - 2 + (239 - y) * 256);
        uint32_t w = *from++;
        ((uint16_t *)to)[1] = w;
        for (to++; from < end; to++) {
            uint32_t next = *from++;
            *to = w >> 16 | next << 16;
            w = next;
        }
        *(uint16_t *)to = w >> 16;
    }
}

// Show the picture of a .bmp file. Only files written by us, or with the same header
static bool bmp_show(const char *path) {
    FIL f;
    unsigned int br = 0;
    uint8_t header[BMP_HEADER];
    if (f_open(&f, path, FA_READ) != FR_OK)
        return false;
    int r = f_size(&f) == BMP_SIZE ? f_read(&f, bmp, BMP_SIZE, &br) : FR_DENIED;
    f_close(&f);
    bmp_header(header);
    if (r != FR_OK || br != BMP_SIZE || memcmp(bmp, header, BMP_HEADER))
        return false;
    for (int y = 0; y < 240; y++) {
        volatile uint32_t *w = NES_PICTURE + y * 256;
        uint8_t *p = bmp + BMP_HEADER + (239 - y) * 256;
        for (int x = 0; x < 256; x += 4, p += 4, w += 4) {
            w[0] = p[0]; w[1] = p[1]; w[2] = p[2]; w[3] = p[3];
        }
    }
    return true;
}

// Write a file from two parts in memory. A file that is not complete is deleted
int write_file(const char *path, const void *a, int size_a, const void *b, int size_b) {
    FIL f;
    unsigned int bw = 0, bw2 = 0;
    int r = f_open(&f, path, FA_WRITE | FA_CREATE_ALWAYS);
    if (r != FR_OK)
        return r;
    r = f_write(&f, a, size_a, &bw);
    if (r == FR_OK && size_b)
        r = f_write(&f, b, size_b, &bw2);
    if (r == FR_OK && bw + bw2 != size_a + size_b)
        r = FR_DENIED;                          // card full
    int r2 = f_close(&f);
    if (r == FR_OK)
        r = r2;
    if (r != FR_OK)
        f_unlink(path);
    return r;
}

static uint8_t nes_prg_byte(uint32_t addr) {
    return NES_PRGROM[addr / 4] >> (addr & 3) * 8;
}

// nes_state and nes_state_ext for the functions in fcs.c
static fcs_state nes_state_fcs() {
    uint32_t *region = nes_state_ext + NES_STATE_EXT_CHAIN;
    fcs_state s = {
        nes_rom_header, nes_rom_mapper, (nes_state_regions(region, false, false) - region) * 4, nes_state.chain, nes_state_ext,
        (uint8_t *)nes_state.oam, (uint8_t *)nes_state.palette, (uint8_t *)nes_state.ram, (uint8_t *)nes_state.vram,
        (uint8_t *)nes_state.chr, (uint8_t *)nes_state.cartram, (uint8_t *)region, nes_prg_byte
    };
    return s;
}

// Read the FCEUX state of a slot into fcs_file. Returns the size, or 0
static int fcs_read(int slot) {
    char path[280];
    FIL f;
    unsigned int br = 0;
    nes_slot_path(path, ".fc", slot, "");
    if (f_open(&f, path, FA_READ) != FR_OK)
        return 0;
    int size = f_size(&f), r = size <= FCS_SIZE ? f_read(&f, fcs_file, size, &br) : FR_DENIED;
    f_close(&f);
    return r == FR_OK && br == size ? size : 0;
}

// Did FCEUX (or tools/fcs.py) write the FCEUX state of this slot?
static bool fcs_foreign(int slot) {
    char path[280];
    FIL f;
    unsigned int br = 0;
    nes_slot_path(path, ".fc", slot, "");
    if (f_open(&f, path, FA_READ) != FR_OK)
        return false;
    int r = f_read(&f, fcs_file, FCS_MARK_SIZE, &br);
    f_close(&f);
    return r == FR_OK && br == FCS_MARK_SIZE && !fcs_is_ours(fcs_file);
}

// Show the picture that is in the FCEUX state of a slot
static bool fcs_show(int slot) {
    const uint8_t *data, *p;
    int used, size = fcs_read(slot);
    if (!size || fcs_unpack(fcs_file, size, fcs_buf, FCS_SIZE, &data, &used) || !(p = fcs_picture(data, used)))
        return false;
    volatile uint32_t *w = NES_PICTURE;
    for (int i = 0; i < PICTURE_SIZE; i++)
        w[i] = p[i] & 63;
    return true;
}

// Convert the FCEUX state of a slot into nes_state. The NES must be frozen. Returns 0 or an error text
static const char *nes_state_from_fcs(int slot) {
    fcs_state s = nes_state_fcs();
    int size = fcs_read(slot);
    if (!size)
        return "Cannot read this file";
    if (fcs_chain_bits(&s) && fcs_chain_bits(&s) != reg_state_length)
        return "State is for another\ncore version";
    copy_words(nes_state.chr, NES_CHRRAM, 2048);        // stays the same if it is ROM
    const char *e = fcs_import(&s, fcs_file, size, fcs_buf, FCS_SIZE);
    nes_state.chain_bits = reg_state_length;
    return e;
}

// Save the running game with the picture in picture_now
static bool nes_state_save(int slot) {
    char path[280], tmp[280], picture[280], fceux[280];
    int r;

    // copy everything while the NES is frozen, and write it to the card after that
    int ext_size = nes_state_capture();
    nes_pause(overlay_status());                // stays frozen until the menu is closed
    if (ext_size < 0) {
        message("Cannot stop the game", 1);
        return false;
    }

    // write a temporary file first, so that there is always a complete one
    uint32_t start = time_millis();
    nes_slot_path(path, ".ss", slot, "");
    nes_slot_path(tmp, ".st", slot, "");
    nes_slot_path(picture, ".ss", slot, ".bmp");
    nes_slot_path(fceux, ".fc", slot, "");
    r = f_mkdir("/saves");
    if (r == FR_OK || r == FR_EXIST)
        r = write_file(tmp, &nes_state, sizeof(nes_state), nes_state_ext, ext_size);
    if (r == FR_OK) {
        f_unlink(picture);                      // never the old picture with the new state
        f_unlink(fceux);
        r = f_unlink(path);
        if (r == FR_OK || r == FR_NO_FILE)
            r = f_rename(tmp, path);
    }
    if (r != FR_OK) {
        uart_printf("Cannot write state: %d\n", r);
        message("Cannot write state\nto the SD card", 1);
        return false;
    }
    uart_printf("Saved state: %s, %d ms\n", path, time_millis() - start);
    if (fpga_build()) {
        start = time_millis();
        picture_to_bmp(picture_now);
        r = write_file(picture, bmp, BMP_SIZE, 0, 0);
        uart_printf("Saved picture: %d, %d ms\n", r, time_millis() - start);
        if (r != FR_OK) {
            message("The state is saved, but\nnot its picture", 1);
            return true;
        }
    }
    start = time_millis();
    fcs_state s = nes_state_fcs();
    int size = 0;
    const char *e = fcs_export(&s, true, fcs_file, FCS_SIZE, &size);
    uint32_t converted = time_millis();
    if (e) {                                    // FCEUX does not have this mapper
        uart_printf("No state for FCEUX: %s\n", e);
        return true;
    }
    r = write_file(fceux, fcs_file, size, 0, 0);
    uart_printf("Saved for FCEUX: %d, %d bytes, %d + %d ms\n", r, size, converted - start, time_millis() - converted);
    if (r != FR_OK)
        message("The state is saved, but\nnot the file for FCEUX", 1);
    return true;
}

// read a file into nes_state. return 0: OK, 1: no file, 2: bad file, 3: for another ROM or version
static int nes_state_read(const char *path) {
    FIL f;
    unsigned int br = 0;
    int r = f_open(&f, path, FA_READ);
    if (r != FR_OK)
        return r == FR_NO_FILE || r == FR_NO_PATH ? 1 : 2;
    int ext_size = nes_state_ext_size();
    unsigned int br2 = 0;
    bool ok = f_size(&f) == sizeof(nes_state) + ext_size;
    r = f_read(&f, &nes_state, sizeof(nes_state), &br);
    if (r == FR_OK && ok && ext_size) {
        r = f_read(&f, nes_state_ext, ext_size, &br2);
        ok = br2 == ext_size && nes_state_ext[ext_size/4 - 1] == sum_words(nes_state_ext, ext_size/4 - 1);
    }
    f_close(&f);
    if (r != FR_OK || br < 32 || nes_state.magic != NES_STATE_MAGIC)
        return 2;
    if (nes_state.version != NES_STATE_VERSION || nes_state.size != sizeof(nes_state) + ext_size ||
        nes_state.chain_bits != reg_state_length || nes_state.rom_sum != nes_rom_sum ||
        nes_state.mapper != nes_rom_mapper)
        return 3;
    return ok && nes_state.sum == nes_state_sum() ? 0 : 2;
}

static bool nes_state_load(int slot, bool fceux) {
    char path[280];

    // check the whole file before changing anything in the NES
    uint32_t start = time_millis();
    nes_slot_path(path, fceux ? ".fc" : ".ss", slot, "");
    int r = 0;
    if (fceux) {
        const char *e = nes_state_from_fcs(slot);
        if (e) {
            message((char *)e, 1);
            return false;
        }
    } else
        r = nes_state_read(path);
    if (r == 1) {                               // power was lost between deleting the old file and renaming the new one
        nes_slot_path(path, ".st", slot, "");
        r = nes_state_read(path);
        if (r == 2)
            r = 1;                              // never completed
    }
    if (r) {
        message(r == 1 ? "No saved state\nin this slot" :
                r == 2 ? "State file is damaged" :
                         "State is for another ROM\nor core version", 1);
        return false;
    }

    if (!nes_freeze()) {
        message("Cannot stop the game", 1);
        return false;
    }
    int bits = nes_state.chain_bits;
    for (int i = 0; i < bits; i += 32) {
        reg_state_mode = min(bits - i, 32);
        reg_state_data = *nes_state_chain(i);
    }
    for (int i = 0; i < 256; i++)
        NES_OAM[i] = ((uint8_t *)nes_state.oam)[i];
    for (int i = 0; i < 32; i++)
        NES_PALETTE[i] = ((uint8_t *)nes_state.palette)[i];
    copy_words(NES_RAM, nes_state.ram, 512);
    copy_words(NES_VRAM, nes_state.vram, 512);
    copy_words(NES_CHRRAM, nes_state.chr, 2048);
    copy_words(NES_CARTRAM, nes_state.cartram, 2048);
    nes_state_regions(nes_state_ext + NES_STATE_EXT_CHAIN, true, true);
    (void)reg_state_data;                       // waits until the last bit is shifted
    nes_pause(overlay_status());                // stays frozen until the menu is closed
    uart_printf("Loaded state: %s, %d ms\n", path, time_millis() - start);
    return true;
}

// Write the picture of the frozen game to /screenshots/<game>-001.bmp, or the next free number. Shows a message at the end.
void nes_screenshot() {
    static FILINFO fno;
    char path[272];
    char *name = path + 13;                     // behind "/screenshots/"
    DIR dir;
    int r, last = 0;

    if (nes_test_mode) {
        message("Test mode: nothing saved\nLoad game again to save", 1);
        return;
    }
    if (!(reg_state_ctrl & 2)) {                // not frozen
        message("Cannot stop the game", 1);
        return;
    }
    status("Saving screenshot...");

    // the name of the game without .srm, and not too long for a file name
    strcpy(path, "/screenshots/");
    int len = min(strlen(core_backup_name) - 4, 240);
    strncpy(name, core_backup_name, len);
    name[len] = '-';
    name[len + 1] = 0;

    // find the highest number so far
    r = f_mkdir("/screenshots");
    if (r == FR_OK || r == FR_EXIST)
        r = f_opendir(&dir, "/screenshots");
    if (r == FR_OK) {
        while ((r = f_readdir(&dir, &fno)) == FR_OK && fno.fname[0]) {
            char *p = fno.fname + len + 1;
            if (strlen(fno.fname) != len + 8 || strcasecmp(p + 3, ".bmp"))
                continue;
            int n = 0, i = 0;
            for (; i < 3 && p[i] >= '0' && p[i] <= '9'; i++)
                n = n * 10 + p[i] - '0';
            p[0] = 0;
            if (i == 3 && n > last && strcasecmp(fno.fname, name) == 0)
                last = n;
        }
        f_closedir(&dir);
    }
    if (r == FR_OK && ++last > 999) {
        message("999 screenshots of this\ngame. Delete some first", 1);
        return;
    }
    char *number = name + len + 1;
    number[0] = '0' + last / 100;
    number[1] = '0' + last / 10 % 10;
    number[2] = '0' + last % 10;
    strcpy(number + 3, ".bmp");

    if (r == FR_OK) {
        picture_get(picture_now);
        picture_to_bmp(picture_now);
        r = write_file(path, bmp, BMP_SIZE, 0, 0);
    }
    if (r != FR_OK) {
        uart_printf("Cannot write screenshot: %d\n", r);
        message("Cannot write screenshot\nto the SD card", 1);
        return;
    }
    uart_printf("Saved screenshot: %s\n", path);
    char text[] = "Screenshot 000 saved\nin /screenshots";
    strncpy(text + 11, number, 3);
    message(text, 1);
}

// Close the menu once the buttons are released, so that the game does not see them
void close_menu() {
    int joy1, joy2, start = time_millis();
    do
        joy_get(&joy1, &joy2);
    while ((joy1 || joy2) && time_millis() - start < 3000);
    delay(20);
    overlay(0);
}

#define FPGA_SEE_THROUGH 13                     // first FPGA build with a see-through menu and a picture that we can change

// Text for the see-through menu: spaces are black too. The picture shows only where nothing was written
static void label(int x, int y, const char *text) {
    for (; *text; text++, x++) {
        cursor(x, y);
        putchar(*text == ' ' ? 0 : *text);      // character 0 is empty too, but not see-through
    }
}

// which slots of this game have a file
#define SLOT_STATE 1
#define SLOT_PICTURE 2
#define SLOT_FCEUX 4
#define SLOT_USED (SLOT_STATE | SLOT_FCEUX)
static void slot_scan(uint8_t *slots) {
    static FILINFO fno;
    char name[256];
    DIR dir;
    int len = strlen(core_backup_name) - 3;     // with the dot
    memset(slots, 0, 10);
    strcpy(name, core_backup_name);
    name[len] = 0;
    if (f_opendir(&dir, "/saves") != FR_OK)
        return;
    while (f_readdir(&dir, &fno) == FR_OK && fno.fname[0]) {
        if (strlen(fno.fname) < len + 3)
            continue;
        char kind[8];
        strncpy(kind, fno.fname + len, 7);
        kind[7] = 0;
        fno.fname[len] = 0;
        int slot = kind[2] - '0';
        if (strcasecmp(fno.fname, name) || slot < 0 || slot > 9)
            continue;
        kind[2] = '#';
        if (!strcasecmp(kind, "ss#") || !strcasecmp(kind, "st#"))
            slots[slot] |= SLOT_STATE;
        else if (!strcasecmp(kind, "ss#.bmp"))
            slots[slot] |= SLOT_PICTURE;
        else if (!strcasecmp(kind, "fc#"))
            slots[slot] |= SLOT_FCEUX;
    }
    f_closedir(&dir);
}

static void wait_release() {
    int joy1, joy2;
    do {
        serial_poll();
        joy_get(&joy1, &joy2);
    } while (joy1 || joy2);
    delay(20);
}

// "Save state" and "Load state": choose one of the 10 slots, and see the picture of each. Returns true if the menu can be closed
static bool slot_menu(bool save) {
    uint8_t slots[10];
    char path[280];
    int joy1, joy2, joy, slot = -1, shown = -1;
    bool view = fpga_build() >= FPGA_SEE_THROUGH, draw = true, ask = false, ok = false, fceux = false;

    if (nes_test_mode && save) {
        message("Test mode: nothing saved\nLoad game again to save", 1);
        return false;
    }
    if (!nes_state_supported())
        return false;
    if (!(reg_state_ctrl & 2)) {                // not frozen
        message("Cannot stop the game", 1);
        return false;
    }
    slot_scan(slots);
    // Start with the first empty slot to save, and with the last used one to load. The order is 1-9, 0
    if (!save && slot_last >= 0 && slots[slot_last] & SLOT_USED)
        slot = slot_last;
    for (int i = 1; i <= 10 && slot < 0; i++)
        if (!(slots[i % 10] & SLOT_USED) == save)
            slot = i % 10;
    if (slot < 0 && !save) {
        message("No saved state\nfor this game", 1);
        return false;
    }
    if (slot < 0)
        slot = slot_last >= 0 ? slot_last : 1;

    if (fpga_build())
        picture_get(picture_now);
    clear();
    if (view)
        reg_textdisp = 0x03000000;              // see-through
    wait_release();
    for (;;) {
        bool used = slots[slot] & SLOT_USED;
        if (draw) {
            draw = false;
            char line[32];
            strcpy(line, save ? " Save state: slot 0 (empty) " : " Load state: slot 0         ");
            line[18] = '0' + slot;
            // The file for FCEUX, if FCEUX wrote it (newer than our state), or if there is nothing else
            fceux = slots[slot] & SLOT_FCEUX && (!(slots[slot] & SLOT_STATE) || fcs_foreign(slot));
            if (used)
                strcpy(line + 19, fceux ? " (FCEUX) " : "         ");
            label(2, 1, line);
            for (int i = 1; i <= 10; i++) {     // all slots: a number, or a dot if empty
                char mark[4] = " . ";
                if (slots[i % 10] & SLOT_USED)
                    mark[1] = '0' + i % 10;
                if (i % 10 == slot)
                    mark[0] = '[', mark[2] = ']';
                label(i * 3 - 2, 2, mark);
            }
            label(1, 23, ask ? " Overwrite?  A: yes   B: no   " : save ? " A: save   B: back   Up/Down  " :
                                                                         " A: load   B: back   Up/Down  ");
        }
        serial_poll();
        joy_get(&joy1, &joy2);
        joy = joy1 | joy2;
        // The picture, once no button is held: not for all slots in between
        if (slot != shown && !(joy & 0xf0)) {
            shown = slot;
            if (view) {
                cursor(9, 13);
                print("            ");

                nes_slot_path(path, ".ss", slot, ".bmp");
                uint32_t start = time_millis();
                bool found = used && (fceux ? fcs_show(slot) : (slots[slot] & SLOT_PICTURE) && bmp_show(path));
                if (found)
                    uart_printf("Picture of slot %d: %d ms\n", slot, time_millis() - start);
                else if (!used)
                    picture_put(picture_now);   // what would be saved here
                else {
                    memset(bmp, 0x0f, PICTURE_SIZE);
                    picture_put(bmp);
                }
                if (used && !found)
                    label(9, 13, " No picture ");
            }
            continue;                           // a button may have been pressed meanwhile
        }
        if (serial_load[0])                     // the PC starts another game
            break;
        if (reset_buttons(joy1)) {
            reset_poll(joy1);
            if (view)
                reg_textdisp = 0x03000000;
            continue;
        }
        if (joy & 0x101) {                      // NES A
            wait_release();
            if (save && used && !ask) {
                ask = draw = true;
                continue;
            }
            label(1, 23, save ? " Saving...                    " : " Loading...                   ");
            ok = save ? nes_state_save(slot) : nes_state_load(slot, fceux);
            if (ok)
                slot_last = slot;
            break;
        }
        if (joy & 0x202) {                      // NES B
            wait_release();
            if (!ask)
                break;
            ask = false;
            draw = true;
            continue;
        }
        int step = joy & 0xa0 ? 1 : joy & 0x50 ? 9 : 0;     // down and right, up and left
        if (step && !ask) {
            do
                slot = (slot + step) % 10;
            while (!save && !(slots[slot] & SLOT_USED));
            draw = true;
            delay(150);
        }
    }
    if (view && !ok) {
        picture_put(picture_now);
        clear();
        overlay(1);                             // black background again
    }
    return ok;
}

void backup_load(char *name, int size) {
    core_backup_valid = false;
    if (!option_backup_bsram || size == 0) return;
    char path[266] = "/saves/";
    FILINFO fno;
    uint8_t *bsram = (uint8_t *)0x700000;			// directly read into BSRAM

    if (f_stat(path, &fno) != FR_OK) {
        if (f_mkdir(path) != FR_OK) {
            status("Cannot create /saves");
            uart_printf("Cannot create /saves\n");
            goto backup_load_crc;
        }
    }
    strcat(path, core_backup_name);
    uart_printf("Loading save file from: %s\n", core_backup_name);
    FIL f;
    if (f_open(&f, path, FA_READ) != FR_OK) {
        core_backup_valid = true;					// new save file, mark as valid
        uart_printf("Cannot open save file, assuming new\n");
        goto backup_load_crc;
    }
    uint8_t *p = bsram;	
    unsigned int load = 0;
    while (load < size) {
        unsigned int br;
        if (f_read(&f, p, 1024, &br) != FR_OK || br < 1024) 
            break;
        p += br;
        load += br;
    }
    core_backup_valid = true;
    f_close(&f);
    uart_printf("Save file loaded\n", load);

backup_load_crc:
    if (CORE_ID == CORE_SNES) {
        snes_bsram_crc16 = gen_crc16(bsram, size);
        uart_printf("CRC16: %x\n", snes_bsram_crc16);
    }
    if (CORE_ID == CORE_GBA)
        reg_cartram_dirty = 0;

    return;
}

// return 0: successfully saved, 1: BSRAM unchanged, 2: file write failure
int backup_save(char *name, int size) {
    if (!option_backup_bsram || !core_backup_valid || size == 0) return 1;
    char path[266] = "/saves/";
    FIL f;
    uint8_t *bsram = (uint8_t *)0x700000;		// directly read from BSRAM
    int r = 0;

    uart_printf("backup_save: start\n");

    // first check if BSRAM content is changed since last save
    if (CORE_ID == CORE_SNES) {
        // SNES uses CRC check
        int newcrc = gen_crc16(bsram, size);
        uart_printf("New CRC: %x, size=%d\n", newcrc, size);
        if (newcrc == snes_bsram_crc16) {
            r = 1;
            goto save_end;
        }
        snes_bsram_crc16 = newcrc;
    } else {
        // GBA uses dirty flag
        if (reg_cartram_dirty == 0) {
            r = 1;
            uart_printf("Save data not changed\n");
            goto save_end;
        }
        uart_printf("Save data CHANGED\n");
        reg_cartram_dirty = 0;
    }

    strcat(path, core_backup_name);
    if (f_open(&f, path, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) {
        status("Cannot write save file");
        uart_printf("Cannot write save file");
        r = 2;
        goto save_end;
    }
    unsigned int bw;
    // for (int off = 0; off < size; off += bw) {
    // 	if (f_write(&f, bsram, 1024, &bw) != FR_OK) {
    uart_printf("Writing save file to: %s, len=%d\n", core_backup_name, size);
    if (f_write(&f, bsram, size, &bw) != FR_OK || bw != size) {
        status("Write failure");
        uart_printf("Write failure, bw=%d\n", bw);
        r = 2;
        goto bsram_save_close;
    }
    // }

bsram_save_close:
    f_close(&f);

save_end:
    uart_printf("backup_save: end\n");
    return r;
}

int backup_success_time;
void backup_process() {
    if (!core_running)
        return;
    int size = 0;
    if (CORE_ID == CORE_GBA) {
        // if (gba_backup_type == GBA_BACKUP_NONE || gba_backup_type == GBA_BACKUP_EEPROM)     // disable EEPROM persistence for now
        if (gba_backup_type == GBA_BACKUP_NONE)
            return;
        if (gba_backup_type == GBA_BACKUP_FLASH1M) 
            size = 128*1024;
        else if (gba_backup_type == GBA_BACKUP_EEPROM)
            size = 8*1024;
        else
            size = 64*1024;
    } else if (CORE_ID == CORE_SNES) {
        if (!option_backup_bsram || core_backup_size == 0)
            return;
        size = core_backup_size;
    } else if (CORE_ID == CORE_NES) {
        if (time_millis() - core_backup_time >= 10000)
            nes_backup_save();
        return;
    } else
        return;
    int t = time_millis();
    if (t - core_backup_time >= 10000) {                    // need to save
        // uart_printf("CHECK 4F4=%x\n", *(volatile uint32_t *)0x4f4);
        uart_printf("Check backup: type=%d, size=%d\n", gba_backup_type, size);
        int r = backup_save(core_backup_name, size);
        // uart_printf("CHECK 4F4=%x\n", *(volatile uint32_t *)0x4f4);
        if (r == 0)
            backup_success_time = t;
        if (backup_success_time != 0) {
            status("");
            printf("Backup saved to sdcard %ds ago ", (t-backup_success_time)/1000);
            print_hex_digits(snes_bsram_crc16, 4);
        }
        core_backup_time = t;
    }
}

#define CRC16 0x8005

uint16_t gen_crc16(const volatile uint8_t *data, int size) {
    uint16_t out = 0;
    int bits_read = 0, bit_flag;

    /* Sanity check: */
    if(data == NULL)
        return 0;

    while(size > 0)
    {
        bit_flag = out >> 15;

        /* Get next bit: */
        out <<= 1;
        out |= (*data >> bits_read) & 1; // item a) work from the least significant bits

        /* Increment bit counter: */
        bits_read++;
        if(bits_read > 7)
        {
            bits_read = 0;
            data++;
            size--;
        }

        /* Cycle check: */
        if(bit_flag)
            out ^= CRC16;

    }

    // item b) "push out" the last 16 bits
    int i;
    for (i = 0; i < 16; ++i) {
        bit_flag = out >> 15;
        out <<= 1;
        if(bit_flag)
            out ^= CRC16;
    }

    // item c) reverse the bits
    uint16_t crc = 0;
    i = 0x8000;
    int j = 0x0001;
    for (; i != 0; i >>=1, j <<= 1) {
        if (i & out) crc |= j;
    }

    return crc;
}

// Start the game that the PC has asked for
static void load_from_pc() {
    static char pwd_was[PWD_SIZE];
    static FILINFO info;
    char *name = strrchr(serial_load, '/');

    overlay(1);
    strcpy(pwd_was, pwd);                       // the game list stays where it was
    f_stat(serial_load, &info);
    strcpy(file_names[0], name + 1);
    file_sizes[0] = info.fsize;
    *name = '\0';
    strcpy(pwd, serial_load);
    serial_load[0] = '\0';
    if (loadnes(0) != 0)
        message("Cannot load rom", 1);
    serial_test = false;
    strcpy(pwd, pwd_was);
}

int main() {
    CORE_ID = reg_core_id;
    overlay(1);

    // initialize UART
    if (CORE_ID == 3) {     // GBA core uses 16.78Mhz clock
        reg_uart_clkdiv = 138; // 16777216 / 115200;
    } else {
        reg_uart_clkdiv = 187; // 21505400 / 115200;
    }

    sd_init();
    delay(100);
    DEBUG("CORE_ID=%d\n", CORE_ID);
    
    int mounted = 0;
    while(!mounted) {
        for (int attempts = 0; attempts < 255; attempts++) {
            if (f_mount(&fs, "", 0) == FR_OK) {
                mounted = 1;
                break;
            }
        }
        if (!mounted)
            message("Insert SD card and press any key", 1);
    }

    int r = load_option();
    if (r == 2) {	// file corrupt
        clear();
        message("Option file corrupt and is not loaded",1);
    } else if (r == 1) {	// file not exist
        // clear();
        // message("Cannot open option file",1);
    }

    for (;;) {
        // main menu
        clear();
        cursor(2, 10);
        //     01234567890123456789012345678901
        if (CORE_ID == 1)
            print("== Welcome to NESTang++ ==");
        else if (CORE_ID == 2)
            print("~~~ Welcome to SNESTang ~~~");
        else if (CORE_ID == 3)
            print("### Welcome to GBATang ###");
        else if (CORE_ID == 4)
            print("@@@ Welcome to MDTang @@@");
        else
            print("--- Welcome to New Core ---");

        cursor(2, 12);
        print("1) Load ROM from SD card\n");
        cursor(2, 13);
        print("2) Setup\n");
        bool states = CORE_ID == CORE_NES && core_running;
        if (states) {
            cursor(2, 14);
            print("3) Save state\n");
            cursor(2, 15);
            print("4) Load state\n");
        }
        bool shots = states && fpga_build();    // older FPGA cores cannot give us the picture
        bool plays = states && fpga_build() >= FPGA_PLAYBACK;
        if (shots) {
            cursor(2, 16);
            print("5) Save screenshot\n");
        }
        if (plays) {
            cursor(2, 17);
            print("6) Record / playback\n");
        }
        cursor(2, 18);
        print("Version: ");
        print(build_date);
        cursor(2, 19);
        print("Build:   ");
        print(build_tag);
        if (CORE_ID == CORE_NES) {
            cursor(2, 20);
            print("FPGA:    ");
            if (fpga_build())
                printf("%d", fpga_build());
            else
                print("old");
        }
        if (nes_test_mode && core_running) {
            cursor(2, 22);
            print("Test mode: nothing is saved");
        }

        delay(300);

        int choice = 0;
        for (;;) {
            int r = joy_choice(12, plays ? 6 : shots ? 5 : states ? 4 : 2, &choice, OSD_KEY_CODE);
            if (serial_load[0]) choice = -1;
            if (r == 1 || choice < 0) break;
        }

        if (choice < 0) {
            load_from_pc();
            if (playback_armed)
                playback_run(OSD_KEY_CODE);
        } else if (choice == 0) {
            int rom;
            delay(300);
            menu_loadrom(&rom);
        } else if (choice == 1) {
            delay(300);
            menu_setup();
            continue;
        } else if (choice == 2) {
            if (slot_menu(true))
                close_menu();
        } else if (choice == 3) {
            if (slot_menu(false))
                close_menu();
        } else if (choice == 4) {
            nes_screenshot();               // the game stays frozen and the menu open
        } else if (choice == 5) {
            playback_menu(OSD_KEY_CODE);             // the game is started in the next round, see serial_load
        }
    }
}
