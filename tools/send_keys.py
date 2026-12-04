"""Send key presses (hardware scan codes, which DirectInput sees) to the running Max Payne window.

Usage: python tools/send_keys.py <delay_s> <scancode_hex>[,<hold_ms>] ...   e.g. 25 1c   (Enter after 25 s)
Scan codes: 1c Enter, 01 Esc, 11 W, 1f S, 1e A, 20 D, 39 Space, 2a LShift.
"""
import ctypes
import ctypes.wintypes as wt
import sys
import time

u32 = ctypes.WinDLL("user32", use_last_error=True)
KEYEVENTF_SCANCODE, KEYEVENTF_KEYUP, INPUT_KEYBOARD = 0x8, 0x2, 1


class KEYBDINPUT(ctypes.Structure):
    _fields_ = [("wVk", wt.WORD), ("wScan", wt.WORD), ("dwFlags", wt.DWORD), ("time", wt.DWORD),
                ("dwExtraInfo", ctypes.c_size_t)]


class INPUT(ctypes.Structure):
    class _U(ctypes.Union):
        _fields_ = [("ki", KEYBDINPUT), ("pad", ctypes.c_byte * 32)]
    _fields_ = [("type", wt.DWORD), ("u", _U)]


def key(scan, up):
    i = INPUT(type=INPUT_KEYBOARD)
    i.u.ki = KEYBDINPUT(0, scan, KEYEVENTF_SCANCODE | (KEYEVENTF_KEYUP if up else 0), 0, 0)
    u32.SendInput(1, ctypes.byref(i), ctypes.sizeof(i))


def main():
    time.sleep(float(sys.argv[1]))
    hwnd = u32.FindWindowW(None, "Max Payne")
    if hwnd:
        u32.SetForegroundWindow(hwnd)
        time.sleep(0.3)
    for k in sys.argv[2:]:
        scan, _, hold = k.partition(",")
        key(int(scan, 16), False)
        time.sleep(int(hold or 80) / 1000)
        key(int(scan, 16), True)
        time.sleep(0.3)
    print("sent", sys.argv[2:], "window", hex(hwnd or 0))


if __name__ == "__main__":
    main()
