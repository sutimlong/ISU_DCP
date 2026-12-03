#!/bin/bash
# Builds, from pinned sources, the libraries a distributable macOS build of
# dcpmaker links: for arm64, running on macOS 14 and later.
#
#   OpenSSL   libcrypto, static                          Apache-2.0
#   OpenJPEG  static                                     BSD-2-Clause
#   HarfBuzz  static, with subset, no optional parts     MIT
#   FFmpeg    shared, LGPL, decoding only                LGPL-2.1-or-later
#
# Homebrew's packages cannot be shipped: its bottles only run on the macOS
# they were built for, and its FFmpeg is configured with --enable-gpl. FFmpeg
# stays a set of dynamic libraries (LGPL: they can be replaced); it is built
# without any external library, so nothing GPL or nonfree can get in.
#
#   tools/build_macos_deps.sh [prefix]      (default: build/deps/macos-arm64)
#
# Every download is checked against the SHA-256 written here (the same
# releases and checksums as the Homebrew formulae of 2026-12). A library that
# is already installed in the prefix at this version is not built again.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PREFIX="${1:-$ROOT/build/deps/macos-arm64}"
mkdir -p "$PREFIX"
PREFIX="$(cd "$PREFIX" && pwd)"
DEPS="$(dirname "$PREFIX")"
DOWNLOADS="$DEPS/downloads"
SOURCES="$DEPS/src"
LOGS="$DEPS/logs"
mkdir -p "$DOWNLOADS" "$SOURCES" "$LOGS"

MIN_MACOS=14.0
export MACOSX_DEPLOYMENT_TARGET="$MIN_MACOS"
JOBS="$(sysctl -n hw.ncpu)"
[ "$(uname -m)" = "arm64" ] || { echo "this script builds for arm64 on an arm64 Mac" >&2; exit 1; }

OPENSSL_VERSION=3.5.10
OPENSSL_URL="https://github.com/openssl/openssl/releases/download/openssl-$OPENSSL_VERSION/openssl-$OPENSSL_VERSION.tar.gz"
OPENSSL_SHA256=809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03

OPENJPEG_VERSION=2.5.4
OPENJPEG_URL="https://github.com/uclouvain/openjpeg/archive/refs/tags/v$OPENJPEG_VERSION.tar.gz"
OPENJPEG_SHA256=a695fbe19c0165f295a8531b1e4e855cd94d0875d2f88ec4b61080677e27188a

HARFBUZZ_VERSION=15.2.0
HARFBUZZ_URL="https://github.com/harfbuzz/harfbuzz/releases/download/$HARFBUZZ_VERSION/harfbuzz-$HARFBUZZ_VERSION.tar.xz"
HARFBUZZ_SHA256=e2ec49090744383cdbe7df808c1cedaafba06a97be8dc4211fe546ba585f12cb

FFMPEG_VERSION=9.1
FFMPEG_URL="https://ffmpeg.org/releases/ffmpeg-$FFMPEG_VERSION.tar.xz"
FFMPEG_SHA256=1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433

# fetch <file name> <url> <sha256>: downloads into $DOWNLOADS unless a copy
# with the right checksum is already there.
fetch() {
  local file="$DOWNLOADS/$1" url="$2" sha="$3"
  if [ -f "$file" ] && echo "$sha  $file" | shasum -a 256 -c - >/dev/null 2>&1; then return 0; fi
  echo "   download $url"
  curl --location --fail --silent --show-error --output "$file.part" "$url"
  echo "$sha  $file.part" | shasum -a 256 -c - >/dev/null || { echo "checksum mismatch for $url" >&2; exit 1; }
  mv "$file.part" "$file"
}

# unpack <file name> <directory name>: a fresh source tree in $SOURCES.
unpack() {
  local dir="${SOURCES:?}/${2:?}"
  rm -rf -- "${dir:?}"
  mkdir -p "$dir"
  tar -xf "$DOWNLOADS/$1" -C "$dir" --strip-components 1
}

done_already() { [ -f "$PREFIX/.built-$1" ]; }
mark_done() { : > "$PREFIX/.built-$1"; }

# run <log name> <command...>: quiet unless it fails.
run() {
  local log="$LOGS/$1.log"
  shift
  if ! "$@" >"$log" 2>&1; then
    echo "FAILED: $* (last lines of $log)" >&2
    tail -n 40 "$log" >&2
    exit 1
  fi
}

# --- OpenSSL ------------------------------------------------------------------
if ! done_already "openssl-$OPENSSL_VERSION"; then
  echo "== OpenSSL $OPENSSL_VERSION"
  fetch "openssl-$OPENSSL_VERSION.tar.gz" "$OPENSSL_URL" "$OPENSSL_SHA256"
  unpack "openssl-$OPENSSL_VERSION.tar.gz" openssl
  (
    cd "$SOURCES/openssl"
    run openssl-configure ./Configure darwin64-arm64-cc no-shared no-tests no-docs no-apps \
      --prefix="$PREFIX" --libdir=lib "-mmacosx-version-min=$MIN_MACOS"
    run openssl-build make -j"$JOBS" build_libs
    run openssl-install make install_dev
  )
  mark_done "openssl-$OPENSSL_VERSION"
fi

# --- OpenJPEG -----------------------------------------------------------------
if ! done_already "openjpeg-$OPENJPEG_VERSION"; then
  echo "== OpenJPEG $OPENJPEG_VERSION"
  fetch "openjpeg-$OPENJPEG_VERSION.tar.gz" "$OPENJPEG_URL" "$OPENJPEG_SHA256"
  unpack "openjpeg-$OPENJPEG_VERSION.tar.gz" openjpeg
  run openjpeg-configure cmake -S "$SOURCES/openjpeg" -B "$SOURCES/openjpeg/_build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PREFIX" -DCMAKE_INSTALL_LIBDIR=lib \
    -DCMAKE_OSX_DEPLOYMENT_TARGET="$MIN_MACOS" -DCMAKE_OSX_ARCHITECTURES=arm64 \
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
    -DBUILD_SHARED_LIBS=OFF -DBUILD_CODEC=OFF -DBUILD_TESTING=OFF
  run openjpeg-build cmake --build "$SOURCES/openjpeg/_build"
  run openjpeg-install cmake --install "$SOURCES/openjpeg/_build"
  mark_done "openjpeg-$OPENJPEG_VERSION"
fi

# --- HarfBuzz -----------------------------------------------------------------
# Built from the two amalgamated sources HarfBuzz ships for exactly this:
# the core library and the subsetter, with no optional dependency (FreeType,
# GLib, ICU, Graphite, CoreText). dcpmaker only uses hb-subset and the face
# and set APIs.
if ! done_already "harfbuzz-$HARFBUZZ_VERSION"; then
  echo "== HarfBuzz $HARFBUZZ_VERSION"
  fetch "harfbuzz-$HARFBUZZ_VERSION.tar.xz" "$HARFBUZZ_URL" "$HARFBUZZ_SHA256"
  unpack "harfbuzz-$HARFBUZZ_VERSION.tar.xz" harfbuzz
  (
    cd "$SOURCES/harfbuzz"
    [ -f src/harfbuzz.cc ] && [ -f src/harfbuzz-subset.cc ] || { echo "HarfBuzz: amalgamated sources not found" >&2; exit 1; }
    mkdir -p _build
    HB_FLAGS=(-std=c++17 -O2 -fPIC -arch arm64 "-mmacosx-version-min=$MIN_MACOS" -fno-exceptions -fno-rtti
              -fno-threadsafe-statics -DHAVE_PTHREAD=1 -DNDEBUG -Isrc)
    run harfbuzz-core c++ "${HB_FLAGS[@]}" -c src/harfbuzz.cc -o _build/harfbuzz.o
    run harfbuzz-subset c++ "${HB_FLAGS[@]}" -c src/harfbuzz-subset.cc -o _build/harfbuzz-subset.o
    rm -f _build/libharfbuzz.a _build/libharfbuzz-subset.a
    run harfbuzz-ar-core ar rcs _build/libharfbuzz.a _build/harfbuzz.o
    run harfbuzz-ar-subset ar rcs _build/libharfbuzz-subset.a _build/harfbuzz-subset.o
    mkdir -p "$PREFIX/lib/pkgconfig" "$PREFIX/include/harfbuzz"
    cp _build/libharfbuzz.a _build/libharfbuzz-subset.a "$PREFIX/lib/"
    # Public headers: hb.h and what it includes, plus the subset API.
    for h in src/hb.h src/hb-*.h; do
      case "$(basename "$h")" in
        *.hh|hb-private*|hb-*-private*) ;;
        *) cp "$h" "$PREFIX/include/harfbuzz/" ;;
      esac
    done
    cat > "$PREFIX/lib/pkgconfig/harfbuzz.pc" <<PC
prefix=$PREFIX
libdir=\${prefix}/lib
includedir=\${prefix}/include

Name: harfbuzz
Description: HarfBuzz text shaping library (static, no optional dependencies)
Version: $HARFBUZZ_VERSION
Libs: -L\${libdir} -lharfbuzz
Cflags: -I\${includedir}/harfbuzz
PC
    cat > "$PREFIX/lib/pkgconfig/harfbuzz-subset.pc" <<PC
prefix=$PREFIX
libdir=\${prefix}/lib
includedir=\${prefix}/include

Name: harfbuzz-subset
Description: HarfBuzz font subsetter (static)
Version: $HARFBUZZ_VERSION
Requires: harfbuzz
Libs: -L\${libdir} -lharfbuzz-subset
Cflags: -I\${includedir}/harfbuzz
PC
  )
  mark_done "harfbuzz-$HARFBUZZ_VERSION"
fi

# --- FFmpeg -------------------------------------------------------------------
# LGPL: no --enable-gpl, no --enable-nonfree, and --disable-autodetect so that
# no library from Homebrew is picked up. Only what dcpmaker needs: reading
# files (demuxers, decoders, parsers), scaling and resampling. zlib (PNG,
# compressed QuickTime headers, EXR) is the system's.
if ! done_already "ffmpeg-$FFMPEG_VERSION"; then
  echo "== FFmpeg $FFMPEG_VERSION (LGPL)"
  fetch "ffmpeg-$FFMPEG_VERSION.tar.xz" "$FFMPEG_URL" "$FFMPEG_SHA256"
  unpack "ffmpeg-$FFMPEG_VERSION.tar.xz" ffmpeg
  (
    cd "$SOURCES/ffmpeg"
    run ffmpeg-configure ./configure --prefix="$PREFIX" --cc=clang --arch=arm64 --target-os=darwin \
      --enable-shared --disable-static --disable-programs --disable-doc \
      --disable-autodetect --enable-zlib --disable-network \
      --disable-avdevice --disable-avfilter \
      --disable-encoders --disable-muxers \
      --extra-cflags="-mmacosx-version-min=$MIN_MACOS" --extra-ldflags="-mmacosx-version-min=$MIN_MACOS"
    grep -E "^License:" "$LOGS/ffmpeg-configure.log" | grep -q "LGPL" || { echo "FFmpeg is not configured as LGPL" >&2; exit 1; }
    run ffmpeg-build make -j"$JOBS"
    run ffmpeg-install make install
    # The exact configuration, for the notice that ships with the binaries.
    grep -E "^License:" "$LOGS/ffmpeg-configure.log" > "$PREFIX/ffmpeg-build-info.txt"
    echo "Version: $FFMPEG_VERSION" >> "$PREFIX/ffmpeg-build-info.txt"
    echo "Source: $FFMPEG_URL" >> "$PREFIX/ffmpeg-build-info.txt"
    echo "Configuration: $(sed -n 's/^#define FFMPEG_CONFIGURATION "\(.*\)"$/\1/p' config.h | sed "s|$PREFIX|<prefix>|g")" >> "$PREFIX/ffmpeg-build-info.txt"
  )
  mark_done "ffmpeg-$FFMPEG_VERSION"
fi

# --- Licence texts, to ship with the binaries -----------------------------------
mkdir -p "$PREFIX/licenses"
copy_license() { [ -f "$1" ] && cp "$1" "$PREFIX/licenses/$2" || true; }
copy_license "$SOURCES/openssl/LICENSE.txt" OpenSSL-LICENSE.txt
copy_license "$SOURCES/openjpeg/LICENSE" OpenJPEG-LICENSE.txt
copy_license "$SOURCES/harfbuzz/COPYING" HarfBuzz-COPYING.txt
copy_license "$SOURCES/ffmpeg/COPYING.LGPLv2.1" FFmpeg-COPYING.LGPLv2.1.txt
copy_license "$SOURCES/ffmpeg/LICENSE.md" FFmpeg-LICENSE.md
copy_license "$PREFIX/ffmpeg-build-info.txt" FFmpeg-build-info.txt

echo "dependencies in $PREFIX"
