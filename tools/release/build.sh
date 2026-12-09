#!/usr/bin/env bash
# A release archive, built and packaged: what the release workflow
# (.github/workflows/release.yml) runs for each system, and what makes one by
# hand the same way.
#
#   tools/release/build.sh <system> <out folder> [work folder]
#
# <system> is linux-x86_64 (built on an x86_64 Linux), linux-arm64 (on an
# arm64 Linux, or from x86_64 with cmake/aarch64-linux-gnu.cmake) or
# windows-x64 (from Linux with MinGW-w64, cmake/mingw-w64-x86_64.cmake). The
# build is a release build with no generated code and no tests, with SDL built
# in from SDL's release archive of tools/release/lib.sh's version, checked
# against its SHA-256. The work folder (build-release/ in the source by
# default) keeps that archive and the build. scripts/package.sh puts the
# archive in <out folder>; then its files are checked: none names a folder of
# this computer, and on the system it is for, tadrecomp starts and gives its
# version and sets.
set -euo pipefail

[ $# -ge 2 ] && [ $# -le 3 ] || { echo "usage: $0 <linux-x86_64|linux-arm64|windows-x64> <out folder> [work folder]" >&2; exit 2; }
system=$1
source_dir=$(cd "$(dirname "$0")/../.." && pwd)
out=$(mkdir -p "$2" && cd "$2" && pwd)
work=${3:-$source_dir/build-release}
work=$(mkdir -p "$work" && cd "$work" && pwd)
. "$source_dir/tools/release/lib.sh"

grep -q "GIT_TAG release-$SDL_VERSION\$" "$source_dir/CMakeLists.txt" ||
    { echo "CMakeLists.txt fetches another SDL than tools/release/lib.sh's $SDL_VERSION" >&2; exit 1; }

[ "$(uname -s)" = Linux ] || { echo "release archives are built on Linux" >&2; exit 2; }
host=$(uname -m)
native=false
case $system in
    linux-x86_64)
        [ "$host" = x86_64 ] || { echo "linux-x86_64 is built on an x86_64 Linux" >&2; exit 2; }
        native=true
        flags=(-DCMAKE_EXE_LINKER_FLAGS="-static-libstdc++ -static-libgcc") ;;
    linux-arm64)
        if [ "$host" = aarch64 ]; then
            native=true
            flags=(-DCMAKE_EXE_LINKER_FLAGS="-static-libstdc++ -static-libgcc")
        else
            flags=(-DCMAKE_TOOLCHAIN_FILE="$source_dir/cmake/aarch64-linux-gnu.cmake")
        fi ;;
    windows-x64)
        flags=(-DCMAKE_TOOLCHAIN_FILE="$source_dir/cmake/mingw-w64-x86_64.cmake") ;;
    *) echo "unknown system: $system" >&2; exit 2 ;;
esac

# SDL, from its release archive.
sdl=$work/SDL3-$SDL_VERSION
archive=$sdl.tar.gz
checked() { echo "$SDL_SHA256  $archive" | sha256sum -c --status - 2> /dev/null; }
if ! checked; then
    curl -fsSL --retry 3 -o "$archive.part" \
        "https://github.com/libsdl-org/SDL/releases/download/release-$SDL_VERSION/SDL3-$SDL_VERSION.tar.gz"
    mv "$archive.part" "$archive"
    checked || { echo "SDL3-$SDL_VERSION.tar.gz is not the archive tools/release/lib.sh names: $(sha256sum "$archive" | cut -d' ' -f1)" >&2; exit 1; }
    rm -rf "$sdl"
fi
[ -f "$sdl/CMakeLists.txt" ] || tar -xzf "$archive" -C "$work"

build=$work/$system
cmake -S "$source_dir" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DTADRECOMP_TESTS=OFF -DTADRECOMP_RECOMP_DIR= \
    -DTADRECOMP_FRONTEND=ON -DTADRECOMP_EDITOR=ON -DTADRECOMP_LIBRETRO=ON \
    -DTADRECOMP_FETCH_SDL=ON -DCMAKE_DISABLE_FIND_PACKAGE_SDL3=ON \
    -DFETCHCONTENT_SOURCE_DIR_SDL3="$sdl" "${flags[@]}"
cmake --build "$build"

made=$("$source_dir/scripts/package.sh" "$build" "$system" "$out")
file=${made#*  }

# The archive's files, unpacked.
look=$(mktemp -d)
trap 'rm -r "$look"' EXIT
case $file in
    *.zip) unzip -q "$file" -d "$look" ;;
    *) tar -xzf "$file" -C "$look" ;;
esac
for folder in "$source_dir" "$work"; do
    if grep -rlaF "$folder" "$look"; then
        echo "the files above name $folder: the release builds' paths are to be mapped away (CMakeLists.txt, -ffile-prefix-map)" >&2
        exit 1
    fi
done
if $native; then
    version=$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$build/CMakeCache.txt")
    [ "$("$look/TADreComp/tadrecomp" --version)" = "tadrecomp $version" ] ||
        { echo "tadrecomp --version doesn't give tadrecomp $version" >&2; exit 1; }
    "$look/TADreComp/tadrecomp" --list | grep -q '^bloodbro ' ||
        { echo "tadrecomp --list doesn't list bloodbro" >&2; exit 1; }
fi
echo "$made"
