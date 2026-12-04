"""Generate a DRAFT C++ header of the e2mfc classes a render driver sees, from the static evidence:

- virtual methods in vtable order: e2mfc vtable dump (rtti_vtables.py), names of pure slots taken from the driver's
  derived class at the same slot, signatures demangled with dbghelp;
- fields: this-relative accesses of exported methods (class_fields.py), typed where a getter/setter tells;
- sizes: new+ctor sites (class_sizes.py), else the highest byte the constructor writes (a lower bound).

Packing is not uniform: some classes have fields at odd offsets (P_Buffer +0x26 pointer after two bools,
P_D3DVertexBuffer member at +0x7d, sizes 0x27/0x32/0x46), others are naturally aligned (P_Driver). The header is
emitted with pack(1) and explicit pad_XX arrays, so every offset is stated and holds either way.

Usage: python tools/gen_headers.py <layout dir> <rtti dir> <out.h>
"""
import csv
import ctypes
import os
import re
import sys
from collections import defaultdict

CLASSES = [  # base classes first
    "P_ZBufferFormat", "P_TextureFormat", "P_MaterialDefinitions", "P_Driver", "P_DriverCaps", "P_DisplayMode", "P_DriverMap",
    "P_CPUDriver", "P_Buffer", "P_VertexBuffer", "P_DDVertexBuffer", "P_DDIndexBuffer", "P_TriangleBuffer",
    "P_LineBuffer", "P_ParticleBuffer", "P_Primitive", "P_TriangleMeshBase", "P_TriangleMesh", "P_SkinMesh",
    "P_LinePrimitive", "P_ParticlePrimitive", "P_OutputPrimitive", "P_DeviceMaterialInfo",
    "P_DeviceDependentVirtualObject", "P_DeviceDependentBaseObject", "P_DeviceDependentVertexShader",
    "P_DeviceDependentPixelShader", "P_VertexFormat", "P_Map", "P_Material", "P_MaterialInfo",
]

_und = ctypes.WinDLL("dbghelp").UnDecorateSymbolName
_und.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_uint32, ctypes.c_uint32]


def demangle(n):
    b = ctypes.create_string_buffer(2048)
    return b.value.decode() if _und(n.encode(), b, 2048, 0) else n


# Slots whose names no export gives, named from how e2mfc calls them (P_Buffer::construct/reallocate/destruct
# 0x1002b0c0/0x1002b1b0/0x1002b260/0x1002b320) and the original driver's bodies (ret 8 / 12 / 0 / 8, tools/ret_sizes.py).
SLOT_DECLS = {
    ("P_Buffer", 2): ("public", "virtual void allocate(unsigned int,class P_VertexFormat const *) = 0",
                      "construct/reallocate: allocate(count, &format)"),
    ("P_Buffer", 3): ("public", "virtual void reallocateKeep(unsigned int,unsigned int,class P_VertexFormat const *) = 0",
                      "reallocate(n, keep=true): (newCount, oldCount, &format)"),
    ("P_Buffer", 4): ("public", "virtual void deallocate() = 0", "destruct, reallocate(keep=false)"),
    ("P_Buffer", 5): ("public", "virtual void copyFrom(class P_Buffer const *,unsigned int) = 0",
                      "construct(const P_Buffer&): (source, count) between lock/unlock"),
    ("P_Buffer", 9): ("protected", "virtual void deallocDeviceDependent()",
                      "invalidateDeviceDependent calls +0x24; body exported as ?deallocDeviceDependent@P_Buffer@@MAEXXZ"),
}

SCALAR = {"int": 4, "uint": 4, "float": 4, "long": 4, "ulong": 4, "undefined4": 4, "dword": 4, "uint8_t": 1,
          "byte": 1, "char": 1, "bool": 1, "undefined1": 1, "short": 2, "ushort": 2, "undefined2": 2, "word": 2,
          "double": 8, "undefined8": 8}


def type_size(t):
    if t.endswith("*"):
        return 4
    return SCALAR.get(t, 4)  # named non-pointer types here are enums (4 bytes in MSVC6)


def best_type(counter):
    """Prefer a named type (class pointer, enum), then int/uint/float, never undefinedN when something else exists."""
    def rank(t):
        base = t.rstrip("*")
        if base.startswith("undefined"):
            return 0
        if base in SCALAR:
            return 1
        return 2
    return max(counter.items(), key=lambda kv: (rank(kv[0]), kv[1]))[0]


def c_type(t):
    """Ghidra type name -> C declaration type for the draft header."""
    base = t.rstrip("*")
    stars = t[len(base):]
    m = {"int": "int32_t", "uint": "uint32_t", "float": "float", "long": "int32_t", "ulong": "uint32_t",
         "undefined4": "uint32_t", "uint8_t": "uint8_t", "byte": "uint8_t", "char": "char", "bool": "bool",
         "undefined1": "uint8_t", "short": "int16_t", "ushort": "uint16_t", "undefined2": "uint16_t",
         "double": "double", "undefined8": "uint64_t", "undefined": "void", "code": "void", "void": "void"}
    if base in m:
        return m[base] + stars
    if stars:
        return f"class {base}{stars}"
    return f"int32_t /* enum {base} */"


def e2mfc_exports(game):
    """class -> list of (access, declaration) for exported members that are not vtable slots."""
    import pefile
    pe = pefile.PE(os.path.join(game, "e2mfc.dll"), fast_load=True)
    pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_EXPORT"]])
    out = defaultdict(list)
    for s in pe.DIRECTORY_ENTRY_EXPORT.symbols:
        if not s.name:
            continue
        n = s.name.decode()
        dem = demangle(n)
        m = re.match(r"^(public|protected|private): (.*)$", dem)
        if not m:
            continue
        access, rest = m.groups()
        if rest.startswith("virtual "):
            continue  # vtable slots are declared from the vtable dump
        cm = re.search(r"\b([A-Za-z_][A-Za-z0-9_]*)::(~?[A-Za-z_][A-Za-z0-9_]*|operator.+?)\(", rest)
        if not cm:
            # static data member: 'static class P_Driver * P_Driver::m_initializedDriver'
            dm = re.match(r"^static (.+?) ([A-Za-z_][A-Za-z0-9_]*)::([A-Za-z_][A-Za-z0-9_]*)$", rest)
            if dm and "std::" not in dm.group(1):
                out[dm.group(2)].append((access, f"static {dm.group(1)} {dm.group(3)};", n))
            continue
        cls, meth = cm.group(1), cm.group(2)
        if "std::" in rest and "std::rv<" not in rest:
            continue  # STL containers in the signature: not needed by a driver, and their MSVC6 templates differ
        if meth.startswith("operator"):
            continue  # operators are not needed by a driver
        sig = re.match(r"^(static )?(.*?)\s*(__thiscall|__cdecl|__stdcall|__fastcall) [A-Za-z_0-9:]+::(~?[A-Za-z_][A-Za-z0-9_]*)\((.*)\)(const)?\s*$", rest)
        if not sig:
            continue
        static, ret, conv, name, args, const = sig.groups()
        args = "" if args == "void" else args
        if name == cls or name == "~" + cls:
            decl = f"{name}({args});"
        else:
            cc = f" {conv}" if conv in ("__cdecl", "__fastcall", "__stdcall") else ""
            decl = f"{'static ' if static else ''}{ret}{cc} {name}({args}){' const' if const else ''};"
        out[cls].append((access, decl, n))
    return out


def read_tsv(p):
    with open(p, encoding="utf-8") as f:
        return list(csv.DictReader(f, delimiter="\t"))


def decl_from(dem, cls):
    """'public: virtual void __thiscall P_D3D::m(args)const ' -> 'virtual void m(args) const'"""
    m = re.match(r"^(?:public|protected|private): (virtual )?(.*?)\s*__thiscall [A-Za-z_0-9:]+::(~?[A-Za-z_0-9]+)\((.*)\)(const)?\s*$", dem)
    if not m:
        return None
    virt, ret, name, args, const = m.groups()
    if name.startswith("~"):
        return f"virtual ~{cls}()"
    args = "" if args == "void" else args
    return f"virtual {ret} {name}({args}){' const' if const else ''}"


def main():
    layout, rtti, out = sys.argv[1], sys.argv[2], sys.argv[3]
    game = sys.argv[4] if len(sys.argv) > 4 else os.environ.get(
        "MAXPAYNE_DIR", r"C:\Program Files (x86)\Steam\steamapps\common\Max Payne")
    exports = e2mfc_exports(game)
    fields = defaultdict(dict)
    for r in read_tsv(os.path.join(layout, "fields.tsv")):
        fields[r["class"]][int(r["offset"], 16)] = r
    raw_hi = defaultdict(int)
    for r in read_tsv(os.path.join(layout, "fields_raw.tsv")):
        if r["method"] == "??0" and r["kind"] in ("w", "lea"):
            raw_hi[r["class"]] = max(raw_hi[r["class"]], int(r["offset"], 16) + int(r["size"]))
    # a class allocated with several different sizes is a base whose ctor runs first for its derived classes
    sizes = {r["class"]: int(r["size"], 16) for r in read_tsv(os.path.join(layout, "sizes.tsv")) if not r["other_sizes"]}
    # typed accesses from Ghidra's decompiled C: class -> offset -> Counter(type)
    dtypes = defaultdict(lambda: defaultdict(lambda: defaultdict(int)))
    dpath = os.path.join(layout, "decomp_fields.tsv")
    if os.path.exists(dpath):
        for r in read_tsv(dpath):
            t = r["type"]
            t = "uint8_t" if t == "byte[]" else t[:-1]  # cast 'T *' -> field of type T
            dtypes[r["class"]][int(r["offset"], 16)][t] += int(r["count"])
    overrides = defaultdict(dict)
    opath = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "docs", "layout_overrides.tsv")
    if os.path.exists(opath):
        for r in read_tsv(opath):
            overrides[r["class"]][int(r["offset"], 16)] = r
    for cls, offs in dtypes.items():
        for o, ts in offs.items():
            if o not in fields[cls]:
                fields[cls][o] = {"sizes": str(type_size(best_type(ts))), "kinds": "", "types": "", "methods": "(decompiled C)"}
            fields[cls][o]["dtype"] = best_type(ts)
    hier = {}
    for img in ("e2mfc", "driver"):
        for r in read_tsv(os.path.join(rtti, f"{img}.classes.tsv")):
            chain = r["hierarchy"].split(" > ")
            for i in range(len(chain)):
                hier.setdefault(chain[i], chain[i:])  # a base without its own vtable still gets its parents
    vt = defaultdict(dict)       # class -> slot -> (name, image)
    for img in ("e2mfc", "driver"):
        for r in read_tsv(os.path.join(rtti, f"{img}.vtables.tsv")):
            if r["this_offset"] == "0":
                vt[r["class"]].setdefault(int(r["slot"]), r["name"])
    # direct derived classes per base (driver classes first), to name pure / folded slots
    derived = defaultdict(list)
    for c, h in sorted(hier.items(), key=lambda kv: not kv[0].startswith("P_D3D")):
        if len(h) > 1:
            derived[h[1]].append(c)

    def descendants(cls):
        """All classes below cls, nearest first, driver classes first at each depth."""
        out = []
        for c, h in hier.items():
            if cls in h[1:]:
                out.append((h.index(cls), not c.startswith("P_D3D"), c))
        return [c for _, _, c in sorted(out)]

    def derived_name(cls, s):
        """First name a descendant gives slot s that is not folded inside that class's own vtable."""
        for d in descendants(cls):
            dv = vt.get(d, {})
            n = dv.get(s, "")
            if not n or "_purecall" in n:
                continue
            if sum(1 for v in dv.values() if v == n) > 1:
                continue
            # identical code folding also crosses classes: a body exported as P_CPUDriver::x can fill a vertex buffer
            # slot. Only trust a name whose class is the descendant itself or one of its bases.
            nm = n.split("!", 1)[-1]
            owner = nm.split("@")[1] if nm.startswith("?") and nm.count("@") > 1 else ""
            if owner and owner not in hier.get(d, [d]):
                continue
            return n.split("!", 1)[1] if n.startswith("e2mfc.dll!") else n
        return ""

    lines = ["// DRAFT layout of the MAX-FX (e2mfc.dll) classes seen by a render driver. GENERATED by tools/gen_headers.py.",
             "// Not compiled yet. Offsets are hex, from static evidence only; verify before relying on a field.",
             "// f_XX = field at +XX (type from a getter/setter when one exists), pad_XX = bytes with no access seen.",
             "#pragma once", "#include <stdint.h>", "", "#ifndef E2_IMPORT", "#define E2_IMPORT __declspec(dllimport)", "#endif", "", "#pragma pack(push, 1)", ""]
    fwd = set()
    fwd_struct = set()
    nested = defaultdict(set)   # outer -> {(kind, inner)}
    templates = set()
    std_templates = set()
    body = []

    def note_types(d):
        for kind, outer, inner in re.findall(r"\b(class|struct|enum) ([A-Za-z_][A-Za-z0-9_]*)::([A-Za-z_][A-Za-z0-9_]*)", d):
            if outer == "std":
                continue
            nested[outer].add((kind, inner))
        for t in re.findall(r"\bclass std::([A-Za-z_][A-Za-z0-9_]*)<", d):
            std_templates.add(t)
        for t in re.findall(r"\bclass ([A-Za-z_][A-Za-z0-9_]*)<", d):
            templates.add(t)
        for k, t in re.findall(r"\b(class|struct) ([A-Za-z_][A-Za-z0-9_]*)(?![A-Za-z0-9_<:])", d):
            fwd.add(t)
            if k == "struct":
                fwd_struct.add(t)

    for cls in CLASSES:
        h = hier.get(cls, [cls])
        base = h[1] if len(h) > 1 else None
        base_size = (sizes.get(base) or raw_hi.get(base, 0)) if base else 0
        size = sizes.get(cls)
        size_note = f"size 0x{size:x} (new site)" if size else (f"size >= 0x{raw_hi[cls]:x} (ctor writes)" if cls in raw_hi else "size unknown")
        body.append(f"// {' > '.join(h)}; {size_note}")
        body.append(f"class {cls}{' : public ' + base if base else ''} {{ public:")
        body.append(f"    E2_NESTED_{cls}@@")
        imports = exports.get(cls, [])
        if imports:
            body.append(f"    // non-virtual members exported by e2mfc.dll ({len(imports)}); access is part of the mangled name")
            for acc in ("public", "protected", "private"):
                group = [d for a, d, _ in imports if a == acc]
                if not group:
                    continue
                body.append(f"{acc}:")
                for d in sorted(set(group)):
                    note_types(d)
                    body.append(f"    E2_IMPORT {d}")
            body.append("public:")
        slots = vt.get(cls, {})
        if slots:
            body.append(f"    // vtable: {len(slots)} slots (MSVC lists overloads of one name in reverse declaration order)")
            decls = []  # (slot, method name, text)
            # identical code folding: one body (one exported name) can fill several slots; such a name says nothing
            # about the slot, so take a derived class's name for it instead
            counts = defaultdict(int)
            for v in slots.values():
                counts[v] += 1
            # the scalar deleting destructor is the base's one slot with a body but no exported name
            unnamed = [k for k in range(len(slots)) if not slots.get(k)]
            dtor_slot = unnamed[0] if unnamed else -1
            for s in range(len(slots)):
                n = slots.get(s, "")
                pure = " = 0" if "_purecall" in n else ""
                if (cls, s) in SLOT_DECLS:
                    acc, text, why = SLOT_DECLS[(cls, s)]
                    note_types(text)
                    mname = re.search(r"([~A-Za-z_][A-Za-z0-9_]*)\(", text).group(1)
                    pre, post = (f"{acc}:\n", "\npublic:") if acc != "public" else ("", "")
                    decls.append((s, mname, f"{pre}    /* {s:2d} */ {text};  // NAMED: {why}{post}"))
                    continue
                if s == dtor_slot:
                    decls.append((s, "~", f"    /* {s:2d} */ virtual ~{cls}();  // scalar deleting destructor"))
                    continue
                nm_ = n.split("!", 1)[-1]
                owner_ = nm_.split("@")[1] if nm_.startswith("?") and nm_.count("@") > 1 else ""
                # folded across classes (a P_CPUDriver body in a buffer slot) says nothing about this slot either
                folded = bool(n) and not pure and (counts[n] > 1 or (owner_ and owner_ not in h))
                src = n
                if not n or pure or folded or "!" in n:
                    src = derived_name(cls, s)
                    if src and folded and src == n:  # the descendant reuses the very same folded body
                        src = ""  # the derived class reuses the same folded body
                srcn = src.split("!", 1)[-1] if src else ""
                src_owner = srcn.split("@")[1] if srcn.startswith("?") and srcn.count("@") > 1 else ""
                if base and src_owner and src_owner != cls and src_owner in h[1:] and s < len(vt.get(base, {})):
                    # the body belongs to a base class: the slot is inherited, a redeclaration would need a symbol
                    # (Class::method) e2mfc does not export
                    body.append(f"    /* {s:2d} */ // inherited from {src_owner}")
                    continue
                dem = demangle(src) if src else ""
                d = decl_from(dem, cls) if src else None
                if d:
                    note_types(d)
                    mname = re.search(r"([~A-Za-z_][A-Za-z0-9_]*)\(", d).group(1)
                    if mname.startswith("~"):
                        d, mname = f"virtual void slot_{s}()", f"slot_{s}"
                    # the access level is part of the mangled name of an inherited (imported) body
                    acc = dem.split(":", 1)[0] if dem.startswith(("protected:", "private:")) else "public"
                    pre, post = (f"{acc}:\n", "\npublic:") if acc != "public" else ("", "")
                    decls.append((s, mname, f"{pre}    /* {s:2d} */ {d}{pure};{post}"))
                else:
                    if base and s < len(vt.get(base, {})):
                        # inherited slot whose name this class cannot tell: keep the base's declaration
                        body.append(f"    /* {s:2d} */ // inherited from {base} (name unknown here)")
                        continue
                    why = f"folded body {n}" if folded else (src or n or "no name")
                    decls.append((s, f"slot_{s}", f"    /* {s:2d} */ virtual void slot_{s}() = 0;  // name unknown ({why}); pure here so nothing links to it"))
            # adjacent overloads: declare in reverse so MSVC puts them back in slot order
            i = 0
            while i < len(decls):
                j = i
                while j + 1 < len(decls) and decls[j + 1][1] == decls[i][1]:
                    j += 1
                for k in range(j, i - 1, -1):
                    body.append(decls[k][2])
                i = j + 1
        start = max(base_size, 4 if slots else 0)
        own = {o: r for o, r in fields.get(cls, {}).items() if o >= start}
        # a base class without a known size: accesses past what its constructor writes come from derived objects
        # seen through a base-typed pointer (P_Buffer +0x7c is P_D3DVertexBuffer's), so they stay out of the base
        if cls in derived and not size and cls in raw_hi:
            beyond = sorted(o for o in own if o >= raw_hi[cls] and o not in overrides.get(cls, {}))
            if beyond:
                body.append("    // accesses past the constructor's extent (likely derived-class fields): "
                            + ", ".join(f"+0x{o:x}" for o in beyond))
            own = {o: r for o, r in own.items() if o < raw_hi[cls] or o in overrides.get(cls, {})}
        pos = start
        if slots and not base:
            body.append("    // +0x00 vftable pointer")
        for o in sorted(own):
            if o < pos:
                body.append(f"    // overlap: access at +0x{o:x} inside the previous field")
                continue
            if o > pos:
                body.append(f"    uint8_t pad_{pos:02x}[0x{o - pos:x}];")
            r = own[o]
            sz = max(int(s) for s in r["sizes"].split(","))
            ctype = {1: "uint8_t", 2: "uint16_t", 4: "uint32_t", 8: "uint64_t", 10: "uint8_t", 16: "uint8_t"}[sz]
            arr = f"[{sz}]" if sz in (10, 16) else ""
            if r.get("dtype") and type_size(r["dtype"]) == sz and not arr:
                ctype = c_type(r["dtype"])
                for t in re.findall(r"\bclass ([A-Za-z_][A-Za-z0-9_]*)", ctype):
                    fwd.add(t)
            note = r["types"] or ""
            meth = r["methods"]
            if "lea" in r["kinds"]:
                note = (note + "; " if note else "") + "address taken (embedded object or array)"
            ov = overrides.get(cls, {}).get(o)
            if ov:
                for t in re.findall(r"\bclass ([A-Za-z_][A-Za-z0-9_]*)", ov["ctype"]):
                    fwd.add(t)
                tag = "VERIFIED" if ov["evidence"].startswith("runtime") else "NAMED (static)"
                body.append(f"    {ov['ctype']} {ov['name']};  // +0x{o:02x} {tag}: {ov['evidence']}")
                pos = o + type_size(ov["ctype"].replace("class ", "").replace(" ", ""))
                continue
            body.append(f"    {ctype} f_{o:02x}{arr};  // {note}{' | ' if note else ''}{meth}")
            pos = o + sz
        end = size or raw_hi.get(cls)
        if end and end > pos:
            body.append(f"    uint8_t pad_{pos:02x}[0x{end - pos:x}];")
        body.append("};")
        if size:
            body.append(f"static_assert(sizeof({cls}) == 0x{size:x}, \"{cls} size\");")
        body.append("")
    # nested types: inside our own structs, or a stub struct for an outer class we do not lay out
    text = "\n".join(body)
    for cls in CLASSES:
        inner = nested.pop(cls, set())
        decl = " ".join(f"enum {n} : int32_t {{}};" if k == "enum" else f"{k} {n};" for k, n in sorted(inner, key=lambda x: x[1]))
        text = text.replace(f"    E2_NESTED_{cls}@@", f"    {decl}" if decl else "    // (no nested types)")
    stubs = []
    for outer, inner in sorted(nested.items()):
        decl = " ".join(f"enum {n} : int32_t {{}};" if k == "enum" else f"{k} {n} {{}};" for k, n in sorted(inner, key=lambda x: x[1]))
        stubs.append(f"class {outer} {{ public: {decl} }};  // stub: only its nested types are needed here")
    skip = set(CLASSES) | set(nested) | templates | {"std"}
    lines += [f"{'struct' if t in fwd_struct else 'class'} {t};" for t in sorted(fwd - skip) if not t.startswith("tag")]
    lines += [f"template <class T> class {t};" for t in sorted(templates - {"rv"})]
    if std_templates:
        lines += ["namespace std { " + " ".join(f"template <class T> class {t};" for t in sorted(std_templates)) + " }"]
    lines += ["struct tagRECT;"] + stubs + [""] + [text] + ["#pragma pack(pop)", ""]
    with open(out, "w", encoding="utf-8") as f:
        f.write("\n".join(lines))
    print(f"wrote {out}: {len(CLASSES)} classes")


if __name__ == "__main__":
    main()
