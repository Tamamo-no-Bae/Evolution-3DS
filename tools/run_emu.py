"""Self-terminating Azahar test run for the Evolution 3DS port (own Azahar copy, old-3DS mode).

usage: python tools/run_emu.py <out_dir> <rom.3dsx> [timeout_sec] [log_name] [autotest.txt]

- log_name (default aoelog.txt) is watched in sdmc:/3ds/aoe; the run ends when it contains
  'autotest: quit', 'done' on its own line or 'FATAL', or on timeout
- kills only Azahar processes started from this project's copy (twin sessions run their own)
- copies the log and shots/*.bmp (as png) to out_dir
"""
import os, shutil, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
AZ = os.path.join(ROOT, 'tools', 'azahar', 'azahar-windows-msvc-2127.1')
EXE = os.path.join(AZ, 'azahar.exe')
SD = os.path.join(AZ, 'user', 'sdmc', '3ds', 'evolution')


def own_pids():
    ps = ("Get-CimInstance Win32_Process -Filter \"Name='azahar.exe'\" | "
          "ForEach-Object { \"$($_.ProcessId)|$($_.ExecutablePath)\" }")
    r = subprocess.run(['powershell', '-NoProfile', '-Command', ps], capture_output=True, text=True)
    mine = os.path.normcase(os.path.abspath(EXE))
    out = []
    for line in r.stdout.splitlines():
        pid, _, path = line.strip().partition('|')
        if pid.isdigit() and path and os.path.normcase(os.path.abspath(path)) == mine:
            out.append(int(pid))
    return out


def kill():
    for pid in own_pids():
        subprocess.run(['taskkill', '/F', '/PID', str(pid)], capture_output=True)
    for _ in range(20):
        if not own_pids():
            return
        time.sleep(0.5)


GAME_SRC = os.environ.get('EVO_GAME', r'C:\Games\Evolution')
SKIP = ('EvolutionFix12_backup',)


def stage_game():
    """hardlink the installed Pocket PC game folder into sdmc:/3ds/aoe/game (incl. aoeppc.exe + fmodce.dll: the port loads them at boot)"""
    dst_root = os.path.join(SD, 'game')
    for dp, dn, fn in os.walk(GAME_SRC):
        dn[:] = [d for d in dn if d not in SKIP]
        rel = os.path.relpath(dp, GAME_SRC)
        for f in fn:
            if f.lower().endswith(('.pdf', '.zip', '.evo', '.hlp')):
                continue
            if os.path.basename(dp).upper() == 'MOVIES' and not f.lower().endswith('_15.smk'):
                continue
            dst_rel = rel
            if os.path.basename(dp).upper() == 'BC':   # only the 15 fps intro, put with the other movies (as on the SD card)
                if f.upper() != 'INTRO_15.SMK':
                    continue
                dst_rel = os.path.dirname(rel)
            d = os.path.join(dst_root, dst_rel, f)
            if not os.path.exists(d):
                os.makedirs(os.path.dirname(d), exist_ok=True)
                os.link(os.path.join(dp, f), d)


def main():
    out, rom = sys.argv[1], os.path.abspath(sys.argv[2])
    timeout = float(sys.argv[3]) if len(sys.argv) > 3 else 60
    logname = sys.argv[4] if len(sys.argv) > 4 else 'log.txt'
    script = sys.argv[5] if len(sys.argv) > 5 else None
    os.makedirs(out, exist_ok=True)
    os.makedirs(SD, exist_ok=True)
    kill()
    stage_game()
    log = os.path.join(SD, logname)
    if os.path.exists(log):
        os.remove(log)
    shots = os.path.join(SD, 'shots')
    if os.path.isdir(shots):
        shutil.rmtree(shots)
    at = os.path.join(SD, 'autotest.txt')
    if script:
        shutil.copyfile(script, at)
    elif os.path.exists(at):
        os.remove(at)
    shutil.copyfile(os.path.join(ROOT, 'run', 'fonts.bin'), os.path.join(SD, 'fonts.bin'))
    p = subprocess.Popen([EXE, rom], stdout=open(os.path.join(out, 'emu_stdout.txt'), 'w'), stderr=subprocess.STDOUT)
    t0 = time.time()
    try:
        while time.time() - t0 < timeout:
            time.sleep(1)
            if p.poll() is not None:
                break
            if os.path.exists(log):
                txt = open(log, 'r', errors='replace').read()
                if 'autotest: quit' in txt or '\ndone\n' in '\n' + txt or 'FATAL' in txt:
                    time.sleep(1)
                    break
        print(f'ran {time.time() - t0:.0f}s')
    finally:
        kill()
        print('leftover azahar instances:', len(own_pids()))
        if script and os.path.exists(at):
            os.remove(at)
        if os.path.exists(log):
            shutil.copyfile(log, os.path.join(out, logname))
            print(open(log, 'r', errors='replace').read()[-3000:])
        if os.path.isdir(shots):
            from PIL import Image
            for n in sorted(os.listdir(shots)):
                if n.endswith('.raw'):
                    shutil.copyfile(os.path.join(shots, n), os.path.join(out, n))
                if n.endswith('.bmp'):
                    Image.open(os.path.join(shots, n)).save(os.path.join(out, n[:-4] + '.png'))
                    print('shot', n[:-4])


if __name__ == '__main__':
    main()
