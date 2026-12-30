#!/bin/bash
# Whether programs keep to a Pentium II's instructions: no MMX, SSE or later, the C library's
# start-up code included. For fmtprobe.exe and fmtcal.dll, before they go to such a machine:
#
#   tools/check-old-cpu.sh build/fmtprobe.exe build/fmtcal.dll
#
# Exit code: 0 when none has one. (objdump: llvm-objdump, or OBJDUMP.)
set -u
bad=0
for f in "$@"; do
    dump=$("${OBJDUMP:-llvm-objdump}" -d "$f") && [ -n "$dump" ] || { echo "$f: not read" >&2; exit 2; }
    # An instruction's bytes less its prefixes: 0F and then 10-17, 28-2F, 38, 3A, 50-7F, AE, C2, C4-C6
    # or D0-FF is MMX's, SSE's or a later one's; so is C4 or C5 (AVX) where the disassembler says so.
    found=$(awk '
        function sse(b) { return b ~ /^(1[0-7]|2[89a-f]|38|3a|[567][0-9a-f]|ae|c[2456]|[def][0-9a-f])$/ }
        /^[0-9a-f]+ </ { name = $2 }
        /^ *[0-9a-f]+:/ {
            i = 2
            while ($i ~ /^(66|f2|f3|2e|36|3e|26|64|65|f0)$/) i++
            if (($i == "0f" && sse($(i + 1))) || /%[xyz]mm[0-7]|%mm[0-7]/) print "    " name " " $0
        }' <<<"$dump")
    if [ -n "$found" ]; then
        echo "$f: instructions a Pentium II lacks:"
        head -n 20 <<<"$found"
        bad=1
    else
        echo "$f: none a Pentium II lacks"
    fi
done
exit $bad
