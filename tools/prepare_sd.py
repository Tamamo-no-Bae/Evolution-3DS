"""Put the Evolution 3DS port on an SD card (or into a folder to copy over).

usage: python tools/prepare_sd.py [target]      target: SD card root (e.g. E:\\) or a folder;
                                                 default run/sd_hw
Writes <target>/3ds/evolution/: evolution.3dsx, fonts.bin and game/ (a copy of
C:\\Games\\Evolution without MOVIES, the fix backup, manuals/zips, help and .evo saves).
Files already on the target that match (game data: same size) are skipped, nothing is deleted, and the
game folder is only read. Saves and registry.dat live in 3ds/evolution/ and are kept.
"""
import filecmp, os, shutil, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GAME_SRC = os.environ.get('EVO_GAME', r'C:\Games\Evolution')
SKIP_DIRS = ('EvolutionFix12_backup',)   # MOVIES: only the 15 fps files (the 3DS build asks for those)
SKIP_EXT = ('.pdf', '.zip', '.evo', '.hlp')


def copy_if_changed(src, dst):
    if os.path.exists(dst) and os.path.getsize(dst) == os.path.getsize(src):
        # same size: game data is skipped; small files (the 3dsx, fonts) are compared byte for byte
        if os.path.getsize(src) > (32 << 20) or filecmp.cmp(src, dst, shallow=False):
            return 0
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copyfile(src, dst)
    return 1


def main():
    target = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, 'run', 'sd_hw'))
    if os.path.normcase(target).startswith(os.path.normcase(GAME_SRC)):
        sys.exit('refusing to write inside the game folder')
    base = os.path.join(target, '3ds', 'evolution')
    n = 0
    n += copy_if_changed(os.path.join(ROOT, 'port3ds', 'evolution.3dsx'), os.path.join(base, 'evolution.3dsx'))
    n += copy_if_changed(os.path.join(ROOT, 'run', 'fonts.bin'), os.path.join(base, 'fonts.bin'))
    for dp, dn, fn in os.walk(GAME_SRC):
        dn[:] = [d for d in dn if d.upper() not in SKIP_DIRS]
        rel = os.path.relpath(dp, GAME_SRC)
        for f in fn:
            if f.lower().endswith(SKIP_EXT):
                continue
            if os.path.basename(dp).upper() == 'MOVIES' and not f.lower().endswith('_15.smk'):
                continue
            dst_rel = rel
            if os.path.basename(dp).upper() == 'BC':   # MOVIESc is a PC-side backup: only the 15 fps intro, put with the other movies
                if f.upper() != 'INTRO_15.SMK':
                    continue
                dst_rel = os.path.dirname(rel)
            n += copy_if_changed(os.path.join(dp, f), os.path.normpath(os.path.join(base, 'game', dst_rel, f)))
    old_bc = os.path.join(base, 'game', 'MOVIES', 'bc')   # earlier layouts put the intro there
    if os.path.isdir(old_bc):
        shutil.rmtree(old_bc)
        print('removed', old_bc)
    at = os.path.join(base, 'autotest.txt')
    if os.path.exists(at):
        print('note: %s exists; it drives a scripted test run - delete it for normal play' % at)
    print('%d files copied to %s' % (n, base))


if __name__ == '__main__':
    main()
