"""Check draft layout facts on the live game: run MaxPayne.exe under the debugger, stop at the first
P_D3D::DRV_beginScene (driver initialised, a frame starting), dump the driver object and the objects it points to,
then let the game go (or kill it with --kill).

Usage: python tools/verify_layout.py "<game dir>" out/verify [--kill] [--frames N] [game args...]
Writes <out>/p_d3d.json: raw dwords of the P_D3D object plus decoded draft fields.
"""
import argparse
import csv
import json
import os
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import trace_driver as td  # noqa: E402  (reuses the ctypes debugger structures)

k32 = td.k32


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    p = argparse.ArgumentParser()
    p.add_argument("game")
    p.add_argument("out")
    p.add_argument("--kill", action="store_true")
    p.add_argument("--frames", type=int, default=120, help="beginScene hits to skip before the dump")
    p.add_argument("game_args", nargs="*")
    a = p.parse_args()
    begin = None
    with open(os.path.join(here, "..", "docs", "driver_vtables.tsv"), encoding="utf-8") as f:
        for r in csv.DictReader(f, delimiter="\t"):
            if r["class"] == "P_D3D" and "DRV_beginScene" in r["name"]:
                begin = int(r["target"], 16)
    exe = os.path.join(a.game, "maxpayne.exe")
    si = td.STARTUPINFOW()
    si.cb = ctypes_sizeof(si)
    pi = td.PROCESS_INFORMATION()
    cmd = td.ctypes.create_unicode_buffer(f'"{exe}" ' + " ".join(a.game_args))
    if not k32.CreateProcessW(exe, cmd, None, None, False, td.DEBUG_ONLY_THIS_PROCESS, None, a.game,
                              td.ctypes.byref(si), td.ctypes.byref(pi)):
        raise td.ctypes.WinError(td.ctypes.get_last_error())
    k32.DebugSetProcessKillOnExit(False)
    t = td.Tracer.__new__(td.Tracer)
    t.hp, t.threads, t.modules = pi.hProcess, {}, {}
    t.targets, t.bps, t.rebased = {}, {}, {}
    ev = td.DEBUG_EVENT()
    live = None
    orig = None
    hits = 0
    rearm = None
    result = None
    while True:
        if not k32.WaitForDebugEvent(td.ctypes.byref(ev), 120000):
            print("timeout waiting for the game (start-up dialog? press Play)")
            break
        code, tid = ev.dwDebugEventCode, ev.dwThreadId
        status = td.DBG_CONTINUE
        if code == td.CREATE_PROCESS:
            t.threads[tid] = ev.u.CreateProcessInfo.hThread
            t.add_module(ev.u.CreateProcessInfo.lpBaseOfImage, ev.u.CreateProcessInfo.hFile, "maxpayne.exe")
        elif code == td.CREATE_THREAD:
            t.threads[tid] = ev.u.CreateThread.hThread
        elif code == td.LOAD_DLL:
            base = ev.u.LoadDll.lpBaseOfDll
            t.add_module(base, ev.u.LoadDll.hFile, "?")
            # the driver is loaded twice (start-up dialog, then the game): arm on every load
            if t.modules.get(base, ("",))[0] == "e2_d3d8_driver_mfc.dll":
                live = t.driver_base + (begin - td.DRIVER_PREFERRED_BASE)
                orig = t.read(live, 1)
                t.write(live, b"\xcc")
        elif code == td.EXIT_PROCESS:
            print("game exited before the dump")
            break
        elif code == td.EXCEPTION_DEBUG_EVENT:
            rec = ev.u.Exception.ExceptionRecord
            addr = rec.ExceptionAddress or 0
            if rec.ExceptionCode in td.BP_CODES and addr == live:
                c = t.ctx(tid)
                t.write(live, orig)
                c.Eip = live
                hits += 1
                if hits >= a.frames:
                    result = dump(t, c.Ecx)
                    t.set_ctx(tid, c)
                    break
                c.EFlags |= 0x100
                rearm = tid
                t.set_ctx(tid, c)
            elif rec.ExceptionCode in td.STEP_CODES and rearm == tid:
                t.write(live, b"\xcc")
                rearm = None
            elif rec.ExceptionCode in td.BP_CODES:
                pass
            else:
                status = td.DBG_EXCEPTION_NOT_HANDLED
        k32.ContinueDebugEvent(ev.dwProcessId, tid, status)
    if result:
        os.makedirs(a.out, exist_ok=True)
        with open(os.path.join(a.out, "p_d3d.json"), "w", encoding="utf-8") as f:
            json.dump(result, f, indent=1)
        print(json.dumps(result["decoded"], indent=1))
        if a.kill:
            k32.TerminateProcess(pi.hProcess, 0)
        k32.ContinueDebugEvent(ev.dwProcessId, ev.dwThreadId, td.DBG_CONTINUE)
        k32.DebugActiveProcessStop(pi.dwProcessId)


def ctypes_sizeof(x):
    return td.ctypes.sizeof(x)


def dump(t, this):
    raw = t.read(this, 0x124)
    dw = [struct.unpack_from("<I", raw, o)[0] for o in range(0, len(raw) - 3, 4)]
    u = lambda o: struct.unpack_from("<I", raw, o)[0]
    b = lambda o: raw[o]
    dec = {
        "this": f"0x{this:08x}",
        "vftable": t.where(u(0)),
        "+04 width": u(0x4), "+08 height": u(0x8), "+0c bitsPerPixel": u(0xc), "+10 bytesPerPixel": u(0x10),
        "+14": u(0x14), "+30 renderTarget P_Map*": f"0x{u(0x30):08x}",
        "+34 rt width?": u(0x34), "+38 rt height?": u(0x38), "+3c rt bpp?": u(0x3c), "+40 rt Bpp?": u(0x40),
        "+54 P_DriverCaps*": f"0x{u(0x54):08x}", "+c8 inScene?": b(0xc8),
    }
    vp = lambda p: t.where(t.u32(p) or 0) if p else None
    dec["*(+54) vftable"] = vp(u(0x54))
    dm = u(0x1c)
    dec["+1c P_DisplayMode*"] = f"0x{dm:08x}"
    if dm:
        dec["*(+1c) vftable"] = vp(dm)
        dec["*(+1c) dwords 0..0x30"] = [t.u32(dm + o) for o in range(0, 0x34, 4)]
    for o, n in ((0x118, "P_D3DVertexBufferManager*"), (0x11c, "P_D3DIndexBufferManager*")):
        p = u(o)
        dec[f"+{o:x} {n}"] = f"0x{p:08x}"
        if p:
            dec[f"*(+{o:x}) vftable"] = vp(p)
    # capture of the active level's caps (P_D3DDriverCaps, 0x248 bytes) and of its first display mode + formats
    lvl = u(0x54)
    if lvl:
        caps = t.u32(lvl + 0x18) or 0
        dec["*(+54) level dwords"] = [t.u32(lvl + o) for o in range(0, 0x1c, 4)]
        dec["caps"] = f"0x{caps:08x}"
        if caps:
            craw = t.read(caps, 0x248)
            dec["caps vftable"] = t.where(struct.unpack_from("<I", craw, 0)[0])
            dec["caps bytes"] = craw.hex()
            mb, me = struct.unpack_from("<II", craw, 0x13c)
            dec["modes"] = (me - mb) // 0xb7 if mb else 0
            if mb:
                m0 = t.read(mb, 0xb7)
                dec["mode0 bytes"] = m0.hex()
                tb, te = struct.unpack_from("<II", m0, 0x38)
                dec["mode0 texture formats"] = [t.read(tb + i * 0x2b, 0x2b).hex() for i in range((te - tb) // 0x2b)] if tb else []
                # the four vectors of a P_DisplayMode: refresh rates, z-buffer formats, multisample modes, textures
                for name, off in (("refresh", 0x8), ("zbuffer", 0x18), ("multisample", 0x28), ("texture", 0x38)):
                    vb, ve = struct.unpack_from("<II", m0, off)
                    dec[f"mode0 {name} vector"] = t.read(vb, ve - vb).hex() if vb and ve > vb else ""
                modes = []
                for i in range(dec["modes"]):
                    mm = t.read(mb + i * 0xb7, 0xb7)
                    modes.append(mm.hex())
                dec["all modes bytes"] = modes
    dec["+cc"] = f"0x{u(0xcc):08x}"
    dec["+d0 (IDirect3DDevice8*?) -> vftable"] = vp(u(0xd0)) if u(0xd0) else None
    return {"decoded": dec, "dwords": [f"0x{x:08x}" for x in dw]}


if __name__ == "__main__":
    main()
