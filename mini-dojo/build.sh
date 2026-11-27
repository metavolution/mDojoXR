#!/usr/bin/env bash
set -euo pipefail
task_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
cmake -S "$task_root" -B "$task_root/build" -G Ninja -DCMAKE_BUILD_TYPE=Release "$@"
cmake --build "$task_root/build" --target mini-dojo --parallel "${MINI_DOJO_JOBS:-4}"
