"""Write out/build/sndmfc/sndmfc.def: the original sndmfc.dll export names (the 70 maxpayne.exe imports) mapped to
our wrapper functions, whose decorated __fastcall names (@name@bytes) are read from the compiled object.

Usage: python tools/make_sndmfc_def.py <sndmfc.obj> <out .def>   (run from the MSVC environment: needs dumpbin)
"""
import re
import subprocess
import sys

EXPORTS = {
    "??0S_Listener@@QAE@ABV0@@Z": "xListener_ctorCopy",
    "??0S_Listener@@QAE@ABV?$M_Vector3Template@M@@ABV?$M_Matrix3Template@M@@0MM@Z": "xListener_ctor",
    "??0S_Sound@@QAE@PBDIMMPAVS_Listener@@H@Z": "xSound_ctorArgs",
    "??0S_Sound@@QAE@XZ": "xSound_ctor",
    "??0S_SoundOmni@@QAE@XZ": "xOmni_ctor",
    "??1S_Sound@@UAE@XZ": "xSound_dtor",
    "??1S_SoundOmni@@UAE@XZ": "xOmni_dtor",
    "?addTo@S_Sound@@UAEXPAVP_BaseObject@@@Z": "xSound_addTo",
    "?attach@S_Sound@@QAEXPAVS_Listener@@@Z": "xSound_attach",
    "?construct@S_Sound@@QAEXABV1@@Z": "xSound_constructCopy",
    "?construct@S_Sound@@QAEXPBDIMMPAVS_Listener@@H@Z": "xSound_construct",
    "?construct@S_SoundOmni@@QAEXABV1@@Z": "xOmni_constructCopy",
    "?construct@S_SoundOmni@@QAEXPBDIMMABV?$M_Vector3Template@M@@MM1PAVS_Listener@@H@Z": "xOmni_construct",
    "?destruct@S_Sound@@QAEXXZ": "xSound_destruct",
    "?destruct@S_SoundOmni@@QAEXXZ": "xOmni_destruct",
    "?executeAlways@S_Sound@@UAE_NXZ": "xSound_executeAlways",
    "?getChannelCount@S_Listener@@SIHXZ": "xListener_getChannelCount",
    "?getEffectsVolume@S_Listener@@QAEMXZ": "xListener_getEffectsVolume",
    "?getFalloff@S_SoundOmni@@QAEMXZ": "xOmni_getFalloff",
    "?getFileName@S_Sound@@QBEABVrs@std@@XZ": "xSound_getFileName",
    "?getFirstDevice@S_Listener@@SIPAVS_Device@@XZ": "xListener_getFirstDevice",
    "?getFrequency@S_Sound@@QAEMXZ": "xSound_getFrequency",
    "?getGUID@S_Device@@QBEPBU_GUID@@XZ": "xDevice_getGUID",
    "?getInternalPriority@S_Sound@@QBEMXZ": "xSound_getInternalPriority",
    "?getMusicVolume@S_Listener@@QAEMXZ": "xListener_getMusicVolume",
    "?getNextDevice@S_Listener@@SIPAVS_Device@@XZ": "xListener_getNextDevice",
    "?getNullDeviceGUID@S_Device@@SIPAU_GUID@@XZ": "xDevice_getNullDeviceGUID",
    "?getObjectType@S_Sound@@UBEPBDXZ": "xSound_getObjectType",
    "?getObjectType@S_SoundOmni@@UBEPBDXZ": "xOmni_getObjectType",
    "?getPlayingPosition@S_Sound@@QAEIXZ": "xSound_getPlayingPosition",
    "?getSamplesPerSecond@S_Sound@@QAEIXZ": "xSound_getSamplesPerSecond",
    "?getSoundOnChannel@S_Listener@@SIPBVS_Sound@@H@Z": "xListener_getSoundOnChannel",
    "?isSoundPlaying@S_Sound@@QAE_NXZ": "xSound_isSoundPlaying",
    "?killProgramFocus@S_Listener@@SIX_N@Z": "xListener_killProgramFocus",
    "?mute@S_Listener@@QAEXXZ": "xListener_mute",
    "?pause@S_Listener@@QAEX_N@Z": "xListener_pause",
    "?play@S_Sound@@QAEXXZ": "xSound_play",
    "?restart@S_Sound@@QAE_NXZ": "xSound_restart",
    "?resume@S_Listener@@QAEXXZ": "xListener_resume",
    "?set2DSoundFrequency@S_Listener@@QAEMM@Z": "xListener_set2DSoundFrequency",
    "?set3DSoundFrequency@S_Listener@@QAEMM@Z": "xListener_set3DSoundFrequency",
    "?setActive@S_Listener@@QAEXXZ": "xListener_setActive",
    "?setAudibility@S_Sound@@QAEX_N@Z": "xSound_setAudibility",
    "?setEffectsVolume@S_Listener@@QAEMM@Z": "xListener_setEffectsVolume",
    "?setFalloff@S_SoundOmni@@QAEMM@Z": "xOmni_setFalloff",
    "?setFrequency@S_Sound@@QAEMM@Z": "xSound_setFrequency",
    "?setGlobalEffectsVolume@S_Listener@@SIXM@Z": "xListener_setGlobalEffectsVolume",
    "?setGlobalMusicVolume@S_Listener@@SIXM@Z": "xListener_setGlobalMusicVolume",
    "?setHotspot@S_SoundOmni@@QAEMM@Z": "xOmni_setHotspot",
    "?setID@S_Sound@@QAEXH@Z": "xSound_setID",
    "?setListenerFrequencyAffects@S_Sound@@QAEX_N@Z": "xSound_setListenerFrequencyAffects",
    "?setMusicFrequency@S_Listener@@QAEMM@Z": "xListener_setMusicFrequency",
    "?setMusicVolume@S_Listener@@QAEMM@Z": "xListener_setMusicVolume",
    "?setPlayStart@S_Sound@@QAEXI@Z": "xSound_setPlayStart",
    "?setPosition@S_SoundOmni@@UAEXABV?$M_Vector3Template@M@@@Z": "xOmni_setPositionV",
    "?setPosition@S_SoundOmni@@UAEXMMM@Z": "xOmni_setPosition3",
    "?setPriority@S_Sound@@QAEMM@Z": "xSound_setPriority",
    "?setProgramFocus@S_Listener@@SIXXZ": "xListener_setProgramFocus",
    "?setProperties@S_Listener@@SIXIIW4Speakers@1@PAVS_Device@@PAUHWND__@@@Z": "xListener_setProperties",
    "?setRepeatCount@S_Sound@@QAEII@Z": "xSound_setRepeatCount",
    "?setThreadPriority@S_Listener@@SIXH@Z": "xListener_setThreadPriority",
    "?setUpdateInterval@S_Listener@@SIXM@Z": "xListener_setUpdateInterval",
    "?setUpdateMechanism@S_Listener@@SIXW4UpdateMechanism@1@@Z": "xListener_setUpdateMechanism",
    "?setVolume@S_Sound@@QAEMM@Z": "xSound_setVolume",
    "?stop@S_Listener@@QAEXXZ": "xListener_stop",
    "?stop@S_Sound@@QAEXXZ": "xSound_stop",
    "?unmute@S_Listener@@QAEXXZ": "xListener_unmute",
    "?update@S_Listener@@SIXXZ": "xListener_update",
}
DATA = {}  # S_Sound::STREAM / MUSIC / DESTROY are exported with __declspec(dllexport) in the source


def main():
    obj, out = sys.argv[1], sys.argv[2]
    syms = subprocess.run(["dumpbin", "/symbols", obj], capture_output=True, text=True).stdout
    decorated = {m.group(1): m.group(0) for m in re.finditer(r"@(x\w+)@\d+", syms)}
    missing = [w for w in EXPORTS.values() if w not in decorated]
    if missing:
        sys.exit("missing wrappers: " + ", ".join(missing))
    with open(out, "w") as f:
        f.write("LIBRARY sndmfc.dll\nEXPORTS\n")
        for name, w in EXPORTS.items():
            f.write("    %s=%s\n" % (name, decorated[w]))
        for name, sym in DATA.items():
            f.write("    \"%s\"=%s DATA\n" % (name, sym))  # quoted: unquoted, '@' would be read as an ordinal
    print("%d functions, %d data -> %s" % (len(EXPORTS), len(DATA), out))


if __name__ == "__main__":
    main()
