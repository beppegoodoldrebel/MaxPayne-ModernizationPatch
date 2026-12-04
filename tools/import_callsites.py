"""List the call sites of a PE's imports from a given DLL, with the instructions just before each call.

Usage: python tools/import_callsites.py <exe> <dll name> [name filter substring] [--before N]
Used to see how maxpayne.exe uses sndmfc.dll (allocation sizes before constructors, arguments, ...).
"""
import sys
import pefile
import capstone


def main():
    exe, dll = sys.argv[1], sys.argv[2].lower()
    filt = sys.argv[3] if len(sys.argv) > 3 and not sys.argv[3].startswith("--") else ""
    before = int(sys.argv[sys.argv.index("--before") + 1]) if "--before" in sys.argv else 6
    pe = pefile.PE(exe)
    base = pe.OPTIONAL_HEADER.ImageBase
    iat = {}
    for e in pe.DIRECTORY_ENTRY_IMPORT:
        if e.dll.decode().lower() != dll:
            continue
        for imp in e.imports:
            name = imp.name.decode() if imp.name else "#%d" % imp.ordinal
            if filt in name:
                iat[imp.address] = name
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    md.skipdata = True
    for s in pe.sections:
        if not (s.Characteristics & 0x20000000 or s.Name.rstrip(b"\0") == b".text"):
            continue
        code = s.get_data()
        start = base + s.VirtualAddress
        insns = list(md.disasm(code, start))
        for i, ins in enumerate(insns):
            if ins.mnemonic not in ("call", "jmp", "mov"):
                continue
            for a, name in iat.items():
                if "0x%x" % a in ins.op_str:
                    print("%08x %s" % (ins.address, name))
                    for p in insns[max(0, i - before):i + 1]:
                        print("    %08x %s %s" % (p.address, p.mnemonic, p.op_str))


if __name__ == "__main__":
    main()
