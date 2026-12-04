"""Call graph of a Ghidra export (ghidra/export/<name>/functions/*.c): the functions reachable from given entry
points, with their sizes and the external calls they make.

Usage: python tools/callgraph.py <export dir> <entry names file or comma list> [--extra name,name]
Entry names are mangled export names (as in an import list) or Ghidra function names / addresses (FUN_xxxxxxxx).
"""
import os
import re
import sys
import csv
import collections


def main():
    exp_dir = sys.argv[1]
    entries_arg = sys.argv[2]
    extra = []
    if "--extra" in sys.argv:
        extra = sys.argv[sys.argv.index("--extra") + 1].split(",")
    funcs_dir = os.path.join(exp_dir, "functions")
    rows = list(csv.reader(open(os.path.join(exp_dir, "functions.tsv"), encoding="utf-8", errors="replace"), delimiter="\t"))
    size = {r[0]: int(r[2]) for r in rows[1:] if len(r) > 2 and r[2].isdigit()}
    bodies = {}
    names = {}  # address -> ghidra name
    mangled = {}  # mangled export name -> address
    for fn in os.listdir(funcs_dir):
        addr = fn.split("_", 1)[0]
        text = open(os.path.join(funcs_dir, fn), encoding="utf-8", errors="replace").read()
        bodies[addr] = text
        m = re.search(r"// ==== (\S+) @", text)
        names[addr] = m.group(1) if m else fn
        for mm in re.findall(r"0x[0-9a-f]+\s+\d+\s+(\?\S+)", text):
            mangled[mm] = addr
    by_name = collections.defaultdict(list)
    for a, n in names.items():
        by_name[n].append(a)

    def resolve(token):
        if token in mangled:
            return [mangled[token]]
        if re.fullmatch(r"FUN_[0-9a-f]{8}", token):
            return [token[4:]] if token[4:] in bodies else []
        if re.fullmatch(r"[0-9a-f]{8}", token):
            return [token] if token in bodies else []
        return by_name.get(token, [])

    if os.path.exists(entries_arg):
        entries = [l.strip() for l in open(entries_arg) if l.strip()]
    else:
        entries = entries_arg.split(",")
    entries += extra
    todo, seen, missing = [], set(), []
    for e in entries:
        r = resolve(e)
        if not r:
            missing.append(e)
        todo += r
    externals = collections.Counter()
    while todo:
        a = todo.pop()
        if a in seen:
            continue
        seen.add(a)
        body = bodies[a]
        for callee in set(re.findall(r"\b(?:thunk_)?FUN_([0-9a-f]{8})\s*\(", body)):
            if callee in bodies and callee not in seen:
                todo.append(callee)
        for cls, meth in set(re.findall(r"\b(\w+)::(~?\w+)\s*\(", body)):
            hits = [x for x in by_name.get(meth, []) if cls in bodies[x][:400]]
            if hits:
                todo += [h for h in hits if h not in seen]
            else:
                externals[cls + "::" + meth] += 1
        for api in set(re.findall(r"\b(DirectSound\w*|CoCreateInstance|CreateThread|Sleep|WaitForSingleObject|SetEvent|CreateEvent\w*|timeGetTime|QueryPerformance\w+|SetThreadPriority)\s*\(", body)):
            externals["WIN32 " + api] += 1
    total = sum(size.get(a, 0) for a in seen)
    print("entry points: %d (unresolved %d: %s)" % (len(entries), len(missing), ", ".join(missing[:10])))
    print("reachable functions: %d, %d bytes" % (len(seen), total))
    for a in sorted(seen):
        print("  %s %6d %s" % (a, size.get(a, 0), names[a]))
    print("external calls:")
    for k, v in externals.most_common():
        print("  %4d %s" % (v, k))


if __name__ == "__main__":
    main()
