# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Steve Teal
"""NC4000 instruction-level reference simulator.

Implements the decode in docs/NOVIX_NC4000_Rev6.pdf, plus a memory-mapped
UART at UDR=0xFFF0 / USR=0xFFF1.
Interactive:  python3 nc4sim.py --image ../cmforth/cmforth_pico.bin
              (type at the ok prompt; Ctrl-C or Ctrl-D to quit)
Scripted:     python3 nc4sim.py --image ../cmforth/cmforth_pico.bin "1 2 + ." "3 4 * ."
              (each argument is one input line; \\r or \\n inside an argument
               also ends a line; runs until all input is used)
ROM pair:     python3 nc4sim.py Hi.bin Lo.bin [lines...]
              (a 16-bit ROM split into high/low byte files, mapped at 1000;
               not supplied with this repository)
Options:      --image FILE   cmFORTH image built by xcomp.py
              --blocks FILE  serve 1K disk blocks (so LOAD works) from a .fth source
                             or a .blk file (FLUSH writes changes back to a .blk)
              --save-image F save the image a 3 LOAD built at 2000
              --trace FILE   write one line per instruction (format below)
              --max N        stop after N instructions

Trace format (hex unless noted; '#' lines are comments).  One line per executed
instruction, giving the state AFTER it completes.  A TIMES-repeated instruction
appears once per repetition.
  STEP  instruction count (decimal)
  CYC   cycle count after the instruction (decimal)
  PC    address of the instruction        IR  the instruction word
  T N I registers                         C   carry flag (0/1)
  DD RD data / return stack depth (external stack cells, 2 hex digits)
  S2 R2 top cell of the external data / return stack (0000 if empty)
  W     memory write: 1 AAAA DDDD, or 0 0000 0000 if none
  ; ... disassembly (ignored by the VHDL testbench)
"""
import sys

M16 = 0xFFFF
UDR, USR = 0xFFF0, 0xFFF1
KEY_LO, KEY_HI = 0x11D9, 0x11DD      # patched KEY polling loop


class NC4000:
    def __init__(self, rom_words, inp=b'', image=None):
        self.mem = [0] * 65536
        self.polls = 0                        # UART status reads since the last data access
        self.blocks = None                    # host block server (see serve_block)
        self.blockfile = None                 # .blk file that FLUSH writes back to
        self.binp = bytearray()               # bytes from the block server, ahead of keyboard
        self.bstate = None
        if image is None:                     # Turbo-Frame ROM at 1000-1FFF, reset at 1000
            self.rom = True
            for a in range(0x1000, min(0x2000, len(rom_words))):
                self.mem[a] = rom_words[a]
            self.pc = 0x1000                  # reset vector (Ting 4.2.1)
        else:                                 # cmFORTH image built from source, as FORTHkit
            self.rom = False                  # BOOT leaves it: RAM from 16 up, 0-15 unused
            for a in range(0x16, len(image)):
                self.mem[a] = image[a]
            self.pc = image[9] if image[9] < 0x8000 else 0   # BOOT ends with CALL reset
        self.T = self.N = self.I = 0
        self.C = 0                            # carry flag
        self.c17 = 0                          # 17th ALU bit, shifted in by 2/ and D2/
        self.dbit = 0                         # bit shifted out of T by D2* / divide steps
        self.ds = []; self.rs = []            # external stacks (256 deep on the chip)
        self.reg = {4: 0, 6: 0, 8: 0, 9: 0, 10: 0, 11: 0, 12: 0x10, 13: 0, 14: 0, 15: 0}
        self.inp = bytearray(inp); self.out = bytearray()
        self.cycles = 0; self.steps = 0
        self.times = 0                        # TIMES state: 0 off, 1 first execution, 2 repeating
        self.lastw = None
        self.echo = True                      # write UART output to the console as it happens
        self.getch = None                     # interactive keyboard reader, or None for scripted

    def need_input(self):
        if self.getch is None:                # scripted run: input exhausted, so stop
            raise SystemExit
        c = self.getch()
        if c in ('\x03', '\x04', ''): raise SystemExit      # Ctrl-C / Ctrl-D
        if c == '\n': c = '\r'
        if c == '\x7f': c = '\x08'
        self.inp += c.encode('latin-1', 'replace')

    # ---- memory with UART ----
    def rd(self, a):
        a &= M16
        if a == USR:
            self.polls += 1
            waiting = (KEY_LO <= self.pc <= KEY_HI) if self.rom else self.polls > 200
            if not self.inp and not self.binp and waiting:   # KEY is waiting for input
                self.need_input()
            return (1 if (self.inp or self.binp) else 0) | 2
        if a == UDR:
            self.polls = 0
            if self.binp: return self.binp.pop(0)
            return self.inp.pop(0) if self.inp else 0
        return self.mem[a]

    def wr(self, a, v):
        a &= M16
        self.lastw = (a, v & M16)             # for the trace
        if a == UDR:
            self.polls = 0
            if self.blocks is not None and self.serve_block(v & 0xFF):
                return
            self.out.append(v & 0xFF)
            if self.echo: sys.stdout.write(chr(v & 0xFF)); sys.stdout.flush()
            return
        if self.rom and 0x1000 <= a < 0x2000: return   # ROM
        self.mem[a] = v & M16

    def serve_block(self, b):
        """Play the host computer of a FORTHkit, serving 1K blocks over the serial line.

        cmFORTH's ## sends 0, then the block number high and low byte.  For a
        read (BLOCK) the host replies with 1024 bytes; for a write (FLUSH of an
        UPDATEd buffer, block number with bit 15 set) cmFORTH sends 1024 bytes
        and waits for one acknowledgement byte.  Returns True if b was protocol."""
        st = self.bstate
        if st is None:
            if b != 0: return False
            self.bstate = ['hdr', []]; return True
        if st[0] == 'hdr':
            st[1].append(b)
            if len(st[1]) == 2:
                n = (st[1][0] << 8) | st[1][1]
                if n & 0x8000:
                    self.bstate = ['write', n & 0x7FFF, bytearray()]
                else:
                    data = self.blocks[n] if n < len(self.blocks) else b' ' * 1024
                    self.binp += data
                    self.bstate = None
            return True
        if st[0] == 'write':
            st[2].append(b)
            if len(st[2]) == 1024:
                n = st[1]
                while len(self.blocks) <= n: self.blocks.append(b' ' * 1024)
                if n < 0x2000:
                    self.blocks[n] = bytes(st[2])
                    if self.blockfile:
                        with open(self.blockfile, 'r+b') as f:
                            f.seek(0, 2)
                            if f.tell() < n * 1024: f.write(b' ' * (n * 1024 - f.tell()))
                            f.seek(n * 1024); f.write(self.blocks[n])
                self.binp.append(6)           # acknowledge
                self.bstate = None
            return True
        return False

    # ---- stacks ----
    def push(self, v): self.ds.append(v & M16)
    def pop(self): return self.ds.pop() if self.ds else 0
    def rpush(self, v): self.rs.append(v & M16)
    def rpop(self): return self.rs.pop() if self.rs else 0

    # ---- internal registers ----
    def rreg(self, n):
        if n == 1: return self.I
        if n == 17:                           # I as counter: read pops the return stack (R>)
            v = self.I; self.I = self.rpop(); return v
        if n == 2: return self.pc
        if n == 3: return M16
        if n == 0: return (len(self.ds) & 0xFF) | ((len(self.rs) & 0xFF) << 8)
        return self.reg.get(n & ~1 if n in (5, 7) else n, 0)

    def wreg(self, n, v):
        if n == 1: self.rpush(self.I); self.I = v; return            # >R
        if n == 17: self.rpush(self.I); self.I = v; self.times = 1; return   # TIMES (see step)
        if n in (5, 7): n -= 1
        self.reg[n] = v & M16

    def xreg(self, n, v):                     # I@! exchange
        if n == 1: old = self.I; self.I = v; return old
        if n in (5, 7): n -= 1
        old = self.reg.get(n, 0); self.reg[n] = v & M16; return old

    # ---- ALU ----
    def alu(self, a, t, y, usec=False):
        """ALU.  Also sets self.c17, the 17th bit that 2/ and D2/ shift into
        bit 15: the carry of an add, the borrow of a subtract, otherwise the
        sign of the result (so a plain 2/ is arithmetic).  cmFORTH relies on
        this: U< is "- 2/ 0<", and 2/MOD uses "0 + 2/" for a logical shift."""
        if a in (0, 1, 3, 5, 7):
            r = (t, t & y, 0, t | y, 0, t ^ y, 0, y)[a]
            self.c17 = r >> 15
            return r
        cin = self.C if usec else (0 if a == 4 else 1)
        if a == 4: r = t + y + cin
        elif a == 2: r = t + (~y & M16) + cin
        else: r = y + (~t & M16) + cin
        self.C = (r >> 16) & 1
        self.c17 = self.C if a == 4 else 1 - self.C
        return r & M16

    # ---- execution ----
    def step(self):
        """Execute one instruction (one repetition, while TIMES is active).

        TIMES model (matches cmForth: "n TIMES op" executes op n+2 times):
        the first execution leaves I = n; each later one is followed by a
        NEXT-style test - if I = 0 the repeat ends (I is popped from the return
        stack), otherwise I is decremented.  The return bit acts only on the
        final execution.  How I counts inside the chip is an assumption [check].
        """
        x = self.mem[self.pc]
        if self.times:
            last = self.times == 2 and self.I == 0
            pc = self.pc
            self.exec_(x, suppress_ret=True)
            if self.times == 1:
                self.times = 2                            # first execution done
            elif last:
                self.times = 0; self.I = self.rpop()
                self.pc = (pc + 1) & M16
                if x & 0x20:
                    self.pc = self.I & 0x7FFF; self.I = self.rpop()
            else:
                self.I = (self.I - 1) & M16
            self.steps += 1
            return
        self.exec_(x)
        self.steps += 1

    def exec_(self, x, suppress_ret=False):
        pc = self.pc; nxt = (pc + 1) & M16
        if x < 0x8000:                                    # CALL
            self.rpush(self.I); self.I = nxt | (self.C << 15); self.pc = x; self.cycles += 1; return
        cls = x >> 12
        if cls in (9, 10, 11):
            tgt = (pc & 0xF000) | (x & 0xFFF); self.cycles += 1
            if cls == 9:                                  # IF
                t = self.T; self.T = self.N; self.N = self.pop()
                self.pc = tgt if t == 0 else nxt
            elif cls == 10:                               # NEXT
                if self.I == 0: self.I = self.rpop(); self.pc = nxt
                else: self.I = (self.I - 1) & M16; self.pc = tgt
            else:
                self.pc = tgt
            return
        a = (x >> 9) & 7
        T, N = self.T, self.N
        self.pc = nxt if not suppress_ret else pc
        if cls == 8:
            self.cycles += 1
            base = x & ~0x20
            y = (x >> 7) & 3; tn = (x >> 6) & 1; sa = (x >> 4) & 1
            d = (x >> 3) & 1; pct = (x >> 2) & 1; sl = (x >> 1) & 1; sr = x & 1
            MD, SR = self.reg[4], self.reg[6]
            if base == 0x8909 or base == 0x8509:          # *'  *-
                s = (T + MD if a == 4 else T - MD) if N & 1 else T
                self.N = ((N >> 1) | ((s & 1) << 15)) & M16
                self.T = (s >> 1) & M16
            elif base == 0x850E or base == 0x850C:        # /'  /''
                q = 1 if (self.dbit or T >= MD) else 0
                if q: T = (T - MD) & M16
                if base == 0x850E:
                    nt = (T << 1) | (N >> 15); self.dbit = nt >> 16; self.T = nt & M16
                else:
                    self.T = T; self.dbit = 0
                self.N = ((N << 1) | q) & M16
            elif base == 0x8504:                          # MOD'
                if T >= MD: self.T = T - MD
            elif base == 0x850A or base == 0x858E:
                raise NotImplementedError(f'{x:04x} at {pc:04x}')
            else:
                Y = [N, N, MD, SR][y]
                r = self.alu(a, T, Y, usec=(y == 1))
                newN = T if tn else (None if sa else N)
                if d == 0:
                    if sl and sr: r = M16 if r & 0x8000 else 0
                    elif sr: r = (r >> 1) | (self.c17 << 15)
                    elif sl: r = (r << 1) & M16
                else:
                    if sr and not sl: newN = ((N >> 1) | ((r & 1) << 15)) & M16; r = (r >> 1) | (self.c17 << 15)
                    elif sl and not sr: self.dbit = r >> 15; newN = (N << 1) & M16; r = ((r << 1) | (N >> 15)) & M16
                    else: raise NotImplementedError(f'shift {x:04x} at {pc:04x}')
                if sa and tn: self.push(N)
                if newN is None: newN = self.pop()
                self.N = newN; self.T = r
        else:                                             # memory / IO
            g = (x >> 12) & 3; s = (x >> 6) & 7; n = x & 0x1F
            self.cycles += 1 if (g, s) in ((0, 3), (0, 7), (1, 2), (1, 3), (1, 4), (1, 5), (1, 6), (1, 7)) else 2
            usec = s in (2, 6) or (g == 1 and s == 2 and a not in (0, 7) and False)
            if g == 0:
                if s in (0, 1, 2): m = self.rd(n)
                elif s in (4, 5, 6): m = self.rd(nxt); self.pc = (nxt + 1) & M16 if not suppress_ret else pc
                else: m = self.rreg(n)
                if s in (1, 3, 5): self.push(N); self.N = T
                self.T = self.alu(a, T, m, usec)
            elif g == 1:
                if s == 0: self.wr(n, T); self.T = self.alu(a, T, N); self.N = self.pop()
                elif s == 2: self.wreg(n, T); self.T = self.alu(a, T, N); self.N = self.pop()
                elif s == 3: self.wreg(n, T); self.T = self.alu(a, T, N)
                elif s in (4, 6): self.T = self.alu(a, T, n, usec)
                elif s == 5: self.push(N); self.N = T; self.T = self.alu(a, T, n)
                elif s == 7: old = self.xreg(n, T); self.T = self.alu(a, T, old)
                else: raise NotImplementedError(f'undefined {x:04x} at {pc:04x}')
            elif g == 2:
                if s in (0, 1, 2, 4, 5, 6):
                    m = self.rd(T)
                    self.T = self.alu(a, N, m, usec)
                    if s in (0, 2, 4, 6): self.N = self.pop()
                elif s == 7: m = self.rd(T); self.push(N); self.N = m; self.T = self.alu(a, T, n)
                else: raise NotImplementedError(f'undefined {x:04x} at {pc:04x}')
            else:
                if s in (0, 4): self.wr(T, N); N2 = self.pop(); self.T = self.alu(a, T, N2); self.N = self.pop()
                elif s in (3, 5): self.wr(T, N); self.T = self.alu(a, T, N); self.N = self.pop()
                elif s == 7: self.wr(T, N); self.N = self.pop(); self.T = self.alu(a, T, n)
                else: raise NotImplementedError(f'undefined {x:04x} at {pc:04x}')
        if x & 0x20 and not suppress_ret:                 # return bit
            self.pc = self.I & 0x7FFF; self.I = self.rpop()


def load(hi, lo):
    h = open(hi, 'rb').read(); l = open(lo, 'rb').read()
    return [(h[i] << 8) | l[i] for i in range(len(h))]


def load_image(path):
    """Raw image from xcomp.py: big-endian 16-bit words from address 0."""
    d = open(path, 'rb').read()
    return [(d[i] << 8) | d[i + 1] for i in range(0, len(d) - 1, 2)]


def keyboard():
    """Return a function that reads one key without echo (Windows or Unix)."""
    try:
        import msvcrt

        def getch():
            while True:
                c = msvcrt.getwch()
                if c in ('\x00', '\xe0'):   # arrow / function key: skip its second code
                    msvcrt.getwch(); continue
                return c
        return getch
    except ImportError:
        import termios, tty, atexit
        fd = sys.stdin.fileno(); old = termios.tcgetattr(fd)
        tty.setraw(fd); atexit.register(termios.tcsetattr, fd, termios.TCSADRAIN, old)
        return lambda: sys.stdin.read(1)


TRACE_HDR = '# STEP     CYC      PC   IR   T    N    I    C DD RD S2   R2   W AAAA DDDD ; disassembly\n'


def trace_line(cpu, pc, ir, dis):
    w = cpu.lastw
    txt, ln = dis(ir, pc)
    if ln == 2: txt = txt.replace('#lit', f'{cpu.mem[(pc + 1) & M16]:04x}')
    return (f'{cpu.steps:<8d} {cpu.cycles:<8d} {pc:04X} {ir:04X} {cpu.T:04X} {cpu.N:04X} {cpu.I:04X} {cpu.C} '
            f'{len(cpu.ds) & 0xFF:02X} {len(cpu.rs) & 0xFF:02X} {cpu.ds[-1] if cpu.ds else 0:04X} '
            f'{cpu.rs[-1] if cpu.rs else 0:04X} '
            + (f'1 {w[0]:04X} {w[1]:04X}' if w else '0 0000 0000') + f' ; {txt}\n')


if __name__ == '__main__':
    import argparse
    ap = argparse.ArgumentParser(description='NC4000 reference simulator')
    ap.add_argument('files', nargs='*', help='Hi.bin Lo.bin [input lines...], or input lines with --image')
    ap.add_argument('--image', help='cmFORTH image built by xcomp.py (instead of Hi.bin Lo.bin)')
    ap.add_argument('--blocks', help='serve 1K blocks from a .fth source (64-char lines, 16 per block, '
                    'read only) or a .blk file (1024-byte blocks, written back by FLUSH)')
    ap.add_argument('--save-image', help='after the run, save the image a 3 LOAD built at 2000 to this file')
    ap.add_argument('--trace'); ap.add_argument('--max', type=int, default=0)
    args = ap.parse_args()
    if args.image:
        hi = lo = None; lines = args.files
    else:
        if len(args.files) < 2: ap.error('give Hi.bin and Lo.bin, or --image')
        hi, lo, lines = args.files[0], args.files[1], args.files[2:]
    text = ''.join(l.replace('\\r', '\r').replace('\\n', '\r').replace('\n', '\r').rstrip('\r') + '\r' for l in lines)
    if args.image:
        cpu = NC4000(None, text.encode('latin-1'), image=load_image(args.image))
    else:
        cpu = NC4000(load(hi, lo), text.encode('latin-1'))
    if args.blocks and args.blocks.lower().endswith('.blk'):
        # 1024-byte blocks, as BLOCKS.BLK on the Pico's microSD card; FLUSH writes back
        data = open(args.blocks, 'rb').read()
        data += b' ' * (-len(data) % 1024)
        cpu.blocks = [data[i:i + 1024] for i in range(0, len(data), 1024)]
        cpu.blockfile = args.blocks
    elif args.blocks:
        # text source: 64-character lines, 16 per block; changes are not saved
        src = open(args.blocks, encoding='latin-1').read().replace('\r', '').split('\n')
        src = [(l + ' ' * 64)[:64] for l in src]
        src += [' ' * 64] * (-len(src) % 16)
        cpu.blocks = [''.join(src[i:i + 16]).encode('latin-1') for i in range(0, len(src), 16)]
    if not lines and sys.stdin.isatty():
        cpu.getch = keyboard()
    tf = None
    if args.trace:
        import os
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        from nc4dis import dis
        tf = open(args.trace, 'w')
        tf.write(f'# nc4sim trace  image={os.path.basename(args.image) if args.image else (hi + "," + lo)}  input={lines!r}\n' + TRACE_HDR)
    try:
        while not args.max or cpu.steps < args.max:
            pc = cpu.pc; ir = cpu.mem[pc]; cpu.lastw = None
            cpu.step()
            if tf: tf.write(trace_line(cpu, pc, ir, dis))
    except SystemExit:
        pass
    except KeyboardInterrupt:
        pass
    except Exception as e:
        print(f'\r\n*** stopped: {e}  pc={cpu.pc:04x}')
    print(f'\r\n[{cpu.steps} instructions, {cpu.cycles} cycles]')
    if args.save_image:
        # end of the new image: BOOT's last cell calls reset, whose first cell
        # calls RESET = CALL FORGET followed by the two vocabulary heads
        reset = cpu.mem[0x2009]; RESET = cpu.mem[0x2000 + reset]
        end = 0x2000 + RESET + 3
        with open(args.save_image, 'wb') as f:
            for a in range(0x2000, end):
                f.write(bytes([cpu.mem[a] >> 8, cpu.mem[a] & 0xFF]))
        print(f'{args.save_image}: {end - 0x2000} words')
