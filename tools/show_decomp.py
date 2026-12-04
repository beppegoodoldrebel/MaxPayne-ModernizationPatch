"""Print Ghidra's decompiled C for driver/e2mfc exports, following the incremental-link jmp thunk to the body.

Usage: python tools/show_decomp.py <driver|e2mfc> <regex on mangled export name> [max_chars]
Strips the runtimeVerbose / getDevice logging lines that drown the real code.
"""
import os
import re
import struct
import sys

import pefile

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
GAME = os.environ.get("MAXPAYNE_DIR", r"C:\Program Files (x86)\Steam\steamapps\common\Max Payne")
IMG = {"driver": os.path.join(GAME, "e2driver", "e2_d3d8_driver_mfc.dll"),
       "e2mfc": os.path.join(GAME, "e2mfc.dll")}
NOISE = re.compile(r"^\s*(pPVar\d+ = (P_Driver::)?getDevice\(\);|P_Device::runtimeVerbose\([^;]*;|pcVar\d+ = \(char \*\)\(\*pcVar\d+\)\([^;]*;)\s*$")


def main():
    which, pat = sys.argv[1], re.compile(sys.argv[2])
    limit = int(sys.argv[3]) if len(sys.argv) > 3 else 6000
    pe = pefile.PE(IMG[which])
    base = pe.OPTIONAL_HEADER.ImageBase
    mem = pe.get_memory_mapped_image()
    funcs = os.path.join(ROOT, "ghidra", "export", which, "functions")
    files = {f[:8]: f for f in os.listdir(funcs)}
    for s in pe.DIRECTORY_ENTRY_EXPORT.symbols:
        if not s.name or not pat.search(s.name.decode()):
            continue
        a = base + s.address
        for _ in range(4):
            o = a - base
            if mem[o] == 0xE9:
                a = (a + 5 + struct.unpack_from("<i", mem, o + 1)[0]) & 0xFFFFFFFF
            else:
                break
        f = files.get(f"{a:08x}")
        print(f"######## {s.name.decode()}  body 0x{a:08x}  {f}")
        if f:
            text = open(os.path.join(funcs, f), encoding="utf-8", errors="replace").read()
            lines = [l for l in text.splitlines() if l.strip() and not NOISE.match(l)]
            out = "\n".join(lines)
            print(out[:limit] + ("\n... (cut)" if len(out) > limit else ""))


if __name__ == "__main__":
    main()
