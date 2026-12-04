"""Make an x86 import library (.lib) for one of the game's DLLs from its export table.

Exports whose demangled form has no parameter list are data (static members, vftables) and get the DATA keyword.
Usage: python tools/make_import_lib.py "<game dir>" e2mfc.dll [rlmfc.dll ...]   -> out/lib/<name>.lib
Needs MSVC (lib.exe via vcvarsall x86).
"""
import ctypes
import os
import subprocess
import sys

import pefile

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
_und = ctypes.WinDLL("dbghelp").UnDecorateSymbolName
_und.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_uint32, ctypes.c_uint32]


def demangle(n):
    b = ctypes.create_string_buffer(2048)
    return b.value.decode() if _und(n.encode(), b, 2048, 0) else n


def main():
    game = sys.argv[1]
    outdir = os.path.join(ROOT, "out", "lib")
    os.makedirs(outdir, exist_ok=True)
    cmds = []
    for dll in sys.argv[2:]:
        pe = pefile.PE(os.path.join(game, dll), fast_load=True)
        pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_EXPORT"]])
        base = os.path.splitext(dll)[0]
        deff = os.path.join(outdir, base + ".def")
        n_data = 0
        with open(deff, "w") as f:
            f.write(f"LIBRARY {dll}\nEXPORTS\n")
            for s in pe.DIRECTORY_ENTRY_EXPORT.symbols:
                if not s.name:
                    continue
                name = s.name.decode()
                dem = demangle(name)
                is_data = name.startswith("?") and "(" not in dem
                n_data += is_data
                f.write(f"    {name} @{s.ordinal}{' DATA' if is_data else ''}\n")
        print(f"{dll}: {len(pe.DIRECTORY_ENTRY_EXPORT.symbols)} exports ({n_data} data) -> {deff}")
        cmds.append(f'lib /nologo /machine:x86 /def:"{deff}" /out:"{os.path.join(outdir, base + ".lib")}"')
    bat = os.path.join(outdir, "make_libs.bat")
    with open(bat, "w") as f:
        f.write("@echo off\r\n")
        f.write('for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\\Microsoft Visual Studio\\Installer\\vswhere.exe" '
                '-latest -products * -property installationPath`) do set "VS=%%I"\r\n')
        f.write('call "%VS%\\VC\\Auxiliary\\Build\\vcvarsall.bat" x86 >nul\r\n')
        for c in cmds:
            f.write(c + " || exit /b 1\r\n")
    r = subprocess.run(["cmd", "/c", bat], capture_output=True, text=True, errors="replace")
    print(r.stdout.strip() or "lib ok", r.stderr.strip())
    sys.exit(r.returncode)


if __name__ == "__main__":
    main()
