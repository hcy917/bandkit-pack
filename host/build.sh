#!/bin/sh
# 一键复现：按 6 个固件目标逐目标编译「BandKit 卡包主机」→ 打包 .canopus → 校验。
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "$HERE"
CANOPUS=${CANOPUS_CLI:-canopus}
: "${CANOPUS_ROOT:?请 export CANOPUS_ROOT=<Canopus 仓库路径>}"

python3 - <<'PY'
import re
src = open('Canopus.toml', encoding='utf-8').read()
rows = {
 'xiaomi-band-10-3.1.28':  ('BP_T1028', ["0x200a2594","0x200a2598","0x200a25a0","0x0c2f8861","0x0c2f88d9"]),
 'xiaomi-band-10-3.1.33':  ('BP_T1033', ["0x200a24cc","0x200a24d0","0x200a24d8","0x0c2aeea9","0x0c2aef21"]),
 'xiaomi-band-11-4.100.139':('BP_T139',  ["0x200bd3b8","0x200bd3bc","0x200bd3c4","0x0c3a6195"]),
 'xiaomi-band-11-4.100.155':('BP_T155',  ["0x200bd3b8","0x200bd3bc","0x200bd3c4","0x0c3a6195"]),
 'xiaomi-band-11-4.100.179':('BP_T179',  ["0x200bd25c","0x200bd260","0x200bd268","0x0c3a60c1"]),
 'xiaomi-band-11-4.100.230':('BP_T230',  ["0x200bd288","0x200bd28c","0x200bd294","0x0c3a6159"]),
}
for t, (macro, consts) in rows.items():
    s = src.replace('[build]\nsources',
        '[build]\nallowed_constants = [' + ', '.join('"%s"' % c for c in consts) + ']\nsources')
    s = s.replace('defines = ["NDEBUG=1"]', 'defines = ["NDEBUG=1", "%s=1"]' % macro)
    s = re.sub(r'\[targets\]\ninclude = \[.*?\]\n', '[targets]\ninclude = ["%s"]\n' % t, s, flags=re.S)
    open('.build_%s.toml' % macro.replace('BP_', ''), 'w', encoding='utf-8').write(s)
PY

for t in T1028 T1033 T139 T155 T179 T230; do
    "$CANOPUS" build --manifest ".build_$t.toml"
done
rm -f .build_*.toml
"$CANOPUS" package
