#!/bin/bash
# Called from the Clearwave root. Keep pinned dependencies outside the source tree.
set -euo pipefail
cache="$PWD/build/vendor/EasyRu"
mkdir -p "$cache"

checkout_dependency() {
    local dir="$cache/$1" remote=$2 revision=$3
    if [[ ! -d "$dir/.git" ]]; then
        git init -q "$dir"
        git -C "$dir" remote add origin "https://github.com/$remote.git"
    fi
    if ! git -C "$dir" cat-file -e "$revision^{commit}" 2>/dev/null; then
        git -C "$dir" fetch --no-tags --depth=1 origin "$revision"
    fi
    if [[ "$(git -C "$dir" rev-parse --verify HEAD 2>/dev/null || true)" != "$revision" ]]; then
        git -C "$dir" checkout --detach "$revision"
    fi
    git -C "$dir" diff --quiet "$revision" --ignore-submodules || {
        echo "Есть локальные изменения в $dir. Проверьте их перед сборкой." >&2
        exit 1
    }
}
checkout_dependency JUCE juce-framework/JUCE 51d11a2be6d5c97ccf12b4e5e827006e19f0555a
checkout_dependency ext free-audio/clap-juce-extensions 6da5b6dc5b3c342c99409410c2251c3f95a0b761
git -C "$cache/ext" submodule update --init --recursive --depth=1

export CMAKE_BUILD_PARALLEL_LEVEL=${CMAKE_BUILD_PARALLEL_LEVEL:-3}
cmake -S EasyRu -B "$cache/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0 -DCMAKE_OSX_ARCHITECTURES=arm64 \
    -DJUCE_DIR="$cache/JUCE" -DCLAP_JUCE_EXTENSIONS_DIR="$cache/ext" \
    -DCLARITY_BUILD_TESTS=ON
cmake --build "$cache/build" --target ClarityXL_CLAP
