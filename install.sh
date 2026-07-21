#!/usr/bin/env sh

set -eu

project_directory=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build_directory="$project_directory/build/release"
install_directory="${HOME:?HOME must be set}/.local/bin"

cmake -S "$project_directory" -B "$build_directory" -DCMAKE_BUILD_TYPE=Release
cmake --build "$build_directory" --parallel

mkdir -p "$install_directory"
mv "$build_directory/scalps" "$install_directory/scalps"
