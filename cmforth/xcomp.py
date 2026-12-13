#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Steve Teal
"""xcomp.py - stage-1 cross-compiler for Chuck Moore's cmFORTH (Dec 1987).

Builds a bootable NC4000 cmFORTH image straight from the source blocks,
without needing a running cmFORTH.  It does what "3 LOAD" does on a real
FORTHkit: compiles target blocks 7-30 at 2000 (relocated to run at 0) with the
optimising compiler of blocks 4-6 and 25-30, then PRUNEs the dictionary.

The host side of that metacompilation is modelled in Python, word for word
from the source: the compile-time words (; EXIT LITERAL @ ! I@ I! ... IF THEN
FOR NEXT, the BINARY and SHIFT compactors, uCODE words, CREATE : CONSTANT),
the { } separated-head mechanism and PRUNE.  The handful of host-only colon
definitions that appear inside { } in the target blocks (ARRAY, -ZERO and the
host ABORT" and .") are recognised by name and modelled directly.

Usage:  python3 xcomp.py cmforth.fth -o cmforth.bin [--map cmforth.map]
Output: raw image, 16-bit big-endian words, runtime address 0 upwards.
"""
import argparse
import sys

M = 0xFFFF
O = lambda s: int(s, 8)          # octal literal helper, as in the source

# runtime addresses of cmFORTH's low-RAM variables (block 12)
VAR = {'dA': 0x19, '?CODE': 0x1A, 'BASE': 0x1D, 'H': 0x1E, 'CONTEXT': 0x24}
HPRIME = 0x0F00                  # stand-in host address of the variable H'


class XErr(Exception):
    pass


class Entry:
    """A dictionary entry, host (Python) or target (in the image)."""
    def __init__(self, name, vocab, kind, **kw):
        self.name, self.vocab, self.kind = name, vocab, kind
        self.smudged = False
        self.func = kw.get('func')         # host: Python action
        self.code0 = kw.get('code0')       # host: first code cell, for ] inlining
        self.value = kw.get('value')       # host constant value
        self.addr = kw.get('addr')         # target / headless: code address (2000-space)
        self.link = kw.get('link')         # target: address of link cell

    def __repr__(self):
        return f'<{self.vocab}:{self.name} {self.kind} {self.addr and hex(self.addr)}>'


class XCompiler:
    def __init__(self, blocks):
        self.blocks = blocks
        self.mem = [0] * 0x10000            # target image lives at 2000.. (2000-space)
        self.hostmem = {}
        self.stack = []
        self.dict = []                      # all entries, oldest first
        self.mode = 'host'
        self.H, self.dA = 0x1000, 0         # current dictionary pointer and offset
        self.Hp = [0, 0x2000]               # H' : (other H, other dA)
        self.QC = 0                         # ?CODE
        self.base = 10
        self.context = 1                    # 1 FORTH, 2 COMPILER
        self.state = 'interp'
        self.text, self.pos, self.blk = '', 0, None
        self.done = False
        self.log = []
        self._host_words()

    # ------------------------------------------------------------------ util
    def push(self, x): self.stack.append(x & M)

    def pop(self):
        if not self.stack:
            raise XErr('stack underflow')
        return self.stack.pop()

    def err(self, msg):
        raise XErr(f'block {self.blk}: {msg}')

    def vocab(self, n=None):
        return 'F' if (n or self.context) == 1 else 'C'

    def find(self, vocab, name):
        for e in reversed(self.dict):
            if e.vocab == vocab and e.name == name and not e.smudged:
                return e
        return None

    def latest(self):
        v = self.vocab()
        for e in reversed(self.dict):
            if e.vocab == v:
                return e
        self.err('no previous word')

    def word(self, delim=' '):
        t, p = self.text, self.pos
        while p < len(t) and t[p] == delim:
            p += 1
        s = p
        while p < len(t) and t[p] != delim:
            p += 1
        self.pos = p + 1                      # the delimiter is consumed
        return t[s:p]

    # ---------------------------------------------------------------- memory
    def rd(self, a):
        a &= M
        if a == 0:
            return 0                          # host RAM 0 is unused (BOOT runs from PROM)
        return self.mem[a] if a >= 0x2000 else self.hostmem.get(a, 0)

    def comma(self, x):
        if self.mode != 'target':
            self.err('compiling into the host is not modelled')
        self.mem[self.H] = x & M
        self.H += 1

    def comma_c(self, x):
        self.QC = self.H
        self.comma(x)

    def comma_a(self, a):
        self.comma_c((a - self.dA) & M)

    def allot(self, n):
        self.H += n
        self.QC = 0

    def fetch(self, a):                       # interpret-time @
        a &= M
        for k, v in VAR.items():
            if a == v:
                return {'dA': self.dA, '?CODE': self.QC, 'BASE': self.base,
                        'H': self.H, 'CONTEXT': self.context}[k] & M
        if a == HPRIME: return self.Hp[0]
        if a == HPRIME + 1: return self.Hp[1]
        return self.rd(a)

    def store(self, x, a):                    # interpret-time !
        a &= M; x &= M
        if a == VAR['BASE']: self.base = x
        elif a == VAR['CONTEXT']: self.context = x
        elif a == VAR['H']: self.H = x
        elif a == VAR['dA']: self.dA = x
        elif a == VAR['?CODE']: self.QC = x
        elif a == HPRIME: self.Hp[0] = x
        elif a == HPRIME + 1: self.Hp[1] = x
        elif a >= 0x2000: self.mem[a] = x
        else: self.hostmem[a] = x

    def put_string(self, s):
        """Lay down a counted string at H as WORD does; return its cell count."""
        b = [len(s)] + [ord(c) & 0x7F for c in s] + [0x20]
        cells = len(s) // 2 + 1
        b += [0] * (2 * cells - len(b))
        for i in range(cells):
            self.mem[self.H + i] = (b[2 * i] << 8) | b[2 * i + 1]
        if len(s) % 2:                        # WORD's trailing space lands in the next cell
            self.mem[self.H + cells] = 0x2000 | (self.mem[self.H + cells] & 0xFF)
        return cells

    # ------------------------------------------------- compile-time helpers
    def literal(self, n):                     # LITERAL (block 25)
        n &= M
        if n & 0xFFE0:
            self.comma_c(O('147500')); self.comma(n)
        else:
            self.comma_c(O('157500') ^ n)

    def not_short(self):                      # -SHORT (block 28)
        return (self.rd(self.QC) & O('177700')) ^ O('157500')

    def fix(self, n):                         # FIX
        if self.QC == 0:
            self.err('FIX with nothing to merge')
        self.mem[self.QC] = n | (self.mem[self.QC] & O('77'))

    def short(self, n):                       # SHORT
        if self.not_short():
            self.err('n? (needs a 5-bit literal)')
        self.fix(n)

    def dup_q(self):                          # DUP? (block 4)
        if self.mem[self.H - 2] == O('100120'):
            x = self.mem[self.H - 1] ^ O('7100')
            self.allot(-2)
            self.comma_c(x)

    def binary(self, m, i):                   # BINARY (block 6)
        c = self.QC
        if c:
            x = self.rd(c)
            if (x & O('117100')) == O('107100') or (x & O('177700')) == O('157500'):
                if x != O('107020'):
                    y = x ^ m
                    if (y & O('700')) == O('200'):
                        y ^= O('500')
                    elif (y & O('70000')) == 0:
                        y ^= O('20')
                    self.mem[c] = y
                    return
        self.comma_c(i)

    def shift(self, code, mask):              # SHIFT (block 6)
        c = self.QC
        if c and (self.rd(c) & mask) == O('100000'):
            self.mem[c] = (self.mem[c] + code) & M
            return
        self.comma_c(O('100000') ^ code)

    def pack(self, c, x):                     # PACK (block 5)
        if (x & O('160257')) ^ O('140201'):
            self.mem[c] = (self.mem[c] + O('40')) & M
        else:
            self.comma(O('100040'))

    def exit_(self):                          # COMPILER EXIT (block 5)
        c = self.QC
        if c:
            self.QC = 0
            x = self.rd(c)
            if x & 0x8000:
                if (x & O('170000')) == O('100000'): return self.pack(c, x)
                if (x & O('170300')) == O('140300'): return self.pack(c, x)
                if (x & O('170000')) == O('150000') and (x & O('170600')) != O('150000'):
                    return self.pack(c, x)
            elif ((x ^ ((self.H - self.dA) & M)) & O('170000')) == 0:
                self.mem[c] = (x & O('7777')) ^ O('130000')
                return
        self.comma(O('100040'))

    def smudge_latest(self, xor=True, clear=False):
        e = self.latest()
        e.smudged = False if clear else (not e.smudged if xor else True)
        if e.kind == 'target':
            a = e.link + 1
            self.mem[a] = (self.mem[a] & 0xDFFF) | (0x2000 if e.smudged else 0)

    def begin(self):
        self.push(self.H); self.QC = 0

    def or_comma(self, op):                   # OR, (block 29)
        self.QC = 0
        a = self.pop()
        self.comma(op | (a & 0xFFF))

    def then(self):
        a = self.pop()
        self.begin()
        h = self.pop()
        self.mem[a] = (self.mem[a] + (h & 0xFFF)) & M

    # ----------------------------------------------------------- definitions
    def create(self, name, code=O('147342')):
        v = self.vocab()
        if self.mode == 'target':
            link = self.H
            self.comma(0)                     # link: fixed up by PRUNE
            cells = self.put_string(name)
            self.H += cells
            e = Entry(name, v, 'target', link=link, addr=self.H)
            self.comma(code)
        else:
            e = Entry(name, v, 'host')
        self.dict.append(e)
        return e

    def colon(self):
        name = self.word()
        if self.mode == 'host':
            save = self.pos
            nxt = self.word()
            while nxt == '(':                 # a stack comment may sit between
                self.word(')')                # the name and the }
                nxt = self.word()
            if nxt == '}':                    # ": name }" -> separated head (headless word)
                e = Entry(name, self.vocab(), 'headless')
                e.smudged = True                  # : smudges until ; (RECURSIVE)
                self.dict.append(e)
                self.toggle()
                e.addr = self.H
                self.QC = 0
                self.state = 'compile'
                return
            self.pos = save
            return self.host_colon(name)
        self.create(name)
        self.allot(-1)
        self.smudge_latest()
        self.state = 'compile'

    def host_colon(self, name):
        """Host-only colon definitions found inside { } in the target blocks."""
        body = []
        while True:
            t = self.word()
            if t == ';':
                break
            if t == '(':
                self.word(')'); continue
            if t == '':
                self.err(f'unterminated host definition {name}')
            body.append(t)
        v = self.vocab()
        if name == 'ARRAY':                   # : ARRAY ( n) CONSTANT 154462 USE ;
            def array():
                self.constant(code0=O('154462'))
            self.dict.append(Entry(name, v, 'host', func=array))
        elif name == '-ZERO':                 # COMPILER : -ZERO 1 + \ BEGIN 130000 , ;
            def zero():
                self.push(self.pop() + 1); self.begin(); self.comma(O('130000'))
            self.dict.append(Entry(name, v, 'host', func=zero))
        elif name in ('ABORT"', '."'):        # COMPILE abort" (or dot") 22 STRING
            target = body[1]
            def strword(target=target):
                e = self.find('F', target)
                self.comma_a(e.addr)
                self.string('"')
            self.dict.append(Entry(name, v, 'host', func=strword))
        else:
            self.err(f'host definition {name} not modelled: {" ".join(body)}')

    def constant(self, code0=None):
        n = self.pop()
        name = self.word()
        if self.mode == 'target':
            self.create(name)
            self.allot(-1)
            self.literal(n)
            self.exit_()
        else:
            if code0 is None:
                code0 = (O('157540') | n) if not (n & 0xFFE0) else None
            self.dict.append(Entry(name, self.vocab(), 'host', value=n, code0=code0,
                                   func=lambda n=n: self.push(n)))

    def string(self, delim):                  # STRING (block 30)
        s = self.word(delim)
        self.H += self.put_string(s)
        self.QC = 0

    def toggle(self):                         # { and the FORTH }
        self.H, self.Hp[0] = self.Hp[0], self.H
        self.dA, self.Hp[1] = self.Hp[1], self.dA
        self.mode = 'target' if self.mode == 'host' else 'host'

    # ---------------------------------------------------- outer interpreter
    def code_cell(self, e):
        if e.kind == 'host':
            return e.code0
        return self.mem[e.addr]

    def compile_forth(self, e):               # the FORTH branch of ] (block 25)
        x = self.code_cell(e)
        if x is not None:
            inline = ((x & O('140040')) == O('140040') and ((x & O('170377')) ^ O('140342'))) \
                or (x & O('170040')) == O('100040')
            if inline:
                return self.comma_c(x ^ O('40'))
        if e.kind == 'host':
            self.err(f'cannot compile a call to host word {e.name}')
        self.comma_a(e.addr)

    def number(self, t):
        neg = t.startswith('-') and len(t) > 1
        s = t[1:] if neg else t
        n = 0
        for ch in s:
            d = ord(ch) - 0x30
            if d > 9:
                d -= 7
                if d < 10: d = -1
            if not 0 <= d < self.base:
                self.err(f'{t} ?')
            n = n * self.base + d
        return (-n if neg else n) & M

    PRIM = {
        '@': lambda s: s.push(s.fetch(s.pop())),
        '!': lambda s: (lambda a, x: s.store(x, a))(s.pop(), s.pop()),
        '+': lambda s: s.push(s.pop() + s.pop()),
        '-': lambda s: (lambda b, a: s.push(a - b))(s.pop(), s.pop()),
        'HEX': lambda s: setattr(s, 'base', 16),
        'DECIMAL': lambda s: setattr(s, 'base', 10),
        'OCTAL': lambda s: setattr(s, 'base', 8),
    }

    def execute(self, e):
        if e.kind == 'host':
            return e.func()
        if e.kind == 'target' and e.vocab == 'F':
            x = self.mem[e.addr]
            if (x & O('177740')) == O('157540'):          # short constant
                return self.push(x & 0x1F)
            if x == O('147500') and self.mem[e.addr + 2] == O('100040'):
                return self.push(self.mem[e.addr + 1])
            if e.name in self.PRIM:
                return self.PRIM[e.name](self)
        self.err(f'cannot execute target word {e.name} on the host')

    def run(self, text, blk):
        self.text, self.pos, self.blk = text, 0, blk
        while not self.done:
            t = self.word()
            if t == '':
                break
            if self.state == 'compile':
                e = self.find('C', t)
                if e:
                    if e.kind != 'host':
                        self.err(f'would execute target COMPILER word {t}')
                    e.func()
                    continue
                e = self.find('F', t)
                if e:
                    self.compile_forth(e)
                else:
                    self.literal(self.number(t))
            else:
                e = self.find('F', t)
                if e:
                    self.execute(e)
                else:
                    self.push(self.number(t))

    def load(self, n):
        save = (self.text, self.pos, self.blk)
        self.run(self.blocks[n], n)
        self.base = 10                        # LOAD ends with 10 BASE !
        self.text, self.pos, self.blk = save

    # -------------------------------------------------------------- PRUNE
    def prune(self):
        self.toggle()                         # PRUNE's first { : into the target
        for v in ('C', 'F'):                  # CONTEXT 2 - CLIP  then 1 + CLIP
            chain = [e for e in reversed(self.dict) if e.vocab == v and e.kind == 'target']
            prev = None
            for e in chain:                   # SCAN / TRIM
                if prev is not None:
                    self.mem[prev] = (e.link - self.dA) & M
                a = e.link + 1
                self.mem[a] &= 0xDFFF
                last = a + ((self.mem[a] // 0x200) & 0xF)
                self.mem[last] &= 0xFF7F
                prev = e.link
            head = (chain[0].link - self.dA) & M if chain else 0x25
            if prev is not None:
                self.mem[prev] = (0x2025 - self.dA) & M
            self.comma(head)                  # @ ,  : the head, after RESET's FORGET call
        self.toggle()
        self.mem[0x2025], self.mem[0x2026] = 0, 0x20   # 20 0 2025 2!  '#' becomes null
        self.end = self.Hp[0]                 # the target's H
        self.done = True

    # -------------------------------------------------------- host vocabulary
    def _host_words(self):
        F, C = 'F', 'C'

        def add(name, v, func=None, code0=None):
            self.dict.append(Entry(name, v, 'host', func=func, code0=code0))

        def stk(f):
            return lambda: f(self)

        # FORTH: stack primitives (executable now, inlined when compiled)
        add('DUP', F, stk(lambda s: s.push(s.stack[-1])), O('100160'))
        add('SWAP', F, stk(lambda s: s.stack.__setitem__(slice(-2, None), s.stack[-1:-3:-1])), O('107140'))
        add('OVER', F, stk(lambda s: s.push(s.stack[-2])), O('107160'))
        add('DROP', F, stk(lambda s: s.pop()), O('107060'))
        add('NEGATE', F, stk(lambda s: s.push(-s.pop())), O('156440'))
        add('+', F, stk(lambda s: s.push(s.pop() + s.pop())), O('104060'))
        add('-', F, stk(lambda s: (lambda b, a: s.push(a - b))(s.pop(), s.pop())), O('106060'))
        add('@', F, stk(lambda s: s.push(s.fetch(s.pop()))))
        add('!', F, stk(lambda s: (lambda a, x: s.store(x, a))(s.pop(), s.pop())))
        for name, addr in VAR.items():
            add(name, F, (lambda a=addr: self.push(a)), O('157540') | addr if addr < 32 else None)
        add("H'", F, lambda: self.push(HPRIME))
        add('HEX', F, lambda: setattr(self, 'base', 16))
        add('DECIMAL', F, lambda: setattr(self, 'base', 10))
        add('OCTAL', F, lambda: setattr(self, 'base', 8))
        add('(', F, lambda: self.word(')'))
        add('FORTH', F, lambda: setattr(self, 'context', 1))
        add('COMPILER', F, lambda: setattr(self, 'context', 2))
        add(':', F, self.colon)
        add('CONSTANT', F, self.constant)
        add('VARIABLE', F, lambda: (self.create(self.word()), self.comma(0)))
        add(',', F, lambda: self.comma(self.pop()))
        add('ALLOT', F, lambda: self.allot(self.pop()))
        add('\\\\', F, lambda: setattr(self, 'QC', 0))
        add(']', F, lambda: setattr(self, 'state', 'compile'))
        add('{', F, self.toggle)
        add('}', F, self.toggle)
        add('forget', F, lambda: self.smudge_latest())
        add('RECOVER', F, lambda: self.allot(-1))
        add("'", F, self.tick)
        add('FILL', F, self.fill)
        add('LOAD', F, lambda: self.load(self.pop()))
        add('THRU', F, self.thru)
        add('EMPTY', F, lambda: None)
        add('PRUNE', F, self.prune)
        add('uCODE', F, self.ucode)

        # COMPILER: compile-time words (blocks 1, 4-6, 25-30)
        add(';', C, self.semicolon)
        add('EXIT', C, self.exit_)
        add('RECURSIVE', C, lambda: self.smudge_latest(clear=True))
        add('LITERAL', C, lambda: self.literal(self.pop()))
        add('[', C, lambda: setattr(self, 'state', 'interp'))
        add('(', C, lambda: self.word(')'))
        add('\\', C, self.backslash)
        add('}', C, None)                     # only valid as ": name }", handled in colon()
        add('@', C, lambda: self.comma_c(O('167100')) if self.not_short() else self.fix(O('147100')))
        add('!', C, lambda: self.comma_c(O('177000')) if self.not_short() else self.fix(O('157000')))
        add('I@', C, lambda: self.short(O('147300')))
        add('I!', C, lambda: (self.short(O('157200')), self.dup_q()))
        add('@+', C, lambda: self.short(O('164700')))
        add('!+', C, lambda: self.short(O('174700')))
        add('!-', C, lambda: self.short(O('172700')))
        add('I@!', C, lambda: self.short(O('157700')))
        add('R>', C, lambda: self.comma_c(O('147321')))
        add('POP', C, lambda: self.comma_c(O('147321')))
        add('PUSH', C, lambda: (self.comma_c(O('157201')), self.dup_q()))
        add('I', C, lambda: self.comma_c(O('147301')))
        add('TIMES', C, lambda: self.comma_c(O('157221')))
        for name, code in (('NOP', '100000'), ('TWO', '140000'), ('0+c', '154600'),
                           ("MOD'", '102404'), ('N!', '177300'), ('-1', '147303')):
            add(name, C, lambda c=O(code): self.comma_c(c))
        for name, m, i in (('DROP', '7100', '107020'), ('OR', '4100', '103020'),
                           ('XOR', '2100', '105020'), ('AND', '6100', '101020'),
                           ('+', '3100', '104020'), ('-', '5100', '106020'),
                           ('SWAP-', '1100', '102020')):
            add(name, C, lambda m=O(m), i=O(i): self.binary(m, i))
        add('2*', C, lambda: self.shift(2, O('171003')))
        add('2/', C, lambda: self.shift(1, O('171003')))
        add('0<', C, lambda: (self.shift(3, O('177003')), self.comma_c(O('100000'))))  # block 1
        add('BEGIN', C, self.begin)
        add('UNTIL', C, lambda: self.or_comma(O('110000')))
        add('AGAIN', C, lambda: self.or_comma(O('130000')))
        add('NEXT', C, lambda: self.or_comma(O('120000')))
        add('THEN', C, self.then)
        add('IF', C, self.if_)
        add('WHILE', C, lambda: (self.if_(), self.swap()))
        add('REPEAT', C, lambda: (self.or_comma(O('130000')), self.then()))
        add('ELSE', C, self.else_)
        # FOR is the base compiler's (block 29), bound to block 28's PUSH: no DUP? merge
        add('FOR', C, lambda: (self.comma_c(O('157201')), self.begin()))

    def swap(self):
        self.stack[-1], self.stack[-2] = self.stack[-2], self.stack[-1]

    def if_(self):
        self.begin(); self.comma(O('110000'))

    def else_(self):
        self.begin(); self.comma(O('130000')); self.swap(); self.then()

    def semicolon(self):
        self.smudge_latest(clear=True)
        self.state = 'interp'
        self.exit_()

    def backslash(self):
        name = self.word()
        e = self.find('C', name)
        if not e or e.kind == 'host':
            self.err(f'\\ {name}: no target COMPILER word')
        self.comma_a(e.addr)

    def tick(self):
        name = self.word()
        e = self.find(self.vocab(), name)
        if not e or e.kind == 'host':
            self.err(f"' {name} ?")
        self.push(e.addr)

    def fill(self):
        x, n, a = self.pop(), self.pop(), self.pop()
        for i in range(n):
            self.store(x, a + i)

    def thru(self):
        b, a = self.pop(), self.pop()
        for n in range(a, b + 1):
            self.load(n)

    def ucode(self):
        n = self.pop()
        self.dict.append(Entry(self.word(), self.vocab(), 'host',
                               func=lambda n=n: self.comma_c(n)))


def read_blocks(path):
    text = open(path, encoding='latin-1').read().replace('\r', '')
    lines = text.split('\n')
    lines = [(l + ' ' * 64)[:64] for l in lines]
    while len(lines) % 16:
        lines.append(' ' * 64)
    return [''.join(lines[i:i + 16]) for i in range(0, len(lines), 16)]


def build(src):
    blocks = read_blocks(src)
    x = XCompiler(blocks)
    # block 3, from "HEX 2000 800 0 FILL" on; EMPTY and 2 LOAD set up the
    # host compiler, which is modelled here.
    b3 = blocks[3]
    start = b3.index('HEX 2000')
    x.Hp = [0, 0x2000]                        # VARIABLE H'  HEX 2000 ,
    x.run(b3[start:], 3)
    if not x.done:
        raise XErr('PRUNE was not reached')
    return x


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('source')
    ap.add_argument('-o', '--output', default='cmforth.bin')
    ap.add_argument('--map')
    a = ap.parse_args()
    try:
        x = build(a.source)
    except XErr as e:
        sys.exit(f'xcomp: {e}')
    image = x.mem[0x2000:x.end]
    with open(a.output, 'wb') as f:
        for w in image:
            f.write(bytes([w >> 8, w & 0xFF]))
    print(f'{a.output}: {len(image)} words (0000-{len(image) - 1:04X}), '
          f'reset at {image[9]:04X}')
    if a.map:
        with open(a.map, 'w') as f:
            for e in x.dict:
                if e.kind in ('target', 'headless'):
                    f.write(f'{(e.addr - 0x2000) & M:04X}  {e.vocab}  {e.name}'
                            f'{"  (headless)" if e.kind == "headless" else ""}\n')


if __name__ == '__main__':
    main()
