"""resdump.py <pe>: dump accelerator tables and menus (with command ids)."""
import sys, struct, pefile
pe = pefile.PE(sys.argv[1])
VK = {0x70+i: 'F%d' % (i+1) for i in range(12)}
VK.update({0x08:'Back',0x09:'Tab',0x0D:'Enter',0x1B:'Esc',0x20:'Space',0x21:'PgUp',0x22:'PgDn',0x23:'End',0x24:'Home',0x25:'Left',0x26:'Up',0x27:'Right',0x28:'Down',0x2D:'Ins',0x2E:'Del',0x6B:'Num+',0x6D:'Num-',0xBB:'=',0xBD:'-'})
def menu(d, p, depth):
    while True:
        fl = struct.unpack_from('<H', d, p)[0]; p += 2
        mid = None
        if not fl & 0x10: mid = struct.unpack_from('<H', d, p)[0]; p += 2
        s = ''
        while True:
            ch = struct.unpack_from('<H', d, p)[0]; p += 2
            if not ch: break
            s += chr(ch)
        print('  ' * depth + (s.replace('\t', '   [') + (']' if '\t' in s else '') if s else '----') + ('' if mid is None else '  #%d' % mid))
        if fl & 0x10: p = menu(d, p, depth + 1)
        if fl & 0x80: return p
for t in pe.DIRECTORY_ENTRY_RESOURCE.entries:
    for e in t.directory.entries:
        l = e.directory.entries[0]
        d = pe.get_data(l.data.struct.OffsetToData, l.data.struct.Size)
        if t.id == 9:
            print('== accelerators', e.id or e.name)
            for p in range(0, len(d), 8):
                fl, key, cmd, _ = struct.unpack_from('<HHHH', d, p)
                mods = ('Ctrl+' if fl & 8 else '') + ('Shift+' if fl & 4 else '') + ('Alt+' if fl & 0x10 else '')
                k = VK.get(key, chr(key) if 32 <= key < 127 else hex(key)) if fl & 1 else repr(chr(key))
                print('  %-14s #%d' % (mods + k, cmd))
        if t.id == 4:
            print('== menu', e.id or e.name)
            menu(d, 4 + struct.unpack_from('<H', d, 2)[0], 1)
