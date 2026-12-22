"""Build fonts.bin: bitmap fonts for the recompiled game's GDI.

MS Sans Serif comes from the Windows bitmap font sserife.fon (FNT resources,
pixel exact). Arial is rendered (non-antialiased) from arial.ttf / arialbd.ttf.
Output format (little endian):
  'EVFN' u32 count
  per font: char face[32]; i32 height, ascent, weight, maxw; u8 widths[256]; u32 stride;
            bitmap: 256 glyphs * height rows * stride bytes (MSB = leftmost pixel)
usage: python tools/mkfonts.py <out fonts.bin>
"""
import struct, sys, os
from PIL import Image, ImageDraw, ImageFont

FONTS = r'C:\Windows\Fonts'


def parse_fon(path):
    d = open(path, 'rb').read()
    ne = struct.unpack_from('<I', d, 0x3C)[0]
    assert d[ne:ne + 2] == b'NE'
    rt = ne + struct.unpack_from('<H', d, ne + 0x24)[0]
    shift = struct.unpack_from('<H', d, rt)[0]
    p = rt + 2
    fonts = []
    while True:
        tid = struct.unpack_from('<H', d, p)[0]
        if tid == 0:
            break
        cnt = struct.unpack_from('<H', d, p + 2)[0]
        p += 8
        for i in range(cnt):
            off, ln = struct.unpack_from('<HH', d, p)
            if tid == 0x8008:
                fonts.append(d[off << shift:(off << shift) + (ln << shift)])
            p += 12
    out = []
    for f in fonts:
        ver = struct.unpack_from('<H', f, 0)[0]
        ascent = struct.unpack_from('<H', f, 74)[0]
        weight = struct.unpack_from('<H', f, 83)[0]
        pixh = struct.unpack_from('<H', f, 88)[0]
        first, last, default = f[95], f[96], f[97]
        if ver == 0x200:
            tbl, ent = 118, 4
        else:
            tbl, ent = 148, 6
        glyphs = {}
        for ch in range(first, last + 1):
            o = tbl + (ch - first) * ent
            w = struct.unpack_from('<H', f, o)[0]
            go = struct.unpack_from('<H', f, o + 2)[0] if ent == 4 else struct.unpack_from('<I', f, o + 2)[0]
            rows = []
            ncols = (w + 7) // 8
            for y in range(pixh):
                row = 0
                for cx in range(ncols):
                    row |= f[go + cx * pixh + y] << (8 * (ncols - 1 - cx))
                rows.append((row, ncols * 8))
            glyphs[ch] = (w, rows)
        out.append(dict(face='MS Sans Serif', height=pixh, ascent=ascent, weight=weight, glyphs=glyphs,
                        default=first + default))
    return out


def render_ttf(path, face, px, weight):
    f = ImageFont.truetype(path, px)
    asc, desc = f.getmetrics()
    height = asc + desc
    glyphs = {}
    for ch in range(32, 256):
        try:
            s = bytes([ch]).decode('cp1252')
        except UnicodeDecodeError:
            continue
        w = int(round(f.getlength(s)))
        if w <= 0:
            w = 1
        img = Image.new('1', (w + 4, height), 0)
        dr = ImageDraw.Draw(img)
        dr.fontmode = '1'
        dr.text((0, 0), s, font=f, fill=1)
        rows = []
        for y in range(height):
            row = 0
            for x in range(w):
                if img.getpixel((x, y)):
                    row |= 1 << (w - 1 - x)
            rows.append((row, w))
        glyphs[ch] = (w, rows)
    return dict(face=face, height=height, ascent=asc, weight=weight, glyphs=glyphs, default=ord('?'))


def pack(fonts):
    out = [b'EVFN', struct.pack('<I', len(fonts))]
    for ft in fonts:
        maxw = max(w for w, r in ft['glyphs'].values())
        stride = (maxw + 7) // 8
        h = ft['height']
        widths = bytearray(256)
        bits = bytearray(256 * h * stride)
        for ch in range(256):
            g = ft['glyphs'].get(ch) or ft['glyphs'].get(ft['default']) or ft['glyphs'][ord('?')]
            w, rows = g
            widths[ch] = w
            for y, (row, nb) in enumerate(rows):
                # left-align: row has nb bits with MSB = leftmost pixel
                v = row << (stride * 8 - nb) if nb <= stride * 8 else row >> (nb - stride * 8)
                for k in range(stride):
                    bits[(ch * h + y) * stride + k] = (v >> (8 * (stride - 1 - k))) & 0xFF
        out.append(ft['face'].encode()[:31].ljust(32, b'\0'))
        out.append(struct.pack('<iiii', h, ft['ascent'], ft['weight'], maxw))
        out.append(bytes(widths))
        out.append(struct.pack('<I', stride))
        out.append(bytes(bits))
    return b''.join(out)


def main():
    fonts = parse_fon(os.path.join(FONTS, 'sserife.fon'))
    for px in range(8, 41):
        fonts.append(render_ttf(os.path.join(FONTS, 'arial.ttf'), 'Arial', px, 400))
        fonts.append(render_ttf(os.path.join(FONTS, 'arialbd.ttf'), 'Arial', px, 700))
    data = pack(fonts)
    open(sys.argv[1], 'wb').write(data)
    print('%d fonts, %d bytes' % (len(fonts), len(data)))
    for f in fonts[:8]:
        print(' ', f['face'], f['height'], f['ascent'], f['weight'])


if __name__ == '__main__':
    main()
