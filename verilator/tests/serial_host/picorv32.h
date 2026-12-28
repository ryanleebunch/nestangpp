// Stands in for firmware/picorv32.h: serial.c, terminal.c and FatFs run as a program on the PC, see host.cpp
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
uint32_t time_millis();
void delay(int ms);
int sd_init();
#ifdef __cplusplus
}
struct Uart { operator uint32_t(); void operator=(uint32_t c); };
extern Uart reg_uart_data;
extern volatile uint32_t reg_state_ctrl, reg_state_run, reg_state_joy, reg_textdisp, reg_joystick, reg_sys_reset;
extern volatile uint32_t *NES_PICTURE;
#define SCREEN_SIZE (28*32)
int overlay_status();
void screen_save(char *), screen_restore(const char *);
int uart_printf(const char *, ...);
#endif
