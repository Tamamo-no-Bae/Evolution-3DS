"""Code discovery for the static recompiler.

Finds function entries (entry points, imported exports, call targets,
relocated code pointers), explores each function's instructions, and
recognises MSVC jump tables. Any address reached by an indirect jump/call at
run time must be an entry: the generated code treats every such transfer as a
tail call into a C function starting there (which is semantically exact).
"""
import capstone as cs
from capstone import x86 as X

md = cs.Cs(cs.CS_ARCH_X86, cs.CS_MODE_32)
md.detail = True

BRANCH_JCC = {X.X86_INS_JAE, X.X86_INS_JA, X.X86_INS_JBE, X.X86_INS_JB, X.X86_INS_JE, X.X86_INS_JGE,
              X.X86_INS_JG, X.X86_INS_JLE, X.X86_INS_JL, X.X86_INS_JNE, X.X86_INS_JNO, X.X86_INS_JNP,
              X.X86_INS_JNS, X.X86_INS_JO, X.X86_INS_JP, X.X86_INS_JS, X.X86_INS_JCXZ, X.X86_INS_JECXZ,
              X.X86_INS_LOOP, X.X86_INS_LOOPE, X.X86_INS_LOOPNE}


class Program:
    def __init__(self, images):
        self.images = images
        self.insn = {}          # va -> capstone insn
        self.bad = set()        # va that failed to decode
        self.entries = set()
        self.funcs = {}         # entry -> Func
        self.jt_sites = set()   # VAs of jump-table dwords
        self.import_by_iat = {}  # iat va -> (img, dll, name, ord)
        for im in images:
            for iat, (dll, name, ordn) in im.imports.items():
                self.import_by_iat[iat] = (im, dll, name, ordn)

    def image_of(self, va):
        for im in self.images:
            if im.contains(va):
                return im
        return None

    def is_code(self, va):
        im = self.image_of(va)
        return im is not None and im.is_code(va)

    def decode(self, va):
        if va in self.insn:
            return self.insn[va]
        if va in self.bad:
            return None
        im = self.image_of(va)
        if im is None or not im.is_code(va):
            self.bad.add(va)
            return None
        code = im.bytes_at(va, 16)
        r = list(md.disasm(code, va, 1))
        if not r:
            self.bad.add(va)
            return None
        self.insn[va] = r[0]
        return r[0]

    def jump_table(self, ins):
        """jmp dword ptr [idx*4 + table] -> list of targets, or None"""
        if len(ins.operands) != 1:
            return None
        op = ins.operands[0]
        if op.type != X.X86_OP_MEM or op.mem.base != 0 or op.mem.index == 0 or op.mem.scale != 4:
            return None
        tbl = op.mem.disp & 0xFFFFFFFF
        im = self.image_of(tbl)
        if im is None:
            return None
        targets = []
        a = tbl
        while a in im.relocset and im.contains(a + 3):
            t = im.u32(a)
            if not self.is_code(t):
                break
            targets.append(t)
            self.jt_sites.add(a)
            a += 4
            if len(targets) > 4096:
                break
        return (tbl, targets) if targets else None


class Func:
    def __init__(self, entry):
        self.entry = entry
        self.addrs = set()
        self.jtables = {}    # jmp insn va -> (table, targets)
        self.bad = False


def explore(prog, entry):
    f = Func(entry)
    stack = [entry]
    while stack:
        a = stack.pop()
        if a in f.addrs:
            continue
        ins = prog.decode(a)
        if ins is None:
            f.bad = True
            continue
        f.addrs.add(a)
        nxt = a + ins.size
        iid = ins.id
        if iid == X.X86_INS_RET or iid == X.X86_INS_RETF or iid in (X.X86_INS_INT3, X.X86_INS_HLT, X.X86_INS_UD2):
            continue
        if iid == X.X86_INS_JMP:
            op = ins.operands[0]
            if op.type == X.X86_OP_IMM:
                t = op.imm & 0xFFFFFFFF
                if t in prog.entries and t != entry:
                    continue  # tail call
                if prog.is_code(t):
                    stack.append(t)
                continue
            if op.type == X.X86_OP_MEM:
                jt = prog.jump_table(ins)
                if jt:
                    f.jtables[a] = jt
                    stack.extend(jt[1])
            continue  # other indirect jumps: dynamic tail call
        if iid in BRANCH_JCC:
            t = ins.operands[0].imm & 0xFFFFFFFF
            if prog.is_code(t):
                stack.append(t)
            stack.append(nxt)
            continue
        if iid == X.X86_INS_CALL:
            op = ins.operands[0]
            if op.type == X.X86_OP_IMM:
                t = op.imm & 0xFFFFFFFF
                if prog.is_code(t) and t not in prog.entries:
                    prog.entries.add(t)
                    prog.pending.append(t)
            stack.append(nxt)
            continue
        stack.append(nxt)
    return f


def discover(prog, initial):
    prog.pending = []
    for e in initial:
        if e not in prog.entries and prog.is_code(e):
            prog.entries.add(e)
            prog.pending.append(e)
    rounds = 0
    while True:
        while prog.pending:
            e = prog.pending.pop()
            prog.funcs[e] = explore(prog, e)
        # relocated code pointers
        insn_cover = None
        new = []
        for im in prog.images:
            for s in im.relocs:
                if s in prog.jt_sites:
                    continue
                t = im.u32(s)
                if not prog.is_code(t) or t in prog.entries:
                    continue
                new.append(t)
        new = [t for t in set(new) if prog.decode(t) is not None]
        rounds += 1
        if not new:
            break
        for t in new:
            prog.entries.add(t)
            prog.pending.append(t)
    # Mod caves leave through "pop reg ... jmp reg": they return by jumping to their
    # caller's return address. Make those return addresses entries; rec.py emits
    # calls to such caves as tail transfers (the cave runs the caller's remainder).
    for _ in range(3):
        prog.pop_ret = set()
        for e, f in prog.funcs.items():
            if any(prog.insn[a].id in (X.X86_INS_RET, X.X86_INS_RETF) for a in f.addrs):
                continue  # caves never return normally
            for a in f.addrs:
                ins = prog.insn[a]
                if ins.id == X.X86_INS_JMP and ins.operands and ins.operands[0].type == X.X86_OP_REG:
                    r = ins.operands[0].reg
                    if any(prog.insn.get(b) is not None and b in f.addrs and prog.insn[b].id == X.X86_INS_POP
                           and prog.insn[b].operands[0].type == X.X86_OP_REG and prog.insn[b].operands[0].reg == r
                           and b + prog.insn[b].size <= a for b in range(a - 16, a)):
                        prog.pop_ret.add(e)
                        break
        new = set()
        for e, f in list(prog.funcs.items()):
            for a in f.addrs:
                ins = prog.insn[a]
                if ins.id == X.X86_INS_CALL and ins.operands[0].type == X.X86_OP_IMM and (ins.operands[0].imm & 0xFFFFFFFF) in prog.pop_ret:
                    r = a + ins.size
                    if r not in prog.entries and prog.decode(r) is not None:
                        new.add(r)
        if not new:
            break
        for t in new:
            prog.entries.add(t)
            prog.pending.append(t)
        while prog.pending:
            e = prog.pending.pop()
            prog.funcs[e] = explore(prog, e)
    # re-explore functions whose bodies jumped to entries discovered later?
    # Not needed: a jump to an address that later became an entry is still
    # correct as an in-body label.
    return rounds
