#!/bin/bash
# Every test, all three games, before every push (rule 12 in DEVELOPMENT.md): tools/test/run.sh
# Needs: the three .exe files in $CTE_EXES, minhook in /tmp/minhook, the headers in /tmp/fakeout, Wine (all in DEVELOPMENT.md, "Starting a new chat").
cd "$(dirname "$0")/../.."; M=/tmp/cte-mods; bad=0
grep -qE "^[0-9]+\.[0-9]+\.[0-9]+$" version.txt || { echo "== version.txt is empty or not a version"; bad=1; }
python3 - "$M" <<'P'
import sys, os, glob, zipfile, urllib.request
m = sys.argv[1]
for z in glob.glob('vendor/**/*.zip', recursive=True):
    d = os.path.join(m, os.path.basename(z)[:-4])
    if not os.path.isdir(d): zipfile.ZipFile(z).extractall(d)
for u in ('https://github.com/gennariarmando/menu-map/releases/download/v0.120/MenuMapIII.zip', 'https://github.com/gennariarmando/menu-map/releases/download/v0.120/MenuMapVC.zip',
          'https://github.com/aap/skygfx_vc/releases/download/v3.0b/SkyGfx_III_VC_3.0b.zip'):
    d = os.path.join(m, u.split('/')[-1][:-4])
    if not os.path.isdir(d):
        f, _ = urllib.request.urlretrieve(u); zipfile.ZipFile(f).extractall(d)
P
build() { rm -f /tmp/cte-$1.exe; i686-w64-mingw32-g++ -std=c++17 -O2 -msse2 -mfpmath=sse -Wno-unknown-pragmas -D_WIN32_WINNT=0x0601 -I/tmp/minhook/include -I/tmp/fakeout tools/test/$1.cpp /tmp/minhook/src/*.c /tmp/minhook/src/hde/hde32.c -o /tmp/cte-$1.exe -luser32 -lgdi32 -lwinmm -static -Wl,--image-base,0x400000 -Wl,-Ttext,0x2000000 -Wl,--disable-dynamicbase 2>&1 | grep -E 'error|undefined'; [ -f /tmp/cte-$1.exe ] || { bad=1; echo "== $1 DOESN'T COMPILE"; }; }
win() { echo "Z:${1//\//\\}"; }
one() { # test, game, exe, mods...
    local t=$1 g=$2 e=$3; shift 3; local a=(); for f in "$@"; do a+=("$(win "$f")"); done
    local o; o=$(env -i HOME=/root PATH="$PATH" WINEDEBUG=-all timeout 200 wine /tmp/cte-$t.exe $g "$(win "$CTE_EXES/$e")" "${a[@]}" 2>&1 | grep -v ld.so)
    if echo "$o" | grep -qE 'BAD|WRONG|nhandled|not found|NOT ' || ! echo "$o" | grep -qE '^all right|^ok '; then bad=1; echo "== $t $g FAILED"; echo "$o" | grep -v '^Mod\|^PE\|^ELF' | head -40; else echo "ok  $t $g"; fi
}
III=($(find $M/SilentPatchIII $M/III.Project2DFX $M/GTA3.WidescreenFix $M/MenuMapIII -name '*.asi'))
VC=($(find $M/VC.Project2DFX $M/GTAVC.WidescreenFix $M/MenuMapVC -name '*.asi'))
SA=($(find $M/SilentPatchSA $M/SA.Project2DFX $M/GTASA.WidescreenFix -name '*.asi'))
g++ -std=c++17 tools/test/frames.cpp -o /tmp/cte-frames && /tmp/cte-frames | tail -1
for t in everything hooked retry pools drive turn traffic aim fill markers; do
    build $t
    one $t gta3 gta3.exe $([ $t = everything ] && echo "${III[@]}"); one $t gtavc gta-vc.exe $([ $t = everything ] && echo "${VC[@]}")
    [ $t = markers ] || [ $t = turn ] || one $t gtasa gta_sa.exe $([ $t = everything ] && echo "${SA[@]}")
done
python3 tools/re/checkpat.py | tail -1
[ $bad = 0 ] && echo "EVERYTHING OK" || { echo "SOMETHING FAILED: don't push"; exit 1; }
