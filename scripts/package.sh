#!/usr/bin/env bash
# A release archive from a release build, as OSD/OS's Arcade downloads it:
#
#   scripts/package.sh <build folder> <system> <out folder>
#
# <system> is windows-x64, linux-x86_64, linux-arm64, macOS, freebsd-amd64 or
# openbsd-amd64. The archive is TADreComp-<system>.zip (Windows, macOS) or
# TADreComp-<system>.tar.gz (Linux, the BSDs), with one folder, TADreComp/:
# the launcher (tadrecomp), a program per set beside it, tadedit and
# tadrecomp-headless, the libretro core and its .info in libretro/, and
# LICENSE, NOTICE, README.md and SOURCE.txt. On macOS the programs are in an
# app, TADreComp/TAD reComp.app (Contents/MacOS, as OSD/OS runs them; the
# notices and SOURCE.txt in Contents/Resources; opened from the Finder, it
# starts tadedit), signed ad hoc. SOURCE.txt names the source by the release's
# tag (the build's TADRECOMP_RELEASE; a build that isn't a release's, by its
# commit) and its commit, HEAD's (or TADRECOMP_COMMIT's, where git can't read
# the source, as in the BSD VMs): build and package from the commit the tag
# is on.
#
# Build it with no generated code (TADRECOMP_RECOMP_DIR empty: the
# interpreter only) and no tests; tools/release/build.sh does it all for each
# system.
set -euo pipefail

[ $# -eq 3 ] || { echo "usage: $0 <build folder> <windows-x64|linux-x86_64|linux-arm64|macOS|freebsd-amd64|openbsd-amd64> <out folder>" >&2; exit 2; }
build=$(cd "$1" && pwd)
system=$2
out=$(mkdir -p "$3" && cd "$3" && pwd)
source_dir=$(cd "$(dirname "$0")/.." && pwd)
. "$source_dir/tools/release/lib.sh"

case $system in
    windows-x64) exe=.exe ;;
    linux-x86_64 | linux-arm64 | macOS | freebsd-amd64 | openbsd-amd64) exe= ;;
    *) echo "unknown system: $system" >&2; exit 2 ;;
esac

# The version: a release's tag's (CMakeLists.txt), else the project's.
release=$(sed -n 's/^TADRECOMP_RELEASE:STRING=//p' "$build/CMakeCache.txt")
version=${release#v}
[ -n "$version" ] || version=$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$build/CMakeCache.txt")
[ -n "$version" ] || { echo "no project version in $build/CMakeCache.txt" >&2; exit 1; }
recomp=$(sed -n 's/^TADRECOMP_RECOMP_DIR:PATH=//p' "$build/CMakeCache.txt")
[ -z "$recomp" ] || { echo "$build has generated code in it (TADRECOMP_RECOMP_DIR=$recomp): build it with none" >&2; exit 1; }
commit=${TADRECOMP_COMMIT:-$(git -C "$source_dir" rev-parse HEAD)}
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
notes=$top
if [ "$system" = macOS ]; then
    app="$top/TAD reComp.app"
    mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
    for program in "$top"/*; do
        [ -f "$program" ] && mv "$program" "$app/Contents/MacOS/"
    done
    notes=$app/Contents/Resources
    cat > "$app/Contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>CFBundleName</key>
	<string>TAD reComp</string>
	<key>CFBundleDisplayName</key>
	<string>TAD reComp</string>
	<key>CFBundleIdentifier</key>
	<string>io.github.mehmetraif.tadrecomp</string>
	<key>CFBundleExecutable</key>
	<string>tadedit</string>
	<key>CFBundlePackageType</key>
	<string>APPL</string>
	<key>CFBundleShortVersionString</key>
	<string>$version</string>
	<key>CFBundleVersion</key>
	<string>$version</string>
	<key>CFBundleInfoDictionaryVersion</key>
	<string>6.0</string>
	<key>LSMinimumSystemVersion</key>
	<string>11.0</string>
	<key>NSHighResolutionCapable</key>
	<true/>
</dict>
</plist>
EOF
fi
cp "$source_dir/LICENSE" "$source_dir/NOTICE" "$source_dir/README.md" "$notes/"
{
    echo "$remote/tree/${release:-$commit}"
    echo "commit $commit"
} > "$notes/SOURCE.txt"
if [ "$system" = macOS ]; then
    # Signed ad hoc, each program and then the app: Apple silicon runs no
    # program without a signature. The app's own program, tadedit, is signed
    # with the app, which needs the others signed first.
    for program in "$app"/Contents/MacOS/* "$top"/libretro/tadrecomp_libretro.dylib; do
        [ "$program" = "$app/Contents/MacOS/tadedit" ] || codesign --force --sign - "$program"
    done
    codesign --force --sign - "$app"
fi

case $system in
    windows-x64 | macOS)
        archive=$out/TADreComp-$system.zip
        rm -f "$archive"
        (cd "$stage" && zip -q -9 -r -y "$archive" TADreComp) ;;
    *)
        archive=$out/TADreComp-$system.tar.gz
        # Every file root's: GNU tar and bsdtar say so; OpenBSD's tar runs as
        # root in its VM, whose files they are.
        if tar --version 2> /dev/null | grep -q 'GNU tar'; then
            tar -C "$stage" --owner=0 --group=0 -czf "$archive" TADreComp
        elif tar --version 2> /dev/null | grep -q bsdtar; then
            tar -C "$stage" --uid 0 --gid 0 -czf "$archive" TADreComp
        else
            tar -C "$stage" -czf "$archive" TADreComp
        fi ;;
esac
echo "$(sha256_of "$archive")  $archive"
