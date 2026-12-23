#!/bin/sh
# Whether shared/ is the same here and in the other project's repository (dd2d9's and gl2d9's,
# see shared/README.md): tools/check-shared.sh <path to the other repository>
[ -d "$1/shared" ] || { echo "usage: $0 <path to the other repository>" >&2; exit 2; }
diff -r "$(dirname "$0")/../shared" "$1/shared" && echo "shared/ is the same in both"
