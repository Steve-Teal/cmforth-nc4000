# cmforth-nc4000

Chuck Moore's **cmFORTH** (FORTHkit, December 1987) running on the **Novix
NC4000** Forth processor again: rebuilt from the published source, run on an
instruction-level simulator, and on a Raspberry Pi Pico. A VHDL version of the
NC4000 is the next step.

```
cmFORTH 1987  Chuck Moore
hi
: SQ DUP * ; ok
9 SQ . 81 ok
```

## What's here

- **The cmFORTH source, proofread.** The published transcription has four
  errors. They are corrected, and the evidence for each is documented.
- **A cross-compiler, `xcomp.py`.** No binary of the 1987 cmFORTH could be
  found, so this Python program builds one from the source. It follows
  cmFORTH's own compiler rules.
- **A verified image.** The image boots in the simulator and then rebuilds
  itself with Chuck Moore's own metacompiler. Stage 1 = stage 2 = stage 3,
  word for word.
- **A reference simulator, `nc4sim.py`.** An instruction-level model of the
  NC4000 in Python. It has an interactive console, serves disk blocks so that
  `LOAD` works, and writes golden traces for checking a hardware design.
- **A Raspberry Pi Pico emulator, `novix.c`.** A C port of the simulator.
  The NC4000's I/O ports are on the GPIO pins, and the console is on USB
  serial. Ready-built `.uf2` files are included.
- **Disk blocks on a microSD card.** On the Adafruit Feather RP2040
  Adalogger, the emulator plays the FORTHkit's host computer and serves
  cmFORTH's 1K blocks from `BLOCKS.BLK` on the card, so `LOAD` and `FLUSH`
  work. cmFORTH can even rebuild itself on the board.
- **Documentation.** A detailed description of the instruction set (every
  opcode, cycle by cycle), and a quick start and wiring guide for the Pico.

## Quick start

### On a Raspberry Pi Pico

1. Hold down BOOTSEL on the Pico while plugging it into USB, then let go.
2. Copy the right file onto the drive that appears:
   - `pico/novix.uf2` for a Pico or Pico W (RP2040);
   - `pico/novix_pico2.uf2` for a Pico 2 (RP2350);
   - `pico/novix_adalogger.uf2` for an Adafruit Feather RP2040 Adalogger,
     with disk blocks on its microSD card (see [`pico/README.md`](pico/README.md)).
3. Open the Pico's serial port in a terminal program (PuTTY, Tera Term,
   minicom...). The banner and `hi` appear.

Then flash the on-board LED (GP25 is bit 9 of the X port):

```
HEX
: LED-OUT  200 E I! ;    ( X9 = GP25 an output )
: LED-ON   200 C I! ;
: LED-OFF  0 C I! ;
DECIMAL
: DELAY  1000 FOR 1000 FOR NEXT NEXT ;
: FLASH  9 FOR LED-ON DELAY LED-OFF DELAY NEXT ;
LED-OUT FLASH
```

Ctrl-R resets the NC4000, and Ctrl-T shows its registers. The full pinout,
wiring and more examples are in
[`docs/NC4000_Pico_Quick_Start_and_Wiring_Guide.pdf`](docs/NC4000_Pico_Quick_Start_and_Wiring_Guide.pdf).

### On a PC

You need Python 3 and nothing else:

```
cd sim
python nc4sim.py --image ../cmforth/cmforth_pico.bin               # interactive; Ctrl-C quits
python nc4sim.py --image ../cmforth/cmforth_pico.bin "1 2 + ."      # scripted
```

## Repository layout

| Path | What it is |
|---|---|
| `cmforth/original_cmforth.fth` | The source as published at [ForthHub/cmFORTH](https://github.com/ForthHub/cmFORTH) (commit 15ad6ae), unchanged |
| `cmforth/original_shadows.txt` | The shadow blocks (Chuck Moore's commentary), unchanged |
| `cmforth/cmforth.fth` | The source with four transcription errors corrected |
| `cmforth/corrections.patch` | The four corrections, as a diff |
| `cmforth/PROOFREADING.md` | How the source was checked, and the evidence for each correction |
| `cmforth/cmforth_pico.fth` | `cmforth.fth` plus the local changes below |
| `cmforth/pico.patch` | The local changes, as a diff |
| `cmforth/xcomp.py` | Stage-1 cross-compiler |
| `cmforth/cmforth_pico.bin` | The image: 1606 16-bit words, big-endian, from address 0 |
| `cmforth/cmforth_pico.map` | Address, vocabulary and name of every word in the image |
| `cmforth/README.md` | How the build works and how it was verified |
| `sim/nc4sim.py` | Reference simulator |
| `sim/nc4dis.py` | Disassembler |
| `sim/traces/boot.trc` | Golden trace: reset to `hi` (2,110 instructions) |
| `sim/traces/session1.trc.gz` | Golden trace: boot plus a test session (170,195 instructions) |
| `sim/README.md` | Simulator options, trace format and model assumptions |
| `pico/novix.c` | Pico emulator, with the cmFORTH image built in |
| `pico/blockdisk.h`, `pico/blockdisk_sd.c` | Disk blocks in `BLOCKS.BLK` on a microSD card |
| `pico/CMakeLists.txt`, `pico/pico_sdk_import.cmake` | Pico SDK build files |
| `pico/novix.uf2`, `pico/novix_pico2.uf2`, `pico/novix_adalogger.uf2` | Ready-built firmware for the Pico (RP2040), the Pico 2 (RP2350) and the Feather RP2040 Adalogger |
| `pico/README.md` | Pins, microSD use and building |
| `tools/blocks.py` | Converts source between `.fth` text and `.blk` block files |
| `tools/sd_demo.fth` | A demo block for the microSD card (`LIST` and a greeting) |
| `docs/NOVIX_NC4000_Rev6.pdf` | *NOVIX NC4000: Instruction Set, Simulator and cmForth*, Revision 6 |
| `docs/NC4000_Pico_Quick_Start_and_Wiring_Guide.pdf` | Pinout, wiring and examples for the Pico |

## Local changes to cmFORTH

`cmforth.fth` is the faithful text for the original FORTHkit hardware. The
simulator and the Pico run `cmforth_pico.fth`, which has these changes (all in
`pico.patch`):

1. `EMIT`, `KEY` and `RX` use a memory-mapped UART instead of bit-banging
   pins X0 and X4. `FFF0` is the data register. `FFF1` is the status
   register: bit 0 means a character is waiting, and bit 1 means ready to send.
2. `BPS` (auto-baud) and `RS232` (line-polarity check) are removed.
3. `reset` leaves every I/O pin as an input.
4. `reset` prints the banner `cmFORTH 1987  Chuck Moore`.

## Building

**The cmFORTH image:**

```
cd cmforth
python3 xcomp.py cmforth_pico.fth -o cmforth_pico.bin --map cmforth_pico.map
```

**The self-rebuild check.** This simulates about 6 million instructions,
which takes a few seconds.

```
cd cmforth
python3 ../sim/nc4sim.py --image cmforth_pico.bin --blocks cmforth_pico.fth \
        "1 LOAD" "3 LOAD" --save-image stage2.bin
cmp cmforth_pico.bin stage2.bin
```

**The Pico firmware** needs the [Raspberry Pi Pico SDK](https://github.com/raspberrypi/pico-sdk).
The image is embedded in `novix.c`, so the build does not need Python.

```
cd pico
mkdir build && cd build
cmake -DPICO_SDK_PATH=/path/to/pico-sdk -DPICO_BOARD=pico ..     # or pico2, adafruit_feather_rp2040_adalogger
make
```

## A finding about the NC4000

Rebuilding cmFORTH settled one detail that the published descriptions leave
open: what `2/` shifts into bit 15. It is a 17th ALU bit. That bit is the
carry of an add, the borrow of a subtract, and otherwise the sign of the
result. cmFORTH depends on this:

- `U<` is defined as `- 2/ 0<`;
- `2/MOD` uses `0 + 2/` for an unsigned shift.

With a plain arithmetic shift, the self-rebuild hangs. Note 6.4 of the
instruction-set document has the details.

## Status

- [x] Instruction decode written up (all four instruction classes)
- [x] Python reference simulator and golden traces
- [x] cmFORTH 1987 proofread, cross-compiled and verified by self-rebuild
- [x] Raspberry Pi Pico emulator, tested on hardware
- [x] Disk blocks on a microSD card (Adafruit Feather RP2040 Adalogger)
- [ ] Pull-up control on the Pico
- [ ] VHDL NC4000 core for FPGAs, checked against the golden traces

## Acknowledgements

- **Chuck Moore** designed the NC4000 and wrote cmFORTH.
- **Lars Brinkhoff** and ForthHub keep the cmFORTH transcription that this
  work starts from.
- **C. H. Ting**'s *Footsteps in an Empty Valley* documents the NC4000's
  instruction formats. Its listing was used to check the source.

## Licence

The original code in this repository is released under the MIT licence
(see [`LICENSE`](LICENSE)). It includes the simulator, the disassembler, the
cross-compiler, the Pico emulator and the documentation.

cmFORTH itself is Chuck Moore's work, and it has long been distributed as
public-domain software. The MIT licence does not cover it. That includes the
files in `cmforth/` derived from his source, `cmforth.fth`, `cmforth_pico.fth`
and the built image, as well as the copy of the image inside `novix.c`. The
corrections and local changes are offered on the same terms as the original.

This project does not include or need the 1986 Forth-Systeme Turbo-Frame
cmForth ROM. That ROM was used during development only, to check the decode.
