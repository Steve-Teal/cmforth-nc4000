# NC4000 reference simulator

Instruction-level model of the Novix NC4000 in Python 3 (no other packages).
It is written from the decode document (`docs/NOVIX_NC4000_Rev6.pdf`) and
checked by running cmFORTH, including letting cmFORTH rebuild itself.

| File | Purpose |
|---|---|
| `nc4sim.py` | Simulator: interactive console, scripted runs, block server, trace output |
| `nc4dis.py` | Disassembler: `python nc4dis.py ../cmforth/cmforth_pico.bin 2c 52` lists an address range |
| `traces/boot.trc` | Golden trace: reset to the `hi` prompt (2,110 instructions) |
| `traces/session1.trc.gz` | Golden trace: boot plus a test session (170,195 instructions; 13 MB unzipped) |

## Running

```
python nc4sim.py --image ../cmforth/cmforth_pico.bin                     # interactive, Ctrl-C quits
python nc4sim.py --image ../cmforth/cmforth_pico.bin "1 2 + ." "9 9 * ."  # scripted, one argument per line
python nc4sim.py --image ../cmforth/cmforth_pico.bin "1 2 + ." --trace out.trc
python nc4sim.py --image ../cmforth/cmforth_pico.bin --max 1000 --trace first1000.trc
python nc4sim.py --image ../cmforth/cmforth_pico.bin --blocks ../cmforth/cmforth_pico.fth \
                 "1 LOAD" "3 LOAD" --save-image stage2.bin             # let cmFORTH rebuild itself
```

`--image` loads a raw image built by `xcomp.py` (16-bit big-endian words from
address 0). It is loaded the way the FORTHkit's `BOOT` leaves memory: RAM from
16 (hex) up, 0-15 unused, execution starting at `reset`.

`--blocks` makes the simulator play the FORTHkit's host computer. It serves
1K blocks over the serial line, using cmFORTH's protocol: 0, then the block
number high and low byte, then 1024 bytes. A write sets bit 15 of the block
number and gets a one-byte acknowledgement. With this, `LOAD` works. The file
can be a `.fth` source (64-character lines, 16 lines per block; changes are
not saved) or a `.blk` file of 1024-byte blocks, as used on the Pico's
microSD card (`FLUSH` writes changes back). `../tools/blocks.py` converts
between the two.

`--save-image` writes out the image that a `3 LOAD` built at 2000, at the end
of the run.

The simulator can also run a 16-bit ROM split into high-byte and low-byte
files (`python nc4sim.py Hi.bin Lo.bin`), mapped at 1000 with reset at 1000.
This was used during development with a 1986 Turbo-Frame cmForth ROM, which is
not part of this repository.

`session1.trc` (unzip with `gunzip -k traces/session1.trc.gz`) was made with
this input:

```
"1 2 + ." "3 4 * ." ": SQ DUP * ; 9 SQ ." "1000 7 / ." "-1 0< . 3 5 < . 2 3 > ."
"12345 100 /MOD . ." "-5 3 * . 100 200 300 */ ." "HEX 41 2001 C! 1000 @ U. 2001 C@ . DECIMAL"
"VARIABLE X 42 X ! 7 X +! X @ ." ": T 3 FOR I . NEXT ; T"
```

## Trace format

The trace has one line per executed instruction. Each line shows the state
**after** the instruction completes. Fields are space-separated, in hex unless
marked. Lines starting with `#` are comments.

```
STEP CYC PC IR T N I C DD RD S2 R2 W AAAA DDDD ; disassembly
```

| Field | Meaning |
|---|---|
| STEP, CYC | Instruction count and cycle count (decimal). Memory instructions and inline literals take 2 cycles. |
| PC, IR | Address and value of the instruction just executed |
| T, N, I | On-chip registers |
| C | Carry flag |
| DD, RD | Depth of the external data and return stacks (cells held in stack RAM, not counting T/N/I) |
| S2, R2 | Top cell of the external data and return stacks (0000 when empty) |
| W AAAA DDDD | Memory write in this instruction (`1 addr data`), or `0 0000 0000` if there was none. UART output shows up as writes to FFF0. |
| `; ...` | Disassembly. The testbench should ignore it. |

The VHDL testbench can read the fields with `textio` (`read` for decimals,
`hread` for hex). It should compare at instruction boundaries, that is, when
the core fetches a new instruction. A TIMES-repeated instruction has one line
per repetition.

## Model assumptions (what the VHDL must agree with, or flag)

- **Reset state:** T, N, I, C = 0; both external stacks empty; memory 0-15
  is 0. With `--image`, PC = the `reset` address (image word 9); with a ROM
  pair, PC = 1000 and the ROM ignores writes.
- **Calls:** push I onto the return stack, then load I with (PC+1) | carry<<15.
  The return bit loads PC from I & 7FFF and pops I.
- **TIMES n:** the next instruction executes n+2 times. The first execution
  leaves I = n. Each later one is followed by a NEXT-style test: if I = 0 the
  repeat ends and I is popped; otherwise I is decremented. The I values during
  the repeat are an assumption, but the n+2 count is fixed by cmFORTH.
- **Carry:** set by ALU codes 2, 4 and 6 only. For subtraction, carry = no
  borrow (T + ~Y + 1). "With carry" uses C in place of the constant 0 or 1.
- **Shifts:** `2/` and `D2/` shift a 17th ALU bit into bit 15. That bit is
  the carry of an add, the borrow of a subtract, and otherwise the sign of
  the result, so a plain `2/` is arithmetic. cmFORTH depends on this: `U<` is
  `- 2/ 0<`, and `2/MOD` uses `0 + 2/` for a logical shift. Sign (shift
  code 3) is the sign of the ALU result.
- **Divide steps:** a 17th bit (the bit shifted out of T) is kept between
  steps and takes part in the T >= MD test.
- **Not implemented:** `*F`, `S'`, interrupts, extended memory (XOUT is
  ignored), and the NC4000P silicon bugs.
