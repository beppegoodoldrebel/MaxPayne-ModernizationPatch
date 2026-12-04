"""Find direct call/jmp rel32 sites and absolute dword references to an address (and its jmp thunks).

Usage: python tools/xrefs.py <image> <hex addr> [--dis N]   (--dis prints N instructions before each site)
"""
import struct
import sys

import capstone
import pefile


def main():
    pe = pefile.PE(sys.argv[1])
    base = pe.OPTIONAL_HEADER.ImageBase
    mem = pe.get_memory_mapped_image()
    target = int(sys.argv[2], 16)
    ndis = int(sys.argv[sys.argv.index("--dis") + 1]) if "--dis" in sys.argv else 0
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    # targets = the address plus every jmp-rel32 thunk that leads to it
    targets = {target}
    for o in range(len(mem) - 5):
        if mem[o] == 0xE9:
            t = (base + o + 5 + struct.unpack_from("<i", mem, o + 1)[0]) & 0xFFFFFFFF
            if t == target:
                targets.add(base + o)
    print("targets:", [hex(t) for t in sorted(targets)])
    for o in range(len(mem) - 5):
        op = mem[o]
        if op in (0xE8, 0xE9):
            t = (base + o + 5 + struct.unpack_from("<i", mem, o + 1)[0]) & 0xFFFFFFFF
            if t in targets and base + o not in targets:
                site = base + o
                print(f"{'call' if op == 0xE8 else 'jmp '} at 0x{site:08x} -> 0x{t:08x}")
                if ndis:
                    for st in range(site - ndis * 6, site):
                        ins = list(md.disasm(mem[st - base:site - base + 5], st))
                        if ins and ins[-1].address == site:
                            for x in ins[-ndis - 1:]:
                                print(f"    0x{x.address:08x} {x.mnemonic} {x.op_str}")
                            break
    needle = [struct.pack("<I", t) for t in targets]
    for n in needle:
        i = mem.find(n)
        while i != -1:
            print(f"dword ref at 0x{base + i:08x} = 0x{struct.unpack('<I', n)[0]:08x}")
            i = mem.find(n, i + 1)


if __name__ == "__main__":
    main()
