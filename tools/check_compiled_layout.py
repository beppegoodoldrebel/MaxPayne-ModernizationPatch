"""Compare the layout MSVC compiles from include/e2/e2mfc_draft.h with the game's real vtables and sizes.

Runs cl /d1reportAllClassLayout on src/layout_check/layout_check.cpp (x86) and checks, per class of the draft:
- vtable slot count == the RTTI vtable of e2mfc.dll (out/rtti/e2mfc.vtables.tsv);
- for each slot, the compiled method name == the name the generator chose (no reordering by the compiler);
- sizeof == the size from new sites when one is known.

Usage: python tools/check_compiled_layout.py
"""
import csv
import os
import re
import subprocess
import sys
from collections import defaultdict

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")


def compile_report():
    bat = os.path.join(ROOT, "out", "build", "layout_report.bat")
    os.makedirs(os.path.dirname(bat), exist_ok=True)
    with open(bat, "w") as f:
        f.write("@echo off\r\n")
        f.write('for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\\Microsoft Visual Studio\\Installer\\vswhere.exe" '
                '-latest -products * -property installationPath`) do set "VS=%%I"\r\n')
        f.write('call "%VS%\\VC\\Auxiliary\\Build\\vcvarsall.bat" x86 >nul\r\n')
        f.write(f'cl /nologo /c /std:c++17 /d1reportAllClassLayout /I "{ROOT}\\include" '
                f'/Fo"{ROOT}\\out\\build\\\\" "{ROOT}\\src\\layout_check\\layout_check.cpp"\r\n')
    return subprocess.run(["cmd", "/c", bat], capture_output=True, text=True, errors="replace").stdout


def parse(report):
    sizes, vt = {}, defaultdict(dict)
    cur_vt = None
    for line in report.splitlines():
        m = re.match(r"^class (\w+)\s+size\((\d+)\):", line)
        if m:
            sizes[m.group(1)] = int(m.group(2))
            cur_vt = None
            continue
        m = re.match(r"^(\w+)::\$vftable@:", line)
        if m:
            cur_vt = m.group(1)
            continue
        if cur_vt:
            m = re.match(r"^\s*(\d+)\s*\|\s*&(.+)$", line)
            if m:
                vt[cur_vt][int(m.group(1))] = m.group(2).strip()
            elif not line.strip():
                cur_vt = None
    return sizes, vt


def main():
    report = compile_report()
    with open(os.path.join(ROOT, "out", "build", "layout_report.txt"), "w", encoding="utf-8") as f:
        f.write(report)
    sizes, vt = parse(report)
    real = defaultdict(int)
    with open(os.path.join(ROOT, "out", "rtti", "e2mfc.vtables.tsv"), encoding="utf-8") as f:
        for r in csv.DictReader(f, delimiter="\t"):
            if r["this_offset"] == "0":
                real[r["class"]] = max(real[r["class"]], int(r["slot"]) + 1)
    known = {}
    with open(os.path.join(ROOT, "out", "layout", "sizes.tsv"), encoding="utf-8") as f:
        for r in csv.DictReader(f, delimiter="\t"):
            if not r["other_sizes"]:
                known[r["class"]] = int(r["size"], 16)
    header = open(os.path.join(ROOT, "include", "e2", "e2mfc_draft.h"), encoding="utf-8").read()
    classes = [c for c in re.findall(r"^class (\w+)(?: : public \w+)? \{ public:(?!.*// stub)", header, re.M)]
    bad = 0
    for c in classes:
        # slot comments as the generator wrote them: /* N */ ... name(
        chosen = {}
        start = re.search(rf"^class {c}(?: : public \w+)? \{{ public:", header, re.M).end()
        block = header[start:].split("\n};", 1)[0]
        for s, name in re.findall(r"/\*\s*(\d+) \*/ virtual (?:[^(]*?[ *&])?(~?\w+)\(", block):
            chosen[int(s)] = name
        compiled = vt.get(c, {})
        n_real = real.get(c, 0)
        issues = []
        if n_real and len(compiled) != n_real:
            issues.append(f"slots compiled {len(compiled)} != real {n_real}")
        for s, name in chosen.items():
            got = compiled.get(s, "")
            if name.startswith("~"):
                ok = "{dtor}" in got or "dtor" in got
            else:
                ok = got.endswith("::" + name)
            if not ok:
                issues.append(f"slot {s}: expected {name}, compiled {got or '-'}")
        if c in known and sizes.get(c) != known[c]:
            issues.append(f"sizeof {sizes.get(c)} != 0x{known[c]:x}")
        status = "OK " if not issues else "BAD"
        bad += bool(issues)
        print(f"{status} {c:32s} slots {len(compiled):3d}/{n_real:3d}  sizeof {sizes.get(c, '?')}"
              + ("" if not issues else "\n      " + "\n      ".join(issues[:6])))
    print(f"\n{len(classes) - bad}/{len(classes)} classes match")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
