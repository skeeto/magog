#!/bin/sh
# Write the LICENSES file a release ships beside its program: magog's
# own, then the license of each part linked into it on PLATFORM, from a
# source tarball's tree, and the C runtime's from this system's
# packages, so run it where the program was built.
#
#   sh tools/licenses.sh SRC OUT windows|macos|linux
#
# SRC is an unpacked source tarball (tools/dist.py), with deps/. Each
# part gets a heading of its name. A missing file is an error.
set -eu
src=$1
out=$2
platform=$3

part() {  # NAME FILE...
    name=$1
    shift
    printf '%s\n%s\n\n' "$name" "$(printf '%s' "$name" | tr '[:print:]' '=')"
    cat "$@"
    printf '\n\n'
}

wuffs() {  # a single file, its notice in a comment (Apache-2.0 OR MIT)
    for f in "$src"/deps/wuffs/wuffs-*.c; do break; done
    sed -n '/^\/\/ Copyright/,/^\/\/ SPDX-License-Identifier/s|^// \{0,1\}||p' "$f"
}

{
    part "Magog" "$src/UNLICENSE"
    part "Dear ImGui" "$src/deps/imgui/LICENSE.txt"
    wuffs >"$out.wuffs"
    test -s "$out.wuffs"
    part "Wuffs" "$out.wuffs"
    rm "$out.wuffs"
    case $platform in
    macos|linux)
        part "SDL" "$src/deps/sdl3/LICENSE.txt"
        part "Mbed TLS" "$src/deps/mbedtls/LICENSE"
        part "cpp-httplib" "$src/deps/cpp-httplib/LICENSE"
        ;;
    windows) ;;
    *) echo "licenses.sh: no platform \"$platform\"" >&2; exit 1 ;;
    esac
    part "Fonts" "$src/assets/FONTS"
    part "Roboto: Apache License 2.0" "$src/assets/Apache-2.0.txt"
    part "JetBrains Mono: SIL Open Font License 1.1" \
        "$src/assets/JetBrainsMono-OFL.txt"
    # The C runtime and GCC's (its library exception), as Debian and
    # Ubuntu record them
    case $platform in
    windows)
        part "Mingw-w64 runtime" /usr/share/doc/mingw-w64-x86-64-dev/copyright
        part "GCC runtime" /usr/share/doc/gcc-mingw-w64-base/copyright
        ;;
    linux)
        part "GNU C Library" /usr/share/doc/libc6/copyright
        part "GCC runtime" /usr/share/doc/libgcc-s1/copyright
        ;;
    esac
} >"$out"
