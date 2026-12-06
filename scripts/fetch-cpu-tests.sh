#!/bin/sh
# Fetches the SingleStepTests suites the CPU cores are checked against into
# tests/data/ (not committed), then prints how to run them.
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
data="$here/tests/data"
mkdir -p "$data"

fetch() { # repo folder destination
    if [ -d "$data/$3" ]; then echo "have $3"; return; fi
    tmp="$data/.clone-$3"
    rm -rf "$tmp"
    git clone --depth 1 --filter=blob:none --sparse "https://github.com/SingleStepTests/$1.git" "$tmp"
    git -C "$tmp" sparse-checkout set "$2"
    mv "$tmp/$2" "$data/$3"
    rm -rf "$tmp"
}

fetch 680x0 68000/v1 m68k
fetch z80 v1 z80

cat <<EOT
Run them from a build folder:
  ./m68k_singlestep $data/m68k
  ./z80_singlestep  $data/z80
EOT
