"""Find a class in a PE through its MSVC RTTI: type descriptor, complete object locators, vtables, and the code that
references the vtables (constructors / destructors).

Usage: python tools/find_class.py <pe> <mangled type name, e.g. .?AVMaxPayne_FlyCamera@@>
"""
import struct
import sys

import capstone
import pefile


def main():
    pe = pefile.PE(sys.argv[1])
    name = sys.argv[2].encode()
    base = pe.OPTIONAL_HEADER.ImageBase
    img = pe.get_memory_mapped_image()
    i = img.find(name + b"\0")
    if i < 0:
        sys.exit("type name not found")
    td = base + i - 8
    print("type descriptor %08x" % td)
    tdb = struct.pack("<I", td)
    cols = []
    j = 0
    while True:
        j = img.find(tdb, j)
        if j < 0:
            break
        # COL: signature, offset, cdOffset, pTypeDescriptor, pClassHierarchy
        if j >= 12 and struct.unpack_from("<I", img, j - 12)[0] == 0:
            cols.append((base + j - 12, struct.unpack_from("<I", img, j - 8)[0]))
        j += 4
    vtables = []
    for col, off in cols:
        cb = struct.pack("<I", col)
        k = 0
        while True:
            k = img.find(cb, k)
            if k < 0:
                break
            vtables.append((base + k + 4, off))
            k += 4
    for vt, off in vtables:
        slots = [struct.unpack_from("<I", img, vt - base + 4 * s)[0] for s in range(12)]
        print("vtable %08x (subobject +%d): %s" % (vt, off, " ".join("%08x" % s for s in slots)))
    text = [s for s in pe.sections if s.Name.rstrip(b"\0") == b".text"][0]
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    md.skipdata = True
    code = text.get_data()
    start = base + text.VirtualAddress
    targets = {"0x%x" % vt for vt, _ in vtables}
    for ins in md.disasm(code, start):
        if ins.mnemonic == "mov" and any(t in ins.op_str for t in targets):
            print("vtable store at %08x: %s %s" % (ins.address, ins.mnemonic, ins.op_str))


if __name__ == "__main__":
    main()
