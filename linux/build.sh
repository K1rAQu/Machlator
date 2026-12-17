#!/usr/bin/env bash
# Builds linux/out/machlator in the cross image (linux/docker). Arguments go to linux/build_linux.py.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)
image=${MLR_LINUX_IMAGE:-machlator-linux-cross:3}
if ! docker image inspect "$image" >/dev/null 2>&1; then
  docker build -t "$image" "$here/docker"
fi
MSYS_NO_PATHCONV=1 docker run --rm -v "$root:/src" -w /src "$image" python3 linux/build_linux.py "$@"
