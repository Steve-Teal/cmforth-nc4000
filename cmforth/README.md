# cmFORTH built from source

This folder builds a bootable NC4000 cmFORTH image from Chuck Moore's
published source, without using the Forth-Systeme Turbo-Frame ROM.

## Files

| File | What it is |
|---|---|
| `original_cmforth.fth` | Source as published at github.com/ForthHub/cmFORTH (FORTHkit, December 1987) |
| `original_shadows.txt` | The shadow blocks (commentary) from the same repository |
| `cmforth.fth` | The source with the four transcription errors corrected (see `PROOFREADING.md` and `corrections.patch`) |
| `cmforth_pico.fth` | `cmforth.fth` plus the local changes listed below (see `pico.patch`) |
| `xcomp.py` | Stage-1 cross-compiler: builds an image from the source in Python |
| `cmforth_pico.bin` | The image, built from `cmforth_pico.fth` (1606 words, 16-bit big-endian, address 0 up) |
| `cmforth_pico.map` | Address, vocabulary and name of every word in the image |

## Local changes (`pico.patch`)

There are four changes, all in blocks 13 and 23:

1. `EMIT`, `KEY` and `RX` use a memory-mapped UART instead of bit-banging pins
   X0 and X4:
   - `FFF0` is the data register.
   - `FFF1` is the status register: bit 0 means a character is waiting, bit 1
     means ready to send.
2. `BPS` (auto-baud) and `RS232` (line-polarity check) are removed.
3. `reset` leaves every I/O pin an input. The original made all of the B port
   and X0-X3 outputs.
4. `reset` prints a one-line banner, `cmFORTH 1987  Chuck Moore`, before `hi`.

The corrected source `cmforth.fth`, without these changes, is the faithful text
for the original FORTHkit hardware.

## How the build works

cmFORTH is a metacompiler. It builds itself: on a running system,
`1 LOAD` adds the optimising compiler (blocks 4-6), and `3 LOAD` compiles
blocks 7-30 as a new system at 2000, relocated to run at 0, then `PRUNE`s the
dictionary.

`xcomp.py` does the same job without a running cmFORTH. The host side of the
metacompiler is modelled in Python, following the source definitions word for
word:

- the compile-time words (`;`, `EXIT`, `LITERAL`, `@`, `!`, `IF`, `THEN`, `FOR` and the rest)
- the `BINARY` and `SHIFT` compactors
- the `uCODE` words
- `{ }` separated heads
- `PRUNE`

```
python3 xcomp.py cmforth_pico.fth -o cmforth_pico.bin --map cmforth_pico.map
```

## Verification: the build reproduces itself

The image from `xcomp.py` boots in the simulator. It then rebuilds itself from
the same source, with the simulator serving the source blocks over the serial
line as the FORTHkit's host computer did. The result is identical, word for
word:

```
python3 ../sim/nc4sim.py --image cmforth_pico.bin --blocks cmforth_pico.fth \
        "1 LOAD" "3 LOAD" --save-image stage2.bin          # 6.3 M instructions
cmp cmforth_pico.bin stage2.bin                            # identical
```

| Stage | Built by | Result |
|---|---|---|
| 1 | `xcomp.py` (Python) | `cmforth_pico.bin`, 1606 words |
| 2 | Stage 1 running `1 LOAD 3 LOAD`, which is Chuck Moore's own compiler | identical to stage 1 |
| 3 | Stage 2 running `1 LOAD 3 LOAD` | identical to stage 2 |

This shows that `xcomp.py` compiles exactly as cmFORTH does, and that the image
is a faithful product of the published source.

## Running it

```
python3 ../sim/nc4sim.py --image cmforth_pico.bin              # interactive
python3 ../sim/nc4sim.py --image cmforth_pico.bin "1 2 + ."     # scripted
```

The image is loaded the way the FORTHkit's `BOOT` leaves memory: RAM from 16
(hex) up holds the image, addresses 0-15 are unused, and execution starts at
`reset`.

## Differences from the Turbo-Frame ROM

This is the leaner FORTHkit cmFORTH of 1987:

- There is no `WORDS`, no dump words other than `DUMP ( a - a)`, and no
  self-test.
- `2/MOD` is a logical (unsigned) shift, for byte addresses.
- `0<` is followed by a `NOP` for the NC4000P's timing.
