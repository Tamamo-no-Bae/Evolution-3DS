#!/bin/sh
# Build the PC development host: build/pc/evo.exe
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"
python -X utf8 tools/mkstubs.py
OUT=${OUT:-build/pc}; mkdir -p $OUT
CC="python -m ziglang cc -target x86_64-windows-gnu"
CFLAGS="-O2 -w -Irt -Igen -fno-strict-aliasing ${EXTRA_CFLAGS}"
# generated code (cached by timestamp)
ls gen/f_*.c | xargs -P 12 -I{} sh -c 'o='$OUT'/$(basename {} .c).o; if [ ! -f $o ] || [ {} -nt $o ] || [ rt/rec.h -nt $o ]; then '"$CC $CFLAGS"' -c {} -o $o || exit 255; fi'
for f in gen/tables.c gen/stubs.c rt/core.c rt/crt.c rt/k32.c rt/eh.c rt/fntrace.c rt/smacker.c rt/plat_win.c $(ls rt/w_*.c 2>/dev/null); do
  o=$OUT/$(basename $f .c).o
  echo "$CC $CFLAGS -c $f -o $o"
done | xargs -P 12 -I{} sh -c '{}'
$CC -O2 -o $OUT/evo.exe $OUT/*.o -lgdi32 -luser32 -lwinmm -Wl,--stack,16777216
echo built $OUT/evo.exe
