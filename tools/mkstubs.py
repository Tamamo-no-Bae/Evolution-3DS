"""Generate gen/stubs.c: a logging stub for every host import that rt/ does not implement.

Stack-argument sizes for stdcall APIs come from zig's mingw lib32 .def files
(decorated Name@N), SMACKW32's own export names, and the SH33W32 shim .def.
"""
import os, re, sys, json, glob
import ziglang

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEN = os.path.join(ROOT, 'gen')
RT = os.path.join(ROOT, 'rt')
DEFDIR = os.path.join(os.path.dirname(ziglang.__file__), 'lib', 'libc', 'mingw', 'lib32')

SMACK = {37: '_SetDirectSoundHWND@4', 3: '_SmackBufferBlit@32', 8: '_SmackBufferClear@8', 6: '_SmackBufferClose@4',
         13: '_SmackBufferCopyPalette@12', 4: '_SmackBufferFocused@4', 12: '_SmackBufferFromScreen@16',
         5: '_SmackBufferNewPalette@12', 2: '_SmackBufferOpen@24', 7: '_SmackBufferSetPalette@4',
         1: '_SmackBufferString@8', 10: '_SmackBufferToBuffer@32', 11: '_SmackBufferToBufferTrans@36',
         18: '_SmackClose@4', 25: '_SmackColorRemap@16', 24: '_SmackColorTrans@8', 19: '_SmackDoFrame@4',
         16: '_SmackFrameRate@4', 26: '_SmackGetTrackData@12', 27: '_SmackGoto@8', 21: '_SmackNextFrame@4',
         14: '_SmackOpen@12', 9: '_SmackSetSystemRes@4', 15: '_SmackSimulate@4', 31: '_SmackSoundCheck@0',
         29: '_SmackSoundInTrack@8', 17: '_SmackSoundOnOff@8', 34: '_SmackSoundUseDW@12',
         38: '_SmackSoundUseDirectSound@4', 33: '_SmackSoundUseMSS@4', 39: '_SmackSoundUseWin@0',
         20: '_SmackSummary@8', 23: '_SmackToBuffer@28', 28: '_SmackToBufferRect@8', 22: '_SmackToScreen@28',
         30: '_SmackVolumePan@16', 32: '_SmackWait@4', 36: '_TimerFunc@20', 35: '_donemarker@20'}
SH33 = {10: 'MemPoolInit@4', 20: 'MemPoolSetPageSize@8', 22: 'MemPoolSetBlockSizeFS@8', 30: 'MemPoolShrink@4',
        34: 'MemPoolSize@4', 46: 'MemPoolWalk@8', 48: 'MemPoolCheck@4', 70: 'MemAllocPtr@12', 72: 'MemFreePtr@4',
        74: 'MemReAllocPtr@12', 77: 'MemSizePtr@4', 79: 'MemCheckPtr@8', 298: '_shi_enterCriticalSection@0',
        299: '_shi_leaveCriticalSection@0'}
DPLAY = {4: 'DirectPlayLobbyCreateA@20'}  # ordinal 4 of dplayx


def def_sizes(dll):
    p = os.path.join(DEFDIR, dll.lower().replace('.dll', '') + '.def')
    res = {}
    if not os.path.exists(p):
        return res
    for l in open(p, encoding='latin1'):
        m = re.match(r'\s*([A-Za-z_][\w]*)@(\d+)', l)
        if m:
            res[m.group(1)] = int(m.group(2))
    return res


def main():
    g = json.load(open(os.path.join(GEN, 'gen.json')))
    impl = set()
    import subprocess
    for f in glob.glob(os.path.join(RT, '*.c')):
        if f.endswith('plat_3ds.c'):
            continue
        out = subprocess.run([sys.executable, '-m', 'ziglang', 'cc', '-E', '-P', '-I', RT, '-I', GEN, f],
                             capture_output=True, text=True, errors='replace').stdout
        impl |= set(re.findall(r'void\s+(H_\w+)\s*\(\s*CPU\s*\*\s*c\s*\)\s*\{', out))
    cache = {}
    out = ['#include "rec.h"', '#include "funcs.h"', 'void host_unimpl(CPU *c, const char *name);', '']
    info = []
    missing = []
    for dll, name, ordn, sym in g['host']:
        disp = '%s!%s' % (dll, name if name else '#%d' % ordn)
        nbytes = None
        if dll == 'MSVCRT.DLL' or dll == 'MSVCIRT.DLL':
            nbytes = -1
        elif dll == 'SMACKW32.DLL' and ordn in SMACK:
            nbytes = int(SMACK[ordn].split('@')[1]); disp += ' ' + SMACK[ordn]
        elif dll == 'SH33W32.DLL' and ordn in SH33:
            nbytes = int(SH33[ordn].split('@')[1]); disp += ' ' + SH33[ordn]
        elif dll == 'DPLAYX.DLL' and ordn in DPLAY:
            nbytes = int(DPLAY[ordn].split('@')[1])
        else:
            if dll not in cache:
                cache[dll] = def_sizes(dll)
            nbytes = cache[dll].get(name)
        info.append((sym, disp, nbytes))
        if sym in impl:
            continue
        if nbytes is None:
            missing.append(disp)
            pop = 'RET_CDECL();'
        elif nbytes < 0:
            pop = 'RET_CDECL();'
        else:
            pop = 'RET_STD(%d);' % (nbytes // 4)
        out.append('HOSTFN(%s) { host_unimpl(c, "%s"); c->eax = 0; %s }' % (sym, disp, pop))
    out.append('')
    out.append('const char *host_name(uint32_t idx) { static const char *n[] = {')
    for sym, disp, nb in info:
        out.append('  "%s",' % disp)
    out.append('}; return idx < %d ? n[idx] : "?"; }' % len(info))
    out.append('const int host_nargs[] = {' + ','.join(str(-1 if nb is None or nb < 0 else nb // 4) for s, d, nb in info) + '};')
    open(os.path.join(GEN, 'stubs.c'), 'w').write('\n'.join(out) + '\n')
    print('stubs: %d of %d host imports unimplemented; unknown arg size: %d' % (
        len(info) - len([1 for s, d, n in info if s in impl]), len(info), len(missing)))
    for m in missing:
        print('  ?', m)


if __name__ == '__main__':
    main()
