#!/bin/bash
# Runs fmtprobe (tests/fmtprobe.cpp: what a ddraw.dll answers, written down, not checked)
# under Wine with a build's ddraw.dll, and compares what it wrote with an earlier run's:
# between two builds every line that differs is a change in what games are told.
#
#   tools/runprobe.sh [build folder [results folder [earlier results folder]]]
#                                                    (defaults: build, build/proberun)
#
# wine from PATH, the prefix from WINEPREFIX; without DISPLAY, or with XVFB=1, an X server
# from xvfb-run (SCREEN=WxHxD, 1280x720x24). T: seconds the whole probe may take (7200; its
# section of calls with bad arguments runs each call in a process of its own).
# SECTIONS="3 5 12" runs only those sections of the second part (their numbers are in
# fmtprobe2.cpp's list) instead of the whole probe.
# Exit code: 0 when the probe ran, and, with an earlier run given, wrote the same.
# (A few lines hold window handles, addresses and timings and differ from run to run.)
set -u
B=$(cd "${1:-build}" 2>/dev/null && pwd) || { echo "no build folder: ${1:-build}" >&2; exit 2; }
O=${2:-$B/proberun}
OLD=${3:-}
[ -f "$B/ddraw.dll" ] && [ -f "$B/fmtprobe.exe" ] || { echo "$B: no ddraw.dll and fmtprobe.exe (build first)" >&2; exit 2; }
command -v wine >/dev/null || { echo "wine not found" >&2; exit 2; }
X=()
if [ -z "${DISPLAY:-}" ] || [ "${XVFB:-0}" = 1 ]; then
    command -v xvfb-run >/dev/null || { echo "no DISPLAY and no xvfb-run" >&2; exit 2; }
    X=(xvfb-run -a -s "-screen 0 ${SCREEN:-1280x720x24}")
fi
export WINEDEBUG=${WINEDEBUG:--all}
rm -rf "$O"
mkdir -p "$O" && O=$(cd "$O" && pwd) || exit 2
cp "$B"/fmtprobe.exe "$B"/*.dll "$O"/
printf '[dd2d9]\nlog=0\n' > "$O/dd2d9.ini"
probe() {
    (cd "$O" && WINEDLLOVERRIDES="ddraw=n;mscoree=;mshtml=" timeout "${T:-7200}" ${X[@]+"${X[@]}"} wine fmtprobe.exe "$@" >> out.txt 2>&1)
}
code=0
if [ -n "${SECTIONS:-}" ]; then
    for n in $SECTIONS; do
        probe section "$n" || { code=$?; echo "section $n: exit code $code"; }
    done
else
    probe || code=$?
fi
[ -f "$O/fmtprobe.txt" ] || { echo "no fmtprobe.txt (exit code $code)" >&2; exit 1; }
echo "$(wc -l < "$O/fmtprobe.txt") lines in $O/fmtprobe.txt (exit code $code)"
[ "$code" = 124 ] && { echo "stopped after ${T:-7200} seconds" >&2; exit 1; }
if [ -n "$OLD" ]; then
    [ -f "$OLD/fmtprobe.txt" ] || { echo "no $OLD/fmtprobe.txt to compare with" >&2; exit 2; }
    # (Not the first line: the path of the ddraw.dll.)
    d=$(diff <(grep -v '^ddraw\.dll: ' "$OLD/fmtprobe.txt") <(grep -v '^ddraw\.dll: ' "$O/fmtprobe.txt"))
    n=$(printf '%s\n' "$d" | grep -c '^[<>]')
    echo "$n lines differ from $OLD/fmtprobe.txt"
    printf '%s\n' "$d" | head -40 | cut -c1-300
    [ "$n" = 0 ] || exit 1
fi
exit 0
