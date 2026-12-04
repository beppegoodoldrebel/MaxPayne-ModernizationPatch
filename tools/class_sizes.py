"""Recover class sizes from `operator new(size)` + constructor call sites, in every game image.

Pattern (MSVC6): push SIZE; call <operator new>; ... mov ecx, eax / mov ecx, reg; ... call ??0Class@@...
A constructor is recognised by name: an export of the same image, or an import (call [iat]).
Also records sizes passed to `??2@YAPAXI@Z` right before a vtable store `mov dword ptr [eax], <vtable>` (inlined ctors).

Usage: python tools/class_sizes.py <game dir> <out.tsv> [<rtti classes.tsv> ...]
"""
import csv
import os
import re
import struct
import sys
from collections import Counter, defaultdict

import capstone
import pefile

IMAGES = ["maxpayne.exe", "e2mfc.dll", "e2driver/e2_d3d8_driver_mfc.dll", "rlmfc.dll", "grphmfc.dll", "sndmfc.dll"]


def main():
    game, out = sys.argv[1], sys.argv[2]
    vtables = {}  # (image, vtable va) -> class
    for tsv in sys.argv[3:]:
        img = "e2_d3d8_driver_mfc.dll" if "driver" in os.path.basename(tsv) else "e2mfc.dll"
        with open(tsv, encoding="utf-8") as f:
            for r in csv.DictReader(f, delimiter="\t"):
                vtables[(img, int(r["vtable"], 16))] = r["class"]
    sizes = defaultdict(Counter)
    sites = defaultdict(list)
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    for rel in IMAGES:
        pe = pefile.PE(os.path.join(game, rel))
        name = os.path.basename(rel).lower()
        base = pe.OPTIONAL_HEADER.ImageBase
        mem = pe.get_memory_mapped_image()

        def follow(a):
            for _ in range(8):
                o = a - base
                if 0 <= o < len(mem) - 5 and mem[o] == 0xE9:
                    a = (a + 5 + struct.unpack_from("<i", mem, o + 1)[0]) & 0xFFFFFFFF
                else:
                    break
            return a

        names = {}
        exp = getattr(pe, "DIRECTORY_ENTRY_EXPORT", None)
        if exp:
            for s in exp.symbols:
                if s.name:
                    a = base + s.address
                    names[a] = s.name.decode()
                    names[follow(a)] = s.name.decode()
        iat = {}
        for d in getattr(pe, "DIRECTORY_ENTRY_IMPORT", []):
            for s in d.imports:
                if s.name:
                    iat[s.address] = s.name.decode()

        def target_name(x):
            if x.mnemonic != "call":
                return None
            m = re.match(r"^dword ptr \[0x([0-9a-f]+)\]$", x.op_str)
            if m:
                return iat.get(int(m.group(1), 16))
            m = re.match(r"^0x([0-9a-f]+)$", x.op_str)
            if m:
                t = int(m.group(1), 16)
                return names.get(t) or names.get(follow(t))
            return None

        for s in pe.sections:
            if not s.Characteristics & 0x20000000:
                continue
            lo = s.VirtualAddress
            code = mem[lo:lo + s.Misc_VirtualSize]
            window = []

            def sweep():
                # capstone stops at the first undecodable byte (data in .text): resume one byte later
                off = 0
                while off < len(code):
                    last = None
                    for y in md.disasm(code[off:], base + lo + off):
                        last = y
                        yield y
                    off = (last.address + last.size - base - lo) if last else off + 1
                    if last:
                        continue
            for x in sweep():
                window.append(x)
                if len(window) > 14:
                    window.pop(0)
                tn = target_name(x)
                cls = None
                if tn and tn.startswith("??0"):
                    m = re.match(r"^\?\?0([A-Za-z_][A-Za-z0-9_]*)@@", tn)
                    cls = m.group(1) if m else None
                m = re.match(r"^dword ptr \[(e[a-z]{2})\], 0x([0-9a-f]+)$", x.op_str)
                if x.mnemonic == "mov" and m and (name, int(m.group(2), 16)) in vtables:
                    cls = vtables[(name, int(m.group(2), 16))] + " (inlined ctor)"
                if not cls:
                    continue
                # look back: push imm ; call <new> (any call right after a push imm, before this ctor)
                found = False
                for i in range(len(window) - 2, 0, -1):
                    z = window[i]
                    if z.mnemonic != "call":
                        continue
                    # the size push may sit up to 3 instructions before the call (mov edi, ecx in between)
                    pushes = [y for y in window[max(0, i - 3):i]
                              if y.mnemonic == "push" and re.match(r"^0x[0-9a-f]+$|^\d+$", y.op_str)]
                    zn = target_name(z) or ""
                    if pushes and not zn.startswith("??0") and (not zn or zn.startswith("??2")
                                                                 or "alloc" in zn.lower() or "new" in zn.lower()):
                        y = pushes[-1]
                        size = int(y.op_str, 16) if y.op_str.startswith("0x") else int(y.op_str)
                        if 4 <= size <= 0x100000:
                            sizes[cls][size] += 1
                            sites[cls].append(f"{name}:0x{x.address:08x}")
                        found = True
                        break
                    if zn.startswith("??0"):
                        break  # an earlier ctor (base or member): this one is not the allocation's first
                if found:
                    continue
                    if z.mnemonic == "call" and i < len(window) - 1:
                        zn = target_name(z) or ""
                        if zn.startswith("??0"):
                            break  # another ctor in between
    with open(out, "w", encoding="utf-8") as f:
        f.write("class\tsize\tseen\tother_sizes\texample_sites\n")
        for cls in sorted(sizes):
            (sz, n), *rest = sizes[cls].most_common()
            f.write(f"{cls}\t0x{sz:x}\t{n}\t{','.join(f'0x{s:x}x{c}' for s, c in rest)}\t{' '.join(sites[cls][:3])}\n")
    print(f"{len(sizes)} classes with a size")


if __name__ == "__main__":
    main()
