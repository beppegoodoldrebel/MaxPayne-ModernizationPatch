"""Write rlmfc.dll with the community CPU-check fix, made from the game's own rlmfc.dll (v1.05).

Usage: python tools/patch_rlmfc.py <game's rlmfc.dll> <out rlmfc.dll>

The original masks the CPUID family to 4 bits (`and eax, 0Fh` at file offset 0x256ED); on modern CPUs the game then
fails at start. The fix replaces those 3 bytes with NOPs. An already fixed file is copied as it is; anything else
is refused, so no other version is ever touched.
"""
import hashlib
import sys

OFFSET = 0x256ED
ORIGINAL = bytes([0x83, 0xE0, 0x0F])  # and eax, 0Fh
FIXED = bytes([0x90, 0x90, 0x90])
SIZE = 282624
FIXED_MD5 = "582bfbe2c8462d84313766c7302f1195"


def main():
    src, out = sys.argv[1], sys.argv[2]
    data = bytearray(open(src, "rb").read())
    if len(data) != SIZE:
        sys.exit(f"patch_rlmfc: {src} is not rlmfc.dll v1.05 ({len(data)} bytes)")
    here = bytes(data[OFFSET:OFFSET + 3])
    if here == ORIGINAL:
        data[OFFSET:OFFSET + 3] = FIXED
    elif here != FIXED:
        sys.exit(f"patch_rlmfc: unexpected bytes {here.hex()} at 0x{OFFSET:X}")
    md5 = hashlib.md5(data).hexdigest()
    if md5 != FIXED_MD5:
        sys.exit(f"patch_rlmfc: result {md5} is not the known fixed rlmfc.dll")
    open(out, "wb").write(data)
    print(f"patch_rlmfc: {out} ({'fixed now' if here == ORIGINAL else 'already fixed'})")


if __name__ == "__main__":
    main()
