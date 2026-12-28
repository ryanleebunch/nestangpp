
// Original author: Bruno Levy
// https://github.com/BrunoLevy/learn-fpga/blob/master/FemtoRV/FIRMWARE/LIBFEMTORV32/spi_sd.c
//
// Changes by nand2mario, 1/2014
// - Use byte-based PIO instead of bit-banging
// - Simplified initialization process

#include <stdbool.h>
#include "picorv32.h"

// How to use MMC/SDC: http://elm-chan.org/docs/mmc/mmc_e.html
// SD over SPI: https://onlinedocs.microchip.com/pr/GUID-F9FE1ABC-D4DD-4988-87CE-2AFD74DEA334-en-US-3/index.html?GUID-48879CB2-9C60-4279-8B98-E17C499B12AF
// http://www.dejazzer.com/ee379/lecture_notes/lec12_sd_card.pdf
// https://electronics.stackexchange.com/questions/77417/what-is-the-correct-command-sequence-for-microsd-card-initialization-in-spi
// send and receive a byte over SPI to sd card
uint8_t spi_send(uint8_t x) {
	reg_spimaster_byte = x;			// send
	return reg_spimaster_byte;		// receive
}

uint32_t spi_send_word(uint32_t x) {
    reg_spimaster_word = x;
    return reg_spimaster_word;
}

uint8_t spi_receive() {
    return spi_send(0xff);
}

uint32_t spi_receive_word() {
    return spi_send_word(0xFFFFFFFF);
}

uint8_t spi_sendrecv(uint8_t x) {
    spi_send(x);
    return spi_receive();
}

void spi_readblock(uint8_t *ptr, int length) {
    int i = 0;
    if ((((uint32_t)ptr) & 3) == 0) {   // aligned on word boundaries
        // Transfer in 4-byte words. The next one waits until the last one is done
        for (; i+16<=length; i+=16) {
            uint32_t *w = (uint32_t *)ptr;
            reg_spimaster_word = 0xffffffff; w[0] = reg_spimaster_word;
            reg_spimaster_word = 0xffffffff; w[1] = reg_spimaster_word;
            reg_spimaster_word = 0xffffffff; w[2] = reg_spimaster_word;
            reg_spimaster_word = 0xffffffff; w[3] = reg_spimaster_word;
            ptr += 16;
        }
    }
    for (; i<length; i++) {
        *ptr++ = spi_receive();
    }
}

void spi_writeblock(const uint8_t *ptr, int length) {
    int i = 0;
    if ((((uint32_t)ptr) & 3) == 0) {   // aligned on word boundaries
        for (; i+16<=length; i+=16) {
            const uint32_t *w = (const uint32_t *)ptr;
            reg_spimaster_word = w[0]; reg_spimaster_word = w[1];
            reg_spimaster_word = w[2]; reg_spimaster_word = w[3];
            ptr += 16;
        }
    }
    for (; i<length; i++) {
        spi_send(*ptr++);
    }
}

#define CMD0_GO_IDLE_STATE              0
#define CMD1_SEND_OP_COND               1
#define CMD8_SEND_IF_COND               8
#define CMD12_STOP_TRANSMISSION         12
#define CMD17_READ_SINGLE_BLOCK         17
#define CMD18_READ_MULTIPLE_BLOCK       18
#define CMD25_WRITE_MULTIPLE_BLOCK      25
#define CMD24_WRITE_SINGLE_BLOCK        24
#define CMD32_ERASE_WR_BLK_START        32
#define CMD33_ERASE_WR_BLK_END          33
#define CMD38_ERASE                     38
#define ACMD41_SD_SEND_OP_COND          41
#define CMD55_APP_CMD                   55
#define CMD58_READ_OCR                  58

#define CMD_START_BITS                  0x40
#define CMD0_CRC                        0x95
#define CMD8_CRC                        0x87

#define OCR_SHDC_FLAG                   0x40
#define CMD_OK                          0x01

#define CMD8_3V3_MODE_ARG               0x1AA

#define ACMD41_HOST_SUPPORTS_SDHC       0x40000000

#define CMD_START_OF_BLOCK              0xFE
#define CMD12_CRC                       0x61
#define CMD25_START_OF_BLOCK            0xFC
#define CMD25_STOP                      0xFD
#define CMD_DATA_ACCEPTED               0x05

static int sdhc_card = 0;

uint8_t sd_send_command(uint8_t cmd, uint32_t arg) {
    uint8_t response = 0xFF;
    uint8_t status;

    // If non-SDHC card, use byte addressing rather than block (512) addressing
    if(!sdhc_card) {
        switch (cmd) {
            case CMD17_READ_SINGLE_BLOCK:
            case CMD18_READ_MULTIPLE_BLOCK:
            case CMD25_WRITE_MULTIPLE_BLOCK:
            case CMD24_WRITE_SINGLE_BLOCK:
            case CMD32_ERASE_WR_BLK_START:
            case CMD33_ERASE_WR_BLK_END:
		        arg *= 512;
		        break;
        }
    }

    spi_send(cmd | CMD_START_BITS);
    spi_send((arg >> 24));
    spi_send((arg >> 16));
    spi_send((arg >> 8));
    spi_send((arg >> 0));    

    // CRC required for CMD8 (0x87) & CMD0 (0x95) - default to CMD0
    spi_send((cmd == CMD8_SEND_IF_COND) ? CMD8_CRC : CMD0_CRC);    

    // Wait for response (i.e MISO not held high)
    int count = 0;
    while((response = spi_receive()) == 0xff) {
        if(count > 500) {
                break;
        }
        ++count;   
    }

    // CMD58 has a R3 response
    if(cmd == CMD58_READ_OCR && response == 0x00) {
        // Check for SDHC card
        status = spi_receive();
        if(status & OCR_SHDC_FLAG) {
                sdhc_card = 1;
        } else {
                sdhc_card = 0;
        }
        // Ignore other response bytes for now
        spi_receive();
        spi_receive();
        spi_receive();
    } else if (cmd == CMD8_SEND_IF_COND && response == CMD_OK) {
        // CMD8 has a R7 response with 32-bit return value
        spi_receive();
        spi_receive();
        spi_receive();
        spi_receive();
    }

    // Additional 8 clock cycles over SPI
    spi_send(0xFF);

    return response;
}

int flag;

int sd_init() {
    int retries = 0;
    uint8_t response = 0xFF;
    uint8_t sd_version;

    // 74 or more clock pulses to SCLK
    for (int i = 0; i < 10; i++)
        spi_send(0xff);

    retries = 0;
    do {
        response = sd_send_command(CMD0_GO_IDLE_STATE, 0);
        if(retries++ > 8) {
            DEBUG("SD init failure: CMD0\n");
            return -1;
        }
    } while(response != CMD_OK);

    spi_send(0xff);
    spi_send(0xff);

    // Set to default to compliance with SD spec 2.x
    sd_version = 2; 

    // Send CMD8 to check for SD Ver2.00 or later card
    flag = 1;
    retries = 0;
    do {
        // Request 3.3V (with check pattern)
        response = sd_send_command(CMD8_SEND_IF_COND, CMD8_3V3_MODE_ARG);
        if(retries++ > 8) {
            // No response then assume card is V1.x spec compatible
            sd_version = 1;
            break;
        }
    } while(response != CMD_OK);
   
    retries = 0;
    do {
        // Send CMD55 (APP_CMD) to allow ACMD to be sent
        response = sd_send_command(CMD55_APP_CMD,0);
        // delay(100);
        // Inform attached card that SDHC support is enabled
        response = sd_send_command(ACMD41_SD_SEND_OP_COND, ACMD41_HOST_SUPPORTS_SDHC);
        if(retries++ > 128) {
	        // CS_H(1);
            DEBUG("SD init failure: ACMD41, %d\n", response);
	        return -2;
        }
        // if (retries & 0x15 == 0)       // retry as long as 400ms
        //     delay(50);
    } while(response != 0x00);
    DEBUG("ACMD41 succeeded after %d tries.\n", retries);

    // Query card to see if it supports SDHC mode   
    if (sd_version == 2) {
        retries = 0;
        do {
	        response = sd_send_command(CMD58_READ_OCR, 0);
	        if(retries++ > 8)
	            break;
        } while(response != 0x00);
    } else {
       // Standard density only
       sdhc_card = 0;
    }

    DEBUG("SD init complete. sdhc_card=%d, sd_version=%d\n", sdhc_card, sd_version);
    return 0;
}

void debug_print_buf(uint8_t *buf, int len) {
#ifdef SECTOR_PRINT_FULL
    for (int i = 0; i < len; i++) {
        if ((i & 0xf) == 0 && i != 0)
            uart_print("\n");
        if ((i & 0xf) == 0) {
            uart_print_hex_digits(i, 3);
            uart_print(": ");
        }
        uart_print(" ");
        uart_print_hex_digits(buf[i], 2);
    }
#else 
    uart_print_hex_digits(buf[0], 2);
    uart_print(" ");
    uart_print_hex_digits(buf[1], 2);
    uart_print(" ... ");
    uart_print_hex_digits(buf[510], 2);
    uart_print(" ");
    uart_print_hex_digits(buf[511], 2);
#endif
    uart_print("\n");
}

// Wait until the card sends 0xff, which means that it is not busy
static bool wait_ready(int ms) {
    uint32_t start = time_millis();
    while (spi_receive() != 0xff)
        if (time_millis() - start > ms)
            return false;
    return true;
}

// receive one block after the command
static bool read_data(uint8_t *buffer) {
    uint8_t token;
    uint32_t start = time_millis();
    while ((token = spi_receive()) == 0xff)
        if (time_millis() - start > 500)
            return false;
    if (token != CMD_START_OF_BLOCK)
        return false;                           // an error token
    spi_readblock(buffer, 512);
    spi_receive();                              // ignore the CRC
    spi_receive();
    return true;
}

static bool write_data(uint8_t token, const uint8_t *buffer) {
    spi_send(0xff);
    spi_send(token);
    spi_writeblock(buffer, 512);
    spi_send(0xff);                             // CRC, ignored by the card
    spi_send(0xff);
    if ((spi_receive() & 0x1f) != CMD_DATA_ACCEPTED)
        return false;
    // Cards may be busy for up to 250 ms, and some take longer
    return wait_ready(1000);
}

// ends a CMD18, or a CMD25 after an error
static bool stop_transmission() {
    spi_send(CMD12_STOP_TRANSMISSION | CMD_START_BITS);
    for (int i = 0; i < 4; i++)
        spi_send(0);
    spi_send(CMD12_CRC);
    spi_receive();                              // not part of the response
    for (int i = 0; i < 10; i++)
        if (!(spi_receive() & 0x80))
            break;
    return wait_ready(1000);
}

// Several blocks with one command are much faster: the card can prepare the next block while it sends one, and it stores
// them together. If that fails, they are read or written again one by one.
int sd_readsector(uint32_t start_block, uint8_t *buffer, uint32_t sector_count) {
    if (sector_count == 0)
        return 0;
    if (sector_count > 1 && sd_send_command(CMD18_READ_MULTIPLE_BLOCK, start_block) == 0) {
        int n = 0;
        while (n < sector_count && read_data(buffer + n * 512))
            n++;
        if (stop_transmission() && n == sector_count)
            return 1;
        DEBUG("sd_readsector: %d of %d blocks\n", n, sector_count);
    }
    while (sector_count--) {
        if (sd_send_command(CMD17_READ_SINGLE_BLOCK, start_block++) != 0 || !read_data(buffer))
            return 0;
        spi_sendrecv(0xff);                     // the card needs 8 more clocks
        buffer += 512;
    }
    return 1;
}

int sd_writesector(uint32_t start_block, const uint8_t *buffer, uint32_t sector_count) {
    if (sector_count > 1 && sd_send_command(CMD25_WRITE_MULTIPLE_BLOCK, start_block) == 0) {
        int n = 0;
        while (n < sector_count && write_data(CMD25_START_OF_BLOCK, buffer + n * 512))
            n++;
        if (n == sector_count) {
            spi_send(CMD25_STOP);
            spi_receive();
            if (wait_ready(1000))
                return 1;
        } else
            stop_transmission();
        DEBUG("sd_writesector: %d of %d blocks\n", n, sector_count);
    }
    while (sector_count--) {
        if (sd_send_command(CMD24_WRITE_SINGLE_BLOCK, start_block++) != 0 || !write_data(CMD_START_OF_BLOCK, buffer)) {
            DEBUG("sd_writesector: error in block %d\n", start_block - 1);
            return 0;
        }
        spi_send(0xff);
        buffer += 512;
    }
    return 1;
}
