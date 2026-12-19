# NC4000 emulator for the Raspberry Pi Pico

`novix.c` is a C port of the reference simulator (`../sim/nc4sim.py`) with the
cmFORTH image (`../cmforth/cmforth_pico.bin`) built in. The console is the
board's USB serial port, and the NC4000's two I/O ports are on the GPIO pins.

| File | Board |
|---|---|
| `novix.uf2` | Raspberry Pi Pico and Pico W (RP2040) |
| `novix_pico2.uf2` | Raspberry Pi Pico 2 (RP2350) |
| `novix_adalogger.uf2` | Adafruit Feather RP2040 Adalogger, with disk blocks on its microSD card |

To install: hold BOOTSEL while plugging the board in, then copy the `.uf2`
file to the drive that appears. In the terminal, Ctrl-R resets the NC4000 and
Ctrl-T shows its registers and speed. Pinout, wiring and examples:
`../docs/NC4000_Pico_Quick_Start_and_Wiring_Guide.pdf`.

## I/O pins

| Board | B port (registers 8-B) | X port (registers C-F) | LED |
|---|---|---|---|
| Pico, Pico 2 | GP0-GP15 | X0-X6 = GP16-GP22, X9-X12 = GP25-GP28 | GP25 = X9 |
| Feather RP2040 Adalogger | GP0-GP15 | X8-X13 = GP24-GP29 (D24, D25, A0-A3) | GP13 = B13 |

On the Adalogger, GP16-GP23 are the microSD slot and the NeoPixel, so
X0-X7 are not connected. To flash its red LED:

```
HEX
: LED-OUT  2000 A I! ;    ( B13 = GP13 an output )
: LED-ON   2000 8 I! ;
: LED-OFF  0 8 I! ;
DECIMAL
: DELAY  1000 FOR 1000 FOR NEXT NEXT ;
: FLASH  9 FOR LED-ON DELAY LED-OFF DELAY NEXT ;
LED-OUT FLASH
```

## Disk blocks on a microSD card (Adalogger)

cmFORTH keeps source code in 1K blocks. `BLOCK`, `BUFFER` and `FLUSH` ask a
host computer for them over the serial line, as the FORTHkit did. On the
Adalogger, the emulator answers those requests itself, from a file called
`BLOCKS.BLK` on the microSD card. cmFORTH is unchanged, and the requests never
reach the terminal.

1. Format the card as FAT32 (or exFAT).
2. Make `BLOCKS.BLK` on a PC from a text file with 64-character lines,
   16 lines to a block, and copy it to the card:

   ```
   python3 ../tools/blocks.py fth2blk ../cmforth/cmforth_pico.fth BLOCKS.BLK
   python3 ../tools/blocks.py put BLOCKS.BLK 40 ../tools/sd_demo.fth   # a demo block: 40 LOAD
   ```

   `put` writes any text file into the block file, from the block you give.

   If the card has no `BLOCKS.BLK`, an empty one is created the first time a
   block is used.
3. Put the card in the Adalogger and use the blocks:

   ```
   40 LOAD                 ( interpret block 40 )
   : LIST BLOCK 15 FOR CR 63 FOR 1 @+ SWAP EMIT NEXT NEXT DROP ;
   40 LIST                 ( show block 40 )
   HEX 41 50 BLOCK ! UPDATE FLUSH DECIMAL   ( change one character of block 50, save it )
   ```

`FLUSH` writes changed blocks back to the card. The file is synced after every
block, so the card can be taken out after a `FLUSH`. Each buffer cell holds
one character, so `n BLOCK` gives the address of 1024 cells.

With `cmforth_pico.fth` on the card as blocks 0-30, cmFORTH can rebuild
itself on the board: `1 LOAD` then `3 LOAD` compiles a new system at 2000.

Problems are reported in the terminal, for example
`[SD card: no card, or not FAT formatted - ...]`. A missing block reads as
spaces.

The same works in the simulator on a PC:
`python ../sim/nc4sim.py --image ../cmforth/cmforth_pico.bin --blocks BLOCKS.BLK`.
`FLUSH` writes back to a `.blk` file.

## Building

You need the [Pico SDK](https://github.com/raspberrypi/pico-sdk) and CMake
3.18 or later.

```
mkdir build && cd build
cmake -DPICO_SDK_PATH=/path/to/pico-sdk -DPICO_BOARD=pico ..
make                                                             # gives novix.uf2
```

Use `-DPICO_BOARD=pico2` for a Pico 2, or
`-DPICO_BOARD=adafruit_feather_rp2040_adalogger` for the Adalogger.

The Adalogger build adds `blockdisk_sd.c` and Carl Kugler's
[no-OS-FatFS-SD-SDIO-SPI-RPi-Pico](https://github.com/carlk3/no-OS-FatFS-SD-SDIO-SPI-RPi-Pico)
library (FatFs and an SD card driver, Apache-2.0). CMake downloads version
v3.6.2. To use a local copy instead, add `-DSD_LIB_PATH=/path/to/it`.

For a card on other pins, or another board, add:

```
-DNOVIX_SD=ON -DCMAKE_C_FLAGS="-DNOVIX_SD_SCK=n -DNOVIX_SD_MOSI=n -DNOVIX_SD_MISO=n -DNOVIX_SD_CS=n"
```

Then keep those pins out of `SAFE_GPIO_MASK` in `novix.c`.

If you rebuild the cmFORTH image, regenerate the `cmforth[]` array in
`novix.c` from `cmforth_pico.bin` (16-bit big-endian words, from address 0).
