/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Steve Teal
 *
 * blockdisk_sd.c - cmFORTH disk blocks in a file on a microSD card.
 *
 * The card is FAT (FAT16, FAT32 or exFAT) and holds BLOCKS.BLK in its root
 * folder: block n is bytes n*1024 .. n*1024+1023 (16 lines of 64
 * characters, no line breaks).  tools/blocks.py converts .fth source to
 * .blk and back.  If BLOCKS.BLK does not exist it is created, empty.
 *
 * The SD card is driven over SPI by Carl Kugler's no-OS-FatFS library
 * (FatFs plus an SD driver; fetched by CMakeLists.txt).  The pins default
 * to the board's microSD slot (PICO_SD_* in the board header, for example
 * the Adafruit Feather RP2040 Adalogger), and can be set with
 * -DNOVIX_SD_SCK=... -DNOVIX_SD_MOSI=... -DNOVIX_SD_MISO=... -DNOVIX_SD_CS=...
 * and -DNOVIX_SD_SPI=spi0|spi1 for a card on other pins.
 *
 * The file is synced after every write, and the card is mounted again
 * after any error, so a card can be swapped between FLUSHes.
 */
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "ff.h"
#include "f_util.h"
#include "hw_config.h"
#include "blockdisk.h"

#ifndef BLOCK_FILE
#define BLOCK_FILE "BLOCKS.BLK"
#endif

/* Pins: SPI mode uses CLK = SCK, CMD = MOSI, DAT0 = MISO, DAT3 = CS. */
#ifndef NOVIX_SD_SCK
#  ifdef PICO_SD_CLK_PIN
#    define NOVIX_SD_SCK  PICO_SD_CLK_PIN
#    define NOVIX_SD_MOSI PICO_SD_CMD_PIN
#    define NOVIX_SD_MISO PICO_SD_DAT0_PIN
#    define NOVIX_SD_CS   (PICO_SD_DAT0_PIN + 3 * PICO_SD_DAT_PIN_INCREMENT)
#  else
#    error "No microSD pins: define NOVIX_SD_SCK, NOVIX_SD_MOSI, NOVIX_SD_MISO and NOVIX_SD_CS"
#  endif
#endif
#ifndef NOVIX_SD_SPI
#define NOVIX_SD_SPI spi0        /* GP18/19/20 (Adalogger) are SPI0 pins */
#endif
#ifndef NOVIX_SD_BAUD
#define NOVIX_SD_BAUD (12500 * 1000)
#endif

/* ---- hardware configuration for the SD library ---- */

static spi_t spi = {
    .hw_inst   = NOVIX_SD_SPI,
    .sck_gpio  = NOVIX_SD_SCK,
    .mosi_gpio = NOVIX_SD_MOSI,
    .miso_gpio = NOVIX_SD_MISO,
    .baud_rate = NOVIX_SD_BAUD,
};

static sd_spi_if_t spi_if = {
    .spi     = &spi,
    .ss_gpio = NOVIX_SD_CS,
};

static sd_card_t sd_card = {
    .type     = SD_IF_SPI,
    .spi_if_p = &spi_if,
};

size_t sd_get_num(void) { return 1; }

sd_card_t *sd_get_by_num(size_t num) { return num == 0 ? &sd_card : NULL; }

/* ---- block file ---- */

static FATFS fs;
static FIL   fil;
static bool  is_open;

static void report(const char *what, unsigned n, FRESULT fr)
{
    printf("\r\n[SD card: %s", what);
    if (n != ~0u) printf(" block %u", n);
    printf(" - %s]\r\n", FRESULT_str(fr));
}

static void disk_close(void)
{
    if (!is_open) return;
    f_close(&fil);
    f_unmount("");
    is_open = false;
}

static bool disk_open(void)
{
    if (is_open) return true;
    FRESULT fr = f_mount(&fs, "", 1);
    if (fr != FR_OK) {
        report("no card, or not FAT formatted", ~0u, fr);
        return false;
    }
    fr = f_open(&fil, BLOCK_FILE, FA_READ | FA_WRITE | FA_OPEN_ALWAYS);
    if (fr != FR_OK) {
        report("cannot open " BLOCK_FILE, ~0u, fr);
        f_unmount("");
        return false;
    }
    is_open = true;
    return true;
}

bool disk_read_block(unsigned n, uint8_t buf[1024])
{
    for (int attempt = 0; attempt < 2; attempt++) {
        memset(buf, ' ', 1024);
        if (!disk_open()) return false;
        FSIZE_t pos = (FSIZE_t)n * 1024u;
        if (pos >= f_size(&fil)) return true;           /* beyond the end: blank */
        UINT got = 0;
        FRESULT fr = f_lseek(&fil, pos);
        if (fr == FR_OK) fr = f_read(&fil, buf, 1024, &got);
        if (fr == FR_OK) return true;                   /* a short last block stays padded */
        report("read error,", n, fr);
        disk_close();                                   /* card changed?  mount again */
    }
    memset(buf, ' ', 1024);
    return false;
}

bool disk_write_block(unsigned n, const uint8_t buf[1024])
{
    static uint8_t blanks[256];
    if (blanks[0] != ' ') memset(blanks, ' ', sizeof blanks);
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!disk_open()) break;
        FSIZE_t pos = (FSIZE_t)n * 1024u, size = f_size(&fil);
        UINT put = 0;
        FRESULT fr = FR_OK;
        if (pos > size) {                               /* pad the gap with spaces */
            fr = f_lseek(&fil, size);
            while (fr == FR_OK && size < pos) {
                UINT k = (pos - size) < sizeof blanks ? (UINT)(pos - size) : (UINT)sizeof blanks;
                fr = f_write(&fil, blanks, k, &put);
                if (fr == FR_OK && put != k) fr = FR_DENIED;   /* card full */
                size += put;
            }
        }
        if (fr == FR_OK) fr = f_lseek(&fil, pos);
        if (fr == FR_OK) fr = f_write(&fil, buf, 1024, &put);
        if (fr == FR_OK && put != 1024) fr = FR_DENIED;
        if (fr == FR_OK) fr = f_sync(&fil);
        if (fr == FR_OK) return true;
        report("write error,", n, fr);
        disk_close();
    }
    printf("\r\n[SD card: block %u NOT saved]\r\n", n);
    return false;
}
