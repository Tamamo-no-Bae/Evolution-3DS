"""Pack the Evolution 3DS release: release/Evolution_3DS_<date>.zip

usage: python tools/make_release.py [date]        date defaults to today (YYYY-MM-DD)

Contents: 3ds/evolution/evolution.3dsx, PC/ (EvolutionFix12.zip, a freshly built
EvolutionContinue12.zip that yields the exe the port was recompiled from, the SD installer),
README.txt. No game files and no fonts (the installer converts those of the player's Windows). A dated zip that already exists is never overwritten.
"""
import datetime, hashlib, os, subprocess, sys, tempfile, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FIX = os.path.join(os.path.dirname(ROOT), 'Evolution-1997-fix')
PREBUILT = os.path.join(ROOT, 'pc')   # public repo: ready-made PC patch zips instead of the mod's work folder
GAME = os.environ.get('EVO_GAME', r'C:\Games\Evolution')
EXE_SHA1 = '1AD1892106666A1F1307AADCA963D8FEBA3DC00F'   # orig/EvolutionContinue.exe (what gen/ was made from)


def sha1(p):
    return hashlib.sha1(open(p, 'rb').read()).hexdigest().upper()


def build_mod(out):
    r = subprocess.run([sys.executable, os.path.join(FIX, 'mod', 'make_mod_package.py'), GAME,
                        os.path.join(GAME, 'SH33W32.DLL'), out], capture_output=True, text=True)
    if r.returncode:
        sys.exit('mod package build failed:\n' + r.stdout + r.stderr)


def main():
    date = sys.argv[1] if len(sys.argv) > 1 else datetime.date.today().isoformat()
    out = os.path.join(ROOT, 'release', 'Evolution_3DS_%s.zip' % date)
    if os.path.exists(out):
        sys.exit('%s exists: released zips are frozen, use a new date/suffix' % out)
    if sha1(os.path.join(ROOT, 'orig', 'EvolutionContinue.exe')) != EXE_SHA1:
        sys.exit('orig/EvolutionContinue.exe is not the expected build')
    with tempfile.TemporaryDirectory() as tmp:
        fix = os.path.join(FIX, 'EvolutionFix12.zip')
        mod = os.path.join(tmp, 'EvolutionContinue12.zip')
        if os.path.isdir(PREBUILT):
            fix, mod = (os.path.join(PREBUILT, f) for f in ('EvolutionFix12.zip', 'EvolutionContinue12.zip'))
        else:
            build_mod(mod)
        if ("$ExeModSha1   = '%s'" % EXE_SHA1) not in zipfile.ZipFile(mod).read('EvolutionContinue12.ps1').decode('utf-8', 'replace'):
            sys.exit('the mod package yields another exe')
        readme = open(os.path.join(ROOT, 'tools', 'release', 'README.txt'), encoding='utf-8').read().replace('@DATE@', date)
        cmd = ('@echo off\r\n'
               'powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0Evolution3DS_SD.ps1" %*\r\n'
               'pause\r\n')
        os.makedirs(os.path.dirname(out), exist_ok=True)
        with zipfile.ZipFile(out + '.tmp', 'w', zipfile.ZIP_DEFLATED) as z:
            z.write(os.path.join(ROOT, 'port3ds', 'evolution.3dsx'), '3ds/evolution/evolution.3dsx')
            z.write(fix, 'PC/EvolutionFix12.zip')
            z.write(mod, 'PC/EvolutionContinue12.zip')
            z.write(os.path.join(ROOT, 'tools', 'release', 'Evolution3DS_SD.ps1'), 'PC/Evolution3DS_SD.ps1')
            z.write(os.path.join(ROOT, 'tools', 'release', 'MakeFonts.cs'), 'PC/MakeFonts.cs')
            z.writestr('PC/Evolution3DS_SD_INSTALL.cmd', cmd)
            z.writestr('README.txt', readme.replace('\r\n', '\n').replace('\n', '\r\n'))
        os.replace(out + '.tmp', out)
    with zipfile.ZipFile(out) as z:
        for i in z.infolist():
            print('%10d  %s' % (i.file_size, i.filename))
    print('->', out, os.path.getsize(out), 'bytes')


if __name__ == '__main__':
    main()
