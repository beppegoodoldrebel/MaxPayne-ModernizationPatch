"""Extract the first icon group of a Windows .exe into a .ico file (Windows only: uses the Win32 resource API).

Usage: python -I tools/extract_exe_icon.py <exe> <out.ico>

tools/build_launcher.bat runs it on the player's own MaxPayne.exe so MaxPayneLauncher.exe can carry the game's icon
without the icon being part of this project's sources. Exit code 0 = written, 1 = no icon / not readable.
"""
import ctypes
import struct
import sys
from ctypes import wintypes

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.LoadLibraryExW.restype = wintypes.HMODULE
k32.LoadLibraryExW.argtypes = [wintypes.LPCWSTR, wintypes.HANDLE, wintypes.DWORD]
k32.FindResourceW.restype = wintypes.HRSRC
k32.FindResourceW.argtypes = [wintypes.HMODULE, wintypes.LPVOID, wintypes.LPVOID]
k32.LoadResource.restype = wintypes.HGLOBAL
k32.LoadResource.argtypes = [wintypes.HMODULE, wintypes.HRSRC]
k32.LockResource.restype = wintypes.LPVOID
k32.LockResource.argtypes = [wintypes.HGLOBAL]
k32.SizeofResource.restype = wintypes.DWORD
k32.SizeofResource.argtypes = [wintypes.HMODULE, wintypes.HRSRC]
ENUMPROC = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HMODULE, wintypes.LPVOID, wintypes.LPVOID, ctypes.c_void_p)
k32.EnumResourceNamesW.argtypes = [wintypes.HMODULE, wintypes.LPVOID, ENUMPROC, ctypes.c_void_p]
k32.FreeLibrary.argtypes = [wintypes.HMODULE]

LOAD_AS_DATA = 0x2 | 0x20  # LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE
RT_ICON, RT_GROUP_ICON = 3, 14


def resource(mod, kind, name):
    h = k32.FindResourceW(mod, name, ctypes.c_void_p(kind))
    if not h:
        return None
    size = k32.SizeofResource(mod, h)
    ptr = k32.LockResource(k32.LoadResource(mod, h))
    return ctypes.string_at(ptr, size) if ptr else None


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 1
    mod = k32.LoadLibraryExW(sys.argv[1], None, LOAD_AS_DATA)
    if not mod:
        print("extract_exe_icon: cannot open", sys.argv[1])
        return 1
    try:
        names = []  # the first RT_GROUP_ICON name (an integer id or a string pointer, kept as given)

        def found(m, kind, name, param):
            names.append(name)
            return False  # stop at the first one

        k32.EnumResourceNamesW(mod, ctypes.c_void_p(RT_GROUP_ICON), ENUMPROC(found), None)
        group = resource(mod, RT_GROUP_ICON, names[0]) if names else None
        if not group:
            print("extract_exe_icon: no icon in", sys.argv[1])
            return 1
        # GRPICONDIR: reserved, type, count; then count x GRPICONDIRENTRY (14 bytes: the .ico entry's first 12
        # bytes, then a 2-byte RT_ICON id instead of the .ico's 4-byte file offset)
        _, typ, count = struct.unpack_from("<HHH", group, 0)
        images = []
        for i in range(count):
            entry = group[6 + i * 14: 6 + i * 14 + 14]
            icon_id = struct.unpack_from("<H", entry, 12)[0]
            data = resource(mod, RT_ICON, ctypes.c_void_p(icon_id))
            if data:
                images.append((entry[:8], data))  # width, height, colours, reserved, planes, bit count
        if not images:
            print("extract_exe_icon: icon images missing in", sys.argv[1])
            return 1
        out = bytearray(struct.pack("<HHH", 0, 1, len(images)))
        offset = 6 + 16 * len(images)
        for head, data in images:
            out += head + struct.pack("<II", len(data), offset)
            offset += len(data)
        for _, data in images:
            out += data
        with open(sys.argv[2], "wb") as f:
            f.write(out)
        print("extract_exe_icon: %d images -> %s" % (len(images), sys.argv[2]))
        return 0
    finally:
        k32.FreeLibrary(mod)


if __name__ == "__main__":
    sys.exit(main())
