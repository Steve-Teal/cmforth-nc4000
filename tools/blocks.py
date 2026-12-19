#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Steve Teal
"""blocks.py - convert cmFORTH source between text (.fth) and block (.blk) files.

A .fth file has 64-character lines, 16 lines to a block (the form of the
files in ../cmforth).  A .blk file holds the same text as 1024-byte blocks
with no line breaks: block n is bytes n*1024 .. n*1024+1023.  That is the
format of BLOCKS.BLK on the Pico's microSD card and of `nc4sim.py --blocks`.

  python3 blocks.py fth2blk ../cmforth/cmforth_pico.fth BLOCKS.BLK
  python3 blocks.py blk2fth BLOCKS.BLK blocks.fth
  python3 blocks.py list BLOCKS.BLK 13          show block 13, numbered
  python3 blocks.py put BLOCKS.BLK 40 mywords.fth
                                                write a text file into the
                                                block file from block 40 on

Lines longer than 64 characters are refused rather than cut.  Tabs become
spaces.  Characters outside printable ASCII are refused, because cmFORTH
holds one 7-bit character per cell.
"""
import sys

LINE, LINES = 64, 16
BLOCK = LINE * LINES


def text_to_blocks(text, name='input'):
    """Text with line breaks -> bytes, padded to whole blocks."""
    lines = text.replace('\r\n', '\n').replace('\r', '\n').split('\n')
    if lines and lines[-1] == '':
        lines.pop()                       # final line break
    out = bytearray()
    for i, l in enumerate(lines, 1):
        l = l.expandtabs(8).rstrip()
        if len(l) > LINE:
            sys.exit(f'{name}:{i}: line is {len(l)} characters; the limit is {LINE}')
        bad = [c for c in l if not ' ' <= c <= '~']
        if bad:
            sys.exit(f'{name}:{i}: character {bad[0]!r} is not printable ASCII')
        out += l.ljust(LINE).encode('ascii')
    out += b' ' * (-len(out) % BLOCK)
    return bytes(out)


def blocks_to_text(data):
    """Bytes -> text with 64-character lines (trailing spaces kept)."""
    data = data + b' ' * (-len(data) % LINE)
    return ''.join(data[i:i + LINE].decode('latin-1') + '\n' for i in range(0, len(data), LINE))


def main(argv):
    if len(argv) < 2:
        sys.exit(__doc__)
    cmd = argv[1]
    if cmd == 'fth2blk' and len(argv) == 4:
        data = text_to_blocks(open(argv[2], encoding='latin-1').read(), argv[2])
        open(argv[3], 'wb').write(data)
        print(f'{argv[3]}: {len(data) // BLOCK} blocks')
    elif cmd == 'blk2fth' and len(argv) == 4:
        open(argv[3], 'w', encoding='latin-1', newline='\n').write(blocks_to_text(open(argv[2], 'rb').read()))
        print(f'{argv[3]}: written')
    elif cmd == 'list' and len(argv) == 4:
        data = open(argv[2], 'rb').read()
        n = int(argv[3])
        blk = data[n * BLOCK:(n + 1) * BLOCK].ljust(BLOCK, b' ')
        print(f'Block {n}')
        for i in range(LINES):
            print(f'{i:2d} {blk[i * LINE:(i + 1) * LINE].decode("latin-1")}')
    elif cmd == 'put' and len(argv) == 5:
        try:
            data = bytearray(open(argv[2], 'rb').read())
        except FileNotFoundError:
            data = bytearray()
        n = int(argv[3])
        new = text_to_blocks(open(argv[4], encoding='latin-1').read(), argv[4])
        start = n * BLOCK
        if len(data) < start:
            data += b' ' * (start - len(data))
        data[start:start + len(new)] = new
        open(argv[2], 'wb').write(data)
        print(f'{argv[2]}: blocks {n}-{n + len(new) // BLOCK - 1} written')
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main(sys.argv)
