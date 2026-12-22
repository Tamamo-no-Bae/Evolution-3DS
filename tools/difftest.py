"""Differential test of one recompiled function against the original x86 code.

usage: python tools/difftest.py <snapdir> [max_insns]

<snapdir> holds snap_pre.bin/.txt and snap_post.bin/.txt written by the PC build with
EVO_SNAP="addr:n" (rt/fntrace.c). The guest memory image (images, heap, stacks) from snap_pre is
loaded into Unicorn and the function is run from its entry until it returns to its caller. Calls to
host imports (0xF0000000 + 16*index) are emulated for a few pure CRT functions; any other import
stops the run and is reported. Then guest memory outside the stacks is compared with snap_post
(taken by the recompiled code at the next function entry after the return).
"""
import math, os, re, struct, sys
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE, UC_PROT_ALL, UcError
from unicorn.x86_const import *

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST_BASE = 0xF0000000
STACK_LO, STACK_HI = 0x00010000, 0x00400000


def host_names():
    src = open(os.path.join(ROOT, 'gen', 'stubs.c')).read()
    m = re.search(r'host_name\(uint32_t idx\) \{ static const char \*n\[\] = \{(.*?)\};', src, re.S)
    names = re.findall(r'"([^"]*)"', m.group(1))
    nargs = [int(x) for x in re.search(r'host_nargs\[\] = \{([^}]*)\}', src).group(1).split(',')]
    return names, nargs


def regs(path):
    return {k: int(v) for k, v in (l.split() for l in open(path) if l.strip())}


def main():
    d = sys.argv[1]
    max_insns = int(sys.argv[2]) if len(sys.argv) > 2 else 50_000_000
    pre = open(os.path.join(d, 'snap_pre.bin'), 'rb').read()
    post = open(os.path.join(d, 'snap_post.bin'), 'rb').read()
    r0, r1 = regs(os.path.join(d, 'snap_pre.txt')), regs(os.path.join(d, 'snap_post.txt'))
    names, nargs = host_names()
    size = len(pre)
    mu = Uc(UC_ARCH_X86, UC_MODE_32)
    mu.mem_map(0, size, UC_PROT_ALL)
    mu.mem_write(0, pre)
    # host import area: one RET per slot so the emulation hook can take over
    mu.mem_map(HOST_BASE, 0x10000, UC_PROT_ALL)
    mu.mem_write(HOST_BASE, b'\xc3' * 0x10000)
    # FS segment via a GDT
    GDT = 0x7FF00000
    mu.mem_map(GDT, 0x1000, UC_PROT_ALL)

    def seg(base, limit, access, flags):
        return (limit & 0xFFFF) | ((base & 0xFFFFFF) << 16) | (access << 40) | (((limit >> 16) & 0xF) << 48) | (flags << 52) | ((base >> 24) << 56)
    gdt = [0, seg(0, 0xFFFFF, 0x9A, 0xC), seg(0, 0xFFFFF, 0x92, 0xC), seg(r0['fs'], 0xFFF, 0x92, 0x4), seg(0, 0xFFFFF, 0x92, 0xC)]
    mu.mem_write(GDT, b''.join(struct.pack('<Q', g) for g in gdt))
    mu.reg_write(UC_X86_REG_GDTR, (0, GDT, len(gdt) * 8 - 1, 0))
    mu.reg_write(UC_X86_REG_CS, 1 << 3)
    mu.reg_write(UC_X86_REG_DS, 2 << 3)
    mu.reg_write(UC_X86_REG_ES, 2 << 3)
    mu.reg_write(UC_X86_REG_FS, 3 << 3)
    mu.reg_write(UC_X86_REG_SS, 4 << 3)
    for k, rid in (('eax', UC_X86_REG_EAX), ('ecx', UC_X86_REG_ECX), ('edx', UC_X86_REG_EDX), ('ebx', UC_X86_REG_EBX),
                   ('esp', UC_X86_REG_ESP), ('ebp', UC_X86_REG_EBP), ('esi', UC_X86_REG_ESI), ('edi', UC_X86_REG_EDI)):
        mu.reg_write(rid, r0[k])
    entry, esp0 = r0['cur'], r0['esp']
    ret = struct.unpack_from('<I', pre, esp0)[0]
    print('entry %08X esp %08X returns to %08X' % (entry, esp0, ret))
    state = {'stop': None, 'calls': {}}

    def u32(a): return struct.unpack('<I', mu.mem_read(a, 4))[0]

    rec = []
    rp = os.path.join(d, 'snap_imports.txt')
    if os.path.exists(rp):
        tbl = open(os.path.join(ROOT, 'gen', 'tables.c')).read()
        body = tbl[tbl.index('const HostEnt host_table[] = {'):]
        sym_idx = {m: i for i, m in enumerate(re.findall(r'\{"[^"]*", (?:"[^"]*"|NULL), -?\d+, (H_\w+)\}', body))}
        rows = []
        for l in open(rp):
            f = l.split()
            if len(f) >= 6:
                rows.append((int(f[0]), sym_idx.get(f[1], -1), int(f[2]), int(f[3]), int(f[4]), int(f[5]), f[1]))
        rows.sort()
        rec = [r[1:] for r in rows]
        recstk = []
    state['rec'] = 0
    # _ftol works on the x87 stack: run a real x86 version (truncating fistp)
    FTOL = HOST_BASE + 0x10000
    mu.mem_map(FTOL, 0x1000, UC_PROT_ALL)
    mu.mem_write(FTOL, bytes.fromhex('83EC0C' 'D93C24' '668B0424' '80CC0C' '6689442402' 'D96C2402' 'DF7C2404' 'D92C24' '8B442404' '8B542408' '83C40C' 'C3'))

    MATH = {   # pure x87 imports: real x86 stubs, not part of the recorded sequence
        'fabs': 'DD442404D9E1C3', 'sqrt': 'DD442404D9FAC3', 'sin': 'DD442404D9FEC3', 'cos': 'DD442404D9FFC3',
        'floor': '83EC04D93C24668B042480E4F380CC046689442402D96C2402DD442408D9FCD92C2483C404C3',
        'ceil': '83EC04D93C24668B042480E4F380CC086689442402D96C2402DD442408D9FCD92C2483C404C3',
        'atan2': 'DD442404DD44240CD9F3C3', 'atan': 'DD442404D9E8D9F3C3',
        'fmod': 'DD44240CDD442404D9F8DFE09E7AF9DDD9C3',
        'tan': 'DD442404D9F2DDD8C3', 'log': 'D9EDDD442404D9F1C3', 'log10': 'D9ECDD442404D9F1C3',
    }
    from keystone import Ks, KS_ARCH_X86, KS_MODE_32
    QSORT = """
     push ebp; mov ebp,esp; push ebx; push esi; push edi; sub esp,260; cld
     mov ebx,1
    outer:
     cmp ebx,[ebp+12]; jae done
     mov eax,ebx; imul eax,[ebp+16]; add eax,[ebp+8]; mov esi,eax; mov edi,esp; mov ecx,[ebp+16]; rep movsb
     mov edi,ebx
    inner:
     test edi,edi; jz place
     lea eax,[edi-1]; imul eax,[ebp+16]; add eax,[ebp+8]
     mov edx,esp; push edx; push eax; call dword ptr [ebp+20]; add esp,8
     cmp eax,0; jle place
     lea eax,[edi-1]; imul eax,[ebp+16]; add eax,[ebp+8]; mov esi,eax
     mov eax,edi; imul eax,[ebp+16]; add eax,[ebp+8]; push edi; mov edi,eax; mov ecx,[ebp+16]; rep movsb; pop edi
     dec edi; jmp inner
    place:
     mov eax,edi; imul eax,[ebp+16]; add eax,[ebp+8]; push edi; mov edi,eax; lea esi,[esp+4]; mov ecx,[ebp+16]; rep movsb; pop edi
     inc ebx; jmp outer
    done:
     add esp,260; pop edi; pop esi; pop ebx; pop ebp; ret
    """
    QS_AT = FTOL + 0x800
    mu.mem_write(QS_AT, bytes(Ks(KS_ARCH_X86, KS_MODE_32).asm(QSORT, QS_AT)[0]))
    math_at = {'qsort': QS_AT, '_ftol': FTOL}
    ks = Ks(KS_ARCH_X86, KS_MODE_32)
    ASM = {   # acos(x) = atan2(sqrt(1-x*x), x); asin(x) = atan2(x, sqrt(1-x*x))
        'acos': 'fld qword ptr [esp+4]; fld st(0); fmul st(0), st(0); fld1; fsubrp st(1), st(0); fsqrt; fxch st(1); fpatan; ret',
        'asin': 'fld qword ptr [esp+4]; fld st(0); fmul st(0), st(0); fld1; fsubrp st(1), st(0); fsqrt; fpatan; ret',
    }
    for i, (k, src) in enumerate(ASM.items()):
        math_at[k] = FTOL + 0xA00 + 0x80 * i
        mu.mem_write(math_at[k], bytes(ks.asm(src, math_at[k])[0]))
    for i, (k, hx) in enumerate(MATH.items()):
        math_at[k] = FTOL + 0x80 * (i + 1)
        mu.mem_write(math_at[k], bytes.fromhex(hx))

    def host_hook(uc, addr, sz, _):
        idx = (addr - HOST_BASE) >> 4
        name = names[idx] if idx < len(names) else '?'
        state['calls'][name] = state['calls'].get(name, 0) + 1
        esp = uc.reg_read(UC_X86_REG_ESP)
        a = [u32(esp + 4 + 4 * i) for i in range(4)]
        short = name.split('!')[-1]
        r = rec[state['rec']] if state['rec'] < len(rec) else None
        if short in math_at:
            if r is not None and r[0] == idx:
                state['rec'] += 1          # the port also called this import: keep the sequences aligned
            uc.reg_write(UC_X86_REG_EIP, math_at[short]); return
        ALLOC = ('malloc', 'MemAllocPtr', 'calloc', '??2@YAPAXI@Z', 'operator new')
        FREE = ('free', 'MemFreePtr', '??3@YAXPAX@Z', 'operator delete')
        same = r is not None and (r[0] == idx or any(k in short for k in ALLOC) and any(k in (r[5] if len(r) > 5 else names[r[0]]) for k in ALLOC)
                                  or any(k in short for k in FREE) and any(k in (r[5] if len(r) > 5 else names[r[0]]) for k in FREE))
        site = u32(esp)
        if same and len(r) > 4 and r[4] != site and r[0] == idx:
            state['stop'] = 'call site differs at import #%d %s: x86 returns to %08X, recompiled to %08X' % (state['rec'], name, site, r[4])
            uc.emu_stop(); return
        if not same:
            state['stop'] = 'import %s (args %s) at %08X does not match the recorded sequence (#%d: %s at %s)' % (
                name, ' '.join('%08X' % x for x in a), site, state['rec'], r and (r[5] if len(r) > 5 else names[r[0]]), r and len(r) > 4 and '%08X' % r[4])
            uc.emu_stop(); return
        state['rec'] += 1
        if short == '_ftol':
            uc.reg_write(UC_X86_REG_EIP, FTOL); return
        if short == 'memset':
            uc.mem_write(a[0], bytes([a[1] & 0xFF]) * a[2])
        elif short in ('memcpy', 'memmove'):
            uc.mem_write(a[0], bytes(uc.mem_read(a[1], a[2])))
        elif 'MemAllocPtr' in short and (a[2] & 1) and r[1]:
            uc.mem_write(r[1], bytes(a[1]))
        elif short in ('floor', 'ceil', 'sqrt', 'sin', 'cos', 'atan', 'atan2', 'exp', 'log', 'pow', 'fabs', '_CIpow', '_CIsqrt', '_CIsin', '_CIcos'):
            state['stop'] = 'x87-returning import %s not emulated yet' % name
            uc.emu_stop(); return
        uc.reg_write(UC_X86_REG_EAX, r[1]); uc.reg_write(UC_X86_REG_EDX, r[2])
        retaddr = u32(esp)
        n = nargs[idx] if idx < len(nargs) else 0
        stdcall = not name.upper().startswith(('MSVCRT', 'MFC42', 'MSVCIRT')) and n > 0
        uc.reg_write(UC_X86_REG_ESP, esp + 4 + (4 * n if stdcall else 0))
        uc.reg_write(UC_X86_REG_EIP, retaddr)

    mu.hook_add(UC_HOOK_CODE, host_hook, begin=HOST_BASE, end=HOST_BASE + 0xFFFF)
    count = [0]
    xcount = {}
    if os.environ.get('DIFF_COUNT'):   # per-function entry counts (slow)
        fentries = set(int(x, 16) for x in re.findall(r'\{0x([0-9A-F]+)u, F_', open(os.path.join(ROOT, 'gen', 'tables.c')).read()))

        def entry_hook(uc, addr, sz, _):
            if addr in fentries:
                xcount[addr] = xcount.get(addr, 0) + 1
        mu.hook_add(UC_HOOK_CODE, entry_hook, begin=0x401000, end=0x7FFFFF)
    try:
        pc = entry
        while True:   # run to the return address; a recursive visit at a deeper esp continues
            mu.emu_start(pc, ret)
            if state['stop']:
                break
            if mu.reg_read(UC_X86_REG_EIP) == ret and mu.reg_read(UC_X86_REG_ESP) > esp0:
                state['stop'] = 'returned'; break
            pc = mu.reg_read(UC_X86_REG_EIP)
    except UcError as e:
        state['stop'] = 'unicorn error %s at %08X' % (e, mu.reg_read(UC_X86_REG_EIP))
    print('stop: %s after %d instructions; eip %08X' % (state['stop'], count[0], mu.reg_read(UC_X86_REG_EIP)))
    print('imports called:', state['calls'])
    cp = os.path.join(d, 'snap_counts.txt')
    if os.path.exists(cp):
        rc = {int(a, 16): int(n) for a, n in (l.split() for l in open(cp) if l.strip())}
        more = sorted(((a, n, rc.get(a, 0)) for a, n in xcount.items() if n > rc.get(a, 0)), key=lambda t: t[1] - t[2], reverse=True)
        print('functions entered more often by x86 (so far) than by the recompiled code (whole call):')
        for a, n, m in more[:25]:
            print('  %08X  x86 %d  recompiled %d' % (a, n, m))
        print('all functions entered by x86 (x86 so far / recompiled whole call):')
        for a in sorted(xcount):
            print('  %08X  %d / %d' % (a, xcount[a], rc.get(a, 0)))
    if state['stop'] != 'returned':   # x86 stack: code addresses between esp and the entry esp
        e = mu.reg_read(UC_X86_REG_ESP)
        st = bytes(mu.mem_read(e, max(0, esp0 + 4 - e)))
        print('x86 stack:', ' '.join('[%X]%08X' % (o, v) for o in range(0, len(st) - 3, 4)
                                     for v in [struct.unpack_from('<I', st, o)[0]] if 0x401000 <= v < 0x4E0000))
    print('eax: x86 %08X  recompiled %08X (post snapshot, may include caller code)' % (mu.reg_read(UC_X86_REG_EAX), r1['eax']))
    if state['stop'] != 'returned':
        return
    emu = bytes(mu.mem_read(0, size))
    # compare outside the stack area, in 4-byte words, report ranges
    diffs = []
    step = 1 << 16
    for blk in range(0, size, step):
        if STACK_LO <= blk < STACK_HI:
            continue
        a, b = emu[blk:blk + step], post[blk:blk + step]
        if a == b:
            continue
        for i in range(0, step, 4):
            if a[i:i + 4] != b[i:i + 4]:
                diffs.append(blk + i)
    own = [a for a in diffs if emu[a:a + 4] != pre[a:a + 4]]
    print('%d differing words outside the stacks; %d of them written by the x86 run (the rest: other threads or the recompiled code alone)' % (len(diffs), len(own)))
    if os.environ.get('DIFF_ALL') is None:
        diffs = own
    shown = 0
    for addr in diffs[:60]:
        x = struct.unpack_from('<I', emu, addr)[0]; y = struct.unpack_from('<I', post, addr)[0]; p = struct.unpack_from('<I', pre, addr)[0]
        print('  %08X  pre %08X  x86 %08X  recompiled %08X  (as float: x86 %g rec %g)' % (
            addr, p, x, y, struct.unpack('<f', struct.pack('<I', x))[0], struct.unpack('<f', struct.pack('<I', y))[0]))


if __name__ == '__main__':
    main()
