// Entry points of the game's own DLLs that the original sndmfc.dll imports (e2mfc: P_BaseObject; rlmfc: R_Timer,
// R_File, R_System). Resolved by name at first use (GetProcAddress), called as __thiscall through __fastcall
// pointers (this in ecx, edx unused, the rest on the stack: the same layout).
#pragma once
#include <windows.h>
#include <stdint.h>

namespace imp {

inline void* proc(const char* dll, const char* name)
{
    HMODULE m = GetModuleHandleA(dll);
    if (!m) m = LoadLibraryA(dll);
    return m ? (void*)GetProcAddress(m, name) : nullptr;
}
inline void* e2(const char* name) { return proc("e2mfc.dll", name); }
inline void* rl(const char* name) { return proc("rlmfc.dll", name); }

// ---- P_BaseObject (e2mfc) ----
typedef void(__fastcall* thiscall0)(void*, void*);
inline void base_ctor(void* o) { static thiscall0 f = (thiscall0)e2("??0P_BaseObject@@QAE@XZ"); f(o, 0); }
inline void base_dtor(void* o) { static thiscall0 f = (thiscall0)e2("??1P_BaseObject@@UAE@XZ"); f(o, 0); }
inline void base_calc_world(void* o)
{
    static thiscall0 f = (thiscall0)e2("?calculateObjectToWorldMatrix@P_BaseObject@@IAEXXZ");
    f(o, 0);
}
inline void base_invalidate(void* o)
{
    static thiscall0 f = (thiscall0)e2("?invalidateMatrices@P_BaseObject@@IAEXXZ");
    f(o, 0);
}
inline void base_add_to(void* o, void* container)
{
    typedef void(__fastcall * f_t)(void*, void*, void*);
    static f_t f = (f_t)e2("?addTo@P_BaseObject@@UAEXPAVP_ObjectContainer@@@Z");
    f(o, 0, container);
}
inline void base_set_position(void* o, const float* v)
{
    typedef void(__fastcall * f_t)(void*, void*, const float*);
    static f_t f = (f_t)e2("?setPosition@P_BaseObject@@UAEXABV?$M_Vector3Template@M@@@Z");
    f(o, 0, v);
}

// ---- R_Timer (rlmfc), embedded in S_Sound at +0x1b9 ----
inline void timer_ctor(void* t) { static thiscall0 f = (thiscall0)rl("??0R_Timer@@QAE@XZ"); f(t, 0); }
inline void timer_dtor(void* t) { static thiscall0 f = (thiscall0)rl("??1R_Timer@@QAE@XZ"); f(t, 0); }
inline void timer_reset(void* t) { static thiscall0 f = (thiscall0)rl("?reset@R_Timer@@QAEXXZ"); f(t, 0); }
inline void timer_pause(void* t) { static thiscall0 f = (thiscall0)rl("?pause@R_Timer@@QAEXXZ"); f(t, 0); }
inline void timer_resume(void* t) { static thiscall0 f = (thiscall0)rl("?resume@R_Timer@@QAEXXZ"); f(t, 0); }
inline float timer_age(const void* t)
{
    typedef float(__fastcall * f_t)(const void*, void*);
    static f_t f = (f_t)rl("?getAge@R_Timer@@QBEMXZ");
    return f(t, 0);
}
inline void timer_set_age(void* t, float a)
{
    typedef void(__fastcall * f_t)(void*, void*, float);
    static f_t f = (f_t)rl("?setAge@R_Timer@@QAEXM@Z");
    f(t, 0, a);
}

// ---- R_System::getAppAge on the global Sys ----
inline double app_age()
{
    typedef double(__fastcall * f_t)(void*, void*);
    static f_t f = (f_t)rl("?getAppAge@R_System@@QAENXZ");
    static void** sys = (void**)rl("?Sys@@3PAVR_System@@A");
    return f(*sys, 0);
}

// ---- R_File (the game's file system: loose files and .ras archives) on the global File ----
inline void* file_obj()
{
    static void** file = (void**)rl("?File@@3PAVR_File@@A");
    return *file;
}
inline int file_where(const char* name)
{
    typedef int(__fastcall * f_t)(void*, void*, const char*);
    static f_t f = (f_t)rl("?where@R_File@@QAE?AW4Location@1@PBD@Z");
    return f(file_obj(), 0, name);
}
inline unsigned file_size(const char* name)
{
    typedef unsigned(__fastcall * f_t)(void*, void*, const char*);
    static f_t f = (f_t)rl("?size@R_File@@QAEIPBD@Z");
    return f(file_obj(), 0, name);
}
inline char* file_load(const char* name, unsigned size)
{
    typedef char*(__fastcall * f_t)(void*, void*, const char*, unsigned);
    static f_t f = (f_t)rl("?load@R_File@@QAEPADPBDI@Z");
    return f(file_obj(), 0, name, size);
}
inline void file_free(char* p)
{
    typedef void(__fastcall * f_t)(void*, void*, char*);
    static f_t f = (f_t)rl("?free@R_File@@QAEXPAD@Z");
    f(file_obj(), 0, p);
}

// ---- R_FileStream (rlmfc): how the original S_WaveLoader opens sounds (0x18-byte object; ours gets more room).
// The constructor throws R_FileException_FileNotFound for a missing file.
inline void* stream_open(const char* name)
{
    typedef void*(__fastcall * ctor_t)(void*, void*, const char*, int);
    static ctor_t f = (ctor_t)rl("??0R_FileStream@@QAE@PBDH@Z");
    void* o = calloc(1, 0x80);
    try {
        f(o, 0, name, 0x10000);
    } catch (...) {
        free(o);
        return nullptr;
    }
    return o;
}
inline unsigned stream_size(void* s)
{
    typedef unsigned(__fastcall * f_t)(void*, void*);
    static f_t f = (f_t)rl("?size@R_FileStream@@UBEIXZ");
    return f(s, 0);
}
inline unsigned stream_read(void* s, void* dst, unsigned n)
{
    typedef unsigned(__fastcall * f_t)(void*, void*, void*, unsigned);
    static f_t f = (f_t)rl("?read@R_FileStream@@UAEIPAXI@Z");
    return f(s, 0, dst, n);
}
inline void stream_close(void* s)
{
    static thiscall0 f = (thiscall0)rl("??1R_FileStream@@UAE@XZ");
    f(s, 0);
    free(s);
}

// ---- MSVC6 std::string (msvcp60) for the file name at S_Sound+0x110: the exe reads it through getFileName and
// copies it with msvcp60's reference-counted string, so the buffer must come from msvcp60 itself ----
inline void str_tidy(void* s, bool built)
{
    typedef void(__fastcall * f_t)(void*, void*, bool);
    static f_t f = (f_t)proc("msvcp60.dll",
                             "?_Tidy@?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@AAEX_N@Z");
    f(s, 0, built);
}
inline void str_assign(void* s, const char* p, unsigned n)
{
    typedef void*(__fastcall * f_t)(void*, void*, const char*, unsigned);
    static f_t f = (f_t)proc("msvcp60.dll",
                             "?assign@?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAEAAV12@PBDI@Z");
    f(s, 0, p, n);
}
inline void str_copy(void* s, const void* from)
{
    typedef void*(__fastcall * f_t)(void*, void*, const void*, unsigned, unsigned);
    static f_t f = (f_t)proc(
        "msvcp60.dll", "?assign@?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAEAAV12@ABV12@II@Z");
    f(s, 0, from, 0, 0xffffffffu);
}

}  // namespace imp
