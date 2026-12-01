#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
output=${1:?Specify an output directory}
mkdir -p "$output"
output=$(cd "$output" && pwd)
work=$(mktemp -d "$output/build.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
export TMPDIR="$work/" CFFIXED_USER_HOME="$work" XCRUN_NO_CACHE=1
source="$root/Software/Signal Bench/Signal Bench"
estimator="$root/Firmware/Pico"
developer=$(xcode-select -p)
compiler="$developer/Toolchains/XcodeDefault.xctoolchain/usr/bin"
sdk=$(xcrun --sdk macosx --show-sdk-path)
"$compiler/clang" -O2 -arch arm64 -c -mmacosx-version-min=27.0 -isysroot "$sdk" -I "$estimator" \
    "$source/SignalBenchProcessing.c" -o "$work/core.o"
set -- "$root/Software/Tools/SignalBenchMCPMain.swift"
while IFS= read -r name; do
    set -- "$@" "$source/$name.swift"
done < "$root/Software/Tests/Sources.txt"
"$compiler/swiftc" -O -whole-module-optimization -disable-sandbox -parse-as-library -swift-version 5 \
    -target arm64-apple-macosx27.0 -sdk "$sdk" -module-cache-path "$work/modules" -Xcc "-I$estimator" \
    -import-objc-header "$source/SignalBench-Bridging-Header.h" "$@" "$work/core.o" -o "$output/signal-bench-mcp"
