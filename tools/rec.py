"""x86 -> C static recompiler (Evolution 3DS port).

Every discovered entry becomes `void F_xxxxxxxx(CPU *c)`. Guest registers
live in C locals inside a function and are synced to the CPU struct around
calls. Flags are computed lazily: a flag consumer whose producer sits earlier
in the same basic block reads the producer's saved operands ("direct");
otherwise producers materialise the live flags into locals cf/zf/sf/of/pf.
"""
import capstone as cs
from capstone import x86 as X

C_, Z_, S_, O_, P_ = 1, 2, 4, 8, 16
ALLF = 31

R32 = {X.X86_REG_EAX: 'eax', X.X86_REG_ECX: 'ecx', X.X86_REG_EDX: 'edx', X.X86_REG_EBX: 'ebx',
       X.X86_REG_ESP: 'esp', X.X86_REG_EBP: 'ebp', X.X86_REG_ESI: 'esi', X.X86_REG_EDI: 'edi'}
R16 = {X.X86_REG_AX: 'eax', X.X86_REG_CX: 'ecx', X.X86_REG_DX: 'edx', X.X86_REG_BX: 'ebx',
       X.X86_REG_SP: 'esp', X.X86_REG_BP: 'ebp', X.X86_REG_SI: 'esi', X.X86_REG_DI: 'edi'}
R8L = {X.X86_REG_AL: 'eax', X.X86_REG_CL: 'ecx', X.X86_REG_DL: 'edx', X.X86_REG_BL: 'ebx'}
R8H = {X.X86_REG_AH: 'eax', X.X86_REG_CH: 'ecx', X.X86_REG_DH: 'edx', X.X86_REG_BH: 'ebx'}
REGS = ['eax', 'ecx', 'edx', 'ebx', 'esp', 'ebp', 'esi', 'edi']

UT = {1: 'uint8_t', 2: 'uint16_t', 4: 'uint32_t'}
ST = {1: 'int8_t', 2: 'int16_t', 4: 'int32_t'}
MASK = {1: '0xFFu', 2: '0xFFFFu', 4: '0xFFFFFFFFu'}
SIGNB = {1: '0x80u', 2: '0x8000u', 4: '0x80000000u'}
BITS = {1: 8, 2: 16, 4: 32}

JCC = {X.X86_INS_JO: 'o', X.X86_INS_JNO: 'no', X.X86_INS_JB: 'b', X.X86_INS_JAE: 'ae', X.X86_INS_JE: 'e',
       X.X86_INS_JNE: 'ne', X.X86_INS_JBE: 'be', X.X86_INS_JA: 'a', X.X86_INS_JS: 's', X.X86_INS_JNS: 'ns',
       X.X86_INS_JP: 'p', X.X86_INS_JNP: 'np', X.X86_INS_JL: 'l', X.X86_INS_JGE: 'ge', X.X86_INS_JLE: 'le',
       X.X86_INS_JG: 'g'}
SETCC = {X.X86_INS_SETO: 'o', X.X86_INS_SETNO: 'no', X.X86_INS_SETB: 'b', X.X86_INS_SETAE: 'ae',
         X.X86_INS_SETE: 'e', X.X86_INS_SETNE: 'ne', X.X86_INS_SETBE: 'be', X.X86_INS_SETA: 'a',
         X.X86_INS_SETS: 's', X.X86_INS_SETNS: 'ns', X.X86_INS_SETP: 'p', X.X86_INS_SETNP: 'np',
         X.X86_INS_SETL: 'l', X.X86_INS_SETGE: 'ge', X.X86_INS_SETLE: 'le', X.X86_INS_SETG: 'g'}
CC_FLAGS = {'o': O_, 'no': O_, 'b': C_, 'ae': C_, 'e': Z_, 'ne': Z_, 'be': C_ | Z_, 'a': C_ | Z_,
            's': S_, 'ns': S_, 'p': P_, 'np': P_, 'l': S_ | O_, 'ge': S_ | O_, 'le': Z_ | S_ | O_,
            'g': Z_ | S_ | O_}

I = X
ARITH = {I.X86_INS_ADD: 'add', I.X86_INS_SUB: 'sub', I.X86_INS_CMP: 'sub', I.X86_INS_AND: 'logic',
         I.X86_INS_OR: 'logic', I.X86_INS_XOR: 'logic', I.X86_INS_TEST: 'logic', I.X86_INS_ADC: 'adc',
         I.X86_INS_SBB: 'sbb', I.X86_INS_INC: 'inc', I.X86_INS_DEC: 'dec', I.X86_INS_NEG: 'neg'}
SHIFTS = {I.X86_INS_SHL: 'shl', I.X86_INS_SAL: 'shl', I.X86_INS_SHR: 'shr', I.X86_INS_SAR: 'sar',
          I.X86_INS_ROL: 'rol', I.X86_INS_ROR: 'ror'}
KIND_DEFS = {'add': ALLF, 'sub': ALLF, 'logic': ALLF, 'adc': ALLF, 'sbb': ALLF, 'neg': ALLF,
             'inc': Z_ | S_ | O_ | P_, 'dec': Z_ | S_ | O_ | P_, 'shl': ALLF, 'shr': ALLF, 'sar': ALLF,
             'rol': C_ | O_, 'ror': C_ | O_, 'mul': ALLF, 'bt': C_, 'bsf': Z_}

STR_INS = {I.X86_INS_MOVSB: ('movs', 1), I.X86_INS_MOVSW: ('movs', 2), I.X86_INS_MOVSD: ('movs', 4),
           I.X86_INS_STOSB: ('stos', 1), I.X86_INS_STOSW: ('stos', 2), I.X86_INS_STOSD: ('stos', 4),
           I.X86_INS_LODSB: ('lods', 1), I.X86_INS_LODSW: ('lods', 2), I.X86_INS_LODSD: ('lods', 4),
           I.X86_INS_SCASB: ('scas', 1), I.X86_INS_SCASW: ('scas', 2), I.X86_INS_SCASD: ('scas', 4),
           I.X86_INS_CMPSB: ('cmps', 1), I.X86_INS_CMPSW: ('cmps', 2), I.X86_INS_CMPSD: ('cmps', 4)}


def h(v):
    return '0x%Xu' % (v & 0xFFFFFFFF)


class Unsupported(Exception):
    pass


class FlagInfo:
    """Per-instruction flag behaviour."""
    __slots__ = ('defs', 'uses', 'kind', 'cond', 'size')

    def __init__(self, defs=0, uses=0, kind=None, cond=False, size=4):
        self.defs = defs      # flags unconditionally written
        self.uses = uses      # flags read
        self.kind = kind      # direct-capable producer kind (None: materialise only)
        self.cond = cond      # conditional writer (shift by cl, rep cmps): may keep old flags
        self.size = size


def opsize(ins):
    if ins.operands:
        return ins.operands[0].size
    return 4


def flaginfo(ins):
    iid = ins.id
    if iid in ARITH:
        k = ARITH[iid]
        sz = ins.operands[0].size
        fi = FlagInfo(KIND_DEFS[k], 0, k, size=sz)
        if k in ('adc', 'sbb'):
            fi.uses = C_
        return fi
    if iid in SHIFTS:
        k = SHIFTS[iid]
        sz = ins.operands[0].size
        cnt = ins.operands[1] if len(ins.operands) > 1 else None
        if cnt is not None and cnt.type == X.X86_OP_IMM:
            n = cnt.imm & 31
            if n == 0:
                return FlagInfo()
            return FlagInfo(KIND_DEFS[k], 0, k, size=sz)
        if cnt is None:  # shift by 1 implicit
            return FlagInfo(KIND_DEFS[k], 0, k, size=sz)
        return FlagInfo(0, 0, None, cond=True, size=sz)  # by cl
    if iid in (I.X86_INS_RCL, I.X86_INS_RCR):
        return FlagInfo(0, C_, None, cond=True, size=ins.operands[0].size)
    if iid in (I.X86_INS_SHLD, I.X86_INS_SHRD):
        return FlagInfo(0, 0, None, cond=True, size=4)
    if iid in (I.X86_INS_IMUL, I.X86_INS_MUL):
        return FlagInfo(ALLF, 0, 'mul', size=ins.operands[0].size)
    if iid in (I.X86_INS_DIV, I.X86_INS_IDIV):
        return FlagInfo(ALLF, 0, None)  # undefined; treat as killed
    if iid in (I.X86_INS_BT, I.X86_INS_BTS, I.X86_INS_BTR, I.X86_INS_BTC):
        return FlagInfo(C_, 0, 'bt')
    if iid in (I.X86_INS_BSF, I.X86_INS_BSR):
        return FlagInfo(Z_, 0, 'bsf')
    if iid in JCC:
        return FlagInfo(0, CC_FLAGS[JCC[iid]])
    if iid in SETCC:
        return FlagInfo(0, CC_FLAGS[SETCC[iid]])
    if iid == I.X86_INS_SAHF:
        return FlagInfo(C_ | Z_ | S_ | P_, 0, None)
    if iid == I.X86_INS_LAHF:
        return FlagInfo(0, C_ | Z_ | S_ | P_)
    if iid == I.X86_INS_PUSHFD or iid == I.X86_INS_PUSHF:
        return FlagInfo(0, ALLF)
    if iid == I.X86_INS_POPFD or iid == I.X86_INS_POPF:
        return FlagInfo(ALLF, 0, None)
    if iid in (I.X86_INS_CLC, I.X86_INS_STC):
        return FlagInfo(C_, 0, None)
    if iid == I.X86_INS_CMC:
        return FlagInfo(C_, C_, None)
    if iid == I.X86_INS_SALC:
        return FlagInfo(0, C_)
    if iid in (I.X86_INS_LOOPE, I.X86_INS_LOOPNE):
        return FlagInfo(0, Z_)
    if iid in STR_INS:
        k, sz = STR_INS[iid]
        if k in ('scas', 'cmps'):
            if ins.prefix[0] in (0xF2, 0xF3):
                return FlagInfo(0, 0, None, cond=True, size=sz)
            return FlagInfo(ALLF, 0, 'sub', size=sz)
    if iid in (I.X86_INS_CMPXCHG,):
        return FlagInfo(ALLF, 0, 'sub', size=ins.operands[0].size)
    if iid in (I.X86_INS_XADD,):
        return FlagInfo(ALLF, 0, 'add', size=ins.operands[0].size)
    if iid == I.X86_INS_CALL:
        return FlagInfo(ALLF, 0, None)  # callee clobbers
    return FlagInfo()


def flag_expr(kind, size, flag, t):
    """C expression (0/1) for `flag` produced by a `kind` op with temps t."""
    a, b, r, ci = t
    bits = BITS[size]
    sb = bits - 1
    if flag == Z_:
        if kind == 'mul':
            return '(%s == 0)' % r
        if kind == 'bsf':
            return '(%s == 0)' % a
        return '(%s == 0)' % r
    if flag == S_:
        return '((%s >> %d) & 1)' % (r, sb)
    if flag == P_:
        return 'parity8(%s)' % r
    if flag == C_:
        if kind == 'add':
            return '(%s < %s)' % (r, a)
        if kind == 'adc':
            return '((%s < %s) | (%s & (%s == %s)))' % (r, a, ci, r, a)
        if kind == 'sub':
            return '(%s < %s)' % (a, b)
        if kind == 'sbb':
            return '((uint64_t)%s < (uint64_t)%s + %s)' % (a, b, ci)
        if kind == 'neg':
            return '(%s != 0)' % b
        if kind == 'logic':
            return '0'
        if kind == 'shl':
            return '((%s >> (%d - %s)) & 1)' % (a, bits, b)
        if kind == 'shr':
            return '((%s >> (%s - 1)) & 1)' % (a, b)
        if kind == 'sar':
            return '(((int32_t)(%s)%s >> (%s - 1)) & 1)' % (ST[size], a, b)
        if kind == 'rol':
            return '(%s & 1)' % r
        if kind == 'ror':
            return '((%s >> %d) & 1)' % (r, sb)
        if kind == 'mul':
            return a
        if kind == 'bt':
            return a
    if flag == O_:
        if kind in ('add', 'adc'):
            return '((((%s ^ %s) & (%s ^ %s)) >> %d) & 1)' % (a, r, b, r, sb)
        if kind in ('sub', 'sbb'):
            return '((((%s ^ %s) & (%s ^ %s)) >> %d) & 1)' % (a, b, a, r, sb)
        if kind == 'neg':
            return '(%s == %s)' % (b, SIGNB[size])
        if kind == 'inc':
            return '(%s == %s)' % (r, SIGNB[size])
        if kind == 'dec':
            return '(%s == %s)' % (a, SIGNB[size])
        if kind == 'logic':
            return '0'
        if kind == 'shl':
            return '(((%s >> %d) ^ (%s >> (%d - %s))) & 1)' % (r, sb, a, bits, b)
        if kind == 'shr':
            return '((%s >> %d) & 1)' % (a, sb)
        if kind == 'sar':
            return '0'
        if kind == 'rol':
            return '(((%s >> %d) ^ %s) & 1)' % (r, sb, r)
        if kind == 'ror':
            return '(((%s >> %d) ^ (%s >> %d)) & 1)' % (r, sb, r, sb - 1)
        if kind == 'mul':
            return a
        if kind == 'bsf':
            return '0'
    return '0'


def cond_from(cc, F):
    t = {
        'o': lambda: F(O_), 'b': lambda: F(C_), 'e': lambda: F(Z_), 's': lambda: F(S_), 'p': lambda: F(P_),
        'be': lambda: '(%s | %s)' % (F(C_), F(Z_)), 'l': lambda: '(%s != %s)' % (F(S_), F(O_)),
        'le': lambda: '(%s | (%s != %s))' % (F(Z_), F(S_), F(O_)),
    }
    neg = {'no': 'o', 'ae': 'b', 'ne': 'e', 'ns': 's', 'np': 'p', 'a': 'be', 'ge': 'l', 'g': 'le'}
    if cc in neg:
        return '!' + t[neg[cc]]()
    return t[cc]()


def direct_cond(cc, kind, size, t):
    a, b, r, ci = t
    if kind == 'sub':
        s = ST[size]
        m = {'e': '%s == %s', 'ne': '%s != %s', 'b': '%s < %s', 'ae': '%s >= %s', 'be': '%s <= %s',
             'a': '%s > %s'}
        if cc in m:
            return '(' + (m[cc] % (a, b)) + ')'
        sm = {'l': '<', 'ge': '>=', 'le': '<=', 'g': '>'}
        if cc in sm:
            return '((%s)%s %s (%s)%s)' % (s, a, sm[cc], s, b)
    if kind == 'logic':
        s = ST[size]
        m = {'e': '(%s == 0)', 'ne': '(%s != 0)', 's': '((%s)%s < 0)', 'ns': '((%s)%s >= 0)',
             'l': '((%s)%s < 0)', 'ge': '((%s)%s >= 0)', 'le': '((%s)%s <= 0)', 'g': '((%s)%s > 0)',
             'be': '(%s == 0)', 'a': '(%s != 0)'}
        if cc in m:
            f = m[cc]
            return f % ((s, r) if f.count('%s') == 2 else (r,))
    return cond_from(cc, lambda fl: flag_expr(kind, size, fl, t))


class FuncEmitter:
    def __init__(self, prog, func, resolver):
        self.prog = prog
        self.f = func
        self.resolver = resolver   # object with import_call(iat) -> C call string or None
        self.addrs = sorted(func.addrs)
        self.ins = {a: prog.insn[a] for a in self.addrs}
        self.labels = set()
        self.fi = {a: flaginfo(self.ins[a]) for a in self.addrs}
        self.direct = {}    # use addr -> def addr
        self.temps = set()  # def addrs needing temps
        self.mat = {}       # def addr -> flag mask to materialise
        self.out = []
        self.uses_df = False

    # ---------- analysis ----------
    def succs(self, a):
        ins = self.ins[a]
        iid = ins.id
        nxt = a + ins.size
        if iid in (I.X86_INS_RET, I.X86_INS_RETF, I.X86_INS_INT3, I.X86_INS_HLT, I.X86_INS_UD2):
            return []
        if iid == I.X86_INS_JMP:
            if a in self.f.jtables:
                return [t for t in self.f.jtables[a][1] if t in self.f.addrs]
            op = ins.operands[0]
            if op.type == X.X86_OP_IMM:
                t = op.imm & 0xFFFFFFFF
                if t in self.f.addrs and not self.is_tail(t):
                    return [t]
            return []
        res = []
        if iid in JCC or iid in (I.X86_INS_JECXZ, I.X86_INS_JCXZ, I.X86_INS_LOOP, I.X86_INS_LOOPE,
                                 I.X86_INS_LOOPNE):
            t = ins.operands[0].imm & 0xFFFFFFFF
            if t in self.f.addrs:
                res.append(t)
        if nxt in self.f.addrs:
            res.append(nxt)
        return res

    def is_tail(self, t):
        return t in self.prog.entries and t != self.f.entry

    def analyse(self):
        succ = {a: self.succs(a) for a in self.addrs}
        self.succ = succ
        for a in self.addrs:
            for t in succ[a]:
                if t != a + self.ins[a].size:
                    self.labels.add(t)
        # block starts: labels, or insns whose sorted predecessor does not fall into them
        prev_ft = {}
        for i, a in enumerate(self.addrs):
            if i > 0:
                p = self.addrs[i - 1]
                prev_ft[a] = (p + self.ins[p].size == a) and (a in succ[p])
        # local direct-use scan
        for i, a in enumerate(self.addrs):
            need = self.fi[a].uses
            if not need:
                continue
            j = i
            d = None
            while True:
                b = self.addrs[j]
                if b != a:
                    fb = self.fi[b]
                    if fb.cond or (fb.defs & need and fb.kind is None):
                        break
                    if fb.defs & need:
                        if fb.defs & need == need and fb.kind is not None:
                            d = b
                        break
                if b in self.labels or j == 0 or not prev_ft.get(b, False):
                    break
                j -= 1
            if d is not None:
                self.direct[a] = d
                self.temps.add(d)
        # liveness of materialised flags
        live_in = {a: 0 for a in self.addrs}
        changed = True
        rev = self.addrs[::-1]
        while changed:
            changed = False
            for a in rev:
                lo = 0
                for t in succ[a]:
                    lo |= live_in[t]
                fi = self.fi[a]
                gen = fi.uses if a not in self.direct else 0
                if fi.cond:
                    gen |= lo  # conditional writers keep old values
                li = gen | (lo & ~fi.defs)
                if li != live_in[a]:
                    live_in[a] = li
                    changed = True
        self.live_out = {}
        for a in self.addrs:
            lo = 0
            for t in succ[a]:
                lo |= live_in[t]
            self.live_out[a] = lo
            fi = self.fi[a]
            m = lo & (fi.defs | (ALLF if fi.cond else 0))
            if m:
                self.mat[a] = m

    # ---------- operand helpers ----------
    def reg_read(self, r):
        if r in R32:
            return R32[r]
        if r in R16:
            return '(uint16_t)%s' % R16[r]
        if r in R8L:
            return '(uint8_t)%s' % R8L[r]
        if r in R8H:
            return '(uint8_t)(%s >> 8)' % R8H[r]
        raise Unsupported('reg %d' % r)

    def reg_write(self, r, v):
        if r in R32:
            return '%s = (uint32_t)(%s);' % (R32[r], v)
        if r in R16:
            n = R16[r]
            return '%s = (%s & 0xFFFF0000u) | (uint16_t)(%s);' % (n, n, v)
        if r in R8L:
            n = R8L[r]
            return '%s = (%s & 0xFFFFFF00u) | (uint8_t)(%s);' % (n, n, v)
        if r in R8H:
            n = R8H[r]
            return '%s = (%s & 0xFFFF00FFu) | ((uint32_t)(uint8_t)(%s) << 8);' % (n, n, v)
        raise Unsupported('regw %d' % r)

    def ea(self, ins, op):
        m = op.mem
        parts = []
        if m.base:
            if m.base not in R32:
                raise Unsupported('base')
            parts.append(R32[m.base])
        if m.index:
            if m.index not in R32:
                raise Unsupported('index')
            parts.append('%s*%d' % (R32[m.index], m.scale) if m.scale != 1 else R32[m.index])
        if m.disp or not parts:
            parts.append(h(m.disp))
        e = ' + '.join(parts)
        if m.segment == X.X86_REG_FS:
            e = 'c->fs + ' + e
        elif m.segment not in (0, X.X86_REG_DS, X.X86_REG_ES, X.X86_REG_SS, X.X86_REG_CS):
            raise Unsupported('segment')
        return '(uint32_t)(%s)' % e

    def rd(self, size, addr):
        return {1: 'RD8', 2: 'RD16', 4: 'RD32', 8: 'RD64'}[size] + '(%s)' % addr

    def wr(self, size, addr, v):
        return {1: 'WR8', 2: 'WR16', 4: 'WR32', 8: 'WR64'}[size] + '(%s, %s);' % (addr, v)

    def get(self, ins, op, ea='ea'):
        if op.type == X.X86_OP_REG:
            return self.reg_read(op.reg)
        if op.type == X.X86_OP_IMM:
            return h(op.imm & int(MASK[op.size][:-1], 16)) if op.size in MASK else h(op.imm)
        if op.type == X.X86_OP_MEM:
            return self.rd(op.size, ea)
        raise Unsupported('op')

    def put(self, ins, op, v, ea='ea'):
        if op.type == X.X86_OP_REG:
            return self.reg_write(op.reg, v)
        if op.type == X.X86_OP_MEM:
            return self.wr(op.size, ea, v)
        raise Unsupported('put')

    def mem_ops(self, ins):
        return [op for op in ins.operands if op.type == X.X86_OP_MEM]

    # ---------- flags emission ----------
    def flag_temps(self, a):
        n = '%X' % a
        return ('fa_' + n, 'fb_' + n, 'fr_' + n, 'fc_' + n)

    def emit_flags(self, a, kind, size, va, vb, vr, ci='0'):
        """Emit temp saves and materialisation for producer at a."""
        lines = []
        need_t = a in self.temps
        mat = self.mat.get(a, 0)
        if not need_t and not mat:
            return lines
        t = self.flag_temps(a)
        if need_t:
            self.decl_temps.add(a)
            lines.append('%s = %s; %s = %s; %s = %s; %s = %s;' % (t[0], va, t[1], vb, t[2], vr, t[3], ci))
            src = t
        else:
            # own names: the inputs are often _a/_b/_r/_c themselves ("uint32_t _a = _a" would read the new, uninitialised _a)
            lines.append('{ uint32_t _fa = %s, _fb = %s, _fr = %s, _fc = %s; (void)_fa; (void)_fb; (void)_fr; (void)_fc;' % (va, vb, vr, ci))
            src = ('_fa', '_fb', '_fr', '_fc')
        for fl, nm in ((C_, 'cf'), (Z_, 'zf'), (S_, 'sf'), (O_, 'of'), (P_, 'pf')):
            if mat & fl:
                lines.append('%s = %s;' % (nm, flag_expr(kind, size, fl, src)))
        if not need_t:
            lines.append('}')
        return lines

    def flag_val(self, a, fl):
        """Value of flag fl as seen by the consumer at a."""
        d = self.direct.get(a)
        if d is not None:
            fi = self.fi[d]
            return flag_expr(fi.kind, fi.size, fl, self.flag_temps(d))
        return {C_: 'cf', Z_: 'zf', S_: 'sf', O_: 'of', P_: 'pf'}[fl]

    def cond(self, a, cc):
        d = self.direct.get(a)
        if d is not None:
            fi = self.fi[d]
            return direct_cond(cc, fi.kind, fi.size, self.flag_temps(d))
        return cond_from(cc, lambda fl: {C_: 'cf', Z_: 'zf', S_: 'sf', O_: 'of', P_: 'pf'}[fl])

    # ---------- control transfer ----------
    def goto(self, t):
        self.labels.add(t)
        return 'goto L_%X;' % t

    def call_target(self, t, ret):
        """Direct call to guest code address t."""
        return ['PUSH32(%s);' % h(ret), 'SAVE(); %s if (c->unwind) return; LOAD();' % self.direct_call(t)]

    def direct_call(self, t):
        if t in self.prog.funcs:
            self.resolver.ref(t)
            return 'F_%X(c);' % t
        return 'dispatch(c, %s);' % h(t)

    def jump_to(self, t):
        """jmp to absolute guest address t (intra-function or tail call)."""
        if t in self.f.addrs and not self.is_tail(t):
            return [self.goto(t)]
        return ['SAVE(); %s return;' % self.direct_call(t)]

    # ---------- main ----------
    def emit(self):
        self.analyse()
        self.decl_temps = set()
        body = []
        for i, a in enumerate(self.addrs):
            ins = self.ins[a]
            body.append(('L', a))
            try:
                lines = self.emit_insn(a, ins)
            except (Unsupported, KeyError, IndexError, AttributeError) as e:
                lines = ['TRAP(%s, "%s %s: %s");' % (h(a), ins.mnemonic, ins.op_str.replace('"', ''), str(e))]
            body.append(('C', a, ins, lines))
            # fallthrough
            nxt = a + ins.size
            if nxt in self.succ[a] and (i + 1 >= len(self.addrs) or self.addrs[i + 1] != nxt):
                body.append(('C', a, None, [self.goto(nxt)]))
            elif self.falls(ins) and nxt not in self.f.addrs:
                body.append(('C', a, None, ['TRAP(%s, "fell off function");' % h(nxt)]))
        out = []
        is_try = self.f.entry in getattr(self.resolver, 'try_funcs', ())
        if is_try:
            out.append('static void B_%X(CPU *c);' % self.f.entry)
            out.append('void F_%X(CPU *c) { TRY_WRAPPER(B_%X); }' % (self.f.entry, self.f.entry))
            out.append('static void B_%X(CPU *c) {' % self.f.entry)
        else:
            out.append('void F_%X(CPU *c) {' % self.f.entry)
        out.append('  REGDECL;')
        out.append('  uint32_t cf = 0, zf = 0, sf = 0, of = 0, pf = 0; (void)cf; (void)zf; (void)sf; (void)of; (void)pf;')
        for a in sorted(self.decl_temps | self.temps):
            t = self.flag_temps(a)
            out.append('  uint32_t %s, %s, %s, %s;' % t)
        out.append('  ENTER(%s);' % h(self.f.entry))
        if self.f.entry != self.addrs[0]:
            out.append('  ' + self.goto(self.f.entry))
        for item in body:
            if item[0] == 'L':
                if item[1] in self.labels:
                    out.append('L_%X:' % item[1])
            else:
                _, a, ins, lines = item
                if ins is not None and DEBUG_COMMENTS:
                    out.append('  /* %X: %s %s */' % (a, ins.mnemonic, ins.op_str.replace('*/', '')))
                for l in lines:
                    out.append('  ' + l)
        out.append('}')
        return '\n'.join(out)

    def falls(self, ins):
        iid = ins.id
        if iid in (I.X86_INS_RET, I.X86_INS_RETF, I.X86_INS_JMP, I.X86_INS_INT3, I.X86_INS_HLT, I.X86_INS_UD2):
            return False
        return True

    def emit_insn(self, a, ins):
        iid = ins.id
        ops = ins.operands
        nxt = a + ins.size
        L = []
        if ins.prefix[0] == 0xF0 and iid not in (I.X86_INS_BTR, I.X86_INS_BTS, I.X86_INS_XADD, I.X86_INS_CMPXCHG,
                                                  I.X86_INS_INC, I.X86_INS_DEC, I.X86_INS_ADD, I.X86_INS_SUB,
                                                  I.X86_INS_XCHG, I.X86_INS_OR, I.X86_INS_AND):
            raise Unsupported('lock')
        if ins.bytes[0] in range(0xD8, 0xE0) or (ins.bytes[0] == 0x9B and len(ins.bytes) > 1):
            return self.emit_x87(a, ins)
        mops = self.mem_ops(ins)
        if mops and iid != I.X86_INS_LEA and iid not in STR_INS and iid not in (I.X86_INS_MOVSD,):
            L.append('{ uint32_t ea = %s;' % self.ea(ins, mops[0]))
            close = True
        else:
            close = False

        def fin(lines):
            r = L + lines
            if close:
                r.append('}')
            return r

        if iid in (I.X86_INS_MOV,):
            for o in ops:
                if o.type == X.X86_OP_REG and o.reg not in R32 and o.reg not in R16 and o.reg not in R8L and o.reg not in R8H:
                    raise Unsupported('segreg')
            return fin([self.put(ins, ops[0], self.get(ins, ops[1]))])
        if iid == I.X86_INS_MOVZX:
            return fin([self.put(ins, ops[0], self.get(ins, ops[1]))])
        if iid == I.X86_INS_MOVSX:
            s = ops[1].size
            return fin([self.put(ins, ops[0], '(uint32_t)(int32_t)(%s)(%s)' % (ST[s], self.get(ins, ops[1])))])
        if iid == I.X86_INS_LEA:
            return [self.reg_write(ops[0].reg, self.ea(ins, ops[1]))]
        if iid == I.X86_INS_NOP or iid == I.X86_INS_WAIT or iid == I.X86_INS_FNOP:
            return fin([])
        if iid == I.X86_INS_PUSH:
            o = ops[0]
            sz = o.size if o.type != X.X86_OP_IMM else 4
            v = self.get(ins, o) if o.type != X.X86_OP_IMM else h(o.imm)
            if sz == 2:
                return fin(['{ uint32_t _v = %s; esp -= 2; WR16(esp, _v); }' % v])
            return fin(['{ uint32_t _v = %s; PUSH32(_v); }' % v])
        if iid == I.X86_INS_POP:
            o = ops[0]
            if o.size == 2:
                return fin(['{ uint32_t _v = RD16(esp); esp += 2; %s }' % self.put(ins, o, '_v')])
            if o.type == X.X86_OP_MEM:
                # x86 computes the address after incrementing esp
                return ['{ uint32_t _v = RD32(esp); esp += 4; { uint32_t ea = %s; WR32(ea, _v); } }' % self.ea(ins, o)]
            return fin(['{ uint32_t _v = RD32(esp); esp += 4; %s }' % self.put(ins, o, '_v')])
        if iid == I.X86_INS_PUSHAL:
            return ['{ uint32_t _s = esp; PUSH32(eax); PUSH32(ecx); PUSH32(edx); PUSH32(ebx); PUSH32(_s); PUSH32(ebp); PUSH32(esi); PUSH32(edi); }']
        if iid == I.X86_INS_POPAL:
            return ['edi = RD32(esp); esi = RD32(esp+4); ebp = RD32(esp+8); ebx = RD32(esp+16); edx = RD32(esp+20); ecx = RD32(esp+24); eax = RD32(esp+28); esp += 32;']
        if iid in (I.X86_INS_PUSHFD, I.X86_INS_PUSHF):
            return ['PUSH32(0x202u | %s | (%s << 2) | (%s << 6) | (%s << 7) | (%s << 11) | (c->df << 10));'
                    % tuple(self.flag_val(a, f) for f in (C_, P_, Z_, S_, O_))]
        if iid in (I.X86_INS_POPFD, I.X86_INS_POPF):
            m = self.mat.get(a, 0)
            return ['{ uint32_t _f = RD32(esp); esp += 4; cf = _f & 1; pf = (_f >> 2) & 1; zf = (_f >> 6) & 1; sf = (_f >> 7) & 1; of = (_f >> 11) & 1; c->df = (_f >> 10) & 1; }']
        if iid == I.X86_INS_XCHG:
            a0, a1 = ops
            if a0.type == X.X86_OP_MEM or a1.type == X.X86_OP_MEM:
                mo, ro = (a0, a1) if a0.type == X.X86_OP_MEM else (a1, a0)
                return fin(['{ uint32_t _t = %s; %s %s }' % (self.get(ins, mo), self.put(ins, mo, self.get(ins, ro)), self.put(ins, ro, '_t'))])
            return fin(['{ uint32_t _t = %s; %s %s }' % (self.get(ins, a0), self.put(ins, a0, self.get(ins, a1)), self.put(ins, a1, '_t'))])
        if iid in ARITH:
            return fin(self.emit_arith(a, ins, ARITH[iid]))
        if iid == I.X86_INS_NOT:
            return fin([self.put(ins, ops[0], '~%s' % self.get(ins, ops[0]))])
        if iid in SHIFTS:
            return fin(self.emit_shift(a, ins, SHIFTS[iid]))
        if iid in (I.X86_INS_RCL, I.X86_INS_RCR):
            return fin(self.emit_rc(a, ins))
        if iid in (I.X86_INS_SHLD, I.X86_INS_SHRD):
            return fin(self.emit_shxd(a, ins))
        if iid in (I.X86_INS_IMUL, I.X86_INS_MUL):
            return fin(self.emit_mul(a, ins))
        if iid in (I.X86_INS_DIV, I.X86_INS_IDIV):
            return fin(self.emit_div(a, ins))
        if iid == I.X86_INS_CDQ:
            return ['edx = (uint32_t)((int32_t)eax >> 31);']
        if iid == I.X86_INS_CWDE:
            return ['eax = (uint32_t)(int32_t)(int16_t)eax;']
        if iid == I.X86_INS_CBW:
            return [self.reg_write(X.X86_REG_AX, '(uint16_t)(int16_t)(int8_t)eax')]
        if iid == I.X86_INS_CWD:
            return [self.reg_write(X.X86_REG_DX, '((int16_t)eax < 0) ? 0xFFFF : 0')]
        if iid in JCC:
            t = ops[0].imm & 0xFFFFFFFF
            c = self.cond(a, JCC[iid])
            return ['if (%s) { %s }' % (c, ' '.join(self.jump_to(t)))]
        if iid in SETCC:
            return fin([self.put(ins, ops[0], self.cond(a, SETCC[iid]))])
        if iid in (I.X86_INS_JECXZ,):
            t = ops[0].imm & 0xFFFFFFFF
            return ['if (ecx == 0) { %s }' % ' '.join(self.jump_to(t))]
        if iid in (I.X86_INS_LOOP, I.X86_INS_LOOPE, I.X86_INS_LOOPNE):
            t = ops[0].imm & 0xFFFFFFFF
            extra = ''
            if iid == I.X86_INS_LOOPE:
                extra = ' && %s' % self.flag_val(a, Z_)
            elif iid == I.X86_INS_LOOPNE:
                extra = ' && !%s' % self.flag_val(a, Z_)
            return ['ecx--; if (ecx != 0%s) { %s }' % (extra, ' '.join(self.jump_to(t)))]
        if iid == I.X86_INS_JMP:
            o = ops[0]
            if o.type == X.X86_OP_IMM:
                return self.jump_to(o.imm & 0xFFFFFFFF)
            if a in self.f.jtables:
                tbl, targets = self.f.jtables[a]
                cases = []
                for t in sorted(set(targets)):
                    cases.append('case %s: %s' % (h(t), ' '.join(self.jump_to(t))))
                return fin(['switch (%s) {' % self.get(ins, o)] + ['  ' + x for x in cases] +
                           ['  default: SAVE(); dispatch(c, %s); return;' % self.get(ins, o), '}'])
            if o.type == X.X86_OP_MEM and o.mem.base == 0 and o.mem.index == 0:
                iat = o.mem.disp & 0xFFFFFFFF
                call = self.resolver.import_call(iat)
                if call:
                    return fin(['SAVE(); %s return;' % call])
            return fin(['{ uint32_t _t = %s; SAVE(); dispatch(c, _t); return; }' % self.get(ins, o)])
        if iid == I.X86_INS_CALL:
            o = ops[0]
            if o.type == X.X86_OP_IMM:
                t = o.imm & 0xFFFFFFFF
                if t in getattr(self.prog, 'pop_ret', ()):
                    # cave pops its return address and jumps there itself: tail transfer
                    return ['PUSH32(%s);' % h(nxt), 'SAVE(); %s return;' % self.direct_call(t)]
                return ['PUSH32(%s);' % h(nxt), 'SAVE(); %s if (c->unwind) return; LOAD();' % self.direct_call(t)]
            if o.type == X.X86_OP_MEM and o.mem.base == 0 and o.mem.index == 0:
                iat = o.mem.disp & 0xFFFFFFFF
                call = self.resolver.import_call(iat)
                if call:
                    return fin(['PUSH32(%s);' % h(nxt), 'SAVE(); %s if (c->unwind) return; LOAD();' % call])
            return fin(['{ uint32_t _t = %s; PUSH32(%s); SAVE(); dispatch(c, _t); if (c->unwind) return; LOAD(); }' % (self.get(ins, o), h(nxt))])
        if iid == I.X86_INS_RET:
            n = ops[0].imm if ops else 0
            return ['esp += %d; SAVE(); return;' % (4 + n)]
        if iid == I.X86_INS_LEAVE:
            return ['esp = ebp; ebp = RD32(esp); esp += 4;']
        if iid == I.X86_INS_ENTER:
            sz = ops[0].imm
            lvl = ops[1].imm
            if lvl != 0:
                raise Unsupported('enter level')
            return ['PUSH32(ebp); ebp = esp; esp -= %d;' % sz]
        if iid in STR_INS:
            return self.emit_string(a, ins)
        if iid in (I.X86_INS_BT, I.X86_INS_BTS, I.X86_INS_BTR, I.X86_INS_BTC):
            return fin(self.emit_bt(a, ins))
        if iid in (I.X86_INS_BSF, I.X86_INS_BSR):
            v = self.get(ins, ops[1])
            fn = 'bsf32' if iid == I.X86_INS_BSF else 'bsr32'
            r = ['{ uint32_t _v = %s; if (_v) { %s }' % (v, self.put(ins, ops[0], '%s(_v)' % fn))]
            r += self.emit_flags(a, 'bsf', 4, '_v', '0', '0')
            r.append('}')
            return fin(r)
        if iid == I.X86_INS_BSWAP:
            return [self.reg_write(ops[0].reg, '__builtin_bswap32(%s)' % self.reg_read(ops[0].reg))]
        if iid == I.X86_INS_XADD:
            sz = ops[0].size
            r = ['{ uint32_t _a = %s, _b = %s, _r = (_a + _b) & %s; %s %s' % (
                self.get(ins, ops[0]), self.get(ins, ops[1]), MASK[sz], self.put(ins, ops[1], '_a'), self.put(ins, ops[0], '_r'))]
            r += self.emit_flags(a, 'add', sz, '_a', '_b', '_r')
            r.append('}')
            return fin(r)
        if iid == I.X86_INS_CMPXCHG:
            sz = ops[0].size
            acc = {1: X.X86_REG_AL, 2: X.X86_REG_AX, 4: X.X86_REG_EAX}[sz]
            r = ['{ uint32_t _a = %s, _b = %s, _r = (_a - _b) & %s;' % (self.reg_read(acc), self.get(ins, ops[0]), MASK[sz])]
            r += self.emit_flags(a, 'sub', sz, '_a', '_b', '_r')
            r.append('if (_a == _b) { %s } else { %s } }' % (self.put(ins, ops[0], self.get(ins, ops[1])), self.reg_write(acc, '_b')))
            return fin(r)
        if iid == I.X86_INS_SAHF:
            return ['cf = (eax >> 8) & 1; pf = (eax >> 10) & 1; zf = (eax >> 14) & 1; sf = (eax >> 15) & 1;']
        if iid == I.X86_INS_LAHF:
            return [self.reg_write(X.X86_REG_AH, '0x02u | %s | (%s << 2) | (%s << 6) | (%s << 7)' % tuple(
                self.flag_val(a, f) for f in (C_, P_, Z_, S_)))]
        if iid == I.X86_INS_CLC:
            return ['cf = 0;'] if self.mat.get(a, 0) & C_ else []
        if iid == I.X86_INS_STC:
            return ['cf = 1;'] if self.mat.get(a, 0) & C_ else []
        if iid == I.X86_INS_CMC:
            return ['cf = !%s;' % self.flag_val(a, C_)] if self.mat.get(a, 0) & C_ else []
        if iid == I.X86_INS_SALC:
            return [self.reg_write(X.X86_REG_AL, '%s ? 0xFF : 0' % self.flag_val(a, C_))]
        if iid == I.X86_INS_CLD:
            return ['c->df = 0;']
        if iid == I.X86_INS_STD:
            return ['c->df = 1;']
        if iid == I.X86_INS_XLATB:
            return [self.reg_write(X.X86_REG_AL, 'RD8(ebx + (uint8_t)eax)')]
        if iid == I.X86_INS_INT3:
            return ['TRAP(%s, "int3");' % h(a)]
        if iid == I.X86_INS_CPUID:
            return ['SAVE(); rt_cpuid(c); LOAD();']
        if iid == I.X86_INS_EMMS:
            return []
        raise Unsupported('insn')

    def emit_arith(self, a, ins, kind):
        ops = ins.operands
        sz = ops[0].size
        m = MASK[sz]
        iid = ins.id
        x = self.get(ins, ops[0])
        if kind in ('inc', 'dec'):
            y = '1'
        elif kind == 'neg':
            y = None
        else:
            y = self.get(ins, ops[1])
            if ops[1].type == X.X86_OP_IMM:
                y = h(ops[1].imm & int(m[:-1], 16))
        r = []
        if kind == 'neg':
            r.append('{ uint32_t _b = %s, _r = (0u - _b) & %s;' % (x, m))
            r += self.emit_flags(a, 'neg', sz, '0', '_b', '_r')
            r.append(self.put(ins, ops[0], '_r') + ' }')
            return r
        # xor r,r / sub r,r idiom
        if kind in ('logic', 'sub') and iid in (I.X86_INS_XOR, I.X86_INS_SUB) and ops[0].type == X.X86_OP_REG and \
                ops[1].type == X.X86_OP_REG and ops[0].reg == ops[1].reg:
            r.append(self.put(ins, ops[0], '0'))
            r += self.emit_flags(a, kind, sz, '0', '0', '0')
            return r
        if kind == 'add':
            ex = '(_a + _b) & %s' % m
        elif kind == 'sub':
            ex = '(_a - _b) & %s' % m
        elif kind == 'adc':
            ex = '(_a + _b + _c) & %s' % m
        elif kind == 'sbb':
            ex = '(_a - _b - _c) & %s' % m
        elif kind == 'inc':
            ex = '(_a + 1) & %s' % m
        elif kind == 'dec':
            ex = '(_a - 1) & %s' % m
        elif kind == 'logic':
            op = {I.X86_INS_AND: '&', I.X86_INS_TEST: '&', I.X86_INS_OR: '|', I.X86_INS_XOR: '^'}[iid]
            ex = '_a %s _b' % op
        ci = '0'
        if kind in ('adc', 'sbb'):
            ci = self.flag_val(a, C_)
        r.append('{ uint32_t _a = %s, _b = %s, _c = %s, _r = %s; (void)_c;' % (x, y, ci, ex))
        r += self.emit_flags(a, kind, sz, '_a', '_b', '_r', '_c')
        if iid not in (I.X86_INS_CMP, I.X86_INS_TEST):
            r.append(self.put(ins, ops[0], '_r'))
        r.append('}')
        return r

    def emit_shift(self, a, ins, kind):
        ops = ins.operands
        sz = ops[0].size
        bits = BITS[sz]
        m = MASK[sz]
        x = self.get(ins, ops[0])
        if len(ops) > 1 and ops[1].type == X.X86_OP_IMM:
            n = ops[1].imm & 31
            if n == 0:
                return []
            cnt = str(n)
            var = False
        elif len(ops) == 1:
            n = 1
            cnt = '1'
            var = False
        else:
            cnt = '(%s & 31)' % self.get(ins, ops[1])
            var = True
        r = ['{ uint32_t _a = %s, _n = %s, _r;' % (x, cnt)]
        if kind == 'shl':
            ex = '(_a << _n) & %s' % m
        elif kind == 'shr':
            ex = '_a >> _n'
        elif kind == 'sar':
            ex = '(uint32_t)((int32_t)(%s)_a >> _n) & %s' % (ST[sz], m)
        elif kind == 'rol':
            r.append('uint32_t _k = _n %% %d;' % bits)
            ex = '((_a << _k) | (_a >> ((%d - _k) %% %d))) & %s' % (bits, bits, m)
        elif kind == 'ror':
            r.append('uint32_t _k = _n %% %d;' % bits)
            ex = '((_a >> _k) | (_a << ((%d - _k) %% %d))) & %s' % (bits, bits, m)
        if var:
            r.append('if (_n) {')
            r.append('_r = %s;' % ex if kind not in ('shl', 'shr') else '_r = (_n >= 32) ? 0 : (%s);' % ex)
            # materialised flags only (cond writer)
            mat = self.mat.get(a, 0)
            if mat:
                src = ('_a', '_n', '_r', '0')
                for fl, nm in ((C_, 'cf'), (Z_, 'zf'), (S_, 'sf'), (O_, 'of'), (P_, 'pf')):
                    if mat & fl and (KIND_DEFS[kind] & fl):
                        r.append('%s = %s;' % (nm, flag_expr(kind, sz, fl, src)))
            r.append(self.put(ins, ops[0], '_r'))
            r.append('} }')
            return r
        r.append('_r = %s;' % ex)
        r += self.emit_flags(a, kind, sz, '_a', '_n', '_r')
        r.append(self.put(ins, ops[0], '_r'))
        r.append('}')
        return r

    def emit_rc(self, a, ins):
        ops = ins.operands
        sz = ops[0].size
        bits = BITS[sz]
        if len(ops) > 1 and ops[1].type == X.X86_OP_IMM:
            cnt = str(ops[1].imm & 31)
        elif len(ops) == 1:
            cnt = '1'
        else:
            cnt = '(%s & 31)' % self.get(ins, ops[1])
        fn = 'rcl' if ins.id == I.X86_INS_RCL else 'rcr'
        r = ['{ uint32_t _cf = %s; uint32_t _r = %s%d(%s, %s, &_cf);' % (self.flag_val(a, C_), fn, bits, self.get(ins, ops[0]), cnt)]
        if self.mat.get(a, 0) & C_:
            r.append('cf = _cf;')
        r.append(self.put(ins, ops[0], '_r') + ' }')
        return r

    def emit_shxd(self, a, ins):
        ops = ins.operands
        if ops[2].type == X.X86_OP_IMM:
            cnt = str(ops[2].imm & 31)
        else:
            cnt = '(%s & 31)' % self.get(ins, ops[2])
        d = self.get(ins, ops[0])
        s = self.get(ins, ops[1])
        if ins.id == I.X86_INS_SHLD:
            ex = '(uint32_t)((((uint64_t)_d << 32 | _s) << _n) >> 32)'
            cfx = '((_d >> (32 - _n)) & 1)'
        else:
            ex = '(uint32_t)((((uint64_t)_s << 32) | _d) >> _n)'
            cfx = '((_d >> (_n - 1)) & 1)'
        r = ['{ uint32_t _d = %s, _s = %s, _n = %s; if (_n) { uint32_t _r = %s;' % (d, s, cnt, ex)]
        mat = self.mat.get(a, 0)
        if mat & C_:
            r.append('cf = %s;' % cfx)
        if mat & Z_:
            r.append('zf = (_r == 0);')
        if mat & S_:
            r.append('sf = _r >> 31;')
        if mat & P_:
            r.append('pf = parity8(_r);')
        if mat & O_:
            r.append('of = ((_r ^ _d) >> 31) & 1;')
        r.append(self.put(ins, ops[0], '_r') + ' } }')
        return r

    def emit_mul(self, a, ins):
        ops = ins.operands
        iid = ins.id
        r = []
        if len(ops) == 1:
            sz = ops[0].size
            src = self.get(ins, ops[0])
            signed = iid == I.X86_INS_IMUL
            if sz == 4:
                if signed:
                    r.append('{ int64_t _p = (int64_t)(int32_t)eax * (int32_t)%s; eax = (uint32_t)_p; edx = (uint32_t)((uint64_t)_p >> 32);' % src)
                    ov = '(_p != (int64_t)(int32_t)_p)'
                else:
                    r.append('{ uint64_t _p = (uint64_t)eax * %s; eax = (uint32_t)_p; edx = (uint32_t)(_p >> 32);' % src)
                    ov = '(edx != 0)'
                r += self.emit_flags(a, 'mul', 4, ov, '0', 'eax')
                r.append('}')
            elif sz == 2:
                if signed:
                    r.append('{ int32_t _p = (int32_t)(int16_t)eax * (int16_t)%s;' % src)
                    ov = '(_p != (int16_t)_p)'
                else:
                    r.append('{ uint32_t _p = (uint16_t)eax * (uint32_t)%s;' % src)
                    ov = '((_p >> 16) != 0)'
                r.append(self.reg_write(X.X86_REG_AX, '(uint32_t)_p') + ' ' + self.reg_write(X.X86_REG_DX, '(uint32_t)_p >> 16'))
                r += self.emit_flags(a, 'mul', 2, ov, '0', '((uint32_t)_p & 0xFFFF)')
                r.append('}')
            else:
                if signed:
                    r.append('{ int32_t _p = (int32_t)(int8_t)eax * (int8_t)%s;' % src)
                    ov = '(_p != (int8_t)_p)'
                else:
                    r.append('{ uint32_t _p = (uint8_t)eax * (uint32_t)%s;' % src)
                    ov = '((_p >> 8) != 0)'
                r.append(self.reg_write(X.X86_REG_AX, '(uint32_t)_p'))
                r += self.emit_flags(a, 'mul', 1, ov, '0', '((uint32_t)_p & 0xFF)')
                r.append('}')
            return r
        # 2/3 operand imul
        sz = ops[0].size
        if len(ops) == 2:
            x, y = self.get(ins, ops[0]), self.get(ins, ops[1])
        else:
            x, y = self.get(ins, ops[1]), h(ops[2].imm)
        if sz == 4:
            r.append('{ int64_t _p = (int64_t)(int32_t)%s * (int32_t)%s; uint32_t _r = (uint32_t)_p;' % (x, y))
            ov = '(_p != (int64_t)(int32_t)_p)'
        else:
            r.append('{ int32_t _p = (int32_t)(int16_t)%s * (int16_t)%s; uint32_t _r = (uint32_t)_p & 0xFFFF;' % (x, y))
            ov = '(_p != (int16_t)_p)'
        r += self.emit_flags(a, 'mul', sz, ov, '0', '_r')
        r.append(self.put(ins, ops[0], '_r') + ' }')
        return r

    def emit_div(self, a, ins):
        ops = ins.operands
        sz = ops[0].size
        src = self.get(ins, ops[0])
        signed = ins.id == I.X86_INS_IDIV
        h_ = h(a)
        if sz == 4:
            if signed:
                return ['{ int32_t _d = (int32_t)%s; if (_d == 0) DIVZERO(%s); if (edx == (uint32_t)((int32_t)eax >> 31) && !(eax == 0x80000000u && _d == -1)) {'
                        ' int32_t _q = (int32_t)eax / _d; edx = (uint32_t)((int32_t)eax %% _d); eax = (uint32_t)_q; } else {'
                        ' int64_t _n = (int64_t)(((uint64_t)edx << 32) | eax); int64_t _q = _n / _d; int64_t _m = _n %% _d; eax = (uint32_t)_q; edx = (uint32_t)_m; } }' % (src, h_)]
            return ['{ uint32_t _d = %s; if (_d == 0) DIVZERO(%s); if (edx == 0) { uint32_t _q = eax / _d; edx = eax %% _d; eax = _q; } else {'
                    ' uint64_t _n = ((uint64_t)edx << 32) | eax; eax = (uint32_t)(_n / _d); edx = (uint32_t)(_n %% _d); } }' % (src, h_)]
        if sz == 2:
            if signed:
                return ['{ int32_t _d = (int16_t)%s; int32_t _n = (int32_t)(((uint32_t)(uint16_t)edx << 16) | (uint16_t)eax); if (_d == 0) DIVZERO(%s);'
                        ' %s %s }' % (src, h_, self.reg_write(X.X86_REG_AX, '_n / _d'), self.reg_write(X.X86_REG_DX, '_n % _d'))]
            return ['{ uint32_t _d = (uint16_t)%s; uint32_t _n = ((uint32_t)(uint16_t)edx << 16) | (uint16_t)eax; if (_d == 0) DIVZERO(%s);'
                    ' %s %s }' % (src, h_, self.reg_write(X.X86_REG_AX, '_n / _d'), self.reg_write(X.X86_REG_DX, '_n % _d'))]
        if signed:
            return ['{ int32_t _d = (int8_t)%s; int32_t _n = (int16_t)eax; if (_d == 0) DIVZERO(%s); %s %s }' % (
                src, h_, self.reg_write(X.X86_REG_AL, '_n / _d'), self.reg_write(X.X86_REG_AH, '_n % _d'))]
        return ['{ uint32_t _d = (uint8_t)%s; uint32_t _n = (uint16_t)eax; if (_d == 0) DIVZERO(%s); %s %s }' % (
            src, h_, self.reg_write(X.X86_REG_AL, '_n / _d'), self.reg_write(X.X86_REG_AH, '_n % _d'))]

    def emit_bt(self, a, ins):
        ops = ins.operands
        iid = ins.id
        if ops[0].type == X.X86_OP_MEM and ops[1].type == X.X86_OP_REG:
            # bit string addressing: signed bit offset
            r = ['{ int32_t _o = (int32_t)%s; uint32_t _ea = ea + (uint32_t)((_o >> 5) * 4); uint32_t _v = RD32(_ea), _m = 1u << (_o & 31), _b = (_v & _m) != 0;' % self.get(ins, ops[1])]
            if iid == I.X86_INS_BTS:
                r.append('WR32(_ea, _v | _m);')
            elif iid == I.X86_INS_BTR:
                r.append('WR32(_ea, _v & ~_m);')
            elif iid == I.X86_INS_BTC:
                r.append('WR32(_ea, _v ^ _m);')
        else:
            sz = ops[0].size
            r = ['{ uint32_t _v = %s, _m = 1u << (%s & %d), _b = (_v & _m) != 0;' % (self.get(ins, ops[0]), self.get(ins, ops[1]), BITS[sz] - 1)]
            if iid == I.X86_INS_BTS:
                r.append(self.put(ins, ops[0], '_v | _m'))
            elif iid == I.X86_INS_BTR:
                r.append(self.put(ins, ops[0], '_v & ~_m'))
            elif iid == I.X86_INS_BTC:
                r.append(self.put(ins, ops[0], '_v ^ _m'))
        r += self.emit_flags(a, 'bt', 4, '_b', '0', '0')
        r.append('}')
        return r

    def emit_string(self, a, ins):
        k, sz = STR_INS[ins.id]
        rep = ins.prefix[0]
        RD = {1: 'RD8', 2: 'RD16', 4: 'RD32'}[sz]
        WR = {1: 'WR8', 2: 'WR16', 4: 'WR32'}[sz]
        acc = {1: X.X86_REG_AL, 2: X.X86_REG_AX, 4: X.X86_REG_EAX}[sz]
        st = '(c->df ? -%d : %d)' % (sz, sz)
        seg = ''
        mo = [o for o in ins.operands if o.type == X.X86_OP_MEM and o.mem.base == X.X86_REG_ESI]
        if mo and mo[0].mem.segment == X.X86_REG_FS:
            raise Unsupported('fs string')
        if k == 'movs':
            body = '%s(edi, %s(esi)); esi += _st; edi += _st;' % (WR, RD)
            if rep:
                if sz == 4:
                    return ['if (!c->df) { rep_movsd_fwd(&esi, &edi, ecx); ecx = 0; } else { int32_t _st = %s; while (ecx) { %s ecx--; } }' % (st, body)]
                if sz == 1:
                    return ['if (!c->df) { rep_movsb_fwd(&esi, &edi, ecx); ecx = 0; } else { int32_t _st = %s; while (ecx) { %s ecx--; } }' % (st, body)]
                return ['{ int32_t _st = %s; while (ecx) { %s ecx--; } }' % (st, body)]
            return ['{ int32_t _st = %s; %s }' % (st, body)]
        if k == 'stos':
            v = self.reg_read(acc)
            body = '%s(edi, %s); edi += _st;' % (WR, v)
            if rep:
                if sz == 4:
                    return ['if (!c->df) { rep_stosd_fwd(&edi, eax, ecx); ecx = 0; } else { int32_t _st = %s; while (ecx) { %s ecx--; } }' % (st, body)]
                if sz == 1:
                    return ['if (!c->df) { rep_stosb_fwd(&edi, (uint8_t)eax, ecx); ecx = 0; } else { int32_t _st = %s; while (ecx) { %s ecx--; } }' % (st, body)]
                return ['{ int32_t _st = %s; while (ecx) { %s ecx--; } }' % (st, body)]
            return ['{ int32_t _st = %s; %s }' % (st, body)]
        if k == 'lods':
            body = '%s esi += _st;' % self.reg_write(acc, '%s(esi)' % RD)
            if rep:
                return ['{ int32_t _st = %s; while (ecx) { %s ecx--; } }' % (st, body)]
            return ['{ int32_t _st = %s; %s }' % (st, body)]
        # scas / cmps
        if k == 'scas':
            cmp = 'uint32_t _a = %s, _b = %s(edi); edi += _st;' % (self.reg_read(acc), RD)
        else:
            cmp = 'uint32_t _a = %s(esi), _b = %s(edi); esi += _st; edi += _st;' % (RD, RD)
        m = MASK[sz]
        if rep:
            stop = '_a != _b' if rep == 0xF3 else '_a == _b'
            r = ['{ int32_t _st = %s; while (ecx) { %s ecx--; uint32_t _r = (_a - _b) & %s;' % (st, cmp, m)]
            mat = self.mat.get(a, 0)
            src = ('_a', '_b', '_r', '0')
            for fl, nm in ((C_, 'cf'), (Z_, 'zf'), (S_, 'sf'), (O_, 'of'), (P_, 'pf')):
                if mat & fl:
                    r.append('%s = %s;' % (nm, flag_expr('sub', sz, fl, src)))
            r.append('if (%s) break; } }' % stop)
            return r
        r = ['{ int32_t _st = %s; %s uint32_t _r = (_a - _b) & %s;' % (st, cmp, m)]
        r += self.emit_flags(a, 'sub', sz, '_a', '_b', '_r')
        r.append('}')
        return r

    # ---------- x87 ----------
    def emit_x87(self, a, ins):
        b = ins.bytes
        p = 0
        if b[0] == 0x9B:
            p = 1
        op = b[p]
        modrm = b[p + 1]
        mod = modrm >> 6
        reg = (modrm >> 3) & 7
        rm = modrm & 7
        r = []
        if mod != 3:
            mo = self.mem_ops(ins)
            if not mo:
                raise Unsupported('x87 mem')
            ea = self.ea(ins, mo[0])
            r.append('{ uint32_t ea = %s;' % ea)
            body = self.x87_mem(op, reg)
            r.extend(body)
            r.append('}')
            return r
        return self.x87_reg(a, op, reg, rm, modrm)

    def x87_mem(self, op, reg):
        ARI = ['FADD', 'FMUL', 'FCOM', 'FCOMP', 'FSUB', 'FSUBR', 'FDIV', 'FDIVR']
        if op in (0xD8, 0xDC, 0xDA, 0xDE):
            src = {0xD8: 'RDF32(ea)', 0xDC: 'RDF64(ea)', 0xDA: '(double)(int32_t)RD32(ea)',
                   0xDE: '(double)(int16_t)RD16(ea)'}[op]
            o = ARI[reg]
            if o in ('FCOM', 'FCOMP'):
                s = ['fcom(c, ST0, %s);' % src]
                if o == 'FCOMP':
                    s.append('FPOP();')
                return s
            e = {'FADD': 'ST0 + _v', 'FMUL': 'ST0 * _v', 'FSUB': 'ST0 - _v', 'FSUBR': '_v - ST0',
                 'FDIV': 'ST0 / _v', 'FDIVR': '_v / ST0'}[o]
            return ['{ double _v = %s; ST0 = %s; }' % (src, e)]
        if op == 0xD9:
            if reg == 0:
                return ['FPUSH(RDF32(ea));']
            if reg == 2:
                return ['WRF32(ea, ST0);']
            if reg == 3:
                return ['WRF32(ea, ST0); FPOP();']
            if reg == 5:
                return ['c->fcw = RD16(ea);']
            if reg == 7:
                return ['WR16(ea, c->fcw);']
            if reg == 4:
                return ['fldenv(c, ea);']
            if reg == 6:
                return ['fnstenv(c, ea);']
        if op == 0xDB:
            if reg == 0:
                return ['FPUSH((double)(int32_t)RD32(ea));']
            if reg == 2:
                return ['WR32(ea, (uint32_t)fist32(c, ST0));']
            if reg == 3:
                return ['WR32(ea, (uint32_t)fist32(c, ST0)); FPOP();']
            if reg == 5:
                return ['FPUSH(rd_f80(ea));']
            if reg == 7:
                return ['wr_f80(ea, ST0); FPOP();']
        if op == 0xDD:
            if reg == 0:
                return ['FPUSH(RDF64(ea));']
            if reg == 2:
                return ['WRF64(ea, ST0);']
            if reg == 3:
                return ['WRF64(ea, ST0); FPOP();']
            if reg == 7:
                return ['WR16(ea, FSW());']
            if reg == 6:
                return ['fnsave(c, ea);']
            if reg == 4:
                return ['frstor(c, ea);']
        if op == 0xDF:
            if reg == 0:
                return ['FPUSH((double)(int16_t)RD16(ea));']
            if reg == 2:
                return ['WR16(ea, (uint16_t)fist16(c, ST0));']
            if reg == 3:
                return ['WR16(ea, (uint16_t)fist16(c, ST0)); FPOP();']
            if reg == 5:
                return ['FPUSH((double)(int64_t)RD64(ea));']
            if reg == 7:
                return ['WR64(ea, (uint64_t)fist64(c, ST0)); FPOP();']
        raise Unsupported('x87 mem op %02X/%d' % (op, reg))

    def x87_reg(self, a, op, reg, rm, modrm):
        i = rm
        if op == 0xD8:
            o = ['ST0 = ST0 + ST(%d);', 'ST0 = ST0 * ST(%d);', 'fcom(c, ST0, ST(%d));', 'fcom(c, ST0, ST(%d)); FPOP();',
                 'ST0 = ST0 - ST(%d);', 'ST0 = ST(%d) - ST0;', 'ST0 = ST0 / ST(%d);', 'ST0 = ST(%d) / ST0;'][reg]
            return [o % i]
        if op == 0xDC:
            o = {0: 'ST(%d) = ST(%d) + ST0;', 1: 'ST(%d) = ST(%d) * ST0;', 2: 'fcom(c, ST0, ST(%d));',
                 3: 'fcom(c, ST0, ST(%d)); FPOP();', 4: 'ST(%d) = ST0 - ST(%d);', 5: 'ST(%d) = ST(%d) - ST0;',
                 6: 'ST(%d) = ST0 / ST(%d);', 7: 'ST(%d) = ST(%d) / ST0;'}[reg]
            return [o.replace('%d', str(i))]
        if op == 0xDE:
            if modrm == 0xD9:
                return ['fcom(c, ST0, ST(1)); FPOP(); FPOP();']
            o = {0: 'ST(%d) = ST(%d) + ST0;', 1: 'ST(%d) = ST(%d) * ST0;', 4: 'ST(%d) = ST0 - ST(%d);',
                 5: 'ST(%d) = ST(%d) - ST0;', 6: 'ST(%d) = ST0 / ST(%d);', 7: 'ST(%d) = ST(%d) / ST0;'}.get(reg)
            if o is None:
                raise Unsupported('x87 DE')
            return [o.replace('%d', str(i)) + ' FPOP();']
        if op == 0xD9:
            if reg == 0:
                return ['{ double _v = ST(%d); FPUSH(_v); }' % i]
            if reg == 1:
                return ['{ double _v = ST0; ST0 = ST(%d); ST(%d) = _v; }' % (i, i)]
            if modrm == 0xD0:
                return []
            m = {0xE0: 'ST0 = -ST0;', 0xE1: 'ST0 = fabs(ST0);', 0xE4: 'fcom(c, ST0, 0.0);', 0xE5: 'fxam(c);',
                 0xE8: 'FPUSH(1.0);', 0xE9: 'FPUSH(3.321928094887362347870319429489);',
                 0xEA: 'FPUSH(1.442695040888963407359924681001892137);', 0xEB: 'FPUSH(3.14159265358979323846);',
                 0xEC: 'FPUSH(0.301029995663981195213738894724493027);', 0xED: 'FPUSH(0.693147180559945309417232121458);',
                 0xEE: 'FPUSH(0.0);', 0xF0: 'ST0 = exp2(ST0) - 1.0;', 0xF1: 'ST(1) = ST(1) * log2(ST0); FPOP();',
                 0xF2: 'ST0 = tan(ST0); FPUSH(1.0);', 0xF3: 'ST(1) = atan2(ST(1), ST0); FPOP();',
                 0xF5: 'ST0 = remainder(ST0, ST(1));', 0xF6: 'c->top = (c->top - 1) & 7;', 0xF7: 'c->top = (c->top + 1) & 7;',
                 0xF8: 'ST0 = fmod(ST0, ST(1));', 0xF9: 'ST(1) = ST(1) * log2(ST0 + 1.0); FPOP();',
                 0xFA: 'ST0 = sqrt(ST0);', 0xFB: '{ double _v = ST0; ST0 = sin(_v); FPUSH(cos(_v)); }',
                 0xFC: 'ST0 = frndint(c, ST0);', 0xFD: 'ST0 = ldexp(ST0, (int)trunc(ST(1)));',
                 0xFE: 'ST0 = sin(ST0);', 0xFF: 'ST0 = cos(ST0);'}.get(modrm)
            if m is None:
                raise Unsupported('x87 D9 %02X' % modrm)
            if modrm in (0xF5, 0xF8):
                m += ' c->fsw &= ~0x0400;'  # C2 = 0: reduction complete
            return [m]
        if op == 0xDA:
            if modrm == 0xE9:
                return ['fcom(c, ST0, ST(1)); FPOP(); FPOP();']
        if op == 0xDB:
            if modrm == 0xE2:
                return ['c->fsw &= 0x3800;']
            if modrm == 0xE3:
                return ['fninit(c);']
        if op == 0xDD:
            if reg == 0:
                return []  # ffree
            if reg == 2:
                return ['ST(%d) = ST0;' % i]
            if reg == 3:
                return ['ST(%d) = ST0; FPOP();' % i]
            if reg == 4:
                return ['fcom(c, ST0, ST(%d));' % i]
            if reg == 5:
                return ['fcom(c, ST0, ST(%d)); FPOP();' % i]
        if op == 0xDF:
            if modrm == 0xE0:
                return [self.reg_write(X.X86_REG_AX, 'FSW()')]
        raise Unsupported('x87 reg %02X %02X' % (op, modrm))


DEBUG_COMMENTS = False
