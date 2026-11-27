#!/bin/sh
# Host-side tests for the message and text code, with AddressSanitizer.
# Runs on Linux: needs g++ and libssl-dev.  Usage: sh test/run.sh
set -e
cd "$(dirname "$0")"
SRC=../src
FLAGS="-std=gnu++17 -g -O0 -fsanitize=address,undefined -fno-sanitize-recover=all -Wno-deprecated-declarations"
rm -rf /tmp/fs && mkdir -p /tmp/fs build
g++ $FLAGS -Istubs -I$SRC test_mesh.cpp $SRC/mesh_client.cpp -lcrypto -o build/test_mesh
./build/test_mesh
cp $SRC/richtext.cpp $SRC/richtext.h $SRC/emoji_data.h build/
cp rt/display.h build/
g++ $FLAGS -Ibuild test_rich.cpp build/richtext.cpp -o build/test_rich
./build/test_rich
echo "ALL TESTS PASSED"
