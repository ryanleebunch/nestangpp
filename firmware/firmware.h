#ifndef FIRMWARE_H
#define FIRMWARE_H


// Load backup file content into SNES BSRAM. If no such file exists, this creates an empty one.
// name: save file name (.srm)
// size: in number of KB
void backup_load(char *name, int size);

// Save current BSRAM content on to SD card.
// name: save file name (.srm)
// size: in number of KB
int backup_save(char *name, int size);

// Saves every 10 seconds
void backup_process();

// NES battery saves (8KB). Writes the save file now if the cartridge RAM has changed.
// return 0: saved, 1: nothing to save, 2: failure
int nes_backup_save();

// Fills cartridge RAM from the save file, or clears it
void nes_backup_load(bool has_backup);
bool nes_has_backup(const uint8_t *hdr);
int nes_mapper(const uint8_t *hdr);

// Saves the picture of the running game to /screenshots. The NES must be frozen, as it is behind the menu
void nes_screenshot();

// Write a file from two parts in memory. A file that is not complete is deleted. 0: OK, or an error of FatFs
int write_file(const char *path, const void *a, int size_a, const void *b, int size_b);

// Stops the NES (on = 1) or lets it run
void nes_pause(int on);

// Copy the state of the running game to memory, in two parts as in a .ss1 file. The NES stays frozen.
// Returns the size of the second part, or -1 if it is not possible
int nes_state_capture();
bool nes_state_possible();
extern struct nes_state nes_state;
extern uint32_t nes_state_ext[];
uint32_t nes_state_size();                      // of the first part

// Build number of the FPGA core, 0 for older ones
int fpga_build();

// serial.c: file transfer with a PC. serial_files_changed is set when files or folders were added, moved or deleted
void serial_poll();
extern bool serial_files_changed;
extern char serial_load[];                      // game that the PC wants to start, or ""
extern bool serial_test;                        // start it in test mode, see nes_test_mode
uint32_t joy_remote();                          // buttons "pressed" by the PC in the menu

extern uint32_t CORE_ID;

// build.c
extern const char build_date[], build_tag[];

int loadnes(int rom);
int loadsnes(int rom);
int loadgba(int rom);
int loadmd(int rom);

void message(char *msg, int center);

void status(char *msg);

#define CRC16 0x8005

uint16_t gen_crc16(const volatile uint8_t *data, int size);
uint32_t crc32(uint32_t crc, const uint8_t *p, int n);     // of one block, or of several in a row. Start with 0

#endif