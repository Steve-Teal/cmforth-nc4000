/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Steve Teal
 *
 * blockdisk.h - storage for cmFORTH's 1K disk blocks.
 *
 * novix.c answers cmFORTH's serial block protocol itself and calls these
 * two functions to fetch and store the 1024 bytes of a block.  Block n is
 * bytes n*1024 .. n*1024+1023 of the block file (16 lines of 64
 * characters, no line breaks).
 */
#ifndef BLOCKDISK_H
#define BLOCKDISK_H

#include <stdbool.h>
#include <stdint.h>

/* Fill buf with block n.  A block beyond the end of the file reads as
   1024 spaces.  Returns false (buf = spaces) if there is no disk. */
bool disk_read_block(unsigned n, uint8_t buf[1024]);

/* Store block n, extending the file with spaces if needed.  Returns false
   if the block could not be saved. */
bool disk_write_block(unsigned n, const uint8_t buf[1024]);

#endif
