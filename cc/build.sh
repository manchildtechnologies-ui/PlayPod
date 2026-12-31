#!/bin/sh
# Builds build/vintendo-cc-card.elf (Hermes Control Center Music Card helper).
set -eu
cd "$(dirname "$0")"
: "${PS5_PAYLOAD_SDK:?set it to the ps5-payload-sdk folder}"
CC="$PS5_PAYLOAD_SDK/bin/prospero-clang"
VERSION="${VERSION:-$(cat ../VERSION 2>/dev/null || echo unknown)}"
B=../build/cc
rm -rf "$B"
mkdir -p "$B"

"$CC" -O2 -fPIE -fvisibility=hidden -fdirect-access-external-data -fno-stack-protector \
  -fno-asynchronous-unwind-tables -fno-exceptions -ffreestanding -fno-builtin -mno-red-zone \
  -Wall -Wextra -Werror -c cave.c -o "$B/cave.o"

if readelf -rW "$B/cave.o" | grep -E 'GOTPCREL|PLT32|R_X86_64_(32|32S|64)\b'; then
  echo "cave has relocations that do not survive flattening" >&2
  exit 1
fi

LD=$(command -v ld.lld || command -v ld.lld-18)
OC=$(command -v llvm-objcopy || command -v llvm-objcopy-18 || command -v objcopy)
"$LD" -T cave.ld -nostdlib "$B/cave.o" -o "$B/cave.elf"
"$OC" -O binary "$B/cave.elf" "$B/cave.bin"

python3 -I - "$B" playpod_cc.js <<'PY'
import re, subprocess, sys
b, js = sys.argv[1:]
cave = open(b + '/cave.bin', 'rb').read()
syms = {}
for line in subprocess.check_output(['nm', b + '/cave.elf'], text=True).splitlines():
    parts = line.split()
    if len(parts) == 3 and parts[2].startswith('pp_'):
        syms[parts[2]] = int(parts[0], 16)
assert len(syms) == 4 and len(cave) < 0x4000, (syms, len(cave))
arr = lambda d: ','.join(map(str, d))
with open(b + '/cave_embed.h', 'w') as f:
    for k, v in syms.items():
        f.write('#define CAVE_%s 0x%xu\n' % (k.upper(), v))
    f.write('static const unsigned char cave_bin[] = {%s};\n' % arr(cave))
src = open(js, 'rb').read()
assert src.count(b'@PLAYPOD_KEY@') == 1
cap = int(re.search(r'#define SCRIPT_CAP (0x[0-9a-f]+)u', open('main.c').read()).group(1), 16)
assert len(src) + 32 < cap, 'playpod_cc.js exceeds SCRIPT_CAP'
with open(b + '/script_embed.h', 'w') as f:
    f.write('static const unsigned char playpod_cc_js[] = {%s};\n' % arr(src))
print(f'cc cave={len(cave)} bytes, script={len(src)} bytes')
PY

"$CC" -O2 -Wall -Wextra -Werror -DVERSION="\"$VERSION\"" -I"$B" main.c -lpthread -lkernel_sys -o ../build/vintendo-cc-card.elf
ls -lh ../build/vintendo-cc-card.elf
