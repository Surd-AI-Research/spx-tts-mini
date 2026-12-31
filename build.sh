#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
test -f spx_tts_frontend/CMakeLists.txt || { echo "Run git submodule update --init --recursive first" >&2; exit 1; }
cmake -S spx_tts_frontend -B spx_tts_frontend/build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build spx_tts_frontend/build -j "${JOBS:-4}"

cmake -S w8a8/host -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j "${JOBS:-4}"
