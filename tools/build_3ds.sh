#!/bin/sh
# Build port3ds/evolution.3dsx (generated C must be current: tools/gen.py + tools/mkstubs.py)
ROOT=$(cd "$(dirname "$0")/.." && pwd)
python -X utf8 "$ROOT/tools/mkstubs.py" >/dev/null
sh "$ROOT/tools/dkp.sh" "$ROOT/port3ds" "make -j12 $*" 2>&1 | grep -E " error|undefined|multiple def|built \.\.\.|evolution.3dsx|Error" || true
ls -la "$ROOT/port3ds/evolution.3dsx" 2>/dev/null
