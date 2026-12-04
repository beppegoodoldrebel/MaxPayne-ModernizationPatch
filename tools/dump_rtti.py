"""Dump the MSVC RTTI of a vtable in a PE: complete object locator, class hierarchy and base class array.

Usage: python tools/dump_rtti.py <pe> <vtable va> [<vtable va> ...]
"""
import struct
import sys
import pefile


def main():
    pe = pefile.PE(sys.argv[1])
    base = pe.OPTIONAL_HEADER.ImageBase
    img = pe.get_memory_mapped_image()

    def u32(va):
        return struct.unpack_from("<I", img, va - base)[0]

    def tdname(td):
        s = img[td - base + 8:td - base + 200]
        return s[:s.index(b"\0")].decode()

    for arg in sys.argv[2:]:
        vt = int(arg, 16)
        col = u32(vt - 4)
        sig, off, cdoff, td, chd = struct.unpack_from("<5I", img, col - base)
        print("vtable %08x COL %08x offset %d cdOffset %d type %s" % (vt, col, off, cdoff, tdname(td)))
        csig, attr, nb, bca = struct.unpack_from("<4I", img, chd - base)
        print("  hierarchy attributes %d bases %d" % (attr, nb))
        for i in range(nb):
            bcd = u32(bca + 4 * i)
            btd, ncont, mdisp, pdisp, vdisp, battr = struct.unpack_from("<6I", img, bcd - base)
            print("   %-28s contained %d mdisp %d pdisp %d vdisp %d attr %d" %
                  (tdname(btd), ncont, mdisp, pdisp if pdisp < 0x80000000 else pdisp - 2**32, vdisp, battr))


if __name__ == "__main__":
    main()
