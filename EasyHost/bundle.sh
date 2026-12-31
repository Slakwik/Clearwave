#!/bin/bash
# Called from the project root. Always unpack the verified upstream archive.
set -eu
app=$1
release=EasyAudio-v1.0.4-macOS
archive="build/vendor/$release.zip"
sha=ee5190d4537f508641a5f21a67bcaf29fbb4d23754db54134ee1e347b8c5d96c
mkdir -p build/vendor "$app/Contents/PlugIns" "$app/Contents/Helpers"
staging=$(mktemp -d build/vendor/staging.XXXXXXXX)
trap 'find "$staging" -depth -delete' EXIT
if [[ ! -f "$archive" ]]; then
    curl --fail --location --show-error --retry 3 --proto '=https' --proto-redir '=https' \
        "https://github.com/lichess12345/EasyAudio/releases/download/easyaudio-v1.0.4/$release.zip" \
        -o "$staging/plugin.zip"
    printf '%s  %s\n' "$sha" "$staging/plugin.zip" | shasum -a 256 -c -
    mv "$staging/plugin.zip" "$archive"
fi
printf '%s  %s\n' "$sha" "$archive" | shasum -a 256 -c -
ditto -x -k "$archive" "$staging"
plugin="$app/Contents/PlugIns/EasyAudio.clap"
ditto "$staging/$release/CLAP/EasyAudio.clap" "$plugin"
codesign --verify --strict "$plugin"
cp "$staging/$release/LICENSE" "$app/Contents/Resources/EasyAudio-LICENSE"
cp EasyHost/clap/LICENSE "$app/Contents/Resources/CLAP-LICENSE"
cp EasyHost/NOTICE.txt "$app/Contents/Resources/EasyAudio-NOTICE.txt"
helpers=$(cd "$app/Contents/Helpers" && pwd)
bash EasyHost/build.sh "$helpers/EasyHost"
clang++ -std=c++17 -arch arm64 -mmacosx-version-min=14.0 -O2 -Wall -Wextra -IEasyHost \
    -fobjc-arc -framework AppKit -framework AVFoundation EasyHost/Editor.mm -o "$helpers/EasyEditor"
for helper in EasyHost EasyEditor; do
    codesign --force --sign - "$helpers/$helper"
done
