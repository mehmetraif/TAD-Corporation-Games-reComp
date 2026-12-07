#!/bin/sh
# Takes the editor's screenshots in docs/images, on the demo set drawn for
# this project (tests/editor_demo_set.cpp), with SDL's offscreen video driver.
# Linux; needs python3 to compress the PNGs.
#   scripts/editor-screenshots.sh [BUILD_DIR]   (default: build)
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$here/build}
out=$here/docs/images
demo=$build/synthetic/demo
mkdir -p "$out"
"$build/editor_demo_set" --write-set "$demo"
export SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy
# The robot sprite (2x2 tiles, going down columns) and the stone platform
# (6x2 foreground tiles) open in the editor.
"$build/tadedit" --roms "$demo" --open 3:1:2x2c --ui-frames 40 --ui-screenshot "$out/tadedit.png"
"$build/tadedit" --roms "$demo" --open 2:1:6x2 --ui-frames 40 --ui-screenshot "$out/tadedit-tiles.png"
# A timeline: a coin, start, the stick and fire; stopped on frame 400.
timeline=$build/synthetic/demo.tadtimeline
cat > "$timeline" <<'TL'
length 900
press coin1 120 6
press start1 220 6
press p1_left 300 90
press p1_right 470 120
press p1_b1 330 12
press p1_b1 400 12
press p1_b1 520 30
TL
"$build/tadedit" --roms "$demo" --timeline "$timeline" --at 400 --ui-frames 3 --ui-screenshot "$out/tadedit-timeline.png"
# The programs write PNGs uncompressed: compress their pixel data.
python3 - "$out/tadedit.png" "$out/tadedit-tiles.png" "$out/tadedit-timeline.png" <<'PY'
import struct, sys, zlib
for path in sys.argv[1:]:
    data = open(path, 'rb').read()
    pos, chunks, idat = 8, [], b''
    while pos < len(data):
        n, kind = struct.unpack('>I4s', data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        pos += 12 + n
        if kind == b'IDAT':
            idat += body
        else:
            chunks.append((kind, body))
    def chunk(kind, body):
        return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body))
    out = data[:8]
    for kind, body in chunks:
        if kind == b'IEND':
            out += chunk(b'IDAT', zlib.compress(zlib.decompress(idat), 9))
        out += chunk(kind, body)
    open(path, 'wb').write(out)
    print(path, len(out), 'bytes')
PY
