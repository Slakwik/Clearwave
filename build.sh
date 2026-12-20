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
swiftc -O -swift-version 5 -target arm64-apple-macosx14.0 Audio.swift Live.swift Deep.swift Neural.swift Weights.swift MasterDSP.swift MasterPanel.swift Peak.swift Chain.swift Stems.swift Player.swift -o "$app/Contents/MacOS/Clearwave"
codesign --force --sign - "$app"
