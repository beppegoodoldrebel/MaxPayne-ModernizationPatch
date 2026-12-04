"""Heuristic: which P_Driver vtable slots do e2mfc.dll and MaxPayne.exe call?

Finds every load of P_Driver::m_initializedDriver (directly in e2mfc, through the IAT in other images), follows the
register a few instructions and reports `call [reg + off]` on its vtable. Slot = off / 4, named from the P_D3D vtable dump.

Usage: python tools/driver_calls.py <game dir> <driver.vtables.tsv>
"""
import csv
import os
import re
import struct
import sys
from collections import Counter, defaultdict

import capstone
import pefile

SYM = "?m_initializedDriver@P_Driver@@0PAV1@A"


def load(path):
    pe = pefile.PE(path)
    return pe, pe.OPTIONAL_HEADER.ImageBase, pe.get_memory_mapped_image()


def main():
    game, vt_tsv = sys.argv[1], sys.argv[2]
    names = {}
    with open(vt_tsv, encoding="utf-8") as f:
        for r in csv.DictReader(f, delimiter="\t"):
            if r["class"] == "P_D3D":
                names[int(r["slot"])] = r["name"]
    e2pe, e2base, _ = load(os.path.join(game, "e2mfc.dll"))
    var = None
    for s in e2pe.DIRECTORY_ENTRY_EXPORT.symbols:
        if s.name and s.name.decode() == SYM:
            var = e2base + s.address
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    for img in ["e2mfc.dll", "maxpayne.exe", "sndmfc.dll"]:
        pe, base, mem = load(os.path.join(game, img))
        if img == "e2mfc.dll":
            pats = [(struct.pack("<I", var), False)]
        else:
            iat = [s.address for d in getattr(pe, "DIRECTORY_ENTRY_IMPORT", []) for s in d.imports
                   if s.name and s.name.decode() == SYM]
            if not iat:
                print(f"{img}: does not import m_initializedDriver")
                continue
            pats = [(struct.pack("<I", iat[0]), True)]
        slots = Counter()
        sites = defaultdict(list)
        for pat, indirect in pats:
            i = mem.find(pat)
            while i != -1:
                # decode from the instruction that holds the operand (operand at +2 for mov r32,[m32] / +1 for mov eax)
                for back in (1, 2, 3):
                    st = base + i - back
                    ins = list(md.disasm(mem[i - back:i - back + 80], st))
                    if ins and ins[0].address == st and f"0x{struct.unpack('<I', pat)[0]:x}" in ins[0].op_str:
                        break
                else:
                    i = mem.find(pat, i + 1)
                    continue
                m = re.match(r"(e[a-z]{2}), dword ptr \[0x[0-9a-f]+\]", ins[0].op_str) if ins[0].mnemonic == "mov" else None
                if m:
                    regs = {m.group(1)}
                    deref = indirect  # through the IAT the register first holds &var
                    vt_regs = set()
                    for x in ins[1:16]:
                        op = x.op_str
                        if deref:
                            mm = re.match(r"(e[a-z]{2}), dword ptr \[(e[a-z]{2})\]$", op)
                            if x.mnemonic == "mov" and mm and mm.group(2) in regs:
                                regs = {mm.group(1)}
                                deref = False
                            continue
                        mm = re.match(r"(e[a-z]{2}), dword ptr \[(e[a-z]{2})\]$", op)
                        if x.mnemonic == "mov" and mm and mm.group(2) in regs:
                            vt_regs.add(mm.group(1))
                            continue
                        mm = re.match(r"dword ptr \[(e[a-z]{2})(?: \+ 0x([0-9a-f]+))?\]$", op)
                        if x.mnemonic == "call" and mm and mm.group(1) in vt_regs:
                            off = int(mm.group(2) or "0", 16)
                            slots[off // 4] += 1
                            sites[off // 4].append(x.address)
                            break
                        if x.mnemonic in ("ret", "jmp"):
                            break
                i = mem.find(pat, i + 1)
        print(f"== {img}: {sum(slots.values())} driver vtable calls found")
        for s, n in sorted(slots.items()):
            print(f"  slot {s:2d} x{n:3d}  {names.get(s, '?')}   e.g. {', '.join(hex(a) for a in sites[s][:3])}")


if __name__ == "__main__":
    main()
