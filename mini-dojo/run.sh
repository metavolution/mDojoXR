#!/usr/bin/env bash
set -euo pipefail
task_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
if [[ -x "$task_root/bin/mini-dojo" ]]; then
    exec "$task_root/bin/mini-dojo" "$@"
fi
exec "$task_root/build/bin/mini-dojo" "$@"
