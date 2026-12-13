#!/bin/sh
# Builds and runs the installer tests on a normal computer (Linux or Mac).
# Needs a C compiler, cmake, zlib, libcurl, cJSON and python3.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(dirname "$here")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

cmake -DOUT="$work/head_bin.h" -P "$root/tools/head_bin.cmake"
cc -O2 -Wall -Wextra -I"$root/src" -I"$work" -o "$work/test_install" \
   "$here/test_install.c" "$root/src/vpk_install.c" "$root/src/sha1.c" -lz
python3 "$here/check_install.py" "$work/test_install" "$work/head.bin" "$work"

# The GitHub updater (needs libcurl and cJSON: apt install libcurl4-openssl-dev libcjson-dev).
cmake -DIN="$root/certs/roots.pem" -DOUT="$work/ca_roots.h" -DNAME=CA_ROOTS -P "$root/tools/embed_file.cmake"
cc -O2 -Wall -Wextra -I"$root/src" -I"$work" -I/usr/include/cjson -o "$work/test_github" \
   "$here/test_github.c" "$root/src/github_update.c" "$root/src/vpk_install.c" "$root/src/sha1.c" \
   -lcurl -lcjson -lz -lpthread
"$work/test_github" "$here/fixtures/release.json"
