#!/bin/bash
# Runs dd2d9's own test programs under Wine, each in a fresh folder with the dd2d9.ini it
# needs, and prints how many checks passed and failed in each (the failed ones' lines too).
#
#   tools/runtests.sh [build folder [results folder]]     (defaults: build, build/testruns)
#
# wine is taken from PATH and the prefix from WINEPREFIX, as usual. Without DISPLAY, or with
# XVFB=1, each run gets an X server of its own from xvfb-run (1280x720, 24 bits: the screen
# the checks were written on; SCREEN=WxHxD for another). T: seconds a run may take (400).
# On a real DISPLAY the window manager must be a floating one, or none: under a tiling one (i3,
# sway), which sizes the windows itself and doesn't minimize them, default's and audit-window's
# checks of that fail. With other programs' windows open, one of them gets the focus as the test's is
# minimized: default's checks of the activation, message by message, are skipped then.
# ONLY="name ..." runs just those (the names in the first column of the output).
# D3D9DLL=/path/to/d3d9.dll runs the tests on that Direct3D 9 in place of Wine's (DXVK's 32-bit
# d3d9.dll, with a Vulkan driver for it: VK_ICD_FILENAMES and the like are passed on); the
# runs behind dfshim.dll are left out then. DPI=144 runs them at that scaling (150%): the
# prefix's LogPixels is set for the runs and put back after.
# A run whose results lack their last line ("== N failure(s)") stopped early: said so, and counted
# as failed, whatever passed before.
# Exit code: 0 when nothing failed and every run wrote its results to the end.
#
# The runs named df-, nodepth- and nops- put build/dfshim.dll in front of Direct3D 9 (as
# d3d9.dll beside the test, d3d9=game): a GPU with DF24/DF16 depth textures instead of INTZ,
# one with no depth texture at all, one without pixel shaders, and one that clips the depth
# of transformed vertices as DXVK does on most Vulkan drivers (see tests/dfshim.cpp).
# They take dd2d9 down the paths this machine's own GPU doesn't. The runs named loss,
# threads and threads3d have it lose the Direct3D 9 devices as Windows does
# (tests/losstest.cpp): with the game's threads on one processor (cpus=1, the default) and,
# -allcpus, on all of them at once (cpus=0). The cpus- ones check cpus= itself.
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
[ -z "${D3D9DLL:-}" ] || [ -f "$D3D9DLL" ] || { echo "no $D3D9DLL" >&2; exit 2; }

# DPI: the prefix's scaling for the runs (HKCU\Control Panel\Desktop, LogPixels), put back
# at the end.
dpi_key='HKCU\Control Panel\Desktop'
dpi_back() {
    if [ -n "$dpi_was" ]; then ${X[@]+"${X[@]}"} wine reg add "$dpi_key" /v LogPixels /t REG_DWORD /d "$dpi_was" /f >/dev/null 2>&1
    else ${X[@]+"${X[@]}"} wine reg delete "$dpi_key" /v LogPixels /f >/dev/null 2>&1; fi
    timeout 30 wineserver -w 2>/dev/null
}
if [ -n "${DPI:-}" ]; then
    dpi_was=$(${X[@]+"${X[@]}"} wine reg query "$dpi_key" /v LogPixels 2>/dev/null | tr -d '\r' | awk '$1 == "LogPixels" { print $3 }')
    ${X[@]+"${X[@]}"} wine reg add "$dpi_key" /v LogPixels /t REG_DWORD /d "$DPI" /f >/dev/null 2>&1 || { echo "LogPixels not set" >&2; exit 2; }
    timeout 30 wineserver -w 2>/dev/null
    trap dpi_back EXIT
fi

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
        [ -z "${D3D9DLL:-}" ] || return
        cp "$B/dfshim.dll" "$d/d3d9.dll"
    elif [ -n "${D3D9DLL:-}" ]; then
        cp "$D3D9DLL" "$d/d3d9.dll" || exit 2
    fi
    if [ -f "$d/d3d9.dll" ]; then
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
    if [ -f "$d/dfshim.txt" ] && grep -q '^FAIL' "$d/dfshim.txt"; then note="$note ($(grep -m 1 '^FAIL' "$d/dfshim.txt"))"; bad=1; fi
    local early=
    if [ -f "$d/$file" ] && ! tail -n 1 "$d/$file" | grep -q '^== [0-9]* failure'; then
        early=1
        note="$note (STOPPED EARLY: exit code $code)"
    fi
    [ "$code" = 124 ] && note=" (stopped after ${T:-400} seconds)"
    printf '%-19s %4d pass %3d fail %2d skip%s\n' "$name" "$pass" "$fail" "$skip" "$note"
    [ -f "$d/$file" ] && grep '^FAIL' "$d/$file" | cut -c1-240 | sed 's/^/    /'
    if ! [ -f "$d/$file" ] || [ -n "$early" ]; then  # (what Wine said, and the test and dd2d9 last)
        [ -z "$early" ] || { echo "    $file:"; tail -n 1 "$d/$file" | cut -c1-240 | sed 's/^/      /'; }
        for f in "$d/out.txt" "$d/dd2d9.log"; do
            [ -s "$f" ] && { echo "    ${f##*/}:"; tail -n 6 "$f" | cut -c1-240 | sed 's/^/      /'; }
        done
        df -h "$d" | tail -n 1 | sed 's/^/    disk: /'
    fi
    if [ "$fail" != 0 ] || [ "$pass" = 0 ] || [ "$code" = 124 ] || [ -n "$early" ]; then bad=1; fi
    timeout 30 wineserver -w 2>/dev/null  # (the run's last processes gone before the next)
}

run default          'log=1'              b   ddtest.txt   ddtest.exe
run audit-borderless 'display=borderless' b   ddtest.txt   ddtest.exe audit borderless
run audit-window     'display=window'     b   ddtest.txt   ddtest.exe audit window
run mouse            'display=borderless' b   ddtest.txt   ddtest.exe mouse
run overlay          'log=1'              b   ddtest.txt   ddtest.exe overlay
run mesh             'log=1'              b   ddtest.txt   ddtest.exe mesh
run mesh-cpu         'gpumesh=off'        b   ddtest.txt   ddtest.exe mesh
run texops           'log=1'              b   ddtest.txt   ddtest.exe texops
run texops-ffp       'gpups=off'          b   ddtest.txt   ddtest.exe texops
run gpu2d            'display=borderless' b   ddtest.txt   ddtest.exe gpu2d
run gpu2d-cpu        $'display=borderless\ngpu2d=off' b   ddtest.txt   ddtest.exe gpu2d
run win              'log=1'              b   ddtest.txt   ddtest.exe win
run fuzz             'log=1'              b   ddtest.txt   ddtest.exe fuzz
run desktop8         'desktopbpp=8'       b   ddtest.txt   ddtest.exe desktop8
run d3d7-16          'log=1'              b   d3d7test.txt d3d7test.exe 640 480 16
run d3d7-32          'log=1'              b   d3d7test.txt d3d7test.exe 640 480 32
run gditest          'display=borderless' n,b gditest.txt  gditest.exe
run shimtest         'log=1'              b   shimtest.txt shimtest.exe
run di8mouse         'log=1'              b   di8mouse.txt di8mouse.exe auto
run di8mouse-7       'log=1'              b   di8mouse.txt di8mouse.exe auto 7
run di8mouse-com     'log=1'              b   di8mouse.txt di8mouse.exe auto com
run di8mouse-7-com   'log=1'              b   di8mouse.txt di8mouse.exe auto 7 com
run di8mouse-abs     'log=1'              b   di8mouse.txt di8mouse.exe auto abs
run di8mouse-7-abs   'log=1'              b   di8mouse.txt di8mouse.exe auto 7 abs
run modes            'log=1'              b   ddtest.txt   ddtest.exe modes
run modes-classic    'modes=classic'      b   ddtest.txt   ddtest.exe modes classic
run modes-list       'modes=640x480,1024x768,800x600' b ddtest.txt ddtest.exe modes list
run scale            'resolution=2x'      b   ddtest.txt   ddtest.exe scale
run scale-aa         $'resolution=2x\nantialiasing=4' b ddtest.txt ddtest.exe scale
run scale-cpu        $'resolution=1280x720\ngpu2d=off\ngputl=off' b ddtest.txt ddtest.exe scale
run aspect           'aspect=4:3'         b   ddtest.txt   ddtest.exe scale aspect
run dilist           'log=1'              b   di8mouse.txt di8mouse.exe list
run dilist-7         'log=1'              b   di8mouse.txt di8mouse.exe list 7
run dilist-7-com     'log=1'              b   di8mouse.txt di8mouse.exe list 7 com
run dilist-off       'inputdevices=off'   b   di8mouse.txt di8mouse.exe list
run dilist-km        'inputdevices=keyboardmouse' b di8mouse.txt di8mouse.exe list km
run dilist-km-7      'inputdevices=keyboardmouse' b di8mouse.txt di8mouse.exe list 7 km
for SHIM in df nodepth nops clip; do
    run $SHIM-default 'log=1' b ddtest.txt   ddtest.exe
    run $SHIM-d3d7-16 'log=1' b d3d7test.txt d3d7test.exe 640 480 16
    run $SHIM-d3d7-32 'log=1' b d3d7test.txt d3d7test.exe 640 480 32
done
# Lost devices and a game's threads, behind dfshim.dll too (it loses the devices when told to
# and refuses a Reset on another thread than the device's, as Windows does); cpus=.
SHIM=df
run loss             'log=1'              b   losstest.txt losstest.exe loss
run threads          'log=1'              b   losstest.txt losstest.exe threads
run threads3d        'log=1'              b   losstest.txt losstest.exe threads3d
# (cpus=1 is the default: the game's threads share a processor above. Here they run at once.)
run loss-allcpus     'cpus=0'             b   losstest.txt losstest.exe loss
run threads-allcpus  'cpus=0'             b   losstest.txt losstest.exe threads
run threads3d-allcpus 'cpus=0'            b   losstest.txt losstest.exe threads3d
# d3d9ex=off: the device lost and reset. (Above, a 9Ex one hung and made anew.)
run dx9-loss         $'log=1\nd3d9ex=off' b   losstest.txt losstest.exe loss
run dx9-threads      $'log=1\nd3d9ex=off' b   losstest.txt losstest.exe threads
run dx9-threads3d    $'log=1\nd3d9ex=off' b   losstest.txt losstest.exe threads3d
run dx9-loss-allcpus $'cpus=0\nd3d9ex=off' b  losstest.txt losstest.exe loss
run dx9-threads3d-allcpus $'cpus=0\nd3d9ex=off' b losstest.txt losstest.exe threads3d
# The same things made and released for a minute: memory, handles and Direct3D 9's objects level off.
run soak             'log=1'              b   losstest.txt losstest.exe soak
run dx9-soak         $'log=1\nd3d9ex=off' b   losstest.txt losstest.exe soak
SHIM=noex
run noex-texops      'log=1'              b   ddtest.txt   ddtest.exe texops
SHIM=fifo
run stall            $'display=window\nfilter=point\nlog=1' b losstest.txt losstest.exe stall
SHIM=
# d3d9ex=off: a Direct3D 9 device, with managed textures.
run dx9-default      $'log=1\nd3d9ex=off' b   ddtest.txt   ddtest.exe
run dx9-overlay      $'log=1\nd3d9ex=off' b   ddtest.txt   ddtest.exe overlay
run dx9-mesh         $'log=1\nd3d9ex=off' b   ddtest.txt   ddtest.exe mesh
run dx9-texops       $'log=1\nd3d9ex=off' b   ddtest.txt   ddtest.exe texops
run dx9-gpu2d        $'display=borderless\nd3d9ex=off' b   ddtest.txt   ddtest.exe gpu2d
run dx9-d3d7-16      $'log=1\nd3d9ex=off' b   d3d7test.txt d3d7test.exe 640 480 16
run dx9-d3d7-32      $'log=1\nd3d9ex=off\nmipmaps=on' b d3d7test.txt d3d7test.exe 640 480 32
run mipmaps          $'log=1\nmipmaps=on' b   d3d7test.txt d3d7test.exe 640 480 32
run statetest        'display=borderless' b   statetest.txt statetest.exe
run statetest-ffp    $'display=borderless\ngpups=off' b statetest.txt statetest.exe
run statetest-dx9    $'display=borderless\nd3d9ex=off' b statetest.txt statetest.exe
run dx9mix           'log=1'              b   dx9mix.txt   dx9mix.exe
run dx9mix-dx9       $'log=1\nd3d9ex=off' b   dx9mix.txt   dx9mix.exe
run logtest          'log=1'              b   logtest.txt  logtest.exe
run locktest         'log=1'              b   locktest.txt locktest.exe
run cpus-1           'cpus=1'             b   losstest.txt losstest.exe cpus 1
run cpus-2           'cpus=2'             b   losstest.txt losstest.exe cpus 2
run cpus-all         'cpus=0'             b   losstest.txt losstest.exe cpus 0
echo "results in $O"
exit $bad
