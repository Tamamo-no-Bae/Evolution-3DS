"""dis.py <hexaddr> [count] : disassemble the loaded program images at an address"""
import sys, os
sys.path.insert(0, os.path.dirname(__file__))
from peimg import Image
import capstone as cs
imgs = [Image('orig/EvolutionContinue.exe', 'EXE'), Image('orig/MFC42.DLL', 'MFC42.DLL', 0x600000), Image('orig/MSVCIRT.DLL', 'MSVCIRT.DLL', 0x700000)]
imp = {}
for im in imgs:
    for k, v in im.imports.items(): imp[k] = v
md = cs.Cs(cs.CS_ARCH_X86, cs.CS_MODE_32)
a = int(sys.argv[1], 16); n = int(sys.argv[2]) if len(sys.argv) > 2 else 40
im = [i for i in imgs if i.contains(a)][0]
for i in md.disasm(im.bytes_at(a, n * 15), a, n):
    extra = ''
    import re
    for m in re.finditer(r'0x([0-9a-f]{6,8})', i.op_str):
        v = int(m.group(1), 16)
        if v in imp: extra = '  ; ' + '!'.join(str(x) for x in imp[v][:2] if x)
    print('%08X  %-8s %s%s' % (i.address, i.mnemonic, i.op_str, extra))
