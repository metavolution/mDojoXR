#!/usr/bin/env bash
# Launch one open-ended, played Basic dojo on the desktop.
#
# Flow:  ensure build is current  ->  cd build/  ->  exec ./mdojoxr
#
# The build step is an incremental no-op when nothing changed, and it is what
# guarantees the binary matches current source and data schemas. Set
# MDOJO_SKIP_BUILD=1 to launch the existing binary as-is (e.g. no compiler).
# Later arguments override the defaults below.
set -euo pipefail

MDOJO_PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

if [[ "${MDOJO_SKIP_BUILD:-0}" != "1" ]]; then
    bash "$MDOJO_PROJECT_DIR/tools/desktop_build.sh" mdojoxr
fi

# Resolve assets/shaders relative to the build tree, from any launch directory.
cd "$MDOJO_PROJECT_DIR/build"
exec ./mdojoxr --quality=high --no-record --basic-game --basic-score-goal=0 "$@"
