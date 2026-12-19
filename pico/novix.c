/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Steve Teal.  The embedded cmFORTH image is built from
 * Chuck Moore's public-domain cmFORTH source (see cmforth/ and README.md).
 *
 * novix.c - Novix NC4000 Forth processor emulator for the Raspberry Pi Pico
 *
 * A C port of the Python reference simulator (sim/nc4sim.py).  It runs
 * Chuck Moore's cmFORTH (FORTHkit, December 1987), built from the published
 * source by cmforth/xcomp.py, and talks to a terminal over USB (or UART)
 * stdio.  The source has three local changes (cmforth/pico.patch):
 * EMIT and KEY use the memory-mapped UART below, all I/O pins are left as
 * inputs at reset, and a one-line banner is printed before "hi".
 *
 * Console
 *   Connect a terminal (PuTTY, Tera Term, minicom, VS Code serial monitor ...)
 *   to the Pico's USB serial port.  "cmFORTH 1987  Chuck Moore" and "hi"
 *   appear when the terminal connects.  Type cmForth at the prompt; Enter ends a line.
 *     Ctrl-R  reset the NC4000 (cold start: banner and hi again)
 *     Ctrl-T  show the processor state and the emulation speed
 *   cmForth is case-sensitive (words are upper case) and accepts input
 *   lines of up to 64 characters.
 *
 * Disk blocks
 *   cmFORTH's BLOCK, BUFFER and FLUSH ask a host computer for 1K blocks over
 *   the serial line: 0, the block number (high byte, low byte; bit 15 set
 *   for a write), then 1024 bytes.  With NOVIX_SD (on by default for the
 *   Adafruit Feather RP2040 Adalogger) the emulator answers these requests
 *   itself, from the file BLOCKS.BLK on a microSD card (blockdisk_sd.c), so
 *   LOAD works and cmFORTH can even rebuild itself.  The requests never
 *   reach the terminal.  Without NOVIX_SD they pass through to the USB
 *   serial port, as on the original FORTHkit, for a host program to answer.
 *   (So a program should not EMIT a 0 byte when NOVIX_SD is on.)
 *
 * I/O ports
 *   The NC4000's two I/O ports are mapped onto the Pico's GPIO pins:
 *     B port (registers 8-11)   -> port 0 = GP0-GP15
 *     X port (registers 12-15)  -> port 1 = GP16-GP31 (bit n = GP16+n)
 *   Raspberry Pi Pico / Pico 2: port 1 bits 7, 8 and 13-15 (GP23, GP24,
 *   GP29-31) are not available.  Bit 9 of port 1 is GP25, the on-board LED
 *   (not on a Pico W).
 *   Adafruit Feather RP2040 Adalogger: port 1 bits 0-7 (GP16-23) are the
 *   microSD slot and the NeoPixel, so only bits 8-13 (GP24, GP25, A0-A3 =
 *   GP26-29) are available.  The red LED is GP13, bit 13 of the B port.
 *     reg 8 / 12   data: read = pin levels; write = output latch, except
 *                  bits set in the mask register, which are left unchanged
 *     reg 9 / 13   mask: 1 = bit protected from writes to the data register
 *     reg 10 / 14  direction: 1 = output
 *     reg 11 / 15  tristate: stored only (no effect on the Pico)
 *   I@ and I! only exist inside definitions (they compile a single
 *   register instruction), so define words first, for example:
 *     HEX
 *     : LED-OUT  20F E I! ;     ( GP16-19 and GP25 outputs: X direction )
 *     : LED-ON   200 C I! ;     ( port 1 bit 9 = GP25 high )
 *     : LED-OFF  0 C I! ;
 *     : PINS0@   8 I@ ;         ( read GP0-GP15 )
 *     DECIMAL
 *     LED-OUT LED-ON
 *   At reset every pin is an input: cmFORTH's reset writes 0 to both
 *   direction registers (the original made all B pins and X0-X3 outputs).
 *   Output latches start at 0.  Set NOVIX_GPIO to 0 to keep
 *   the emulator off the pins entirely.
 *
 * Memory map (16-bit words): 0000-FFFF RAM; cmFORTH from 0016 up (0-15 unused);
 *   FFF0 UART data (read: received char, write: send char)
 *   FFF1 UART status (bit 0 = character waiting, bit 1 = ready to send)
 *   The 64K-word memory needs 128 KB of RAM: fine on an RP2040 (264 KB).
 *
 * Build: see CMakeLists.txt and README.md.  -DPICO_BOARD=pico, pico2 or
 *   adafruit_feather_rp2040_adalogger (which adds blockdisk_sd.c and the
 *   SD card library).
 *
 * Model assumptions (as the Python simulator, see sim/README.md):
 *   - TIMES n repeats the next instruction n+2 times; I counts NEXT-style
 *   - a call puts the carry flag in bit 15 of the return address
 *   - carry = "no borrow" for subtraction; 2/ and D2/ shift in the 17th
 *     ALU bit (carry of +, borrow of -, else the sign)
 *   - divide steps keep a 17th bit; 0< uses the sign of the ALU result
 *   - not modelled: *F, S', interrupts, extended memory (XOUT), the
 *     NC4000P silicon bugs.  Both stacks are 256 cells and wrap around.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include "pico/stdlib.h"
#include "hardware/structs/sio.h"
#if LIB_PICO_STDIO_USB
#include "pico/stdio_usb.h"
#endif

#ifndef NOVIX_GPIO
#define NOVIX_GPIO 1            /* 0 = don't touch the GPIO pins */
#endif

/* ------------------------------------------------------------------------ */
/* GPIO ports (two groups of 16 pins)                                        */
/* ------------------------------------------------------------------------ */

#if defined(ADAFRUIT_FEATHER_RP2040_ADALOGGER)
/* GP0-GP15 and GP24-GP29.  GP16 (card detect), GP17 (NeoPixel) and
   GP18-GP23 (microSD) are never touched. */
#define SAFE_GPIO_MASK 0x3F00FFFFu
#ifndef NOVIX_SD
#define NOVIX_SD 1
#endif
#else
/* All 26 exposed header GPIOs + GP25 (onboard LED), excluding the internal
   power/sense pins GP23, GP24 and GP29 */
#define SAFE_GPIO_MASK (0x1FFFFFFFu & ~((1u << 23) | (1u << 24) | (1u << 29)))
#endif
#ifndef NOVIX_SD
#define NOVIX_SD 0              /* 1 = answer block requests from a microSD card */
#endif
#define PORT0_MASK     (SAFE_GPIO_MASK & 0x0000FFFFu)
#define PORT1_MASK     (SAFE_GPIO_MASK & 0xFFFF0000u)

/* Each function changes only the pins of its own port, using the SIO
   toggle registers so that the other port is never disturbed. */
static inline void write_ddr_0(uint16_t value)
{
    sio_hw->gpio_oe_togl = (sio_hw->gpio_oe ^ (uint32_t)value) & PORT0_MASK;
}

static inline void write_port_0(uint16_t value)
{
    sio_hw->gpio_togl = (sio_hw->gpio_out ^ (uint32_t)value) & PORT0_MASK;
}

static inline uint16_t read_port_0(void)
{
    return (uint16_t)(sio_hw->gpio_in & PORT0_MASK);
}

static inline void write_ddr_1(uint16_t value)
{
    sio_hw->gpio_oe_togl = (sio_hw->gpio_oe ^ ((uint32_t)value << 16)) & PORT1_MASK;
}

static inline void write_port_1(uint16_t value)
{
    sio_hw->gpio_togl = (sio_hw->gpio_out ^ ((uint32_t)value << 16)) & PORT1_MASK;
}

static inline uint16_t read_port_1(void)
{
    return (uint16_t)((sio_hw->gpio_in & PORT1_MASK) >> 16);
}

/* ------------------------------------------------------------------------ */
/* cmFORTH image, built from Chuck Moore's published source (FORTHkit,      */
/* December 1987) by cmforth/xcomp.py from cmforth_pico.fth.  Runtime   */
/* address 0 upwards.  Rebuild with:                                        */
/*   python3 xcomp.py cmforth_pico.fth -o cmforth_pico.bin                  */
/* ------------------------------------------------------------------------ */

static const uint16_t cmforth[] = {
    /* 0000 */ 0xDF56, 0xCF40, 0x0FFF, 0xDE81, 0xE9C0, 0xF9C1, 0xA004, 0xCEC3, 0xEE40, 0x03F2, 0x0000, 0x0000,
    /* 000C */ 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x77C0, 0x0000,
    /* 0018 */ 0x0000, 0x0000, 0x0000, 0x0000, 0x01FF, 0x000A, 0x0000, 0x0209, 0xC1D1, 0x8020, 0x0000, 0x0000,
    /* 0024 */ 0x0001, 0x0000, 0x0020, 0xC1D1, 0x8020, 0x0025, 0x0352, 0x4F54, 0xDE81, 0x8E40, 0xCED1, 0x8E60,
    /* 0030 */ 0x0029, 0x0230, 0x3D20, 0x9035, 0xDF60, 0xCEE3, 0x0030, 0x034E, 0x4F54, 0xB033, 0x0036, 0x013C,
    /* 003C */ 0x8C10, 0x8003, 0x8020, 0x003A, 0x013E, 0x8410, 0x8003, 0x8020, 0x003F, 0x013D, 0x8A10, 0xB033,
    /* 0048 */ 0x0044, 0x0255, 0x3C20, 0x8C11, 0x8003, 0x8020, 0x0048, 0x054D, 0x2F4D, 0x4F44, 0xDE84, 0x800A,
    /* 0054 */ 0xDF4D, 0xDE91, 0x850E, 0x852C, 0x004E, 0x024D, 0x2F20, 0x8E50, 0x8003, 0x8000, 0x9062, 0xD0C1,
    /* 0060 */ 0x8810, 0xCED1, 0x0052, 0x8E30, 0x0058, 0x0756, 0x4E45, 0x4741, 0x5445, 0xDD00, 0x8E40, 0xDD00,
    /* 006C */ 0x8E60, 0x0064, 0x024D, 0x2A20, 0x8053, 0x8000, 0x9074, 0x0069, 0xDF40, 0x8E40, 0xDE84, 0xDF4D,
    /* 0078 */ 0xDE91, 0x8909, 0x8529, 0x006D, 0x042F, 0x4D4F, 0x4420, 0xDF40, 0x8E40, 0x0052, 0x8E60, 0x007B,
    /* 0084 */ 0x034D, 0x4F44, 0x007F, 0x8E30, 0x0083, 0x0355, 0x2A2B, 0xDE84, 0xDF4E, 0xDE91, 0x8929, 0x0088,
    /* 0090 */ 0x022A, 0x2F20, 0xDE81, 0x0070, 0xCED1, 0xB05B, 0x008F, 0x012A, 0xDF40, 0x8E40, 0x008B, 0x8E30,
    /* 009C */ 0x0096, 0x012F, 0xDE81, 0x8053, 0x8000, 0xCED1, 0xB05B, 0x009C, 0x0532, 0x2F4D, 0x4F44, 0x8050,
    /* 00A8 */ 0xD301, 0x8E40, 0xDF40, 0x8831, 0x00A3, 0x022B, 0x2120, 0xE9C0, 0xDE81, 0x8810, 0xCED1, 0xFE00,
    /* 00B4 */ 0x8020, 0x00AC, 0x0243, 0x2120, 0x00A7, 0xD0C1, 0xEE40, 0x8E40, 0x90C0, 0xC300, 0xFF00, 0xB0C6,
    /* 00C0 */ 0xC300, 0x00FF, 0x8E40, 0xDF46, 0xDE91, 0x8002, 0x8A10, 0xCED1, 0xFE00, 0x8020, 0x00B5, 0x0243,
    /* 00CC */ 0x4020, 0x00A7, 0xEE40, 0x8E40, 0xD501, 0x90D5, 0xDF46, 0xDE91, 0x8001, 0xC300, 0x00FF, 0x8020,
    /* 00D8 */ 0x00CA, 0x0232, 0x4020, 0xE9C1, 0xEE40, 0x8E60, 0x00D8, 0x0232, 0x2120, 0xF9C1, 0xFE00, 0x8020,
    /* 00E4 */ 0x00DE, 0x044D, 0x4F56, 0x4520, 0xDE81, 0xDE84, 0xB0EF, 0xE9C1, 0xDFC4, 0xF9C1, 0xDFC4, 0xA0EB,
    /* 00F0 */ 0x8E30, 0x00E4, 0x0446, 0x494C, 0x4C20, 0xDE84, 0xDE81, 0xB0FB, 0xCEC4, 0x8E40, 0xF9C1, 0xA0F8,
    /* 00FC */ 0x8E30, 0x00F1, 0x0745, 0x5845, 0x4355, 0x5445, 0xDE81, 0x8020, 0x00FD, 0x0643, 0x5943, 0x4C45,
    /* 0108 */ 0x5320, 0xDE91, 0x8020, 0x0104, 0x043F, 0x4455, 0x5020, 0x8050, 0x9112, 0x8070, 0x8020, 0x010B,
    /* 0114 */ 0x0432, 0x4455, 0x5020, 0x8E50, 0x8E70, 0x0113, 0x0532, 0x4452, 0x4F50, 0x8E10, 0x8E30, 0x0119,
    /* 0120 */ 0x0657, 0x4954, 0x4849, 0x4E20, 0x8400, 0xDE81, 0x8C10, 0xCED1, 0xB04B, 0x011F, 0x0341, 0x4253,
    /* 012C */ 0x8053, 0x8000, 0x9130, 0xDD20, 0x8020, 0x0129, 0x034D, 0x4158, 0x8E50, 0x8400, 0x8003, 0x8000,
    /* 0138 */ 0x9142, 0x8030, 0x0131, 0x034D, 0x494E, 0x8E50, 0x8400, 0x8003, 0x8000, 0x9139, 0x8E30, 0x013A,
    /* 0144 */ 0x024E, 0x4220, 0xDF61, 0x0143, 0x0354, 0x4942, 0xDF75, 0x0147, 0x0453, 0x5041, 0x4E20, 0xDF76,
    /* 0150 */ 0x014B, 0x033E, 0x494E, 0xDF77, 0x0150, 0x0264, 0x4120, 0xDF79, 0x0154, 0x053F, 0x434F, 0x4445,
    /* 015C */ 0xDF7A, 0x0158, 0x0643, 0x5552, 0x534F, 0x5220, 0xDF7B, 0x015D, 0x0442, 0x4153, 0x4520, 0xDF7D,
    /* 0168 */ 0x0163, 0x0148, 0xDF7E, 0x0168, 0x0343, 0x2F42, 0xDF7F, 0x016B, 0x0743, 0x4F4E, 0x5445, 0x5854,
    /* 0174 */ 0xCF40, 0x0024, 0x8020, 0x016F, 0x0445, 0x4D49, 0x5420, 0xCF40, 0xFFF1, 0xEE40, 0xD302, 0x917B,
    /* 0180 */ 0xCF40, 0xFFF0, 0xFE00, 0x8020, 0x0177, 0x0243, 0x5220, 0xDF4D, 0x017B, 0xDF4A, 0xB17B, 0x0184,
    /* 018C */ 0x0454, 0x5950, 0x4520, 0x8002, 0x8050, 0x00CD, 0xD501, 0xDE81, 0xD901, 0x8050, 0x00CD, 0x017B,
    /* 0198 */ 0xA194, 0xD902, 0x8021, 0xCF40, 0xFFF1, 0xEE40, 0xD321, 0x018B, 0x034B, 0x4559, 0x019B, 0x91A2,
    /* 01A4 */ 0xCF40, 0xFFF0, 0xEE40, 0x8020, 0x019F, 0x0553, 0x5041, 0x4345, 0xCF40, 0x0020, 0xB17B, 0x01A8,
    /* 01B0 */ 0x0653, 0x5041, 0x4345, 0x5320, 0xDF40, 0x0134, 0xDE81, 0xB1B9, 0x01AC, 0xA1B8, 0x8020, 0x01AF,
    /* 01BC */ 0x0448, 0x4F4C, 0x4420, 0x8E40, 0xDE81, 0x8E40, 0xD901, 0xCED1, 0x8020, 0x01BB, 0x0645, 0x5850,
    /* 01C8 */ 0x4543, 0x5420, 0x8E40, 0xDE1B, 0xD501, 0x8050, 0xDE81, 0x01A2, 0x8050, 0xDB08, 0x91E2, 0x8050,
    /* 01D4 */ 0xDB0D, 0x91DC, 0x8050, 0xCE5B, 0xF9C1, 0xDE1B, 0x017B, 0xB1E1, 0x01AC, 0x8E10, 0xC5D1, 0xDE16,
    /* 01E0 */ 0x8020, 0xB1EE, 0x8E10, 0x8050, 0xCBC1, 0x91CF, 0xCE5B, 0xD501, 0xDE1B, 0xCED1, 0xD902, 0xDE81,
    /* 01EC */ 0xDF48, 0x017B, 0xA1CF, 0xD901, 0xDE16, 0x8020, 0x01C5, 0x0544, 0x4947, 0x4954, 0x8050, 0xDF49,
    /* 01F8 */ 0x0041, 0xD307, 0x8810, 0xC900, 0x0030, 0x8020, 0x01F2, 0x023C, 0x2320, 0xCEC3, 0x8E60, 0x01FE,
    /* 0204 */ 0x0223, 0x3E20, 0x8E10, 0xDE81, 0x017B, 0xA208, 0x8020, 0x0203, 0x0453, 0x4947, 0x4E20, 0x8003,
    /* 0210 */ 0x8000, 0x9215, 0xCF40, 0x002D, 0x01BF, 0x8020, 0x020B, 0x0123, 0xCE5D, 0x007F, 0x8E40, 0x01F6,
    /* 021C */ 0xB1BF, 0x0216, 0x0223, 0x5320, 0x0218, 0x8050, 0x0033, 0x9220, 0x8020, 0x021D, 0x0328, 0x2E29,
    /* 0228 */ 0xD0C1, 0x012C, 0x0201, 0x0220, 0xCED1, 0xB20F, 0x0225, 0x012E, 0x0228, 0x0206, 0xB1AC, 0x022E,
    /* 0234 */ 0x0355, 0x2E52, 0xDE81, 0x0201, 0x0220, 0x8E50, 0xCDD1, 0xD501, 0x01B4, 0xB206, 0x0233, 0x0255,
    /* 0240 */ 0x2E20, 0xDF40, 0x0236, 0xB1AC, 0x023E, 0x0444, 0x554D, 0x5020, 0x0187, 0x8050, 0xDF45, 0x0236,
    /* 024C */ 0x01AC, 0xDF47, 0xDE81, 0xE9C1, 0x8E40, 0xDF47, 0x0236, 0xA24F, 0xB1AC, 0x0244, 0x0448, 0x4552,
    /* 0258 */ 0x4520, 0xCE5E, 0x8020, 0xCE5E, 0x018F, 0x01AC, 0xCED1, 0xC300, 0x7FFF, 0x018F, 0x011D, 0xCE58,
    /* 0264 */ 0x010F, 0x8E10, 0x03D3, 0xCED1, 0xC300, 0x7FFF, 0x018F, 0xDE81, 0x8020, 0xD91E, 0xDF48, 0xDE91,
    /* 0270 */ 0x8022, 0xDF41, 0xDE81, 0x8050, 0xCEC1, 0xD912, 0xEA00, 0x8002, 0x927B, 0xA273, 0x8020, 0xCED1,
    /* 027C */ 0xDF50, 0xFEC0, 0xC1D1, 0x8010, 0xB26D, 0xCE51, 0xD901, 0xD301, 0x8050, 0xCA10, 0x9282, 0xDF51,
    /* 0288 */ 0xFEC0, 0xDF50, 0xFEC0, 0x8050, 0x026D, 0x8E40, 0xD912, 0x8050, 0xEE40, 0xCF40, 0x2000, 0x002C,
    /* 0294 */ 0xFE00, 0x8053, 0x8000, 0x0039, 0x929B, 0xC1D1, 0x8E10, 0x8020, 0x0255, 0x0655, 0x5044, 0x4154,
    /* 02A0 */ 0x4520, 0xCE50, 0xD912, 0xE9C0, 0x8E40, 0xC700, 0x8000, 0x8E40, 0xFE00, 0x8020, 0x8E40, 0xCE51,
    /* 02AC */ 0xDF50, 0xFEC0, 0xD912, 0xFE00, 0x8020, 0x029C, 0x0849, 0x4445, 0x4E54, 0x4946, 0x5920, 0x8E40,
    /* 02B8 */ 0xCE50, 0xD912, 0xFE00, 0x8020, 0xDF40, 0x017B, 0xCF40, 0x0100, 0x007F, 0x017B, 0x017B, 0x8050,
    /* 02C4 */ 0xCF40, 0x03FF, 0x8020, 0x0281, 0x02BC, 0xDE81, 0xE9C1, 0x8E40, 0x017B, 0xA2CA, 0x01A2, 0xB11D,
    /* 02D0 */ 0x02B1, 0x0642, 0x5546, 0x4645, 0x5220, 0x02C7, 0xB2AA, 0x8E50, 0x02BC, 0xDE81, 0x01A2, 0x8E40,
    /* 02DC */ 0xF9C1, 0xA2DA, 0x8E30, 0x02D0, 0x0542, 0x4C4F, 0x434B, 0x0271, 0x02C7, 0x02D7, 0xB2AA, 0x02DF,
    /* 02E8 */ 0x0546, 0x4C55, 0x5348, 0xDF41, 0xDE81, 0xCF40, 0x2000, 0x02D5, 0x8E10, 0xA2ED, 0x8020, 0x02E7,
    /* 02F4 */ 0x0D45, 0x4D50, 0x5459, 0x2D42, 0x5546, 0x4645, 0x5253, 0xDF50, 0xDF44, 0xDF40, 0x00F5, 0xB2EB,
    /* 0300 */ 0xDE81, 0x8050, 0xEE40, 0xCBC6, 0x930D, 0xE9C1, 0xDE81, 0x8E50, 0x00B8, 0xD901, 0xCED1, 0xA301,
    /* 030C */ 0x8020, 0xCE57, 0xC5D1, 0xDE17, 0x8020, 0x010F, 0x931F, 0xD501, 0xDE81, 0xE9C1, 0x8E40, 0xCBC6,
    /* 0318 */ 0x0033, 0x931C, 0xA315, 0x8020, 0xD501, 0xCED1, 0x0300, 0x8020, 0x02F3, 0x0457, 0x4F52, 0x4420,
    /* 0324 */ 0xDE81, 0xCE5E, 0x8052, 0x8050, 0xD901, 0x8050, 0xCE57, 0xCE58, 0x9333, 0xCE58, 0x02E3, 0x8810,
    /* 0330 */ 0xCF40, 0x0400, 0xB335, 0xC815, 0xCE56, 0xCE57, 0x8E50, 0xDE17, 0x8C10, 0xCED1, 0xDE86, 0x0311,
    /* 033C */ 0x8E10, 0xCF40, 0x0020, 0x8E50, 0x00B8, 0x8410, 0x8E40, 0xB0B8, 0x8E50, 0xDE84, 0x8050, 0xD901,
    /* 0348 */ 0xCEC6, 0xDE81, 0xE9C1, 0x8E40, 0xCEC4, 0xE9C1, 0xDE84, 0x8C12, 0x9353, 0xC1D1, 0xD320, 0xA34A,
    /* 0354 */ 0x8E40, 0xD901, 0xEE40, 0x8003, 0x8000, 0x935B, 0xEE40, 0x8E60, 0xDF47, 0xDE91, 0x8001, 0xD32F,
    /* 0360 */ 0x0174, 0x8430, 0x0360, 0x8E50, 0xEE40, 0x035C, 0xDE86, 0xEE40, 0x8050, 0x936D, 0x0344, 0x9367,
    /* 036C */ 0xDF60, 0xCBE3, 0x0320, 0x062D, 0x4449, 0x4749, 0x5420, 0xC500, 0x0030, 0x8050, 0xDF49, 0x0041,
    /* 0378 */ 0x937E, 0xD507, 0x8050, 0xDF4A, 0x003C, 0x8610, 0x8050, 0xCE5D, 0x004B, 0x9383, 0x8020, 0x011D,
    /* 0384 */ 0x025B, 0x013F, 0xCEC6, 0xD901, 0xD0C6, 0xB0CD, 0x0373, 0xDF4E, 0xDE91, 0x8909, 0x8E30, 0x036E,
    /* 0390 */ 0x064E, 0x554D, 0x4245, 0x5220, 0xCE5D, 0xDE84, 0xDF40, 0x8E40, 0x8002, 0x8050, 0xD901, 0x00CD,
    /* 039C */ 0xCF40, 0x002D, 0x0046, 0xDE81, 0x8050, 0xC5C1, 0xDE86, 0x00CD, 0xC9C1, 0xD501, 0xDE81, 0x0386,
    /* 03A8 */ 0x038A, 0xA3A7, 0xCED1, 0x93AD, 0xDD00, 0x8020, 0x038F, 0x022D, 0x2720, 0xCF40, 0x0020, 0x0324,
    /* 03B4 */ 0x8E40, 0xB362, 0x03AE, 0x0127, 0x0174, 0xEE40, 0x03B1, 0x93BF, 0x8E10, 0x025B, 0x013F, 0x8020,
    /* 03C0 */ 0x03B6, 0x0949, 0x4E54, 0x4552, 0x5052, 0x4554, 0xDF57, 0x00E1, 0xDF41, 0x03B1, 0x93CD, 0x0394,
    /* 03CC */ 0xB3CE, 0x0102, 0xB3C8, 0x03C0, 0x0451, 0x5549, 0x5420, 0x0187, 0xCE55, 0xCF40, 0x0040, 0x01CA,
    /* 03D8 */ 0xDF40, 0xDF40, 0x03C6, 0x0267, 0x026F, 0x6B20, 0xB3D3, 0x03CF, 0x0646, 0x4F52, 0x4745, 0x5420,
    /* 03E4 */ 0xCED1, 0xC300, 0x7FFF, 0x8050, 0xD902, 0xDE1E, 0x00DB, 0x0174, 0xD502, 0x00E1, 0xDF41, 0x0174,
    /* 03F0 */ 0xFE00, 0x8020, 0x0643, 0xDF40, 0xD0C9, 0xD0CA, 0xD0CB, 0xD0C8, 0xD0CD, 0xD0CE, 0xD0CF, 0xDE8C,
    /* 03FC */ 0xDF55, 0x00DB, 0x8A10, 0x9403, 0x02FB, 0xCE56, 0xDE15, 0x0187, 0x0267, 0x1963, 0x6D46, 0x4F52,
    /* 0408 */ 0x5448, 0x2031, 0x3938, 0x3720, 0x2043, 0x6875, 0x636B, 0x204D, 0x6F6F, 0x7265, 0x0187, 0x0267,
    /* 0414 */ 0x0268, 0x6920, 0xB3D3, 0x03DF, 0x0453, 0x5741, 0x5020, 0x8E60, 0x0417, 0x044F, 0x5645, 0x5220,
    /* 0420 */ 0x8E70, 0x041C, 0x0344, 0x5550, 0x8070, 0x0421, 0x0444, 0x524F, 0x5020, 0x8E30, 0x0425, 0x0358,
    /* 042C */ 0x4F52, 0x8A30, 0x042A, 0x0341, 0x4E44, 0x8230, 0x042E, 0x024F, 0x5220, 0x8630, 0x0432, 0x012B,
    /* 0438 */ 0x8830, 0x0436, 0x012D, 0x8C30, 0x0439, 0x0230, 0x3C20, 0x8003, 0x8020, 0x043C, 0x064E, 0x4547,
    /* 0444 */ 0x4154, 0x4520, 0xDD20, 0x0441, 0x0140, 0xEE40, 0x8020, 0x0447, 0x0121, 0xFE00, 0x8020, 0x044B,
    /* 0450 */ 0x054F, 0x4354, 0x414C, 0xDF48, 0xDE1D, 0x8020, 0x044F, 0x0744, 0x4543, 0x494D, 0x414C, 0xDF4A,
    /* 045C */ 0xDE1D, 0x8020, 0x0456, 0x0348, 0x4558, 0xDF50, 0xDE1D, 0x8020, 0x045E, 0x044C, 0x4F41, 0x4420,
    /* 0468 */ 0xDF57, 0x00DB, 0xDE81, 0xDE81, 0xDF40, 0x03C6, 0xDF4A, 0xDE1D, 0xCED1, 0xCED1, 0xDF57, 0xB0E1,
    /* 0474 */ 0x0464, 0x025C, 0x5C20, 0xDF40, 0xDE1A, 0x8020, 0x0474, 0x0541, 0x4C4C, 0x4F54, 0xDF5E, 0x00AF,
    /* 0480 */ 0xB477, 0x047A, 0x012C, 0xCE5E, 0xFE00, 0xDF41, 0xDF5E, 0xB0AF, 0x0481, 0x022C, 0x4320, 0xCE5E,
    /* 048C */ 0xDE1A, 0xB483, 0x0488, 0x022C, 0x4120, 0xC419, 0xB48B, 0x0025, 0x074C, 0x4954, 0x4552, 0x414C,
    /* 0498 */ 0x8050, 0xC300, 0xFFE0, 0x94A0, 0xCF40, 0xCF40, 0x048B, 0xB483, 0xCB00, 0xDF40, 0xB48B, 0x0493,
    /* 04A4 */ 0x015B, 0xC1D1, 0x8020, 0x048E, 0x015D, 0xDF42, 0x03B1, 0x94CF, 0xDF41, 0x0362, 0x94B2, 0x0394,
    /* 04B0 */ 0x0498, 0xB4CE, 0x8050, 0xEE40, 0x8050, 0xC300, 0xC020, 0xCF40, 0xC020, 0x0046, 0x8E50, 0xC300,
    /* 04BC */ 0xF0FF, 0xCB00, 0xC0E2, 0x8210, 0x8E40, 0xC300, 0xF020, 0xCF40, 0x8020, 0x0046, 0x8610, 0x94CD,
    /* 04C8 */ 0xEE40, 0xCB00, 0x0020, 0x048B, 0xB4CE, 0x0491, 0xB4D0, 0x0102, 0xB4A9, 0x04A7, 0x0850, 0x5245,
    /* 04D4 */ 0x5649, 0x4F55, 0x5320, 0x0174, 0xEE40, 0x0360, 0xEE40, 0xD901, 0xE9C0, 0x8E60, 0x04D1, 0x0355,
    /* 04E0 */ 0x5345, 0x04D7, 0x035C, 0x8810, 0xD901, 0xFE00, 0x8020, 0x04DE, 0x0444, 0x4F45, 0x5320, 0xCED1,
    /* 04EC */ 0xC300, 0x7FFF, 0xB4E1, 0x04E7, 0x0653, 0x4D55, 0x4447, 0x4520, 0x04D7, 0xCB00, 0x2000, 0x8E40,
    /* 04F8 */ 0xFE00, 0x8020, 0x04EF, 0x0445, 0x5849, 0x5420, 0xC1D1, 0x8020, 0x04FA, 0x0743, 0x4F4D, 0x5049,
    /* 0504 */ 0x4C45, 0xCED1, 0xC300, 0x7FFF, 0xE9C1, 0xDE81, 0xB491, 0x04A3, 0x0445, 0x5849, 0x5420, 0xCF40,
    /* 0510 */ 0x8020, 0xB48B, 0x050B, 0x0952, 0x4543, 0x5552, 0x5349, 0x5645, 0x04D7, 0xC300, 0xDFFF, 0x8E40,
    /* 051C */ 0xFE00, 0x8020, 0x0512, 0x013B, 0x0518, 0xC1D1, 0xB50F, 0x0500, 0x0643, 0x5245, 0x4154, 0x4520,
    /* 0528 */ 0xCE5E, 0xDF40, 0x0483, 0xCF40, 0x0020, 0x0324, 0x0174, 0xEE40, 0x0360, 0x0117, 0xEE40, 0x8E40,
    /* 0534 */ 0xD501, 0xFE00, 0x8E40, 0xEE40, 0x035C, 0xD901, 0x047E, 0xFE00, 0xCF40, 0xCEE2, 0xB483, 0x0523,
    /* 0540 */ 0x013A, 0x0528, 0xCEC3, 0x047E, 0x04F4, 0xB4A9, 0x053F, 0x0843, 0x4F4E, 0x5354, 0x414E, 0x5420,
    /* 054C */ 0x0528, 0xCEC3, 0x047E, 0x0498, 0xB50F, 0x0546, 0x0856, 0x4152, 0x4941, 0x424C, 0x4520, 0x0528,
    /* 0558 */ 0xDF40, 0xB483, 0x0551, 0x062D, 0x5348, 0x4F52, 0x5420, 0xCE5A, 0xEE40, 0xC300, 0xFFC0, 0xCB00,
    /* 0564 */ 0xDF40, 0x8020, 0x055A, 0x0346, 0x4958, 0xCE5A, 0xEE40, 0xC300, 0x003F, 0x8610, 0xCE5A, 0xFE00,
    /* 0570 */ 0x8020, 0x0566, 0x0553, 0x484F, 0x5254, 0x055F, 0x957B, 0x8E10, 0x025B, 0x026E, 0x3F20, 0xB569,
    /* 057C */ 0x051E, 0x0140, 0x055F, 0x9584, 0xCF40, 0xEE40, 0x048B, 0xB587, 0xCF40, 0xCE40, 0x0569, 0x8020,
    /* 0588 */ 0x057C, 0x0121, 0x055F, 0x9590, 0xCF40, 0xFE00, 0x048B, 0xB593, 0xCF40, 0xDE00, 0x0569, 0x8020,
    /* 0594 */ 0x0588, 0x0249, 0x4020, 0xCF40, 0xCEC0, 0xB575, 0x0594, 0x0249, 0x2120, 0xCF40, 0xDE80, 0xB575,
    /* 05A0 */ 0x059A, 0x0240, 0x2B20, 0xCF40, 0xE9C0, 0xB575, 0x05A0, 0x0221, 0x2B20, 0xCF40, 0xF9C0, 0xB575,
    /* 05AC */ 0x05A6, 0x0252, 0x3E20, 0xCF40, 0xCED1, 0xB48B, 0x05AC, 0x0350, 0x4F50, 0xCF40, 0xCED1, 0xB48B,
    /* 05B8 */ 0x05B2, 0x0450, 0x5553, 0x4820, 0xCF40, 0xDE81, 0xB48B, 0x05B8, 0x0149, 0xCF40, 0xCEC1, 0xB48B,
    /* 05C4 */ 0x05BF, 0x0554, 0x494D, 0x4553, 0xCF40, 0xDE91, 0xB48B, 0x0477, 0x8E40, 0xC300, 0x0FFF, 0x8610,
    /* 05D0 */ 0xB483, 0x05C4, 0x0542, 0x4547, 0x494E, 0xCE5E, 0xB477, 0x05D1, 0x0555, 0x4E54, 0x494C, 0xCF40,
    /* 05DC */ 0x9000, 0xB5CB, 0x05D7, 0x0541, 0x4741, 0x494E, 0xCF40, 0xB000, 0xB5CB, 0x05DE, 0x0454, 0x4845,
    /* 05E8 */ 0x4E20, 0x05D5, 0xC300, 0x0FFF, 0x8E40, 0xB0AF, 0x05E5, 0x0249, 0x4620, 0x05D5, 0xCF40, 0x9000,
    /* 05F4 */ 0xB483, 0x05EE, 0x0557, 0x4849, 0x4C45, 0x05F1, 0x8E60, 0x05F5, 0x0652, 0x4550, 0x4541, 0x5420,
    /* 0600 */ 0x05E2, 0xB5E9, 0x05FB, 0x0445, 0x4C53, 0x4520, 0x05D5, 0xCF40, 0xB000, 0x0483, 0x8E40, 0xB5E9,
    /* 060C */ 0x0602, 0x0346, 0x4F52, 0x05BC, 0xB5D5, 0x060C, 0x044E, 0x4558, 0x5420, 0xCF40, 0xA000, 0xB5CB,
    /* 0618 */ 0x0571, 0x0653, 0x5452, 0x494E, 0x4720, 0x0324, 0xEE40, 0xDF47, 0xDE91, 0x8001, 0xD901, 0xB47E,
    /* 0624 */ 0x0611, 0x0641, 0x424F, 0x5254, 0x2220, 0x0505, 0x025B, 0xCF40, 0x0022, 0xB61D, 0x0624, 0x022E,
    /* 0630 */ 0x2220, 0x0505, 0x0267, 0xCF40, 0x0022, 0xB61D, 0x062E, 0x0128, 0xCF40, 0x0029, 0x0324, 0x8E30,
    /* 063C */ 0x0618, 0x0128, 0xB638, 0x063C, 0x0552, 0x4553, 0x4554, 0x03E4, 0x0636, 0x063F,
};
#define IMAGE_WORDS (sizeof cmforth / sizeof cmforth[0])
#define IMAGE_LOW   0x16u       /* BOOT copies PROM to RAM from 16 hex up; 0-15 unused */

/* ------------------------------------------------------------------------ */
/* Console: keyboard buffer and UART registers                               */
/* ------------------------------------------------------------------------ */

#define UDR 0xFFF0u             /* UART data   */
#define USR 0xFFF1u             /* UART status */

#define KEY_CTRL_R 0x12
#define KEY_CTRL_T 0x14

#define KBUF_SIZE 256           /* power of two */
static uint8_t kbuf[KBUF_SIZE];
static volatile unsigned khead, ktail;
static bool last_was_cr;
static bool reset_request, status_request;

/* Read any waiting characters from stdio into the keyboard buffer.
   Ctrl-R and Ctrl-T are handled here, so they work even when the Forth
   program is stuck in a loop and not reading the keyboard. */
static void poll_keyboard(void)
{
    int c;
    /* Stop when the buffer is full: further characters wait in the stdio
       driver, so pasted text is not lost. */
    while (((khead + 1) & (KBUF_SIZE - 1)) != ktail &&
           (c = getchar_timeout_us(0)) != PICO_ERROR_TIMEOUT) {
        if (c == KEY_CTRL_R) { reset_request = true; continue; }
        if (c == KEY_CTRL_T) { status_request = true; continue; }
        if (c == '\n') {                    /* LF: Enter, unless it follows CR */
            if (last_was_cr) { last_was_cr = false; continue; }
            c = '\r';
        }
        last_was_cr = (c == '\r');
        if (c == 0x7F) c = 0x08;            /* DEL -> backspace */
        kbuf[khead] = (uint8_t)c;
        khead = (khead + 1) & (KBUF_SIZE - 1);
    }
}

/* ------------------------------------------------------------------------ */
/* Block server: plays the FORTHkit's host computer (see "Disk blocks")      */
/* ------------------------------------------------------------------------ */

#if NOVIX_SD
#include <string.h>
#include "blockdisk.h"

static uint8_t  bq[1024];               /* reply bytes, read by KEY before the keyboard */
static unsigned bq_pos, bq_len;
static uint8_t  bs_state;               /* 0 idle, 1 got 0, 2 got high byte, 3 write data */
static uint16_t bs_block;
static unsigned bs_count;
static uint8_t  bs_buf[1024];

static void block_reset(void) { bq_pos = bq_len = 0; bs_state = 0; }

/* Called with every byte cmFORTH sends.  Returns true if it was part of a
   block request (and so must not go to the terminal). */
static bool block_serve(uint8_t b)
{
    switch (bs_state) {
    case 0:                                         /* ## starts with 0 EMIT */
        if (b != 0) return false;
        bs_state = 1;
        return true;
    case 1:                                         /* block number, high byte */
        bs_block = (uint16_t)(b << 8);
        bs_state = 2;
        return true;
    case 2:                                         /* low byte: request complete */
        bs_block |= b;
        if (bs_block & 0x8000u) {                   /* write: 1024 bytes follow */
            bs_block &= 0x7FFFu;
            bs_count = 0;
            bs_state = 3;
        } else {                                    /* read: reply with the block */
            disk_read_block(bs_block, bq);
            bq_pos = 0; bq_len = 1024;
            bs_state = 0;
        }
        return true;
    default:                                        /* write data */
        bs_buf[bs_count++] = b;
        if (bs_count == 1024) {
            /* FLUSH relabels the buffers as block 8192 and never writes
               it back, so 8192 and up are not real blocks. */
            if (bs_block < 0x2000u) disk_write_block(bs_block, bs_buf);
            bq[0] = 6; bq_pos = 0; bq_len = 1;      /* acknowledge (ACK) */
            bs_state = 0;
        }
        return true;
    }
}

static inline bool block_reply_ready(void) { return bq_pos < bq_len; }
#else
static inline void block_reset(void) {}
static inline bool block_serve(uint8_t b) { (void)b; return false; }
static inline bool block_reply_ready(void) { return false; }
#endif

static inline bool key_ready(void) { return khead != ktail; }

static uint8_t key_read(void)
{
#if NOVIX_SD
    if (block_reply_ready()) return bq[bq_pos++];
#endif
    if (!key_ready()) return 0;
    uint8_t c = kbuf[ktail];
    ktail = (ktail + 1) & (KBUF_SIZE - 1);
    return c;
}

/* ------------------------------------------------------------------------ */
/* NC4000 state                                                              */
/* ------------------------------------------------------------------------ */

static uint16_t mem[65536];     /* 64K words of main memory (128 KB) */

static uint16_t T, N, I, PC;    /* on-chip registers */
static uint8_t  C;              /* carry flag */
static uint8_t  c17;            /* 17th ALU bit: shifted into bit 15 by 2/ and D2/ */
static uint8_t  dbit;           /* bit shifted out of T by D2* and the divide steps */
static uint16_t ds[256], rs[256];   /* external data and return stacks */
static uint8_t  dsp, rsp;       /* stack pointers: number of cells held, mod 256 */
static uint16_t MD, SR;         /* multiplier/divisor and square-root registers */
static uint16_t preg[8];        /* port registers 8-15: B data/mask/dir/tri, X data/mask/dir/tri */
static uint8_t  times_state;    /* TIMES: 0 off, 1 first execution, 2 repeating */
static bool     halted;
static uint64_t steps, cycles;

static inline void push(uint16_t v)  { ds[dsp++] = v; }
static inline uint16_t pop(void)     { return ds[--dsp]; }
static inline void rpush(uint16_t v) { rs[rsp++] = v; }
static inline uint16_t rpop(void)    { return rs[--rsp]; }

static void halt(const char *why, uint16_t x)
{
    printf("\r\n*** NC4000 halted: %s %04X at PC=%04X.  Ctrl-R to reset.\r\n", why, x, PC);
    halted = true;
}

/* ---- memory ---- */

static inline uint16_t rd(uint16_t a)
{
    if (a >= 0xFFF0u) {
        if (a == USR) {
            if (block_reply_ready()) return 3u;
            if (!key_ready()) poll_keyboard();
            return (key_ready() ? 1u : 0u) | 2u;
        }
        if (a == UDR) return key_read();
    }
    return mem[a];
}

static inline void wr(uint16_t a, uint16_t v)
{
    if (a == UDR) {
        if (!block_serve((uint8_t)v)) putchar_raw(v & 0xFF);
        return;
    }
    mem[a] = v;
}

/* ---- I/O ports ---- */

static void port_write(int n, uint16_t v)          /* n = register 8..15 */
{
    preg[n - 8] = v;
#if NOVIX_GPIO
    switch (n) {
    case 8:  write_port_0((read_port_0() & preg[1]) | (v & (uint16_t)~preg[1])); break;
    case 10: write_ddr_0(v); break;
    case 12: write_port_1((read_port_1() & preg[5]) | (v & (uint16_t)~preg[5])); break;
    case 14: write_ddr_1(v); break;
    default: break;                                /* mask and tristate: stored only */
    }
#endif
}

static uint16_t port_read(int n)
{
#if NOVIX_GPIO
    if (n == 8)  return read_port_0();
    if (n == 12) return read_port_1();
#endif
    return preg[n - 8];
}

/* ---- internal registers (I@ I! I@!) ---- */

static uint16_t rreg(int n)
{
    switch (n) {
    case 0:  return (uint16_t)(dsp | (rsp << 8));     /* stack pointers */
    case 1:  return I;
    case 2:  return PC;
    case 3:  return 0xFFFF;
    case 4: case 5: return MD;
    case 6: case 7: return SR;
    case 17: { uint16_t v = I; I = rpop(); return v; } /* R>: read and pop */
    default:
        if (n >= 8 && n <= 15) return port_read(n);
        return 0;
    }
}

static void wreg(int n, uint16_t v)
{
    switch (n) {
    case 1:  rpush(I); I = v; break;                   /* >R */
    case 17: rpush(I); I = v; times_state = 1; break;  /* TIMES */
    case 4: case 5: MD = v; break;
    case 6: case 7: SR = v; break;
    default:
        if (n >= 8 && n <= 15) port_write(n, v);
        break;
    }
}

static uint16_t xreg(int n, uint16_t v)                /* I@! exchange */
{
    uint16_t old;
    switch (n) {
    case 1:  old = I;  I = v;  return old;
    case 4: case 5: old = MD; MD = v; return old;
    case 6: case 7: old = SR; SR = v; return old;
    default:
        if (n >= 8 && n <= 15) { old = port_read(n); port_write(n, v); return old; }
        return 0;
    }
}

/* ---- ALU ---- */

static inline uint16_t alu(int a, uint16_t t, uint16_t y, bool usec)
{
    uint32_t r, cin;
    /* c17 is the carry of an add, the borrow of a subtract, otherwise the
       sign of the result: cmFORTH's U< is "- 2/ 0<", and 2/MOD uses "0 + 2/"
       for a logical shift, while a plain 2/ is arithmetic. */
    switch (a) {
    case 0: c17 = t >> 15; return t;
    case 1: r = t & y; c17 = r >> 15; return (uint16_t)r;
    case 3: r = t | y; c17 = r >> 15; return (uint16_t)r;
    case 5: r = t ^ y; c17 = r >> 15; return (uint16_t)r;
    case 7: c17 = y >> 15; return y;
    }
    cin = usec ? C : (a == 4 ? 0u : 1u);
    if (a == 4)      r = (uint32_t)t + y + cin;
    else if (a == 2) r = (uint32_t)t + (uint16_t)~y + cin;   /* T - Y */
    else             r = (uint32_t)y + (uint16_t)~t + cin;   /* Y - T */
    C = (r >> 16) & 1;
    c17 = (a == 4) ? C : (uint8_t)(1 - C);
    return (uint16_t)r;
}

/* ------------------------------------------------------------------------ */
/* Instruction execution                                                     */
/* ------------------------------------------------------------------------ */

static void reset_cpu(void)
{
    /* Memory as the FORTHkit's BOOT leaves it: the image in RAM from 16 hex
       up, addresses 0-15 unused (zero), everything else clear. */
    for (unsigned a = 0; a < 65536u; a++) mem[a] = 0;
    for (unsigned i = IMAGE_LOW; i < IMAGE_WORDS; i++) mem[i] = cmforth[i];
    T = N = I = 0; C = dbit = 0; MD = SR = 0;
    dsp = rsp = 0;
    for (int i = 0; i < 256; i++) ds[i] = rs[i] = 0;
    for (int i = 0; i < 8; i++) preg[i] = 0;
    times_state = 0; halted = false;
    steps = cycles = 0;
    block_reset();
    PC = cmforth[9];             /* BOOT's last cell: CALL reset */
}

/* Execute instruction x at PC.  With suppress_ret the return bit is ignored
   and PC is left unchanged (used while TIMES repeats an instruction). */
static void exec(uint16_t x, bool suppress_ret)
{
    uint16_t pc = PC, nxt = (uint16_t)(pc + 1);

    if (x < 0x8000u) {                                 /* CALL */
        rpush(I);
        I = (uint16_t)(nxt | (C << 15));
        PC = x; cycles++;
        return;
    }

    int cls = x >> 12;
    if (cls >= 9 && cls <= 11) {                       /* branches */
        uint16_t tgt = (pc & 0xF000u) | (x & 0x0FFFu);
        cycles++;
        if (cls == 9) {                                /* IF: branch if T = 0, drop T */
            uint16_t t = T; T = N; N = pop();
            PC = (t == 0) ? tgt : nxt;
        } else if (cls == 10) {                        /* NEXT */
            if (I == 0) { I = rpop(); PC = nxt; }
            else        { I--; PC = tgt; }
        } else {                                       /* ELSE: jump */
            PC = tgt;
        }
        return;
    }

    int a = (x >> 9) & 7;
    uint16_t t = T, n = N;
    PC = suppress_ret ? pc : nxt;

    if (cls == 8) {                                    /* ---- ALU group ---- */
        uint16_t base = x & ~0x20u;
        int y = (x >> 7) & 3, tn = (x >> 6) & 1, sa = (x >> 4) & 1;
        int d = (x >> 3) & 1, sl = (x >> 1) & 1, sr = x & 1;
        cycles++;

        if (base == 0x8909u || base == 0x8509u) {          /* *'  *-  multiply steps */
            int32_t s = t;
            if (n & 1) s = (a == 4) ? (int32_t)t + MD : (int32_t)t - MD;
            N = (uint16_t)((n >> 1) | ((s & 1) << 15));
            T = (uint16_t)(s >> 1);
        } else if (base == 0x850Eu || base == 0x850Cu) {   /* /'  /''  divide steps */
            unsigned q = (dbit || t >= MD) ? 1u : 0u;
            if (q) t = (uint16_t)(t - MD);
            if (base == 0x850Eu) {
                uint32_t nt = ((uint32_t)t << 1) | (n >> 15);
                dbit = (nt >> 16) & 1; T = (uint16_t)nt;
            } else {
                T = t; dbit = 0;
            }
            N = (uint16_t)((n << 1) | q);
        } else if (base == 0x8504u) {                      /* MOD' */
            if (t >= MD) T = (uint16_t)(t - MD);
        } else if (base == 0x850Au || base == 0x858Eu) {
            halt("unimplemented step instruction", x); return;
        } else {
            uint16_t yv = (y == 2) ? MD : (y == 3) ? SR : n;
            uint16_t r = alu(a, t, yv, y == 1);
            int newn_src;                                  /* 0 keep N, 1 = T, 2 = pop */
            uint16_t newn = n;
            newn_src = tn ? 1 : (sa ? 2 : 0);
            if (newn_src == 1) newn = t;
            if (!d) {
                if (sl && sr)  r = (r & 0x8000u) ? 0xFFFFu : 0;          /* sign (0<) */
                else if (sr)   r = (uint16_t)((r >> 1) | (c17 << 15));     /* 2/ */
                else if (sl)   r = (uint16_t)(r << 1);                   /* 2* */
            } else if (sr && !sl) {                                       /* D2/ */
                newn = (uint16_t)((n >> 1) | ((r & 1u) << 15)); newn_src = 0;
                r = (uint16_t)((r >> 1) | (c17 << 15));
            } else if (sl && !sr) {                                       /* D2* */
                dbit = (r >> 15) & 1;
                newn = (uint16_t)(n << 1); newn_src = 0;
                r = (uint16_t)((r << 1) | (n >> 15));
            } else {
                halt("undefined shift", x); return;
            }
            if (sa && tn) push(n);
            if (newn_src == 2) newn = pop();
            N = newn; T = r;
        }
    } else {                                           /* ---- memory and I/O group ---- */
        int g = (x >> 12) & 3, s = (x >> 6) & 7, lit = x & 0x1F;
        bool usec = (s == 2 || s == 6);
        uint16_t m;
        bool one_cycle = (g == 0 && (s == 3 || s == 7)) || (g == 1 && s >= 2);
        cycles += one_cycle ? 1 : 2;

        switch (g) {
        case 0:                                        /* local / literal / register fetch */
            if (s <= 2)       m = rd((uint16_t)lit);
            else if (s == 3 || s == 7) m = rreg(lit);
            else {                                     /* 16-bit inline literal */
                m = rd(nxt);
                PC = suppress_ret ? pc : (uint16_t)(nxt + 1);
            }
            if (s == 1 || s == 3 || s == 5) { push(n); N = t; }
            T = alu(a, t, m, usec);
            break;
        case 1:                                        /* local / register store, short literal */
            switch (s) {
            case 0: wr((uint16_t)lit, t); T = alu(a, t, n, false); N = pop(); break;
            case 2: wreg(lit, t);         T = alu(a, t, n, false); N = pop(); break;
            case 3: wreg(lit, t);         T = alu(a, t, n, false); break;
            case 4: case 6: T = alu(a, t, (uint16_t)lit, usec); break;
            case 5: push(n); N = t; T = alu(a, t, (uint16_t)lit, false); break;
            case 7: { uint16_t old = xreg(lit, t); T = alu(a, t, old, false); break; }
            default: halt("undefined opcode", x); return;
            }
            break;
        case 2:                                        /* fetch via T */
            if (s == 3) { halt("undefined opcode", x); return; }
            m = rd(t);
            if (s == 7) { push(n); N = m; T = alu(a, t, (uint16_t)lit, false); }   /* @+ */
            else {
                T = alu(a, n, m, usec);
                if (!(s & 1)) N = pop();
            }
            break;
        default:                                       /* store via T */
            switch (s) {
            case 0: case 4: { wr(t, n); uint16_t n2 = pop(); T = alu(a, t, n2, false); N = pop(); break; }
            case 3: case 5: wr(t, n); T = alu(a, t, n, false); N = pop(); break;          /* N! */
            case 7: wr(t, n); N = pop(); T = alu(a, t, (uint16_t)lit, false); break;      /* !+ */
            default: halt("undefined opcode", x); return;
            }
            break;
        }
    }

    if ((x & 0x20u) && !suppress_ret) {                /* return bit */
        PC = I & 0x7FFFu;
        I = rpop();
    }
}

/* Execute one instruction, or one repetition while TIMES is active.
   "n TIMES op" executes op n+2 times: the first execution leaves I = n,
   then each repetition is followed by a NEXT-style test (pop I and finish
   when I = 0, otherwise decrement I).  The return bit acts only at the end. */
static void step(void)
{
    uint16_t x = mem[PC];
    if (times_state) {
        bool last = (times_state == 2 && I == 0);
        uint16_t pc = PC;
        exec(x, true);
        if (times_state == 1) {
            times_state = 2;
        } else if (last) {
            times_state = 0;
            I = rpop();
            PC = (uint16_t)(pc + 1);
            if (x & 0x20u) { PC = I & 0x7FFFu; I = rpop(); }
        } else {
            I--;
        }
    } else {
        exec(x, false);
    }
    steps++;
}

/* ------------------------------------------------------------------------ */
/* Main loop                                                                 */
/* ------------------------------------------------------------------------ */

static uint64_t t_start_us;

static void show_status(void)
{
    uint64_t us = time_us_64() - t_start_us;
    uint32_t kips = us ? (uint32_t)(steps * 1000u / us) : 0;   /* thousand instr/s */
    printf("\r\n[PC=%04X T=%04X N=%04X I=%04X C=%u  stacks %u/%u  "
           "%llu instructions, %llu cycles, %lu.%03lu MIPS]\r\n",
           PC, T, N, I, C, dsp, rsp,
           (unsigned long long)steps, (unsigned long long)cycles,
           (unsigned long)(kips / 1000u), (unsigned long)(kips % 1000u));
}

int main(void)
{
    stdio_init_all();
#if NOVIX_GPIO
    gpio_init_mask(SAFE_GPIO_MASK);    /* pins to SIO, inputs */
#endif

#if LIB_PICO_STDIO_USB
    while (!stdio_usb_connected()) sleep_ms(50);   /* wait for the terminal */
    sleep_ms(200);
#endif
    printf("\r\nNC4000 emulator on the Raspberry Pi Pico.  Ctrl-R reset, Ctrl-T status.\r\n");
#if NOVIX_SD
    printf("Disk blocks: BLOCKS.BLK on the microSD card.\r\n");
#endif
    printf("\r\n");

    reset_cpu();
    t_start_us = time_us_64();

    for (;;) {
        if (!halted) {
            for (int i = 0; i < 4096 && !halted; i++) step();
        } else {
            sleep_ms(1);
        }
        poll_keyboard();
        if (status_request) { status_request = false; show_status(); }
        if (reset_request) {
            reset_request = false;
            khead = ktail = 0;
            printf("\r\n");
            reset_cpu();
            t_start_us = time_us_64();
        }
    }
}
