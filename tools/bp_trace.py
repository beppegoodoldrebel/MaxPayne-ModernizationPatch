"""Log registers at chosen addresses of MaxPayne.exe (persistent int3 + single step), for a bounded time.

Usage: python tools/bp_trace.py "<game dir>" <seconds> <addr>[:label] ... [-- game args]
Each hit prints: label, thread, eax ebx ecx edx esi edi ebp esp, and the dwords at [esp], [esp+4], [esp+8].
At the end the game is killed (it is our process). Addresses are exe addresses (image base 0x400000, not relocated).
"""
import os
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import trace_driver as td  # noqa: E402

k32 = td.k32


def main():
    args = sys.argv[1:]
    game_args = []
    if "--" in args:
        i = args.index("--")
        args, game_args = args[:i], args[i + 1:]
    game, secs = args[0], float(args[1])
    bps = {}
    for a in args[2:]:
        addr, _, label = a.partition(":")
        bps[int(addr, 16)] = label or addr
    exe = os.path.join(game, "maxpayne.exe")
    si = td.STARTUPINFOW()
    si.cb = td.ctypes.sizeof(si)
    pi = td.PROCESS_INFORMATION()
    cmd = td.ctypes.create_unicode_buffer(f'"{exe}" ' + " ".join(game_args))
    if not k32.CreateProcessW(exe, cmd, None, None, False, td.DEBUG_ONLY_THIS_PROCESS, None, game,
                              td.ctypes.byref(si), td.ctypes.byref(pi)):
        raise td.ctypes.WinError(td.ctypes.get_last_error())
    t = td.Tracer.__new__(td.Tracer)
    t.hp, t.threads, t.modules = pi.hProcess, {}, {}
    t.targets, t.bps, t.rebased = {}, {}, {}
    orig, rearm, hits = {}, {}, {}
    armed = False
    ev = td.DEBUG_EVENT()
    t_end = time.time() + secs
    while time.time() < t_end:
        if not k32.WaitForDebugEvent(td.ctypes.byref(ev), 200):
            continue
        code, tid = ev.dwDebugEventCode, ev.dwThreadId
        status = td.DBG_CONTINUE
        if code == td.CREATE_PROCESS:
            t.threads[tid] = ev.u.CreateProcessInfo.hThread
            t.add_module(ev.u.CreateProcessInfo.lpBaseOfImage, ev.u.CreateProcessInfo.hFile, "maxpayne.exe")
            for a in bps:
                orig[a] = t.read(a, 1)
                t.write(a, b"\xcc")
            armed = True
        elif code == td.CREATE_THREAD:
            t.threads[tid] = ev.u.CreateThread.hThread
        elif code == td.LOAD_DLL:
            t.add_module(ev.u.LoadDll.lpBaseOfDll, ev.u.LoadDll.hFile, "?")
        elif code == td.EXIT_PROCESS:
            print("game exited")
            break
        elif code == td.EXCEPTION_DEBUG_EVENT:
            rec = ev.u.Exception.ExceptionRecord
            addr = rec.ExceptionAddress or 0
            if rec.ExceptionCode in td.BP_CODES and addr in bps and armed:
                c = t.ctx(tid)
                hits[addr] = hits.get(addr, 0) + 1
                if hits[addr] <= 40:
                    st = [t.u32(c.Esp + 4 * i) or 0 for i in range(3)]
                    print(f"{bps[addr]:>14s} t{tid} eax={c.Eax:08x} ebx={c.Ebx:08x} ecx={c.Ecx:08x} edx={c.Edx:08x} "
                          f"esi={c.Esi:08x} edi={c.Edi:08x} ebp={c.Ebp:08x} | {st[0]:08x} {st[1]:08x} {st[2]:08x}",
                          flush=True)
                t.write(addr, orig[addr])
                c.Eip = addr
                c.EFlags |= 0x100
                rearm[tid] = addr
                t.set_ctx(tid, c)
            elif rec.ExceptionCode in td.STEP_CODES and tid in rearm:
                t.write(rearm.pop(tid), b"\xcc")
            elif rec.ExceptionCode in td.BP_CODES:
                pass
            else:
                status = td.DBG_EXCEPTION_NOT_HANDLED
        k32.ContinueDebugEvent(ev.dwProcessId, tid, status)
    k32.TerminateProcess(pi.hProcess, 0)


if __name__ == "__main__":
    main()
