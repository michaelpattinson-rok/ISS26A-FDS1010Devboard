#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
out=${1:?Specify a local test output directory}
source="$root/Software/Signal Bench/Signal Bench"
estimator="$root/Firmware/Pico"
mkdir -p "$out"
out=$(cd "$out" && pwd)
temp=$(mktemp -d "$out/check.XXXXXXXX")
trap 'rm -rf -- "$temp"' EXIT
export TMPDIR="$temp/" CFFIXED_USER_HOME="$temp"
sdk=$(xcrun --sdk macosx --show-sdk-path)
xcrun clang -O2 -c -mmacosx-version-min=27.0 -isysroot "$sdk" -I "$estimator" \
    "$source/SignalBenchProcessing.c" -o "$temp/core.o"
set -- "$root/Software/Tests/UnoHeadlessViewChecks.swift"
for file in "$source"/*.swift; do
    case "$file" in
        *Signal_BenchApp.swift|*" 2.swift") continue ;;
    esac
    set -- "$@" "$file"
done
xcrun swiftc -Onone -whole-module-optimization -D STREAM_TESTING -disable-sandbox -parse-as-library \
    -swift-version 5 -default-isolation MainActor -target arm64-apple-macosx27.0 -sdk "$sdk" \
    -module-cache-path "$temp/modules" -Xcc "-I$estimator" \
    -import-objc-header "$source/SignalBench-Bridging-Header.h" "$@" "$temp/core.o" -o "$temp/views"
"$temp/views" "$out"
