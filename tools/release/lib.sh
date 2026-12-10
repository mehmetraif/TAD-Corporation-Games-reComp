# shellcheck shell=bash disable=SC2034
# What a release is built with. tools/release/build.sh reads it, and so does
# OSD/OS's engines workflow, when it takes a release: SDL_VERSION and
# SDL_SHA256 name the SDL 3 the programs have built in, by SDL's own release
# archive (SDL3-<version>.tar.gz), so OSD/OS's SDL for them on a console is
# that version or newer. CMakeLists.txt fetches the same version
# (release-<version>) for every other build.
SDL_VERSION=3.2.28
SDL_SHA256=1330671214d146f8aeb1ed399fc3e081873cdb38b5189d1f8bb6ab15bbc04211

# A file's SHA-256, on Linux, macOS and the BSDs alike.
sha256_of() {
    if command -v sha256sum > /dev/null; then
        sha256sum "$1" | cut -d' ' -f1
    elif command -v shasum > /dev/null; then
        shasum -a 256 "$1" | cut -d' ' -f1
    else
        sha256 -q "$1"
    fi
}
