"""PE image model for the static recompiler.

Loads a PE, rebases it to a chosen guest base (applying .reloc), and exposes
the mapped image bytes, code ranges, relocation sites, exports and imports.
The guest address space is flat 32-bit; images live at their (re)based VAs.
"""
import struct
import pefile


class Image:
    def __init__(self, path, name, base=None):
        self.path = path
        self.name = name.upper()
        pe = pefile.PE(path)
        self.pe = pe
        self.orig_base = pe.OPTIONAL_HEADER.ImageBase
        self.base = base if base is not None else self.orig_base
        self.size = pe.OPTIONAL_HEADER.SizeOfImage
        delta = self.base - self.orig_base
        mem = bytearray(self.size)
        mem[:pe.OPTIONAL_HEADER.SizeOfHeaders] = pe.__data__[:pe.OPTIONAL_HEADER.SizeOfHeaders]
        self.sections = []
        for s in pe.sections:
            raw = s.get_data()
            vsz = max(s.Misc_VirtualSize, 0) or s.SizeOfRawData
            n = min(len(raw), vsz) if s.Misc_VirtualSize else len(raw)
            mem[s.VirtualAddress:s.VirtualAddress + n] = raw[:n]
            self.sections.append((s.Name.rstrip(b'\0').decode('latin1'), self.base + s.VirtualAddress,
                                  vsz, s.Characteristics))
        # relocations
        self.relocs = []  # VAs (rebased) of 32-bit absolute pointers
        if hasattr(pe, 'DIRECTORY_ENTRY_BASERELOC'):
            for blk in pe.DIRECTORY_ENTRY_BASERELOC:
                for e in blk.entries:
                    if e.type == 3:  # HIGHLOW
                        rva = e.rva
                        v = struct.unpack_from('<I', mem, rva)[0]
                        if delta:
                            struct.pack_into('<I', mem, rva, (v + delta) & 0xFFFFFFFF)
                        self.relocs.append(self.base + rva)
        self.relocset = set(self.relocs)
        self.mem = mem
        self.entry = self.base + pe.OPTIONAL_HEADER.AddressOfEntryPoint if pe.OPTIONAL_HEADER.AddressOfEntryPoint else None
        # exports
        self.exports_ord = {}
        self.exports_name = {}
        if hasattr(pe, 'DIRECTORY_ENTRY_EXPORT'):
            for e in pe.DIRECTORY_ENTRY_EXPORT.symbols:
                if e.forwarder:
                    continue
                va = self.base + e.address
                self.exports_ord[e.ordinal] = va
                if e.name:
                    self.exports_name[e.name.decode()] = va
        # imports: iat VA -> (dll, name or None, ordinal or None)
        self.imports = {}
        if hasattr(pe, 'DIRECTORY_ENTRY_IMPORT'):
            for d in pe.DIRECTORY_ENTRY_IMPORT:
                for i in d.imports:
                    iat = i.address - self.orig_base + self.base
                    self.imports[iat] = (d.dll.decode().upper(), i.name.decode() if i.name else None, i.ordinal)

    def contains(self, va):
        return self.base <= va < self.base + self.size

    def is_code(self, va):
        for n, a, sz, ch in self.sections:
            if a <= va < a + sz and (ch & 0x20000000):  # MEM_EXECUTE
                return True
        return False

    def code_ranges(self):
        return [(a, a + sz) for n, a, sz, ch in self.sections if ch & 0x20000000]

    def u32(self, va):
        return struct.unpack_from('<I', self.mem, va - self.base)[0]

    def u8(self, va):
        return self.mem[va - self.base]

    def bytes_at(self, va, n):
        o = va - self.base
        return bytes(self.mem[o:o + n])
