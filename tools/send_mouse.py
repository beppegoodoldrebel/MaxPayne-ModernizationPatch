"""Move the mouse (relative, as DirectInput sees it) after a delay: python tools/send_mouse.py <delay_s> <dx> <dy> [steps]
The move is split in `steps` (default 20) events 15 ms apart."""
import ctypes
import ctypes.wintypes as wt
import sys
import time

u32 = ctypes.WinDLL("user32", use_last_error=True)
INPUT_MOUSE, MOUSEEVENTF_MOVE = 0, 0x1


class MOUSEINPUT(ctypes.Structure):
    _fields_ = [("dx", wt.LONG), ("dy", wt.LONG), ("mouseData", wt.DWORD), ("dwFlags", wt.DWORD),
                ("time", wt.DWORD), ("dwExtraInfo", ctypes.c_size_t)]


class INPUT(ctypes.Structure):
    class _U(ctypes.Union):
        _fields_ = [("mi", MOUSEINPUT), ("pad", ctypes.c_byte * 32)]
    _anonymous_ = ("u",)
    _fields_ = [("type", wt.DWORD), ("u", _U)]


def main():
    delay, dx, dy = float(sys.argv[1]), int(sys.argv[2]), int(sys.argv[3])
    steps = int(sys.argv[4]) if len(sys.argv) > 4 else 20
    time.sleep(delay)
    for _ in range(steps):
        i = INPUT(type=INPUT_MOUSE)
        i.mi = MOUSEINPUT(dx // steps, dy // steps, 0, MOUSEEVENTF_MOVE, 0, 0)
        u32.SendInput(1, ctypes.byref(i), ctypes.sizeof(INPUT))
        time.sleep(0.015)
    print("moved", dx, dy)


if __name__ == "__main__":
    main()
