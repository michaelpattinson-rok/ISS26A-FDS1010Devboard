#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
out=${1:?Specify a local test output directory}
uno_build=${2:?Specify the output from build-uno.sh}
source="$root/Firmware/UNO R4 Minima/SignalBenchUno"
tests="$root/Firmware/UNO R4 Minima/tests"
fatfs="$uno_build/SignalBenchUno"
mkdir -p "$out"
out=$(cd "$out" && pwd)
scratch=$(mktemp -d "$out/check.XXXXXXXX")
trap 'rm -rf -- "$scratch"' EXIT
xcrun clang -std=c11 -O2 -I "$fatfs" -c "$fatfs/ff.c" -o "$scratch/ff.o"
xcrun clang++ -std=c++17 -O2 -I "$tests" -I "$fatfs" -I "$source" \
    "$tests/UnoHeadlessChecks.cpp" "$source/UnoHeadless.cpp" "$source/UnoPanel.cpp" "$source/UnoOLEDText.cpp" "$source/UnoJournal.cpp" "$scratch/ff.o" -o "$scratch/uno-headless-checks"
xcrun clang++ -std=c++17 -O2 -I "$tests" -I "$fatfs" -I "$source" \
    "$tests/UnoCardSPIChecks.cpp" "$source/UnoCardSPI.cpp" -o "$scratch/uno-card-spi-checks"
"$scratch/uno-card-spi-checks"
mkdir -p "$out/Fixture/SBRUNS/R0000001" "$out/Fixture/SBRUNS/R0000002"
"$scratch/uno-headless-checks" "$scratch/virtual-card.img" "$out/Fixture/SBRUNS"
export UNO_CARD_FIXTURE="$out/Fixture/SBRUNS/R0000001/U0000000.SBR"
sh "$root/Tools/test-app.sh" uno-card "$out/SwiftTests"
