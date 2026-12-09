#!/usr/bin/env bash
# A release archive from a release build, as OSD/OS's Arcade downloads it:
#
#   scripts/package.sh <build folder> <system> <out folder>
#
# <system> is windows-x64, linux-x86_64 or linux-arm64. The archive is
# TADreComp-<system>.zip (Windows) or TADreComp-<system>.tar.gz (Linux), with
# one folder, TADreComp/: the launcher (tadrecomp), a program per set beside
# it, tadedit and tadrecomp-headless, the libretro core and its .info in
# libretro/, and LICENSE, NOTICE, README.md and SOURCE.txt. SOURCE.txt names
# the source by its tag (v and the project's version) and its commit, which
# is HEAD's: build and package from the commit the tag is on.
#
# Build it with no generated code (TADRECOMP_RECOMP_DIR empty: the
# interpreter only) and no tests, e.g. for Windows:
#   cmake -B rel-win -G Ninja -DCMAKE_BUILD_TYPE=Release \
#     -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake -DTADRECOMP_TESTS=OFF
# for Linux arm64 the same with cmake/aarch64-linux-gnu.cmake, and for Linux
# x86_64 with -DCMAKE_EXE_LINKER_FLAGS="-static-libstdc++ -static-libgcc".
set -euo pipefail

[ $# -eq 3 ] || { echo "usage: $0 <build folder> <windows-x64|linux-x86_64|linux-arm64> <out folder>" >&2; exit 2; }
build=$(cd "$1" && pwd)
system=$2
out=$(mkdir -p "$3" && cd "$3" && pwd)
source_dir=$(cd "$(dirname "$0")/.." && pwd)

case $system in
    windows-x64) exe=.exe ;;
    linux-x86_64 | linux-arm64) exe= ;;
    *) echo "unknown system: $system" >&2; exit 2 ;;
esac

version=$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$build/CMakeCache.txt")
[ -n "$version" ] || { echo "no project version in $build/CMakeCache.txt" >&2; exit 1; }
recomp=$(sed -n 's/^TADRECOMP_RECOMP_DIR:PATH=//p' "$build/CMakeCache.txt")
[ -z "$recomp" ] || { echo "$build has generated code in it (TADRECOMP_RECOMP_DIR=$recomp): build it with none" >&2; exit 1; }
commit=$(git -C "$source_dir" rev-parse HEAD)
remote=https://github.com/mehmetraif/TAD-Corporation-Games-reComp

stage=$(mktemp -d)
trap 'rm -r "$stage"' EXIT
top=$stage/TADreComp
cmake --install "$build" --prefix "$top" --strip > /dev/null
mv "$top"/bin/* "$top"/
rmdir "$top/bin"
mkdir "$top/libretro"
mv "$top"/lib/tadrecomp_libretro.* "$top"/libretro/ 2>/dev/null || true
mv "$top"/tadrecomp_libretro.* "$top"/libretro/ 2>/dev/null || true
[ -d "$top/lib" ] && rmdir "$top/lib"
[ -f "$top/tadrecomp$exe" ] || { echo "the build has no tadrecomp$exe" >&2; exit 1; }
ls "$top"/libretro/tadrecomp_libretro.* > /dev/null || { echo "the build has no libretro core" >&2; exit 1; }
cp "$source_dir/LICENSE" "$source_dir/NOTICE" "$source_dir/README.md" "$top/"
{
    echo "$remote/tree/v$version"
    echo "commit $commit"
} > "$top/SOURCE.txt"

if [ "$system" = windows-x64 ]; then
    archive=$out/TADreComp-$system.zip
    rm -f "$archive"
    (cd "$stage" && zip -q -9 -r "$archive" TADreComp)
else
    archive=$out/TADreComp-$system.tar.gz
    tar -C "$stage" --owner=0 --group=0 -czf "$archive" TADreComp
fi
sha256sum "$archive"
