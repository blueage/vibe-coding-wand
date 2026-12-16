#!/bin/sh
# Build factorytestd static musl binary for TR205 (aarch64)
set -e
cd "$(dirname "$0")"
musl-gcc -static -O2 -pthread -idirafter /usr/include \
    helper.c -o factorytestd -lm
file factorytestd
ls -lh factorytestd