"""Typed field accesses from Ghidra's decompiled C (ghidra/export/<image>/all.c).

Ghidra types parameters and some locals from the demangled signatures (`P_Map *param_1`, `P_D3D *this`) but has no
struct layout for them, so their fields show up as `*(int *)(param_1 + 0x8c)` or `pPVar5[0x1c]`. This collects every
such access on a variable declared as `<Class> *`, with the cast type.

Usage: python tools/decomp_fields.py <out.tsv> ghidra/export/e2mfc ghidra/export/driver ...
Columns: class, offset, type, image, function, count
"""
import os
import re
import sys
from collections import defaultdict

FUNC = re.compile(r"^// ==== (.+?) @ ([0-9a-f]+) ====$")
DECL = re.compile(r"^\s*(?:const )?([A-Z][A-Za-z0-9_]*) \*+\s*([A-Za-z_][A-Za-z0-9_]*)(?:\s*\[[^\]]*\])?;")
SIG_PARAM = re.compile(r"([A-Z][A-Za-z0-9_]*) \*([A-Za-z_][A-Za-z0-9_]*)")
CAST = re.compile(r"\*\(([A-Za-z_][A-Za-z0-9_ ]*?\s*\*+)\)\s*\(\s*([A-Za-z_][A-Za-z0-9_]*)\s*\+\s*(0x[0-9a-f]+|\d+)\s*\)")
INDEX = re.compile(r"\b([A-Za-z_][A-Za-z0-9_]*)\[(0x[0-9a-f]+|\d+)\]")
ADDR = re.compile(r"\(\s*([A-Za-z_][A-Za-z0-9_]*)\s*\+\s*(0x[0-9a-f]+|\d+)\s*\)")

SKIP_TYPES = {"undefined", "undefined1", "undefined2", "undefined4", "undefined8", "byte", "char", "int", "uint",
              "short", "ushort", "float", "double", "bool", "void", "code", "long", "ulong", "dword", "word"}


def main():
    out = sys.argv[1]
    stats = defaultdict(lambda: defaultdict(int))
    funcs = defaultdict(set)
    for d in sys.argv[2:]:
        img = os.path.basename(d.rstrip("/\\"))
        fname = None
        types = {}
        with open(os.path.join(d, "all.c"), encoding="utf-8", errors="replace") as f:
            for line in f:
                m = FUNC.match(line)
                if m:
                    fname, types = m.group(1), {}
                    continue
                if fname is None:
                    continue
                if "__thiscall" in line or "__cdecl" in line or "__stdcall" in line or "__fastcall" in line:
                    if "(" in line and not line.strip().startswith("/*"):
                        for t, v in SIG_PARAM.findall(line):
                            if t not in SKIP_TYPES:
                                types[v] = t
                m = DECL.match(line)
                if m and m.group(1) not in SKIP_TYPES and not m.group(1).startswith("undefined"):
                    types[m.group(2)] = m.group(1)
                if not types:
                    continue
                for ctype, var, off in CAST.findall(line):
                    if var in types:
                        o = int(off, 0)
                        key = (types[var], o, ctype.replace(" ", ""))
                        stats[key][img] += 1
                        funcs[key].add(fname)
                for var, off in INDEX.findall(line):
                    if var in types:
                        o = int(off, 0)
                        key = (types[var], o, "byte[]")
                        stats[key][img] += 1
                        funcs[key].add(fname)
    with open(out, "w", encoding="utf-8") as f:
        f.write("class\toffset\ttype\timages\tcount\tfunctions\n")
        for (cls, o, t) in sorted(stats):
            imgs = stats[(cls, o, t)]
            fs = sorted(funcs[(cls, o, t)])
            f.write(f"{cls}\t0x{o:x}\t{t}\t{','.join(sorted(imgs))}\t{sum(imgs.values())}\t"
                    f"{', '.join(fs[:6])}{' ...' if len(fs) > 6 else ''}\n")
    print(f"{len(stats)} typed accesses in {len({k[0] for k in stats})} classes -> {out}")


if __name__ == "__main__":
    main()
