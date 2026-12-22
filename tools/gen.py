"""Generate C for EvolutionContinue.exe + MFC42.DLL + MSVCIRT.DLL.

usage: python tools/gen.py <game_dir> <out_dir>
"""
import sys, os, re, time, json, hashlib, collections
sys.path.insert(0, os.path.dirname(__file__))
from peimg import Image
from discover import Program, discover
import rec

IMAGES = [  # (file, guest base)
    ('EvolutionContinue.exe', None),
    ('MFC42.DLL', 0x00600000),
    ('MSVCIRT.DLL', 0x00700000),
]
RECOMPILED = {'MFC42.DLL', 'MSVCIRT.DLL'}
CHUNK = 300
HOST_BASE = 0xF0000000

# extra entries found at run time (indirect targets the analysis missed)
EXTRA = os.path.join(os.path.dirname(__file__), 'extra_entries.txt')


def csym(s):
    return s.replace('?', '_Q').replace('@', '_A').replace('$', '_S')


class Resolver:
    def __init__(self, prog, byname):
        self.prog = prog
        self.byname = byname
        self.host = collections.OrderedDict()  # (dll, name, ord) -> (index, sym)
        self.refs = set()

    def host_sym(self, dll, name, ordn):
        key = (dll, name, ordn if name is None else None)
        if key not in self.host:
            base = dll.split('.')[0]
            sym = 'H_%s_%s' % (base, csym(name) if name else 'ord%d' % ordn)
            self.host[key] = (len(self.host), sym)
        return self.host[key]

    def target_of(self, iat):
        imp = self.prog.import_by_iat.get(iat)
        if imp is None:
            return None
        im, dll, name, ordn = imp
        if dll in self.byname:
            d = self.byname[dll]
            va = d.exports_name.get(name) if name else d.exports_ord.get(ordn)
            return ('F', va)
        return ('H',) + self.host_sym(dll, name, ordn)

    def import_call(self, iat):
        t = self.target_of(iat)
        if t is None:
            return None
        if t[0] == 'F':
            if t[1] in self.prog.funcs:
                return 'F_%X(c);' % t[1]
            return 'dispatch(c, 0x%Xu);' % t[1]
        return '%s(c);' % t[2]

    def ref(self, t):
        self.refs.add(t)


def funcinfo_of_stub(prog, s):
    """Handler stub: mov eax, FuncInfo ; jmp ... -> FuncInfo address or None."""
    im = prog.image_of(s)
    if im is None or not im.is_code(s):
        return None
    b = im.bytes_at(s, 10)
    if b[0] != 0xB8 or b[5] not in (0xE9, 0xFF):
        return None
    fi = int.from_bytes(b[1:5], 'little')
    fim = prog.image_of(fi)
    if fim is None or fim.u32(fi) != 0x19930520:
        return None
    return fi


def find_try_funcs(prog):
    from capstone import x86 as X
    res = set()
    for e, f in prog.funcs.items():
        for a in f.addrs:
            ins = prog.insn[a]
            if ins.id not in (X.X86_INS_PUSH, X.X86_INS_MOV) or not ins.operands:
                continue
            op = ins.operands[-1]
            if op.type != X.X86_OP_IMM:
                continue
            if ins.id == X.X86_INS_MOV and (ins.operands[0].type != X.X86_OP_REG or ins.operands[0].reg != X.X86_REG_EAX):
                continue
            fi = funcinfo_of_stub(prog, op.imm & 0xFFFFFFFF)
            if fi is None:
                continue
            im = prog.image_of(fi)
            if im.u32(fi + 12) > 0:
                res.add(e)
                break
    return res


def main():
    game, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    t0 = time.time()
    imgs = [Image(os.path.join(game, f), f, b) for f, b in IMAGES]
    byname = {im.name: im for im in imgs if im.name in RECOMPILED}
    prog = Program(imgs)
    init = [im.entry for im in imgs if im.entry]
    for iat, (im, dll, name, o) in prog.import_by_iat.items():
        if dll in byname:
            d = byname[dll]
            va = d.exports_name.get(name) if name else d.exports_ord.get(o)
            if va is None:
                print('unresolved import', dll, name, o)
            else:
                init.append(va)
    if os.path.exists(EXTRA):
        for l in open(EXTRA):
            l = l.split('#')[0].strip()
            if l:
                init.append(int(l, 16))
    discover(prog, init)
    print('discovered %d funcs, %d insns in %.1fs' % (len(prog.funcs), len(prog.insn), time.time() - t0))
    res = Resolver(prog, byname)
    res.try_funcs = find_try_funcs(prog)
    print('functions with try blocks: %d' % len(res.try_funcs))
    # host imports referenced from any IAT (all of them get thunks)
    for iat in sorted(prog.import_by_iat):
        res.target_of(iat)
    entries = sorted(prog.funcs)
    unsupported = collections.Counter()
    files = []
    for ci in range(0, len(entries), CHUNK):
        chunk = entries[ci:ci + CHUNK]
        fn = 'f_%03d.c' % (ci // CHUNK)
        lines = ['#include "rec.h"', '#include "funcs.h"', '']
        for e in chunk:
            em = rec.FuncEmitter(prog, prog.funcs[e], res)
            code = em.emit()
            for m in re.finditer(r'TRAP\(0x[0-9A-F]+u, "([^"]*)"\)', code):
                if 'fell off' not in m.group(1):
                    unsupported[m.group(1).split(':')[-1].strip() + ' / ' + m.group(1).split(' ')[0]] += 1
            lines.append(code)
            lines.append('')
        data = '\n'.join(lines)
        p = os.path.join(out, fn)
        if not os.path.exists(p) or open(p).read() != data:
            open(p, 'w').write(data)
        files.append(fn)
    # headers
    h = ['#pragma once', '#include "rec.h"']
    for e in entries:
        h.append('void F_%X(CPU *c);' % e)
    for key, (idx, sym) in res.host.items():
        h.append('void %s(CPU *c);' % sym)
    open(os.path.join(out, 'funcs.h'), 'w').write('\n'.join(h) + '\n')
    # tables
    t = ['#include "rec.h"', '#include "funcs.h"', '#include "tables.h"', '']
    t.append('const FuncEnt func_table[] = {')
    for e in entries:
        t.append('  {0x%Xu, F_%X},' % (e, e))
    t.append('};')
    t.append('const uint32_t func_count = %d;' % len(entries))
    t.append('const HostEnt host_table[] = {')
    for (dll, name, ordn), (idx, sym) in res.host.items():
        t.append('  {"%s", %s, %d, %s},' % (dll, '"%s"' % name if name else 'NULL', ordn or 0, sym))
    t.append('};')
    t.append('const uint32_t host_count = %d;' % len(res.host))
    t.append('const ImageDesc image_table[] = {')
    for im in imgs:
        sha = hashlib.sha1(open(im.path, 'rb').read()).hexdigest()
        t.append('  {"%s", 0x%Xu, 0x%Xu, 0x%Xu, "%s"},' % (os.path.basename(im.path), im.base, im.size,
                                                         im.entry or 0, sha))
    t.append('};')
    t.append('const uint32_t image_count = %d;' % len(imgs))
    t.append('const IatFill iat_table[] = {')
    for iat in sorted(prog.import_by_iat):
        tg = res.target_of(iat)
        if tg[0] == 'F':
            t.append('  {0x%Xu, 0x%Xu},' % (iat, tg[1] or 0))
        else:
            t.append('  {0x%Xu, 0x%Xu},' % (iat, HOST_BASE + (tg[1] << 4)))
    t.append('};')
    t.append('const uint32_t iat_count = %d;' % len(prog.import_by_iat))
    open(os.path.join(out, 'tables.c'), 'w').write('\n'.join(t) + '\n')
    json.dump({'files': files, 'host': [[d, n, o, s] for (d, n, o), (i, s) in res.host.items()]},
              open(os.path.join(out, 'gen.json'), 'w'), indent=0)
    print('unsupported:', sum(unsupported.values()))
    for k, v in unsupported.most_common(40):
        print('  %5d %s' % (v, k))
    print('done in %.1fs, %d files' % (time.time() - t0, len(files)))


if __name__ == '__main__':
    main()
