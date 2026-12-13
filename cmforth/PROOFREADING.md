# cmFORTH source proofread

Source: Chuck Moore's FORTHkit cmFORTH, December 1987, as published at
https://github.com/ForthHub/cmFORTH (commit 15ad6ae, 2015).

- `original_cmforth.fth` is that repo's `cmforth.fth`, unchanged.
- `original_shadows.txt` is that repo's `cmforth.txt` (the shadow blocks).
- `cmforth.fth` is the corrected code.
- `corrections.patch` is the diff between the two.

Copies of this listing circulate under other names (often `cmforth.txt`). The
one checked here was byte-identical to the repo's `cmforth.fth`, the code file.

## Result

The source has **four transcription errors**. All four were confirmed by at
least two of the checks listed under "Method". None of them changes the layout:
every line is still 64 characters and every block is 16 lines.

| File line | Block / line | Was | Corrected | Word | Evidence |
|---|---|---|---|---|---|
| 43 | 2 / 10 | `200 \ F AND +` | `200 / F AND +` | `TRIM` (host) | Ting's listing has `/`. `\` must be followed by a COMPILER word, and `F` is not one, so the original line would abort with `?`. The code divides by 200h (shifts right 9 bits) to extract the 4-bit name count, which matches `COUNT` (`7 TIMES 2/ 15 AND`). |
| 216 | 13 / 7 | `0 I@  10 AND` | `C I@  10 AND` | `RX` | Ting's listing and his chapter 5 text both have `C`. Register C (12) is the X-port data register, and `EMIT` writes it with `C I!`. Register 0 holds the stack pointers. The 1986 ROM's `RX` is `X I@ 16 AND`. |
| 296 | 18 / 7 | `KEY  SWAP ]  !+` | `KEY  SWAP 1  !+` | `block` | Ting's listing has `1`. `!+` needs a 5-bit literal before it, and `]` is not one. The 1986 ROM's `block` compiles `1 !+` (`F9C1`). |
| 375 | 23 / 6 | `0B 0 I!` | `0B C I!` | `RS232` | The same error as `RX`. Ting has `C`. Writing 0B to register 0 would corrupt the stack pointers. |

## Places where Ting's listing differs but this source is right

| File line | This source | Ting's listing | Why this source is right |
|---|---|---|---|
| 21 | `CONTEXT 2 - 2@ , ,  \ END` | no `, ,` | `REMEMBER;` must compile the two vocabulary heads inline. `FORGET` reads them back from its return address with `2@`. |
| 46 | `... 1 + CLIP {` | `... 1 + CLIP }` | Inside a definition, the COMPILER `}` would run at compile time. The FORTH `{` is compiled as a call, which is what `PRUNE` needs. |
| 71 | `: !-   172700 SHORT ;` | `!172700` | The shadow block describes `!-` as "stores and decrements". 172700 is `F5C0`. |
| 106 | `@ AND  100000 = WHILE` | `@ DUP 100000 AND =` | Only this order leaves the right stack for `WHILE ?CODE @ +!` in `SHIFT`. |
| 344 | `C@  2D =` | `20=` | 2D (hex) is the minus sign that `NUMBER` tests for. |
| 428 | `: ;   \ RECURSIVE ...` | `: : \ RECURSIVE ...` | `:` is defined in block 27. This line must define `;`. |

All other differences between the two transcriptions are OCR noise in Ting's
text. Examples: `O`/`0`, `l`/`1`, `.` for `,`, `:` for `;`, `F` for `E`, curly
quotes and dashes, `>N` for `>IN`, and line-wrap and column-order changes.

## Differences in comments only (no effect on the build)

| File line | Comment | Ting's listing |
|---|---|---|
| 55 | `( 5MHz 9600b/s)` | `( C/B 5MHz 9600b/s)` |
| 100 | `( v -!)` | `( y -!)` |
| 170 | `2! ( d a)` | `( d u)` |
| 176 | `FILL ... ( 5* 5+)` | `( 5* 8+)` |

## Method

1. **Second transcription.** The listing printed in Ting, *Footsteps in an
   Empty Valley* (4th ed.), Appendix A, was aligned line by line with this
   file. Each disagreement was classified by hand as OCR noise in Ting, an
   error here, or a comment-only difference.
2. **Forth semantics.** Every token was checked against the words the
   source defines, plus the number base in force. The base is DECIMAL at the
   start of each block, because `LOAD` resets it. Every `\` was checked to be
   followed by a COMPILER word. The only failure was `\ F`.
3. **The 1986 Turbo-Frame ROM.** It is the same lineage, a year older. Words it
   shares with this source were disassembled and compared. `RX` and `block`
   confirm corrections 2 and 3. Several other words match the source structure
   exactly, for example `EXPECT` with its `[ OVER ] UNTIL` trick, and `KEY`.

## Version differences from the 1986 ROM (not errors)

The ROM is an earlier cmForth adapted for the Turbo-Frame board, so some words
differ on purpose:

- `KEY` waits `10 -` cycles here and `14 -` in the ROM.
- `EMIT` uses `A -` here and `B -` in the ROM, and takes its polarity from `S0` (fixed `200` in the ROM).
- `BPS` starts its count at 4 here and 2 in the ROM.
- `block` and `EXPECT` in the ROM XOR characters with 4000.

## Limits

- An error present in both transcriptions would not show up. Self-compilation
  is the real test: build cmForth from this source, let it compile itself, and
  check that the result is identical.
- `original_shadows.txt`, the commentary, has not been proofread. It does not
  affect the build.
