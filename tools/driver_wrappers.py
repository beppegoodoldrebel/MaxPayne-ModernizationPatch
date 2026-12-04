"""Map every exported P_Driver::* method of e2mfc.dll to the driver vtable slots it calls.

Usage: python tools/driver_wrappers.py <game dir> <driver.vtables.tsv>
"""
import csv
import os
import re
import struct
import sys

import capstone
import pefile


def main():
    game, vt_tsv = sys.argv[1], sys.argv[2]
    with open(vt_tsv, encoding="utf-8") as f:
        names = {int(r["slot"]): r["name"].split("@")[0].lstrip("?")
                 for r in csv.DictReader(f, delimiter="\t") if r["class"] == "P_D3D"}
    pe = pefile.PE(os.path.join(game, "e2mfc.dll"))
    base = pe.OPTIONAL_HEADER.ImageBase
    m = pe.get_memory_mapped_image()
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)

    def follow(a):
        while m[a - base] == 0xE9:
            a = (a + 5 + struct.unpack_from("<i", m, a - base + 1)[0]) & 0xFFFFFFFF
        return a

    used = set()
    for s in pe.DIRECTORY_ENTRY_EXPORT.symbols:
        if not s.name:
            continue
        n = s.name.decode()
        if "@P_Driver@@" not in n or n.startswith("??_"):
            continue
        a = follow(base + s.address)
        calls = set()
        for x in md.disasm(m[a - base:a - base + 0x600], a):
            mm = re.match(r"dword ptr \[e[a-z]{2} \+ 0x([0-9a-f]+)\]$", x.op_str)
            if x.mnemonic == "call" and mm and int(mm.group(1), 16) // 4 in names:
                sl = int(mm.group(1), 16) // 4
                calls.add(f"{sl}:{names[sl]}")
                used.add(sl)
            if x.mnemonic == "ret":
                break
        if calls:
            print(f"0x{a:08x} {n.split('@')[0].lstrip('?')} -> {sorted(calls)}")
    print("never reached from wrappers:", [f"{k}:{v}" for k, v in sorted(names.items()) if k not in used])


if __name__ == "__main__":
    main()
