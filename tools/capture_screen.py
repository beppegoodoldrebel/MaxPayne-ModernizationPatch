"""Save the primary monitor (or the Max Payne window) to PNG files at given times, for comparing the original D3D8
driver with ours (ours can also save its own back buffer: E2_D3D11_SHOTS).

Usage: python tools/capture_screen.py <out_prefix> <t1> [t2 ...]   (seconds from now)
Uses GDI BitBlt of the desktop: works while the game is shown through DWM (Windows 10/11 fullscreen optimisations).
"""
import ctypes
import ctypes.wintypes as wt
import sys
import time
import zlib
import struct

u32 = ctypes.WinDLL("user32")
g32 = ctypes.WinDLL("gdi32")
u32.SetProcessDPIAware()


class BITMAPINFOHEADER(ctypes.Structure):
    _fields_ = [("biSize", wt.DWORD), ("biWidth", wt.LONG), ("biHeight", wt.LONG), ("biPlanes", wt.WORD),
                ("biBitCount", wt.WORD), ("biCompression", wt.DWORD), ("biSizeImage", wt.DWORD),
                ("biXPelsPerMeter", wt.LONG), ("biYPelsPerMeter", wt.LONG), ("biClrUsed", wt.DWORD),
                ("biClrImportant", wt.DWORD)]


def grab():
    w, h = u32.GetSystemMetrics(0), u32.GetSystemMetrics(1)
    sdc = u32.GetDC(0)
    mdc = g32.CreateCompatibleDC(sdc)
    bmp = g32.CreateCompatibleBitmap(sdc, w, h)
    g32.SelectObject(mdc, bmp)
    g32.BitBlt(mdc, 0, 0, w, h, sdc, 0, 0, 0x00CC0020 | 0x40000000)  # SRCCOPY | CAPTUREBLT
    bi = BITMAPINFOHEADER(ctypes.sizeof(BITMAPINFOHEADER), w, -h, 1, 32, 0, 0, 0, 0, 0, 0)
    buf = ctypes.create_string_buffer(w * h * 4)
    g32.GetDIBits(mdc, bmp, 0, h, buf, ctypes.byref(bi), 0)
    g32.DeleteObject(bmp)
    g32.DeleteDC(mdc)
    u32.ReleaseDC(0, sdc)
    return w, h, buf.raw


def save_png(path, w, h, bgra):
    rows = []
    for y in range(h):
        row = bgra[y * w * 4:(y + 1) * w * 4]
        rgb = bytearray(w * 3)
        rgb[0::3] = row[2::4]
        rgb[1::3] = row[1::4]
        rgb[2::3] = row[0::4]
        rows.append(b"\0" + bytes(rgb))
    raw = zlib.compress(b"".join(rows), 6)

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
                chunk(b"IDAT", raw) + chunk(b"IEND", b""))


def main():
    prefix, times = sys.argv[1], [float(t) for t in sys.argv[2:]]
    start = time.time()
    for t in times:
        time.sleep(max(0, start + t - time.time()))
        w, h, px = grab()
        save_png("%s_%gs.png" % (prefix, t), w, h, px)
        print("captured", t, w, h)


if __name__ == "__main__":
    main()
