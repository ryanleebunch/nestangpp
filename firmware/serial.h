// Shared by serial.c (protocol of tools/nestang.py) and terminal.c (typed commands and Y-modem)
#ifndef SERIAL_H
#define SERIAL_H

#include <stdbool.h>
#include <stdint.h>

#define SERIAL_WAKE  0x10       // the first byte of tools/nestang.py

// Errors above those of FatFs
#define ERR_REQUEST  100        // unknown or malformed request
#define ERR_CHECK    101        // the file on the card is not the one that was sent
#define ERR_IN_USE   102        // save file of the running game
#define ERR_EXISTS   103
#define ERR_FULL     104
#define ERR_NO_GAME  105        // no game is running
#define ERR_CRASHED  106        // the 6502 executes no instructions
#define ERR_FPGA     107        // the FPGA build is too old
#define ERR_MAPPER   108        // no save states for this mapper

int receive_byte(int ms);       // -1 after `ms` of silence

// A file from the PC goes to a temporary file, which is read back and checked before it replaces anything. 0: OK, or an error
int upload_open(const char *path, uint32_t size, bool overwrite);
int upload_write(const uint8_t *p, int len);
int upload_finish(uint32_t crc, uint32_t time, bool overwrite);     // CRC-32, date and time as in FatFs
void upload_cancel();

int file_delete(const char *path);
int file_move(const char *from, const char *to);
int folder_create(const char *path);

bool terminal();                // returns true if tools/nestang.py wants to start

#endif
