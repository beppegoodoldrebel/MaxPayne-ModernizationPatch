"""For each vtable slot body of the given driver classes, print the `ret N` sizes found by a linear scan of the body
(N = bytes of stack arguments a __thiscall callee pops: 4 per dword argument).

Usage: python tools/ret_sizes.py <class> [<class> ...]
"""
import csv
import os
import sys

import capstone
import pefile

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")


def main():
    game = os.environ.get("MAXPAYNE_DIR", r"C:\Program Files (x86)\Steam\steamapps\common\Max Payne")
    pe = pefile.PE(os.path.join(game, "e2driver", "e2_d3d8_driver_mfc.dll"))
    base = pe.OPTIONAL_HEADER.ImageBase
    mem = pe.get_memory_mapped_image()
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    with open(os.path.join(ROOT, "docs", "driver_vtables.tsv"), encoding="utf-8") as f:
        rows = [r for r in csv.DictReader(f, delimiter="\t") if r["class"] in sys.argv[1:]]
    for r in rows:
        a = int(r["target"], 16)
        if not (base <= a < base + 0x60000):
            print(f"{r['class']:22s} {r['slot']:>3s}  (e2mfc) {r['name'][:70]}")
            continue
        rets = []
        for x in md.disasm(mem[a - base:a - base + 0x2000], a):
            if x.mnemonic == "ret":
                rets.append(int(x.op_str, 16) if x.op_str else 0)
                break  # first ret of a straight-line body; good enough for a sanity check
            if x.mnemonic == "int3":
                break
        print(f"{r['class']:22s} {r['slot']:>3s}  ret {rets}  {r['name'][:70]}")


if __name__ == "__main__":
    main()
