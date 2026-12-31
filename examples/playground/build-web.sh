#!/usr/bin/env bash
# Use Emscripten 3.1.74 after downloading the four voices and frontend assets.
set -euo pipefail
cd "$(dirname "$0")"
root=$(cd ../.. && pwd)
front="$root/spx_tts_frontend"
core="$root/w8a8"
web="$root/build/playground"
obj="$root/build/web-objects"
command -v esbuild >/dev/null || { echo "Install esbuild to bundle the static player." >&2; exit 1; }
mkdir -p "$web" "$obj"

compile() {
    local file="$1" name compiler=emcc
    local args=(-O3 -ffp-contract=off -msimd128 -DTV_FUSED_QKV=1 -I"$core/src" -Iwasm)
    name="$obj/$(basename "$file").o"
    if [[ "$file" == *.cpp ]]; then
        compiler=em++
        args+=(-std=c++20 -fexceptions -DG2P_LIBRARY -I"$front/src" -I"$front/src/normalization" -I"$front/src/speech")
    fi
    "$compiler" "${args[@]}" -c "$file" -o "$name"
}
export -f compile
export front core obj
sources=("$core/host/tv_kernels_ref.c" "$core/src/tv.c" "$core/src/tv_dsp.c"
         "$front/src/main.cpp" "$front/src/normalization/"*.cpp
         "$front/src/speech/english_frontend.cpp" "$front/src/speech/speech_frontend.cpp" wasm/*.cpp)
printf '%s\0' "${sources[@]}" | xargs -0 -n1 -P "${JOBS:-4}" bash -c 'compile "$1"' _
objects=()
for file in "${sources[@]}"; do objects+=("$obj/$(basename "$file").o"); done
resources=()
for asset in model.bin lexicon.bin speech/{phones.txt,english_nn.bin,english_lexicon.bin}; do
    resources+=(--embed-file "$front/assets/$asset@/assets/$asset")
done
em++ -O3 -msimd128 -fexceptions -ffp-contract=off "${objects[@]}" "${resources[@]}" \
    -sENVIRONMENT=worker -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=SPX \
    -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=50331648 -sSTACK_SIZE=4194304 \
    -sEXPORTED_FUNCTIONS=_malloc,_free,_spx_front_init,_spx_phones,_spx_load,_spx_speak,_spx_float_load,_spx_float_speak \
    -sEXPORTED_RUNTIME_METHODS=ccall --no-entry -o "$obj/engine.js"
cp "$obj/engine.wasm" "$web/engine.wasm"
python3 -B stage-web.py
