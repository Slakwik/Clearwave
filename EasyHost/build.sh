#!/bin/bash
set -eu
cd "$(dirname "$0")"
clang++ -std=c++17 -arch arm64 -mmacosx-version-min=14.0 -O2 -Wall -Wextra -I. -fobjc-arc -framework Foundation main.mm -o "$1"
