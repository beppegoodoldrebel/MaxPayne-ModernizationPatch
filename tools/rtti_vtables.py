"""Dump MSVC RTTI classes and vtables of a PE image, naming every slot.

Slot names come from (in order): this image's exports, the import a `jmp [iat]` thunk leads to, `_purecall`.
Incremental-link thunks (`jmp rel32`) are followed to the real body.

Usage: python tools/rtti_vtables.py <image> <out.tsv> [--hier <out_hier.tsv>]
Columns: class, vtable, this_offset, slot, entry, target, name
"""
import struct
import sys

import pefile


def demangle_type(name):
    # ".?AVP_D3D@@" -> "P_D3D"; templates are kept mangled
    if name.startswith(".?AV") or name.startswith(".?AU"):
        n = name[4:]
        return n[:-2] if n.endswith("@@") else n
    return name


class Image:
    def __init__(self, path):
        self.pe = pefile.PE(path)
        self.base = self.pe.OPTIONAL_HEADER.ImageBase
        self.mem = self.pe.get_memory_mapped_image()
        self.secs = [(self.base + s.VirtualAddress, self.base + s.VirtualAddress + max(s.Misc_VirtualSize, s.SizeOfRawData),
                      s.Name.rstrip(b"\0").decode(errors="replace"), s.Characteristics) for s in self.pe.sections]
        self.exports = {}
        exp = getattr(self.pe, "DIRECTORY_ENTRY_EXPORT", None)
        if exp:
            for s in exp.symbols:
                if s.name:
                    a = self.base + s.address
                    self.exports.setdefault(a, s.name.decode())
                    self.exports.setdefault(self.follow(a), s.name.decode())
        self.iat = {}
        for d in getattr(self.pe, "DIRECTORY_ENTRY_IMPORT", []):
            for s in d.imports:
                self.iat[s.address] = f"{d.dll.decode()}!{s.name.decode() if s.name else '#%d' % s.ordinal}"

    def u32(self, va):
        o = va - self.base
        return struct.unpack_from("<I", self.mem, o)[0] if 0 <= o <= len(self.mem) - 4 else None

    def sec(self, va):
        for lo, hi, name, ch in self.secs:
            if lo <= va < hi:
                return name, ch
        return None, 0

    def is_code(self, va):
        _, ch = self.sec(va)
        return bool(ch & 0x20000000)  # IMAGE_SCN_MEM_EXECUTE

    def cstr(self, va):
        o = va - self.base
        e = self.mem.find(b"\0", o)
        return self.mem[o:e].decode(errors="replace")

    def follow(self, va, depth=8):
        """Follow jmp rel32 thunks."""
        for _ in range(depth):
            o = va - self.base
            if 0 <= o < len(self.mem) - 5 and self.mem[o] == 0xE9:
                va = (va + 5 + struct.unpack_from("<i", self.mem, o + 1)[0]) & 0xFFFFFFFF
            else:
                break
        return va

    def slot_name(self, target):
        if target in self.exports:
            return self.exports[target]
        o = target - self.base
        if 0 <= o < len(self.mem) - 6 and self.mem[o] == 0xFF and self.mem[o + 1] == 0x25:
            iat = struct.unpack_from("<I", self.mem, o + 2)[0]
            if iat in self.iat:
                return self.iat[iat]
        return ""


def find_cols(img):
    """Complete object locators: sig 0, off, cdoff, ptd -> '.?AV', pchd."""
    cols = {}
    for lo, hi, name, ch in img.secs:
        if ch & 0x20000000:
            continue
        for va in range(lo, hi - 20, 4):
            sig = img.u32(va)
            if sig != 0:
                continue
            ptd = img.u32(va + 12)
            if ptd is None or img.sec(ptd)[0] is None:
                continue
            nm_off = ptd + 8 - img.base
            if not (0 <= nm_off < len(img.mem) - 4) or img.mem[nm_off:nm_off + 3] != b".?A":
                continue
            pchd = img.u32(va + 16)
            if pchd is None or img.sec(pchd)[0] is None:
                continue
            cols[va] = (img.u32(va + 4), img.u32(va + 8), img.cstr(ptd + 8), pchd)
    return cols


def hierarchy(img, pchd):
    n = img.u32(pchd + 8)
    arr = img.u32(pchd + 12)
    out = []
    for i in range(min(n or 0, 64)):
        bcd = img.u32(arr + 4 * i)
        td = img.u32(bcd)
        out.append(demangle_type(img.cstr(td + 8)))
    return out


def main():
    path, out = sys.argv[1], sys.argv[2]
    hier_out = sys.argv[sys.argv.index("--hier") + 1] if "--hier" in sys.argv else None
    img = Image(path)
    cols = find_cols(img)
    col_set = set(cols)
    rows, hrows = [], []
    for lo, hi, name, ch in img.secs:
        if ch & 0x20000000:
            continue
        for va in range(lo, hi - 8, 4):
            c = img.u32(va)
            if c not in col_set:
                continue
            vt = va + 4
            first = img.u32(vt)
            if first is None or not img.is_code(first):
                continue
            off, cdoff, tname, pchd = cols[c]
            cls = demangle_type(tname)
            slot = 0
            while True:
                e = img.u32(vt + 4 * slot)
                if e is None or not img.is_code(e):
                    break
                if slot and (vt + 4 * slot) - 4 in col_set:
                    break
                if slot and img.u32(vt + 4 * slot - 4 + 4) in col_set:
                    pass
                t = img.follow(e)
                rows.append((cls, vt, off, slot, e, t, img.slot_name(t) or img.slot_name(e)))
                slot += 1
                # stop if the next dword is a COL pointer (start of the next vtable)
                if img.u32(vt + 4 * slot) in col_set:
                    break
            hrows.append((cls, vt, off, slot, " > ".join(hierarchy(img, pchd))))
    with open(out, "w", encoding="utf-8") as f:
        f.write("class\tvtable\tthis_offset\tslot\tentry\ttarget\tname\n")
        for r in rows:
            f.write(f"{r[0]}\t0x{r[1]:08x}\t{r[2]}\t{r[3]}\t0x{r[4]:08x}\t0x{r[5]:08x}\t{r[6]}\n")
    if hier_out:
        with open(hier_out, "w", encoding="utf-8") as f:
            f.write("class\tvtable\tthis_offset\tslots\thierarchy\n")
            for r in hrows:
                f.write(f"{r[0]}\t0x{r[1]:08x}\t{r[2]}\t{r[3]}\t{r[4]}\n")
    print(f"{path}: {len(cols)} COLs, {len(hrows)} vtables, {len(rows)} slots")


if __name__ == "__main__":
    main()
