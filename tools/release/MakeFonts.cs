// Builds fonts.bin (bitmap fonts for the 3DS build) from the fonts of this Windows:
// MS Sans Serif from sserife.fon (pixel exact), Arial 8..40 px regular/bold drawn by GDI.
// Same format as tools/mkfonts.py. Compiled on the fly by Evolution3DS_SD.ps1 (C# 5).
using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;

public static class EvoFonts {
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Ansi)]
    struct TEXTMETRIC { public int Height, Ascent, Descent, IntLead, ExtLead, Ave, Max, Weight, Overhang, AspX, AspY;
        public byte First, Last, Default, Break, Italic, Under, Strike, Pitch, Chars; }
    [DllImport("gdi32")] static extern IntPtr CreateCompatibleDC(IntPtr h);
    [DllImport("gdi32")] static extern bool DeleteDC(IntPtr h);
    [DllImport("gdi32")] static extern bool DeleteObject(IntPtr h);
    [DllImport("gdi32")] static extern IntPtr SelectObject(IntPtr h, IntPtr o);
    [DllImport("gdi32")] static extern bool GdiFlush();
    [DllImport("gdi32")] static extern int SetBkMode(IntPtr h, int m);
    [DllImport("gdi32")] static extern uint SetTextColor(IntPtr h, uint c);
    [DllImport("gdi32", CharSet = CharSet.Ansi)] static extern IntPtr CreateFontA(int h, int w, int e, int o, int wt, uint i, uint u, uint s, uint cs, uint op, uint cp, uint q, uint pf, string face);
    [DllImport("gdi32", CharSet = CharSet.Ansi)] static extern int GetTextFaceA(IntPtr h, int n, StringBuilder s);
    [DllImport("gdi32", CharSet = CharSet.Ansi)] static extern bool GetTextMetricsA(IntPtr h, out TEXTMETRIC t);
    [DllImport("gdi32")] static extern bool GetCharWidth32A(IntPtr h, uint a, uint b, int[] w);
    [DllImport("gdi32")] static extern bool TextOutA(IntPtr h, int x, int y, byte[] s, int n);
    [DllImport("gdi32")] static extern IntPtr CreateDIBSection(IntPtr h, byte[] bmi, uint u, out IntPtr bits, IntPtr sec, uint off);

    static ushort U16(byte[] d, int o) { return BitConverter.ToUInt16(d, o); }
    static int I32(byte[] d, int o) { return BitConverter.ToInt32(d, o); }

    static void Put(BinaryWriter w, string face, int h, int asc, int weight, byte[] widths, bool[][] g) {
        int maxw = 0;
        for (int c = 0; c < 256; c++) maxw = Math.Max(maxw, widths[c]);
        int stride = (maxw + 7) / 8;
        byte[] name = new byte[32]; Encoding.ASCII.GetBytes(face, 0, face.Length, name, 0);
        byte[] bits = new byte[256 * h * stride];
        for (int c = 0; c < 256; c++) for (int y = 0; y < h; y++) for (int x = 0; x < widths[c]; x++)
            if (g[c][y * widths[c] + x]) bits[(c * h + y) * stride + x / 8] |= (byte)(0x80 >> (x % 8));
        w.Write(name); w.Write(h); w.Write(asc); w.Write(weight); w.Write(maxw);
        w.Write(widths); w.Write(stride); w.Write(bits);
    }

    static int Fon(BinaryWriter w, string path) {
        byte[] d = File.ReadAllBytes(path);
        int ne = I32(d, 0x3C);
        if (d[ne] != 'N' || d[ne + 1] != 'E') throw new Exception("unexpected format: " + path);
        int p = ne + U16(d, ne + 0x24), shift = U16(d, p), n = 0;
        p += 2;
        while (U16(d, p) != 0) {
            int tid = U16(d, p), cnt = U16(d, p + 2);
            p += 8;
            for (int i = 0; i < cnt; i++, p += 12) {
                if (tid != 0x8008) continue;
                int f = U16(d, p) << shift;
                int ver = U16(d, f), asc = U16(d, f + 74), wt = U16(d, f + 83), h = U16(d, f + 88);
                int first = d[f + 95], last = d[f + 96], def = first + d[f + 97];
                int tbl = ver == 0x200 ? 118 : 148, ent = ver == 0x200 ? 4 : 6;
                byte[] widths = new byte[256]; bool[][] g = new bool[256][];
                for (int c = 0; c < 256; c++) {
                    int ch = c >= first && c <= last ? c : def;
                    int o = f + tbl + (ch - first) * ent;
                    int cw = U16(d, o), go = f + (ent == 4 ? U16(d, o + 2) : I32(d, o + 2));
                    widths[c] = (byte)cw; g[c] = new bool[cw * h];
                    for (int y = 0; y < h; y++) for (int x = 0; x < cw; x++)
                        g[c][y * cw + x] = (d[go + (x / 8) * h + y] >> (7 - x % 8) & 1) != 0;
                }
                Put(w, "MS Sans Serif", h, asc, wt, widths, g); n++;
            }
        }
        return n;
    }

    static void Gdi(BinaryWriter w, string face, int px, int weight) {
        const int W = 128, H = 80;
        byte[] bmi = new byte[40];
        BitConverter.GetBytes(40).CopyTo(bmi, 0); BitConverter.GetBytes(W).CopyTo(bmi, 4); BitConverter.GetBytes(-H).CopyTo(bmi, 8);
        bmi[12] = 1; bmi[14] = 32;
        IntPtr dc = CreateCompatibleDC(IntPtr.Zero), bits;
        IntPtr bmp = CreateDIBSection(dc, bmi, 0, out bits, IntPtr.Zero, 0), ob = SelectObject(dc, bmp);
        IntPtr font = CreateFontA(-px, 0, 0, 0, weight, 0, 0, 0, 0, 0, 0, 3 /* not antialiased */, 0, face), of = SelectObject(dc, font);
        StringBuilder got = new StringBuilder(64); GetTextFaceA(dc, 64, got);
        if (!string.Equals(got.ToString(), face, StringComparison.OrdinalIgnoreCase)) throw new Exception("font not installed: " + face);
        TEXTMETRIC tm; GetTextMetricsA(dc, out tm);
        SetBkMode(dc, 1); SetTextColor(dc, 0xFFFFFF);
        int[] cw = new int[256]; GetCharWidth32A(dc, 0, 255, cw);
        byte[] widths = new byte[256]; bool[][] g = new bool[256][];
        byte[] zero = new byte[W * H * 4], pix = new byte[W * H * 4];
        for (int c = 0; c < 256; c++) {
            int ch = c < 32 ? '?' : c;
            int n = Math.Max(1, Math.Min(120, cw[ch]));
            widths[c] = (byte)n; g[c] = new bool[n * tm.Height];
            Marshal.Copy(zero, 0, bits, zero.Length);
            TextOutA(dc, 0, 0, new byte[] { (byte)ch }, 1); GdiFlush();
            Marshal.Copy(bits, pix, 0, pix.Length);
            for (int y = 0; y < tm.Height; y++) for (int x = 0; x < n; x++) g[c][y * n + x] = pix[(y * W + x) * 4] > 127;
        }
        Put(w, face, tm.Height, tm.Ascent, weight, widths, g);
        SelectObject(dc, of); SelectObject(dc, ob); DeleteObject(font); DeleteObject(bmp); DeleteDC(dc);
    }

    public static int Make(string outPath) {
        string fon = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.Fonts), "sserife.fon");
        MemoryStream ms = new MemoryStream(); BinaryWriter w = new BinaryWriter(ms);
        w.Write(Encoding.ASCII.GetBytes("EVFN")); w.Write(0);
        int n = Fon(w, fon);
        for (int px = 8; px <= 40; px++) { Gdi(w, "Arial", px, 400); Gdi(w, "Arial", px, 700); n += 2; }
        w.Seek(4, SeekOrigin.Begin); w.Write(n); w.Flush();
        File.WriteAllBytes(outPath, ms.ToArray());
        return n;
    }
}
