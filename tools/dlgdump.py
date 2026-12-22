"""dlgdump.py <dll> [text filter]: list dialog templates and their controls."""
import sys, struct, pefile
pe = pefile.PE(sys.argv[1]); filt = sys.argv[2] if len(sys.argv) > 2 else None
def sz(d, p):
    if struct.unpack_from('<H', d, p)[0] == 0xFFFF: return '#%d' % struct.unpack_from('<H', d, p + 2)[0], p + 4
    s = ''
    while True:
        ch = struct.unpack_from('<H', d, p)[0]; p += 2
        if not ch: break
        s += chr(ch)
    return s, p
for t in pe.DIRECTORY_ENTRY_RESOURCE.entries:
    if t.id != 5: continue
    for e in t.directory.entries:
        l = e.directory.entries[0]
        d = pe.get_data(l.data.struct.OffsetToData, l.data.struct.Size)
        ex = struct.unpack_from('<HH', d, 0) == (1, 0xFFFF)
        if ex: continue
        style, exs, n, x, y, cx, cy = struct.unpack_from('<IIHhhhh', d, 0); p = 18
        menu, p = sz(d, p); cls, p = sz(d, p); title, p = sz(d, p)
        if style & 0x40: p += 2; face, p = sz(d, p)
        items = []
        for i in range(n):
            p = (p + 3) & ~3
            st, ix, ix_, ixx, iy, icx, icy, iid = struct.unpack_from('<IIhhhhH', d, p)[0], 0, 0, *struct.unpack_from('<hhhhH', d, p + 8)
            st = struct.unpack_from('<I', d, p)[0]; ex_ = struct.unpack_from('<I', d, p + 4)[0]
            ixx, iy, icx, icy, iid = struct.unpack_from('<hhhhH', d, p + 8); p += 18
            c, p = sz(d, p); tt, p = sz(d, p)
            extra = struct.unpack_from('<H', d, p)[0]; p += 2 + extra
            items.append((c, tt, hex(st), hex(ex_), iid, (ixx, iy, icx, icy)))
        txt = title + ' '.join(str(i) for i in items)
        if filt and filt.lower() not in txt.lower(): continue
        print('== dialog', e.id or e.name, repr(title), hex(style), (x, y, cx, cy), cls)
        for it in items: print('   ', it)
