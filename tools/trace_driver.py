"""Runtime trace of the render driver: who calls which P_D3D* virtual method, with which arguments.

Runs MaxPayne.exe under a small ctypes debugger (64-bit Python, 32-bit target), puts a persistent int3 on the body of
every driver-owned virtual method listed in docs/driver_vtables.tsv, and records per method: hit count, caller
(module + offset, return address), `this`, the first stack arguments. Each breakpoint is removed after --cap hits
(--cap-state for setRenderState/setTextureStageState/setTransform, whose distinct values we want), so the game
keeps a playable speed.

Usage: python tools/trace_driver.py "<game dir>" out/trace [--cap 300] [--cap-state 20000] [--args ...]
       python tools/trace_driver.py "<game dir>" out/trace --attach MaxPayne.exe   (Steam DRM build: start it from Steam)
Results: <out>/driver_trace.json, rewritten every 10 s and at exit (play, then quit the game normally).
"""
import argparse
import csv
import ctypes
import ctypes.wintypes as wt
import json
import os
import struct
import sys
import time
from collections import Counter, defaultdict

k32 = ctypes.WinDLL("kernel32", use_last_error=True)

DEBUG_ONLY_THIS_PROCESS = 0x2
DBG_CONTINUE = 0x00010002
DBG_EXCEPTION_NOT_HANDLED = 0x80010001
EXCEPTION_DEBUG_EVENT, CREATE_THREAD, CREATE_PROCESS, EXIT_THREAD, EXIT_PROCESS, LOAD_DLL, UNLOAD_DLL = 1, 2, 3, 4, 5, 6, 7
BP_CODES = (0x80000003, 0x4000001F)          # int3, WOW64 int3
STEP_CODES = (0x80000004, 0x4000001E)        # single step, WOW64 single step
THREAD_ALL_ACCESS = 0x001FFFFF
WOW64_CONTEXT_FULL = 0x00010000 | 0x1 | 0x2 | 0x4
DRIVER_PREFERRED_BASE = 0x10000000


class STARTUPINFOW(ctypes.Structure):
    _fields_ = [("cb", wt.DWORD), ("lpReserved", wt.LPWSTR), ("lpDesktop", wt.LPWSTR), ("lpTitle", wt.LPWSTR),
                ("dwX", wt.DWORD), ("dwY", wt.DWORD), ("dwXSize", wt.DWORD), ("dwYSize", wt.DWORD),
                ("dwXCountChars", wt.DWORD), ("dwYCountChars", wt.DWORD), ("dwFillAttribute", wt.DWORD),
                ("dwFlags", wt.DWORD), ("wShowWindow", wt.WORD), ("cbReserved2", wt.WORD),
                ("lpReserved2", ctypes.c_void_p), ("hStdInput", wt.HANDLE), ("hStdOutput", wt.HANDLE),
                ("hStdError", wt.HANDLE)]


class PROCESS_INFORMATION(ctypes.Structure):
    _fields_ = [("hProcess", wt.HANDLE), ("hThread", wt.HANDLE), ("dwProcessId", wt.DWORD), ("dwThreadId", wt.DWORD)]


class EXCEPTION_RECORD(ctypes.Structure):
    pass


EXCEPTION_RECORD._fields_ = [("ExceptionCode", wt.DWORD), ("ExceptionFlags", wt.DWORD),
                             ("ExceptionRecord", ctypes.POINTER(EXCEPTION_RECORD)), ("ExceptionAddress", ctypes.c_void_p),
                             ("NumberParameters", wt.DWORD), ("ExceptionInformation", ctypes.c_size_t * 15)]


class EXCEPTION_DEBUG_INFO(ctypes.Structure):
    _fields_ = [("ExceptionRecord", EXCEPTION_RECORD), ("dwFirstChance", wt.DWORD)]


class CREATE_PROCESS_DEBUG_INFO(ctypes.Structure):
    _fields_ = [("hFile", wt.HANDLE), ("hProcess", wt.HANDLE), ("hThread", wt.HANDLE), ("lpBaseOfImage", ctypes.c_void_p),
                ("dwDebugInfoFileOffset", wt.DWORD), ("nDebugInfoSize", wt.DWORD), ("lpThreadLocalBase", ctypes.c_void_p),
                ("lpStartAddress", ctypes.c_void_p), ("lpImageName", ctypes.c_void_p), ("fUnicode", wt.WORD)]


class CREATE_THREAD_DEBUG_INFO(ctypes.Structure):
    _fields_ = [("hThread", wt.HANDLE), ("lpThreadLocalBase", ctypes.c_void_p), ("lpStartAddress", ctypes.c_void_p)]


class LOAD_DLL_DEBUG_INFO(ctypes.Structure):
    _fields_ = [("hFile", wt.HANDLE), ("lpBaseOfDll", ctypes.c_void_p), ("dwDebugInfoFileOffset", wt.DWORD),
                ("nDebugInfoSize", wt.DWORD), ("lpImageName", ctypes.c_void_p), ("fUnicode", wt.WORD)]


class UNLOAD_DLL_DEBUG_INFO(ctypes.Structure):
    _fields_ = [("lpBaseOfDll", ctypes.c_void_p)]


class _U(ctypes.Union):
    _fields_ = [("Exception", EXCEPTION_DEBUG_INFO), ("CreateThread", CREATE_THREAD_DEBUG_INFO),
                ("CreateProcessInfo", CREATE_PROCESS_DEBUG_INFO), ("LoadDll", LOAD_DLL_DEBUG_INFO),
                ("UnloadDll", UNLOAD_DLL_DEBUG_INFO), ("_pad", ctypes.c_byte * 160)]


class DEBUG_EVENT(ctypes.Structure):
    _fields_ = [("dwDebugEventCode", wt.DWORD), ("dwProcessId", wt.DWORD), ("dwThreadId", wt.DWORD), ("u", _U)]


class WOW64_CONTEXT(ctypes.Structure):
    _fields_ = [("ContextFlags", wt.DWORD), ("Dr0", wt.DWORD), ("Dr1", wt.DWORD), ("Dr2", wt.DWORD), ("Dr3", wt.DWORD),
                ("Dr6", wt.DWORD), ("Dr7", wt.DWORD), ("FloatSave", ctypes.c_byte * 112),
                ("SegGs", wt.DWORD), ("SegFs", wt.DWORD), ("SegEs", wt.DWORD), ("SegDs", wt.DWORD),
                ("Edi", wt.DWORD), ("Esi", wt.DWORD), ("Ebx", wt.DWORD), ("Edx", wt.DWORD), ("Ecx", wt.DWORD),
                ("Eax", wt.DWORD), ("Ebp", wt.DWORD), ("Eip", wt.DWORD), ("SegCs", wt.DWORD), ("EFlags", wt.DWORD),
                ("Esp", wt.DWORD), ("SegSs", wt.DWORD), ("ExtendedRegisters", ctypes.c_byte * 512)]


k32.CreateProcessW.argtypes = [wt.LPCWSTR, wt.LPWSTR, ctypes.c_void_p, ctypes.c_void_p, wt.BOOL, wt.DWORD,
                               ctypes.c_void_p, wt.LPCWSTR, ctypes.POINTER(STARTUPINFOW), ctypes.POINTER(PROCESS_INFORMATION)]
k32.WaitForDebugEvent.argtypes = [ctypes.POINTER(DEBUG_EVENT), wt.DWORD]
k32.ContinueDebugEvent.argtypes = [wt.DWORD, wt.DWORD, wt.DWORD]
k32.ReadProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
k32.WriteProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
k32.FlushInstructionCache.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_size_t]
k32.OpenThread.restype = wt.HANDLE
k32.OpenThread.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
k32.Wow64GetThreadContext.argtypes = [wt.HANDLE, ctypes.POINTER(WOW64_CONTEXT)]
k32.Wow64SetThreadContext.argtypes = [wt.HANDLE, ctypes.POINTER(WOW64_CONTEXT)]
k32.GetFinalPathNameByHandleW.argtypes = [wt.HANDLE, wt.LPWSTR, wt.DWORD, wt.DWORD]
k32.CloseHandle.argtypes = [wt.HANDLE]
k32.DebugSetProcessKillOnExit.argtypes = [wt.BOOL]
k32.DebugActiveProcess.argtypes = [wt.DWORD]


def load_targets(tsv):
    """Driver-owned virtual method bodies (unrebased) -> list of 'Class::slot name'."""
    out = defaultdict(list)
    with open(tsv, encoding="utf-8") as f:
        for r in csv.DictReader(f, delimiter="\t"):
            if not r["class"].startswith("P_D3D"):
                continue
            n = r["name"]
            if n.startswith("e2mfc.dll!") or "!" in n:
                continue
            short = n.split("@")[0].lstrip("?") if n else "?"
            out[int(r["target"], 16)].append(f"{r['class']}[{r['slot']}] {short}")
    return out


class Tracer:
    def __init__(self, a):
        self.a = a
        self.targets = load_targets(a.vtables)
        self.modules = {}            # base -> (name, size)
        self.bps = {}                # live address -> original byte
        self.rebased = {}            # live address -> unrebased target
        self.rearm = {}              # thread id -> address to re-arm after the single step
        self.threads = {}
        self.stats = defaultdict(lambda: {"hits": 0, "callers": Counter(), "samples": [], "values": Counter()})
        self.driver_base = None
        self.t0 = time.time()
        self.last_dump = 0
        self.exceptions = []

    # memory ---------------------------------------------------------------
    def read(self, addr, n):
        buf = ctypes.create_string_buffer(n)
        done = ctypes.c_size_t()
        if not k32.ReadProcessMemory(self.hp, addr, buf, n, ctypes.byref(done)):
            return b""
        return buf.raw[:done.value]

    def write(self, addr, data):
        done = ctypes.c_size_t()
        k32.WriteProcessMemory(self.hp, addr, data, len(data), ctypes.byref(done))
        k32.FlushInstructionCache(self.hp, addr, len(data))

    def u32(self, addr):
        b = self.read(addr, 4)
        return struct.unpack("<I", b)[0] if len(b) == 4 else None

    def ctx(self, tid):
        c = WOW64_CONTEXT()
        c.ContextFlags = WOW64_CONTEXT_FULL
        k32.Wow64GetThreadContext(self.thread(tid), ctypes.byref(c))
        return c

    def set_ctx(self, tid, c):
        k32.Wow64SetThreadContext(self.thread(tid), ctypes.byref(c))

    def thread(self, tid):
        if tid not in self.threads:
            self.threads[tid] = k32.OpenThread(THREAD_ALL_ACCESS, False, tid)
        return self.threads[tid]

    # modules --------------------------------------------------------------
    def add_module(self, base, hfile, fallback):
        name = fallback
        if hfile:
            buf = ctypes.create_unicode_buffer(1024)
            if k32.GetFinalPathNameByHandleW(hfile, buf, 1024, 0):
                name = os.path.basename(buf.value)
            k32.CloseHandle(hfile)
        lfanew = self.u32(base + 0x3C) or 0
        size = self.u32(base + lfanew + 0x50) or 0x1000
        self.modules[base] = (name.lower(), size)
        if name.lower() == "e2_d3d8_driver_mfc.dll":
            self.driver_base = base
            for t in self.targets:
                live = base + (t - DRIVER_PREFERRED_BASE)
                orig = self.read(live, 1)
                if orig:
                    self.bps[live] = orig
                    self.rebased[live] = t
                    self.write(live, b"\xcc")
            print(f"[trace] driver at 0x{base:08x}, {len(self.bps)} breakpoints", flush=True)

    def where(self, addr):
        for base, (name, size) in self.modules.items():
            if base <= addr < base + size:
                return f"{name}+0x{addr - base:x}"
        return f"0x{addr:08x}"

    # hits -----------------------------------------------------------------
    def on_hit(self, tid, live):
        t = self.rebased[live]
        c = self.ctx(tid)
        ret = self.u32(c.Esp) or 0
        args = [self.u32(c.Esp + 4 + 4 * i) for i in range(self.a.args)]
        key = f"0x{t:08x}"
        s = self.stats[key]
        s["hits"] += 1
        s["callers"][self.where(ret)] += 1
        state_fn = any(x.split()[-1] in ("setRenderState", "setTextureStageState", "setTransform") for x in self.targets[t])
        if state_fn:
            s["values"][" ".join("%x" % (v or 0) for v in args[:3])] += 1
        if len(s["samples"]) < 12:
            s["samples"].append({"this": f"0x{c.Ecx:08x}", "ret": self.where(ret),
                                 "args": ["0x%x" % (v or 0) for v in args]})
        cap = self.a.cap_state if state_fn else self.a.cap
        # step over the original instruction, re-arm afterwards unless the cap is reached
        self.write(live, self.bps[live])
        c.Eip = live
        if s["hits"] < cap:
            c.EFlags |= 0x100
            self.rearm[tid] = live
        else:
            del self.bps[live]
        self.set_ctx(tid, c)

    def dump(self):
        out = {"seconds": round(time.time() - self.t0, 1), "driver_base": f"0x{(self.driver_base or 0):08x}",
               "modules": {n: f"0x{b:08x}" for b, (n, _) in self.modules.items()},
               "exceptions": self.exceptions, "methods": {}}
        for t, labels in sorted(self.targets.items()):
            key = f"0x{t:08x}"
            s = self.stats.get(key)
            entry = {"labels": labels, "hits": s["hits"] if s else 0}
            if s:
                entry["callers"] = dict(s["callers"].most_common())
                entry["samples"] = s["samples"]
                if s["values"]:
                    entry["distinct_values"] = len(s["values"])
                    entry["values"] = dict(s["values"].most_common(400))
            out["methods"][key] = entry
        os.makedirs(self.a.out, exist_ok=True)
        tmp = os.path.join(self.a.out, "driver_trace.json.tmp")
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(out, f, indent=1)
        os.replace(tmp, os.path.join(self.a.out, "driver_trace.json"))

    # loop -----------------------------------------------------------------
    def wait_for_process(self, name, timeout):
        """Poll for a process started by someone else (Steam's DRM stub relaunches the exe through Steam)."""
        import subprocess
        t_end = time.time() + timeout
        while time.time() < t_end:
            out = subprocess.run(["tasklist", "/fi", f"imagename eq {name}", "/fo", "csv", "/nh"],
                                 capture_output=True, text=True).stdout
            for line in out.splitlines():
                parts = [p.strip('"') for p in line.split('","')]
                if len(parts) > 1 and parts[0].lower() == name.lower():
                    return int(parts[1])
            time.sleep(0.05)
        sys.exit(f"{name} did not start within {timeout} s")

    def run(self):
        self.hp = None
        if self.a.attach:
            print(f"[trace] waiting for {self.a.attach} (start the game from Steam)", flush=True)
            pid = self.wait_for_process(self.a.attach, self.a.attach_timeout)
            if not k32.DebugActiveProcess(pid):
                raise ctypes.WinError(ctypes.get_last_error())
            print(f"[trace] attached to pid {pid}", flush=True)
        else:
            exe = os.path.join(self.a.game, "maxpayne.exe")
            si = STARTUPINFOW()
            si.cb = ctypes.sizeof(si)
            pi = PROCESS_INFORMATION()
            cmd = ctypes.create_unicode_buffer(f'"{exe}" ' + " ".join(self.a.game_args))
            if not k32.CreateProcessW(exe, cmd, None, None, False, DEBUG_ONLY_THIS_PROCESS, None, self.a.game,
                                      ctypes.byref(si), ctypes.byref(pi)):
                raise ctypes.WinError(ctypes.get_last_error())
            self.hp = pi.hProcess
        k32.DebugSetProcessKillOnExit(False)
        ev = DEBUG_EVENT()
        while True:
            if not k32.WaitForDebugEvent(ctypes.byref(ev), 1000):
                if time.time() - self.last_dump > 10:
                    self.dump()
                    self.last_dump = time.time()
                continue
            code, tid = ev.dwDebugEventCode, ev.dwThreadId
            status = DBG_CONTINUE
            if code == CREATE_PROCESS:
                if self.hp is None:
                    self.hp = ev.u.CreateProcessInfo.hProcess
                self.threads[tid] = ev.u.CreateProcessInfo.hThread
                self.add_module(ev.u.CreateProcessInfo.lpBaseOfImage, ev.u.CreateProcessInfo.hFile, "maxpayne.exe")
            elif code == CREATE_THREAD:
                self.threads[tid] = ev.u.CreateThread.hThread
            elif code == LOAD_DLL:
                self.add_module(ev.u.LoadDll.lpBaseOfDll, ev.u.LoadDll.hFile, "?")
            elif code == UNLOAD_DLL:
                self.modules.pop(ev.u.UnloadDll.lpBaseOfDll, None)
            elif code == EXIT_PROCESS:
                print(f"[trace] game exited, code 0x{ev.u.Exception.ExceptionRecord.ExceptionCode:08x}", flush=True)
                self.dump()
                return
            elif code == EXCEPTION_DEBUG_EVENT:
                rec = ev.u.Exception.ExceptionRecord
                addr = rec.ExceptionAddress or 0
                if rec.ExceptionCode in BP_CODES and addr in self.bps:
                    self.on_hit(tid, addr)
                elif rec.ExceptionCode in BP_CODES and addr in self.rebased:
                    # Stale int3: another thread hit it before we restored the byte (cap reached or mid step).
                    # The original byte is back, so rerun the instruction from its start.
                    c = self.ctx(tid)
                    c.Eip = addr
                    self.set_ctx(tid, c)
                elif rec.ExceptionCode in STEP_CODES and tid in self.rearm:
                    live = self.rearm.pop(tid)
                    if live in self.bps:
                        self.write(live, b"\xcc")
                elif rec.ExceptionCode in BP_CODES:
                    pass  # loader breakpoints
                else:
                    status = DBG_EXCEPTION_NOT_HANDLED
                    # C++ throws (0xe06d7363) are normal first-chance events; anything second-chance is a crash.
                    if rec.ExceptionCode != 0xE06D7363 or not ev.u.Exception.dwFirstChance:
                        line = (f"[trace] exception 0x{rec.ExceptionCode:08x} at {self.where(addr)} "
                                f"first_chance={ev.u.Exception.dwFirstChance} t={time.time() - self.t0:.1f}s")
                        print(line, flush=True)
                        self.exceptions.append(line)
            k32.ContinueDebugEvent(ev.dwProcessId, tid, status)
            if time.time() - self.last_dump > 10:
                self.dump()
                self.last_dump = time.time()


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    p = argparse.ArgumentParser()
    p.add_argument("game")
    p.add_argument("out")
    p.add_argument("--vtables", default=os.path.join(here, "..", "docs", "driver_vtables.tsv"))
    p.add_argument("--cap", type=int, default=300)
    p.add_argument("--cap-state", type=int, default=20000)
    p.add_argument("--args", type=int, default=6)
    p.add_argument("--attach", metavar="EXE_NAME", help="attach to this process instead of starting it (Steam builds)")
    p.add_argument("--attach-timeout", type=int, default=120)
    p.add_argument("game_args", nargs="*")
    a = p.parse_args()
    if struct.calcsize("P") != 8:
        sys.exit("needs 64-bit Python")
    Tracer(a).run()


if __name__ == "__main__":
    main()
