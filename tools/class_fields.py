"""Recover C++ class field offsets from the `this`-relative memory accesses of every exported __thiscall method.

For each image, every exported (or vtable-reached) method `?m@Class@@...` with a __thiscall convention is followed
through its control flow; registers holding `this` (ecx at entry, then copies into callee-saved regs) are tracked,
and each [this + disp] access is recorded with its size and direction. Tiny getters/setters also give the field's type
from the demangled signature.

Usage: python tools/class_fields.py <game dir> <out dir>
Outputs: <out>/fields_raw.tsv (one row per access), <out>/fields.tsv (per class + offset summary),
         <out>/methods.tsv (method, demangled, address, image)
"""
import csv
import ctypes
import os
import re
import struct
import sys
from collections import defaultdict

import capstone
import pefile

IMAGES = ["e2mfc.dll", "e2driver/e2_d3d8_driver_mfc.dll", "rlmfc.dll", "grphmfc.dll", "sndmfc.dll"]

_dbghelp = ctypes.WinDLL("dbghelp")
_und = _dbghelp.UnDecorateSymbolName
_und.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_uint32, ctypes.c_uint32]


def demangle(name):
    buf = ctypes.create_string_buffer(2048)
    if _und(name.encode(), buf, 2048, 0):
        return buf.value.decode(errors="replace")
    return name


CALLEE_SAVED = {"ebx", "esi", "edi", "ebp"}
REGS = {"eax", "ebx", "ecx", "edx", "esi", "edi", "ebp", "esp"}
SIZE = {"byte": 1, "word": 2, "dword": 4, "qword": 8, "tbyte": 10, "xmmword": 16}


class Img:
    def __init__(self, path):
        self.name = os.path.basename(path).lower()
        self.pe = pefile.PE(path)
        self.base = self.pe.OPTIONAL_HEADER.ImageBase
        self.mem = self.pe.get_memory_mapped_image()
        self.md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
        self.md.detail = True
        self.text = [(self.base + s.VirtualAddress, self.base + s.VirtualAddress + s.Misc_VirtualSize)
                     for s in self.pe.sections if s.Characteristics & 0x20000000]
        self.exports = []
        exp = getattr(self.pe, "DIRECTORY_ENTRY_EXPORT", None)
        if exp:
            for s in exp.symbols:
                if s.name:
                    self.exports.append((s.name.decode(), self.follow(self.base + s.address)))
        self.func_starts = {a for _, a in self.exports}

    def in_text(self, a):
        return any(lo <= a < hi for lo, hi in self.text)

    def follow(self, a):
        for _ in range(8):
            o = a - self.base
            if 0 <= o < len(self.mem) - 5 and self.mem[o] == 0xE9:
                a = (a + 5 + struct.unpack_from("<i", self.mem, o + 1)[0]) & 0xFFFFFFFF
            else:
                break
        return a

    def insn(self, a):
        o = a - self.base
        for x in self.md.disasm(self.mem[o:o + 16], a, 1):
            return x
        return None


def walk(img, start, limit=4000):
    """DFS over the function's flow; yields (insn, this_regs) with the state on first visit."""
    seen = set()
    stack = [(start, frozenset({"ecx"}))]
    n = 0
    while stack and n < limit:
        a, regs = stack.pop()
        regs = set(regs)
        while a not in seen and n < limit:
            if not img.in_text(a):
                break
            x = img.insn(a)
            if x is None:
                break
            seen.add(a)
            n += 1
            yield x, regs
            m, op = x.mnemonic, x.op_str
            # this tracking
            mm = re.match(r"^(e[a-z]{2}), (e[a-z]{2})$", op)
            if m == "mov" and mm:
                dst, src = mm.groups()
                if src in regs:
                    regs.add(dst)
                else:
                    regs.discard(dst)
            else:
                mm = re.match(r"^(e[a-z]{2}), ", op)
                if mm and m not in ("cmp", "test", "push") and mm.group(1) in REGS:
                    regs.discard(mm.group(1))
                if m in ("pop",) and op in REGS:
                    regs.discard(op)
                if m == "xchg":
                    regs.difference_update(set(re.findall(r"e[a-z]{2}", op)))
            if m == "call":
                regs &= CALLEE_SAVED
            if m in ("ret", "retn"):
                break
            if m == "jmp":
                if x.operands and x.operands[0].type == capstone.x86.X86_OP_IMM:
                    t = x.operands[0].imm
                    if t in img.func_starts and t != start:
                        break  # tail call
                    a = t
                    continue
                break  # indirect jump (switch): stop this path
            if m.startswith("j") and x.operands and x.operands[0].type == capstone.x86.X86_OP_IMM:
                stack.append((x.operands[0].imm, frozenset(regs)))
            a = x.address + x.size


def accesses(img, start):
    out = []
    count = 0
    for x, regs in walk(img, start):
        count += 1
        for i, o in enumerate(x.operands):
            if o.type != capstone.x86.X86_OP_MEM:
                continue
            b = x.reg_name(o.mem.base) if o.mem.base else None
            if b not in regs or o.mem.index:
                continue
            disp = o.mem.disp & 0xFFFFFFFF
            if disp > 0x10000:
                continue
            kind = "lea" if x.mnemonic == "lea" else ("w" if i == 0 and x.mnemonic not in ("cmp", "test", "push", "fld", "fild", "fcom", "fcomp") else "r")
            if x.mnemonic in ("fstp", "fst", "fistp", "fist"):
                kind = "w"
            out.append((disp, o.size, kind, x.mnemonic, x.address))
    return out, count


def parse_method(name):
    """'?m@Class@@QAE...' -> (method, class, thiscall?)"""
    # ctor/dtor/operator: ??0Class@@QAE..., ??1Class@@UAE..., ??4Class@@QAE...
    m = re.match(r"^\?\?([0-9A-Z])([A-Za-z_][A-Za-z0-9_]*)@@([A-Z])([A-Z])([A-Z])", name)
    if m:
        op, cls, acc, cv, conv = m.groups()
        meth = "??" + op
    else:
        m = re.match(r"^\?([A-Za-z_][A-Za-z0-9_]*)@([A-Za-z_][A-Za-z0-9_]*)@@([A-Z])([A-Z])([A-Z])", name)
        if not m:
            return None
        meth, cls, acc, cv, conv = m.groups()
    # access codes: A/B private, I/J protected, Q/R public (non-virtual), E/F private virtual, M/N protected virtual,
    # U/V public virtual; S/K/C static -> no this. Member calling convention letter E = __thiscall.
    if acc in ("S", "K", "C", "D"):
        return None
    return meth, cls, conv == "E"


def main():
    game, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    raw = open(os.path.join(out, "fields_raw.tsv"), "w", encoding="utf-8")
    raw.write("image\tclass\toffset\tsize\tkind\tmnemonic\tinsn\tmethod\n")
    meth_f = open(os.path.join(out, "methods.tsv"), "w", encoding="utf-8")
    meth_f.write("image\tclass\tmethod\taddress\tinstructions\tdemangled\n")
    summary = defaultdict(lambda: defaultdict(lambda: {"sizes": set(), "kinds": set(), "methods": set(), "types": set()}))
    for rel in IMAGES:
        img = Img(os.path.join(game, rel))
        for name, addr in img.exports:
            p = parse_method(name)
            if not p:
                continue
            meth, cls, thiscall = p
            if not thiscall:
                continue
            dem = demangle(name)
            acc, count = accesses(img, addr)
            meth_f.write(f"{img.name}\t{cls}\t{meth}\t0x{addr:08x}\t{count}\t{dem}\n")
            for disp, size, kind, mnem, ia in acc:
                raw.write(f"{img.name}\t{cls}\t0x{disp:x}\t{size}\t{kind}\t{mnem}\t0x{ia:08x}\t{meth}\n")
                s = summary[cls][disp]
                s["sizes"].add(size)
                s["kinds"].add(kind)
                s["methods"].add(meth)
            # getter / setter typing: a short method touching one field
            fields = {d for d, _, k, _, _ in acc if k != "lea"}
            if count <= 6 and len(fields) == 1:
                d = next(iter(fields))
                mm = re.match(r"^(?:public|protected|private): (?:virtual )?(.+?) __thiscall", dem)
                if meth.startswith("get") or meth.startswith("is") or meth.startswith("has"):
                    if mm:
                        summary[cls][d]["types"].add(f"{mm.group(1).strip()} ({meth})")
                elif meth.startswith("set"):
                    am = re.search(r"\((.*)\)", dem)
                    if am and "," not in am.group(1):
                        summary[cls][d]["types"].add(f"{am.group(1).strip()} ({meth})")
    raw.close()
    meth_f.close()
    with open(os.path.join(out, "fields.tsv"), "w", encoding="utf-8") as f:
        f.write("class\toffset\tsizes\tkinds\ttypes\tmethods\n")
        for cls in sorted(summary):
            for d in sorted(summary[cls]):
                s = summary[cls][d]
                ms = sorted(s["methods"])
                f.write(f"{cls}\t0x{d:x}\t{','.join(map(str, sorted(s['sizes'])))}\t{''.join(sorted(s['kinds']))}\t"
                        f"{'; '.join(sorted(s['types']))}\t{', '.join(ms[:8])}{' ...' if len(ms) > 8 else ''}\n")
    print(f"classes: {len(summary)}, fields: {sum(len(v) for v in summary.values())}")


if __name__ == "__main__":
    main()
