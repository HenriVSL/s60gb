#!/bin/sh
# Run a command inside the toolchain sandbox: no network, current user,
# only the s60 project folder mounted (at /work).
ROOT=$(cd "$(dirname "$0")/.." && pwd)
exec docker run --rm --network none -u "$(id -u):$(id -g)" -e HOME=/tmp \
    -v "$ROOT:/work" -w "/work${PWD#$ROOT}" s60-toolchain "$@"
