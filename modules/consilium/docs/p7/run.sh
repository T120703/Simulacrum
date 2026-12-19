#!/usr/bin/env bash
set -euo pipefail
build=$(realpath "${1:?Pass a configured and built Consilium build directory}")
cd "$(dirname "$0")/../.."
scratch=$(mktemp -d)
trap 'rm -f "$scratch/intent" "$scratch/agenda"; rmdir "$scratch"' EXIT
for name in intent agenda; do
    component=intentio
    if [[ $name == agenda ]]; then component=voluntas; fi
    b="$build/submodules/$component"
    includes=()
    for path in submodules/"$component"/{orchestration,primitives}/*/include; do
        includes+=("-I$path")
    done
    libs=("$b"/orchestration/*/*.a "$b"/primitives/*/*.a)
    if [[ $name == agenda ]]; then libs+=("$b/libsqlite3-consilium-static.a"); fi
    "${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -Werror "${includes[@]}" \
        "docs/p7/$name.cpp" -Wl,--start-group "${libs[@]}" -Wl,--end-group -o "$scratch/$name"
    "$scratch/$name"
done
