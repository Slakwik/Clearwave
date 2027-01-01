#!/bin/bash
set -eu
app=$1
bash EasyRu/build.sh
mkdir -p "$app/Contents/PlugIns" "$app/Contents/Helpers"
plugin="$app/Contents/PlugIns/EasyAudio.clap"
ditto build/vendor/EasyRu/build/ClarityXL_artefacts/Release/CLAP/EasyAudio.clap "$plugin"
codesign --force --sign - "$plugin"
codesign --verify --strict "$plugin"
cp EasyRu/LICENSE "$app/Contents/Resources/EasyAudio-LICENSE"
cp EasyHost/clap/LICENSE "$app/Contents/Resources/CLAP-LICENSE"
cp EasyHost/NOTICE.txt "$app/Contents/Resources/EasyAudio-NOTICE.txt"
helpers=$(cd "$app/Contents/Helpers" && pwd)
bash EasyHost/build.sh "$helpers/EasyHost"
clang++ -std=c++17 -arch arm64 -mmacosx-version-min=14.0 -O2 -Wall -Wextra -IEasyHost \
    -fobjc-arc -framework AppKit -framework AVFoundation EasyHost/Editor.mm -o "$helpers/EasyEditor"
for helper in EasyHost EasyEditor; do
    codesign --force --sign - "$helpers/$helper"
done
