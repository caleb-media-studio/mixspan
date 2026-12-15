#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/Engine
compiler="${CXX:-c++}"
for source in Engine/test_*.cpp; do
    name="$(basename "$source" .cpp)"
    binary="build/Engine/${name//_/-}"
    echo "Building $name"
    "$compiler" -std=c++20 -O2 -Wall -Wextra -Werror -pedantic -pthread -IEngine "$source" -o "$binary"
    "$binary"
done
