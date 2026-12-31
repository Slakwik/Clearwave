#!/bin/bash
set -eu
cd "$(dirname "$0")"
app=${CW_APP:-build/Clearwave.app}
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
cp Info.plist "$app/Contents/"
cp Clearwave.icns "$app/Contents/Resources/"
mkdir -p "$app/Contents/Resources/Apollo"
cp Apollo/model.py Apollo/run.py Apollo/*.txt Apollo/LICENSE "$app/Contents/Resources/Apollo/"
if [[ -f Apollo/weights.pt ]]; then
    cp Apollo/weights.pt "$app/Contents/Resources/Apollo/"
fi
mkdir -p "$app/Contents/Resources/Stems"
cp Stems/*.py Stems/*.txt "$app/Contents/Resources/Stems/"
helper=DeepFilterNet/deep-filter-darwin
sha=4601e7f4e4c03e59a4c5b5000216ef3add3e808799cfccd95e14e83ea4611081
verify_helper() {
    printf '%s  %s\n' "$sha" "$1" | shasum -a 256 -c -
}
if [[ ! -f "$helper" ]]; then
    tmp=$(mktemp "$helper.XXXXXXXX")
    trap 'rm -f "$tmp"' EXIT
    curl --fail --location --show-error --retry 3 --proto '=https' --proto-redir '=https' \
        https://github.com/Rikorose/DeepFilterNet/releases/download/v0.5.6/deep-filter-0.5.6-aarch64-apple-darwin \
        -o "$tmp"
    verify_helper "$tmp"
    mv "$tmp" "$helper"
    trap - EXIT
else
    verify_helper "$helper"
fi
mkdir -p "$app/Contents/Helpers"
install -m 755 "$helper" "$app/Contents/Helpers/deep-filter"
cp DeepFilterNet/LICENSE-MIT "$app/Contents/Resources/DeepFilterNet-LICENSE"
codesign --force --sign - "$app/Contents/Helpers/deep-filter"
bash EasyHost/bundle.sh "$app"
swiftc -O -swift-version 5 -target arm64-apple-macosx14.0 Audio.swift Live.swift Deep.swift Neural.swift Weights.swift MasterDSP.swift MasterPanel.swift Peak.swift Chain.swift Stems.swift Voice*.swift Easy*.swift Player.swift -o "$app/Contents/MacOS/Clearwave"
codesign --force --sign - "$app"
