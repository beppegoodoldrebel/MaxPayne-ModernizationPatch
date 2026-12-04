"""Start MaxPayne.exe normally, wait for its start-up dialog, and print every control with its text and the items
of combo/list boxes (read-only: no clicks). Then kill the game.

Usage: python tools/read_dialog.py "<game dir>" [seconds_to_wait]
"""
import ctypes
import ctypes.wintypes as wt
import subprocess
import sys
import time

u32 = ctypes.WinDLL("user32", use_last_error=True)
WNDENUMPROC = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
u32.SendMessageW.restype = ctypes.c_ssize_t
u32.SendMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
CB_GETCOUNT, CB_GETLBTEXT, CB_GETLBTEXTLEN, CB_GETCURSEL = 0x146, 0x148, 0x149, 0x147
LB_GETCOUNT, LB_GETTEXT, LB_GETTEXTLEN = 0x18B, 0x189, 0x18A


def text(h):
    n = u32.GetWindowTextLengthW(h)
    b = ctypes.create_unicode_buffer(n + 1)
    u32.GetWindowTextW(h, b, n + 1)
    return b.value


def cls(h):
    b = ctypes.create_unicode_buffer(256)
    u32.GetClassNameW(h, b, 256)
    return b.value


def items(h, kind):
    count_m, len_m, get_m = (CB_GETCOUNT, CB_GETLBTEXTLEN, CB_GETLBTEXT) if kind == "combo" else (LB_GETCOUNT, LB_GETTEXTLEN, LB_GETTEXT)
    out = []
    for i in range(max(0, u32.SendMessageW(h, count_m, 0, 0))):
        n = u32.SendMessageW(h, len_m, i, 0)
        b = ctypes.create_unicode_buffer(max(n, 0) + 2)
        u32.SendMessageW(h, get_m, i, ctypes.addressof(b))
        out.append(b.value)
    return out


def main():
    game = sys.argv[1]
    wait = float(sys.argv[2]) if len(sys.argv) > 2 else 8
    p = subprocess.Popen([game + "\\maxpayne.exe"], cwd=game)
    time.sleep(wait)
    tops = []

    def on_top(h, _):
        pid = wt.DWORD()
        u32.GetWindowThreadProcessId(h, ctypes.byref(pid))
        if pid.value == p.pid and u32.IsWindowVisible(h):
            tops.append(h)
        return True

    u32.EnumWindows(WNDENUMPROC(on_top), 0)
    for t in tops:
        print(f"window {t:#x} [{cls(t)}] '{text(t)}'")

        def on_child(h, _):
            c = cls(h)
            line = f"   {c:12s} id={u32.GetDlgCtrlID(h):5d} '{text(h)}'"
            if c.lower() == "combobox":
                line += f"  sel={u32.SendMessageW(h, CB_GETCURSEL, 0, 0)} items={items(h, 'combo')}"
            elif c.lower() == "listbox":
                line += f"  items={items(h, 'list')}"
            print(line)
            return True

        u32.EnumChildWindows(t, WNDENUMPROC(on_child), 0)
    p.kill()


if __name__ == "__main__":
    main()
