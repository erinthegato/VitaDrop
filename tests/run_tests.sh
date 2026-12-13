#!/bin/sh
# Builds and runs the installer tests on a normal computer (Linux or Mac).
# Needs a C compiler, cmake, zlib and python3.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(dirname "$here")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

cmake -DOUT="$work/head_bin.h" -P "$root/tools/head_bin.cmake"
cc -O2 -Wall -Wextra -I"$root/src" -I"$work" -o "$work/test_install" \
   "$here/test_install.c" "$root/src/vpk_install.c" "$root/src/sha1.c" -lz
python3 "$here/check_install.py" "$work/test_install" "$work/head.bin" "$work"
