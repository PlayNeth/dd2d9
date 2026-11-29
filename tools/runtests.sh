#!/bin/bash
# Runs dd2d9's own test programs under Wine, each in a fresh folder with the dd2d9.ini it
# needs, and prints how many checks passed and failed in each (the failed ones' lines too).
#
#   tools/runtests.sh [build folder [results folder]]     (defaults: build, build/testruns)
#
# wine is taken from PATH and the prefix from WINEPREFIX, as usual. Without DISPLAY, or with
# XVFB=1, each run gets an X server of its own from xvfb-run (1280x720, 24 bits: the screen
# the checks were written on; SCREEN=WxHxD for another). T: seconds a run may take (400).
# ONLY="name ..." runs just those (the names in the first column of the output).
# Exit code: 0 when nothing failed and every run wrote its results.
#
# The runs named df-, nodepth- and nops- put build/dfshim.dll in front of Direct3D 9 (as
# d3d9.dll beside the test, d3d9=game): a GPU with DF24/DF16 depth textures instead of INTZ,
# one with no depth texture at all, and one without pixel shaders (see tests/dfshim.cpp).
# They take dd2d9 down the paths this machine's own GPU doesn't.
#
# Not run here: ddtest fs8 and focustest (timing, and a person to switch away), ddbench and
# d3dimbench (measurements), fmtprobe (questions, not checks), tests/wine and tests/sdk
# (their own scripts).
set -u
B=$(cd "${1:-build}" 2>/dev/null && pwd) || { echo "no build folder: ${1:-build}" >&2; exit 2; }
O=${2:-$B/testruns}
mkdir -p "$O" && O=$(cd "$O" && pwd) || exit 2
[ -f "$B/ddraw.dll" ] && [ -f "$B/ddtest.exe" ] || { echo "$B: no ddraw.dll and ddtest.exe (build first)" >&2; exit 2; }
command -v wine >/dev/null || { echo "wine not found" >&2; exit 2; }
X=()
if [ -z "${DISPLAY:-}" ] || [ "${XVFB:-0}" = 1 ]; then
    command -v xvfb-run >/dev/null || { echo "no DISPLAY and no xvfb-run" >&2; exit 2; }
    X=(xvfb-run -a -s "-screen 0 ${SCREEN:-1280x720x24}")
fi
export WINEDEBUG=${WINEDEBUG:--all}
bad=0

# run <name> <dd2d9.ini line> <winmm override> <results file> <program and arguments>
# SHIM (set before a call): empty, or dfshim.dll's mode (DFSHIM's words; "df" for none).
SHIM=
run() {
    local name=$1 ini=$2 winmm=$3 file=$4
    shift 4
    if [ -n "${ONLY:-}" ] && ! [[ " $ONLY " == *" $name "* ]]; then return; fi
    local d=$O/$name
    rm -rf "$d"
    mkdir -p "$d"
    cp "$B"/*.exe "$B"/*.dll "$d"/
    printf '[dd2d9]\n%s\n' "$ini" > "$d/dd2d9.ini"
    local d3d9=
    if [ -n "$SHIM" ]; then
        cp "$B/dfshim.dll" "$d/d3d9.dll"
        echo 'd3d9=game' >> "$d/dd2d9.ini"
        d3d9='d3d9=n,b;'
    fi
    (cd "$d" && DFSHIM=$SHIM WINEDLLOVERRIDES="ddraw=n;${d3d9}winmm=$winmm;mscoree=;mshtml=" timeout "${T:-400}" ${X[@]+"${X[@]}"} wine "$@" > out.txt 2>&1)
    local code=$? pass=0 fail=0 skip=0
    if [ -f "$d/$file" ]; then
        pass=$(grep -c '^PASS' "$d/$file")
        fail=$(grep -c '^FAIL' "$d/$file")
        skip=$(grep -c '^SKIP' "$d/$file")
    fi
    local note=
    [ -f "$d/$file" ] || note=" (no $file: exit code $code)"
    if [ -n "$SHIM" ] && ! [ -f "$d/dfshim.txt" ]; then note="$note (dfshim.dll wasn't used)"; bad=1; fi
    [ "$code" = 124 ] && note=" (stopped after ${T:-400} seconds)"
    printf '%-18s %4d pass %3d fail %2d skip%s\n' "$name" "$pass" "$fail" "$skip" "$note"
    [ -f "$d/$file" ] && grep '^FAIL' "$d/$file" | cut -c1-240 | sed 's/^/    /'
    if [ "$fail" != 0 ] || [ "$pass" = 0 ] || [ "$code" = 124 ]; then bad=1; fi
    timeout 30 wineserver -w 2>/dev/null  # (the run's last processes gone before the next)
}

run default          'log=1'              b   ddtest.txt   ddtest.exe
run audit-borderless 'display=borderless' b   ddtest.txt   ddtest.exe audit borderless
run audit-window     'display=window'     b   ddtest.txt   ddtest.exe audit window
run mouse            'display=borderless' b   ddtest.txt   ddtest.exe mouse
run overlay          'log=1'              b   ddtest.txt   ddtest.exe overlay
run win              'log=1'              b   ddtest.txt   ddtest.exe win
run fuzz             'log=1'              b   ddtest.txt   ddtest.exe fuzz
run desktop8         'desktopbpp=8'       b   ddtest.txt   ddtest.exe desktop8
run d3d7-16          'log=1'              b   d3d7test.txt d3d7test.exe 640 480 16
run d3d7-32          'log=1'              b   d3d7test.txt d3d7test.exe 640 480 32
run gditest          'log=1'              n,b gditest.txt  gditest.exe
run shimtest         'log=1'              b   shimtest.txt shimtest.exe
run di8mouse         'log=1'              b   di8mouse.txt di8mouse.exe auto
run di8mouse-7       'log=1'              b   di8mouse.txt di8mouse.exe auto 7
run di8mouse-com     'log=1'              b   di8mouse.txt di8mouse.exe auto com
run di8mouse-7-com   'log=1'              b   di8mouse.txt di8mouse.exe auto 7 com
for SHIM in df nodepth nops; do
    run $SHIM-default 'log=1' b ddtest.txt   ddtest.exe
    run $SHIM-d3d7-16 'log=1' b d3d7test.txt d3d7test.exe 640 480 16
    run $SHIM-d3d7-32 'log=1' b d3d7test.txt d3d7test.exe 640 480 32
done
SHIM=
echo "results in $O"
exit $bad
