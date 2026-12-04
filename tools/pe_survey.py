"""Survey the game's PE images: imports per DLL, exports, and strings that hint at driver loading.

Usage: python tools/pe_survey.py "<game dir>" [out_dir]
Writes out/survey/<image>.imports.tsv, <image>.exports.tsv and prints a summary.
"""
import os
import re
import sys

import pefile

IMAGES = ["maxpayne.exe", "e2mfc.dll", "rlmfc.dll", "grphmfc.dll", "sndmfc.dll", "e2driver/e2_d3d8_driver_mfc.dll"]
HINTS = re.compile(rb"(d3d|driver|e2_|\.dll|Direct3D|DirectDraw|ddraw|LoadLibrary|GetProcAddress|createDriver|DRV_)", re.I)


def ascii_strings(data, minlen=5):
    for m in re.finditer(rb"[\x20-\x7e]{%d,}" % minlen, data):
        yield m.start(), m.group()


def main():
    game = sys.argv[1]
    out = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(__file__), "..", "out", "survey")
    os.makedirs(out, exist_ok=True)
    for rel in IMAGES:
        path = os.path.join(game, rel)
        name = os.path.basename(rel)
        pe = pefile.PE(path)
        base = pe.OPTIONAL_HEADER.ImageBase
        print(f"== {name} base=0x{base:08x} entry=0x{base + pe.OPTIONAL_HEADER.AddressOfEntryPoint:08x} "
              f"sections={[s.Name.rstrip(b'\0').decode(errors='replace') for s in pe.sections]}")
        with open(os.path.join(out, name + ".imports.tsv"), "w", encoding="utf-8") as f:
            f.write("dll\tiat\tname\n")
            for d in getattr(pe, "DIRECTORY_ENTRY_IMPORT", []):
                syms = d.imports
                print(f"   import {d.dll.decode():24s} {len(syms)}")
                for s in syms:
                    nm = s.name.decode() if s.name else f"#{s.ordinal}"
                    f.write(f"{d.dll.decode()}\t0x{s.address:08x}\t{nm}\n")
        exps = getattr(pe, "DIRECTORY_ENTRY_EXPORT", None)
        with open(os.path.join(out, name + ".exports.tsv"), "w", encoding="utf-8") as f:
            f.write("ordinal\taddress\tname\n")
            if exps:
                for s in exps.symbols:
                    nm = s.name.decode() if s.name else ""
                    f.write(f"{s.ordinal}\t0x{base + s.address:08x}\t{nm}\n")
                print(f"   exports {len(exps.symbols)}")
        data = pe.__data__
        hits = []
        for off, s in ascii_strings(data):
            if HINTS.search(s) and len(s) < 120:
                hits.append(s.decode())
        uniq = sorted(set(hits))
        with open(os.path.join(out, name + ".hints.txt"), "w", encoding="utf-8") as f:
            f.write("\n".join(uniq))
        print(f"   hint strings {len(uniq)}")


if __name__ == "__main__":
    main()
