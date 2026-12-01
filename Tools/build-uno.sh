#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
out=${1:-"$root/.build/uno"}
cli=${ARDUINO_CLI:-'/Applications/Arduino IDE.app/Contents/Resources/app/lib/backend/resources/arduino-cli'}
source="$root/Firmware/UNO R4 Minima/SignalBenchUno"
fatfs=${FATFS_SOURCE:-"${PICO_SDK_PATH:-$HOME/.pico-sdk/sdk/2.3.1}/lib/tinyusb/lib/fatfs/source"}
mkdir -p "$out/tmp"
out=$(cd "$out" && pwd)
export ARDUINO_DIRECTORIES_DATA="${ARDUINO_DIRECTORIES_DATA:-$HOME/Library/Arduino15}"
export ARDUINO_DIRECTORIES_DOWNLOADS="$out/downloads" ARDUINO_DIRECTORIES_USER="$out/user"
export ARDUINO_BUILD_CACHE_PATH="$out/cache" TMPDIR="$out/tmp/"
sketch="$out/SignalBenchUno"
mkdir -p "$sketch"
cp "$source"/* "$sketch/"
for file in ff.c ff.h diskio.h ffconf.h; do
    test -f "$fatfs/$file" || { echo "Set FATFS_SOURCE to the installed Pico SDK FatFs source directory." >&2; exit 1; }
    cp "$fatfs/$file" "$sketch/"
done
sed -E -e 's/(^#define FF_(USE_MKFS|USE_EXPAND|FS_TINY)[[:space:]]+)0/\11/' \
    -e 's/(^#define FF_USE_LFN[[:space:]]+)1/\10/' "$fatfs/ffconf.h" > "$sketch/ffconf.h"
# Report exact FAT initialization work from the build copy of FatFs.
python3 - "$sketch/ff.c" <<'PYMKFS'
from pathlib import Path
from sys import argv

path = Path(argv[1])
source = path.read_text()
markers = {
    'FRESULT f_mkfs (': 'extern void uno_format_progress(DWORD completed, DWORD total);\n\nFRESULT f_mkfs (',
    '/* Initialize FAT area */': '/* Initialize FAT area */\n\t\tuno_format_progress(0, sz_fat * n_fat);',
    'memset(buf, 0, ss);\t/* Rest of FAT all are cleared */': (
        'uno_format_progress((DWORD)(sect + n - b_fat), sz_fat * n_fat);\n'
        '\t\t\t\tmemset(buf, 0, ss);\t/* Rest of FAT all are cleared */'
    ),
}
for marker, replacement in markers.items():
    if source.count(marker) != 1:
        raise SystemExit(f'Unexpected FatFs format code: {marker}')
    source = source.replace(marker, replacement)
path.write_text(source)
PYMKFS
core="$ARDUINO_DIRECTORIES_DATA/packages/arduino/hardware/renesas_uno/1.6.0"
# The default core reserves 8 KiB as heap and 1 KiB as stack. This sketch uses
# static buffers and needs a larger stack for filesystem calls plus interrupts.
# Repartition the unused reservation in the build copy of the vendor script.
python3 - "$core/variants/MINIMA/fsp.ld" "$out/uno-headless.ld" <<'PYLINK'
from pathlib import Path
from sys import argv
source = Path(argv[1]).read_text()
replacements = {
    'KEEP(*(.heap))': '. += 0x800;',
    '__StackTop - BSP_CFG_STACK_MAIN_BYTES': '__StackTop - 0x1000',
    '__HeapLimit = .;': '__HeapLimit = __HeapBase + 0x800;',
    '__StackLimit = .;': '__StackLimit = .;\n        . = 0x1000 - BSP_CFG_STACK_MAIN_BYTES;',
    '__StackTopAll = .;': '. = 0x1000;\n        __StackTopAll = .;',
}
for old, new in replacements.items():
    if source.count(old) != 1:
        raise SystemExit(f'Unexpected Minima linker script pattern: {old}')
    source = source.replace(old, new)
# Discard the core's unused 8 KiB placeholder, while retaining the stack
# allocation input and all original RAM and flash addresses.
source = source.replace('SECTIONS\n{', 'SECTIONS\n{\n    /DISCARD/ : { *(.heap) }')
if '/DISCARD/ : { *(.heap) }' not in source:
    raise SystemExit('Minima linker layout changed')
Path(argv[2]).write_text(source)
PYLINK
link_recipe=$(sed -n 's|^recipe.c.combine.pattern=||p' "$core/platform.txt" |
    sed 's|{build.variant.path}/fsp.ld|{build.path}/../uno-headless.ld|')
usb_flags="-O3 -include \"$sketch/SignalBenchUSB.h\""
"$cli" compile --build-property "recipe.c.combine.pattern=$link_recipe" --build-property "compiler.c.extra_flags=$usb_flags" \
    --build-property "compiler.cpp.extra_flags=$usb_flags" --fqbn arduino:renesas_uno:minima \
    --build-path "$out/build" --output-dir "$out/images" "$sketch"

# The startup vector uses the end of the vendor's 1 KiB stack array.
# Confirm it starts at the top of our 4 KiB reservation in the actual BIN.
python3 - "$out/images" <<'PYMEMORY'
from pathlib import Path
import re
import struct
from sys import argv

image = Path(argv[1]) / "SignalBenchUno.ino.bin"
memory_map = image.with_suffix(".map").read_text()

def symbol(name):
    match = re.search(rf"(?m)^\s*(0x[0-9a-fA-F]+)\s+{name}\s*=", memory_map)
    if match is None:
        raise SystemExit(f"Missing memory map symbol {name}")
    return int(match[1], 16)

with image.open("rb") as stream:
    initial_sp, = struct.unpack("<I", stream.read(4))
stack_top, stack_limit = symbol("__StackTop"), symbol("__StackLimit")
heap_base, heap_limit = symbol("__HeapBase"), symbol("__HeapLimit")
if initial_sp != stack_top or stack_top - stack_limit != 4096:
    raise SystemExit("Uno startup vector does not use the 4 KiB stack reservation")
if heap_limit - heap_base != 2048 or heap_limit > stack_limit:
    raise SystemExit("Uno heap reservation overlaps the stack or has the wrong size")
print(f"Verified startup SP {initial_sp:#010x}, 4096-byte stack and 2048-byte heap.")
PYMEMORY
