# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Steve Teal
"""NC4000 disassembler (decode per docs/NOVIX_NC4000_Rev6.pdf).

  python nc4dis.py ../cmforth/cmforth_pico.bin 2c 52    list 002C-0051 of an xcomp.py image
  python nc4dis.py Hi.bin Lo.bin 11d9 11ef              list a ROM split into high/low byte files

Addresses are word addresses in hex.  Both kinds of file are placed at 0000;
the addresses in ../cmforth/cmforth_pico.map can be used directly.
"""
import sys

ALU = ['T', 'AND', 'T-Y', 'OR', '+', 'XOR', 'Y-T', 'Y']
ALUF = ['', 'AND', 'SWAP-', 'OR', '+', 'XOR', '-', '']   # Forth view (ALU group)
REG = {0: 'J/K', 1: 'I', 2: 'P', 3: '-1', 4: 'MD', 5: 'MD', 6: 'SR', 7: 'SR', 8: 'B', 9: 'Bmask',
       10: 'Bdir', 11: 'Btri', 12: 'X', 13: 'Xmask', 14: 'Xdir', 15: 'Xtri', 17: 'I#'}


def load(hi, lo):
    """A ROM split into high-byte and low-byte files, as 16-bit words from 0000."""
    h = open(hi, 'rb').read(); l = open(lo, 'rb').read()
    return [(h[i] << 8) | l[i] for i in range(len(h))]


def load_image(path, base=0):
    """A big-endian image from xcomp.py or --save-image, from address `base` in a 64K-word memory."""
    d = open(path, 'rb').read()
    w = [0] * 0x10000
    for i in range(len(d) // 2):
        w[base + i] = (d[2 * i] << 8) | d[2 * i + 1]
    return w


def dis(x, pc):
    """Return (text, length_in_words)."""
    if x < 0x8000:
        return f'CALL {x:04x}', 1
    cls = x >> 12
    if cls in (9, 10, 11):
        tgt = (pc & 0xF000) | (x & 0x0FFF)
        return f"{ {9: 'IF', 10: 'NEXT', 11: 'ELSE'}[cls] } {tgt:04x}", 1
    a = (x >> 9) & 7
    ret = ' ;' if x & 0x20 else ''
    if cls == 8:
        y = (x >> 7) & 3; tn = (x >> 6) & 1; sa = (x >> 4) & 1
        d = (x >> 3) & 1; pc_ = (x >> 2) & 1; sl = (x >> 1) & 1; sr = x & 1
        special = {0x8909: "*'", 0x8509: '*-', 0x850A: '*F', 0x850E: "/'", 0x850C: "/''", 0x858E: "S'", 0x8504: "MOD'"}
        if x & ~0x20 in special:
            return special[x & ~0x20] + ret, 1
        stk = {(0, 0): '', (0, 1): 'TN', (1, 0): 'POP', (1, 1): 'PUSH'}[(sa, tn)]
        name = {(7, 0, 0): 'DROP DUP', (7, 0, 1): 'SWAP', (7, 1, 0): 'DROP', (7, 1, 1): 'OVER',
                (0, 0, 0): 'NOP', (0, 0, 1): 'NIP DUP', (0, 1, 0): 'NIP', (0, 1, 1): 'DUP'}.get((a, sa, tn))
        if name is None:
            name = f'{ALU[a]}' + {0: '', 1: '+c', 2: '(MD)', 3: '(SR)'}[y] + (f' [{stk}]' if stk else '')
            if sa == 1 and tn == 0 and y == 0:
                name = ALUF[a]
        sh = {(0, 0, 0): '', (0, 0, 1): ' 2/', (0, 1, 0): ' 2*', (0, 1, 1): ' 0<', (1, 0, 1): ' D2/', (1, 1, 0): ' D2*'}.get((d, sl, sr), f' sh{d}{sl}{sr}')
        return f'{name}{sh}{" %" if pc_ else ""}{ret}', 1
    g = (x >> 12) & 3; s = (x >> 6) & 7; n = x & 0x1F
    op = '' if a in (0, 7) and False else ALU[a]
    tbl = {
        (0, 0): f'{n} @ {ALU[a]}', (0, 1): f'{n} @' if a == 7 else f'DUP {n} @ {ALU[a]}', (0, 2): f'{n} @ {ALU[a]}+c',
        (0, 3): f'{REG.get(n, n)} I@' if a == 7 else f'{REG.get(n, n)} I@ [{ALU[a]}]',
        (0, 4): f'#lit {ALU[a]}', (0, 5): '#lit' if a == 7 else f'DUP #lit {ALU[a]}', (0, 6): f'#lit {ALU[a]}+c',
        (0, 7): f'{REG.get(n, n)} I@ {ALU[a]}',
        (1, 0): f'{n} !' if a == 7 else f'DUP {n} ! {ALU[a]}', (1, 1): '??',
        (1, 2): f'{REG.get(n, n)} I!' if a == 7 else f'DUP {REG.get(n, n)} I! {ALU[a]}',
        (1, 3): f'DUP {REG.get(n, n)} I!' if a == 0 else f'{REG.get(n, n)} I!-keep {ALU[a]}',
        (1, 4): f'{n} {ALU[a]}' if a != 0 else 'NOP1', (1, 5): f'{n}' if a == 7 else f'DUP {n} {ALU[a]}', (1, 6): f'{n} {ALU[a]}+c',
        (1, 7): f'{REG.get(n, n)} I@!' if a == 7 else f'{REG.get(n, n)} I@! {ALU[a]}',
        (2, 0): f'@ {ALU[a]}', (2, 1): '@' if a == 7 else f'@ [{ALU[a]}]', (2, 2): f'@ {ALU[a]}+c', (2, 3): '??',
        (2, 4): f'{n} X@ {ALU[a]}', (2, 5): f'{n} X@', (2, 6): f'{n} X@ {ALU[a]}+c',
        (2, 7): f'{n} @+' if a == 4 else (f'{n} @-' if a == 2 else f'{n} @a[{ALU[a]}]'),
        (3, 0): '!', (3, 1): '??', (3, 2): '??', (3, 3): 'N!', (3, 4): f'{n} X!', (3, 5): f'DUP {n} X!', (3, 6): '??',
        (3, 7): f'{n} !+' if a == 4 else (f'{n} !-' if a == 2 else f'{n} !a[{ALU[a]}]'),
    }
    t = tbl[(g, s)]
    special = {0xCED1: 'R>', 0xCEC1: 'R@', 0xC1D1: 'R> DROP', 0xDE81: '>R', 0xDE91: 'TIMES', 0xDFC1: 'R> SWAP >R', 0xC000: 'TWO'}
    if (x & ~0x20) in special:
        t = special[x & ~0x20]
    return t + ret, (2 if g == 0 and s in (4, 5, 6) else 1)


def listing(w, start, end):
    pc = start; out = []
    while pc < end:
        x = w[pc]; t, ln = dis(x, pc)
        if ln == 2:
            t = t.replace('#lit', f'{w[pc + 1]:04x}')
            out.append(f'{pc:04x}: {x:04x} {w[pc + 1]:04x}  {t}')
        else:
            out.append(f'{pc:04x}: {x:04x}       {t}')
        pc += ln
    return out


if __name__ == '__main__':
    a = sys.argv[1:]
    if len(a) == 3:
        w = load_image(a[0]); s, e = int(a[1], 16), int(a[2], 16)
    elif len(a) == 4:
        w = load(a[0], a[1]); s, e = int(a[2], 16), int(a[3], 16)
    else:
        sys.exit(__doc__)
    print('\n'.join(listing(w, s, e)))
