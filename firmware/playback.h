// Recording and playback of button presses (.btn files), see playback.c
#ifndef PLAYBACK_H
#define PLAYBACK_H
#include <stdbool.h>
#include <stdint.h>

#define FPGA_PLAYBACK 16                        // first FPGA build in which a game always starts in the same way

extern bool playback_armed;                     // the next game that starts is recorded, or played from the file in memory

void playback_menu(int menu_key);               // "Record", or choose a file. The main loop starts it
const char *playback_load(const char *path, bool again);    // read a file and arm it. Returns 0, or a text why it is not possible
void playback_start();                          // called by loadnes() right before the NES leaves reset
void playback_run(int menu_key);                // plays or records until the end

#endif
