#!/bin/sh
# Build, test, check and pack the Linux program: the release's linux
# job, where install.sh set up the tools.
#
#   sh tools/linux/build.sh SRC BUILD OUT
#
# SRC is an unpacked source tarball (tools/dist.py), BUILD a build
# directory, and OUT gets magog-VERSION-linux-ARCH.tar.gz, which holds
# the program, magog, and its LICENSES.txt (tools/licenses.sh) at its
# top. The program must need only glibc's own libraries, and none of
# their symbols past GLIBC_2.34 (Ubuntu 22.04, Debian 12, Fedora 35,
# RHEL 9, and later), and must have SDL's Wayland and X11 video and its
# D-Bus, which load their libraries by name.
set -eu
src=$1
build=$2
out=$3
arch=$(uname -m)
floor=GLIBC_2.34

CC=clang-20 CXX=clang++-20 cmake -S "$src" -B "$build" -G Ninja \
    -DCMAKE_BUILD_TYPE=MinSizeRel -DCMAKE_EXE_LINKER_FLAGS=-s \
    -DFETCHCONTENT_FULLY_DISCONNECTED=ON
cmake --build "$build"
ctest --test-dir "$build" --output-on-failure --no-tests=error

v=$(sed -n 's/^CMAKE_PROJECT_VERSION:[A-Z]*=//p' "$build/CMakeCache.txt")
exe=$build/magog
said=$("$exe" version)
if [ "$said" != "Magog $v" ]; then
    echo "build.sh: $exe version says \"$said\"" >&2
    exit 1
fi
st=$(mktemp -d)
"$exe" selftest "$st"
rm -rf "$st"

for lib in libwayland-client.so.0 libdecor-0.so.0 libX11.so.6; do
    if ! grep -qF "$lib" "$exe"; then
        echo "build.sh: magog lacks SDL's video through $lib" >&2
        exit 1
    fi
done
if ! grep -qF org.freedesktop.portal.FileChooser "$exe"; then
    echo "build.sh: magog lacks SDL's D-Bus" >&2
    exit 1
fi
bad=$(readelf -dW "$exe" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' |
      grep -Ev '^(libc|libm|libdl|libpthread|librt|ld-linux[-a-z0-9_]*)\.so\.[0-9]+$' || true)
if [ -n "$bad" ]; then
    echo "build.sh: magog needs $bad" >&2
    exit 1
fi
max=$(readelf -VW "$exe" | grep -o 'GLIBC_2\.[0-9]*' | sort -uV | tail -1)
echo "newest: $max, floor $floor"
if [ "$(printf '%s\n' "$max" $floor | sort -V | tail -1)" != $floor ]; then
    echo "build.sh: magog needs $max" >&2
    exit 1
fi

sh "$src/tools/licenses.sh" "$src" "$build/LICENSES.txt" linux
mkdir -p "$out"
tar czf "$out/magog-$v-linux-$arch.tar.gz" -C "$build" \
    --owner=0 --group=0 --numeric-owner magog LICENSES.txt
