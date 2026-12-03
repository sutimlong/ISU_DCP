#!/bin/bash
# Builds "ISU DCP.app": the SwiftUI front end with a copy of the dcpmaker CLI,
# asdcp-info (for ClairMeta), the XML schemas and the ClairMeta helper.
# The command line tools go in Contents/Helpers, not Contents/MacOS, which
# holds only the app's own executable (a "dcpmaker" there once overwrote an
# executable called "DCPMaker": the volume is case-insensitive).
#
# NAME is what the app is called everywhere a person sees it: the bundle, the
# menu bar, the Dock. It must equal AppInfo.name in the Swift code (a test
# checks). The Swift product, the CLI, the bundle identifier and the project
# file extension keep "dcpmaker": preferences, Keychain items and existing
# projects stay valid.
#
#   gui/macos/build_app.sh [build-dir] [--self-contained <deps-prefix>]
#                                             (build-dir default: build/dev)
#
# Build dcpmaker first (cmake --build --preset dev).
#
# Without --self-contained the CLI keeps linking the Homebrew libraries it was
# built against, including a GPL FFmpeg: a development bundle for this machine,
# not to be distributed.
#
# With --self-contained (the `dist` preset and the libraries of
# tools/build_macos_deps.sh; gui/macos/build_dist.sh does all of it) the
# dynamic libraries the CLI needs, the LGPL FFmpeg, are copied into
# Contents/Frameworks and every reference is made relative to the bundle. The
# script then refuses a bundle that still points outside itself, that would
# not start on the oldest macOS the app supports, or whose FFmpeg is GPL.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
BUILD_ARG=""
DEPS=""
while [ $# -gt 0 ]; do
  case "$1" in
    --self-contained) DEPS="$(cd "${2:?--self-contained needs the dependency prefix}" && pwd)"; shift 2 ;;
    -*) echo "usage: build_app.sh [build-dir] [--self-contained <deps-prefix>]" >&2; exit 2 ;;
    *) BUILD_ARG="$1"; shift ;;
  esac
done
BUILD="$(cd "${BUILD_ARG:-$ROOT/build/dev}" && pwd)"
MIN_MACOS=14.0
CLI="$BUILD/dcpmaker"
ASDCP_INFO="$BUILD/_deps/asdcplib-install/bin/asdcp-info"
NAME="ISU DCP"
APP="$BUILD/$NAME.app"
# The bundle was DCPMaker.app before it was renamed.
OLD_APP="$BUILD/DCPMaker.app"

[ -x "$CLI" ] || { echo "no $CLI: build dcpmaker first (cmake --build --preset dev)" >&2; exit 1; }
[ -d "$ROOT/schemas" ] || { echo "no schemas/: run tools/fetch_schemas.py first" >&2; exit 1; }
if [ -n "$DEPS" ]; then
  grep -q '^DCP_FFMPEG_IS_GPL:INTERNAL=OFF$' "$BUILD/CMakeCache.txt" ||
    { echo "$BUILD links a GPL FFmpeg (or was not configured): it cannot go in a bundle for distribution" >&2; exit 1; }
  [ -d "$DEPS/licenses" ] || { echo "no $DEPS/licenses: run tools/build_macos_deps.sh" >&2; exit 1; }
fi
VERSION="$("$CLI" version | head -n 1 | awk '{print $2}')"

echo "== swift build (release)"
swift build --package-path "$HERE" -c release --product DCPMaker
BIN="$(swift build --package-path "$HERE" -c release --show-bin-path)/DCPMaker"

WORK="$(mktemp -d)"
trap 'rm -rf -- "${WORK:?}"' EXIT

echo "== icon"
swift "$HERE/make_icon.swift" "$WORK/AppIcon.iconset" >/dev/null
iconutil -c icns -o "$WORK/AppIcon.icns" "$WORK/AppIcon.iconset"

echo "== bundle $APP"
rm -rf -- "${APP:?}"
# Two bundles with one identifier: Launch Services could open the stale one.
if [ -d "$OLD_APP" ]; then rm -rf -- "${OLD_APP:?}"; fi
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Helpers" "$APP/Contents/Resources/zh-Hant.lproj" "$APP/Contents/share/dcpmaker/tools"
cp "$BIN" "$APP/Contents/MacOS/$NAME"
cp "$CLI" "$APP/Contents/Helpers/dcpmaker"
if [ -x "$ASDCP_INFO" ]; then cp "$ASDCP_INFO" "$APP/Contents/Helpers/asdcp-info"; fi
# dcpmaker looks for <exe>/../share/dcpmaker (src/cli/main.cpp, find_share).
cp -R "$ROOT/schemas" "$APP/Contents/share/dcpmaker/schemas"
cp "$ROOT/tools/clairmeta_check.py" "$APP/Contents/share/dcpmaker/tools/"
cp "$WORK/AppIcon.icns" "$APP/Contents/Resources/AppIcon.icns"

# Every Mach-O file the bundle runs, one per line.
bundle_binaries() {
  echo "$APP/Contents/MacOS/$NAME"
  local f
  for f in "$APP/Contents/Helpers/"* "$APP/Contents/Frameworks/"*; do
    if [ -f "$f" ]; then echo "$f"; fi
  done
}

# What a binary loads, without the header line of otool.
dependencies() { otool -L "$1" | tail -n +2 | awk '{print $1}'; }

if [ -n "$DEPS" ]; then
  echo "== embed libraries"
  FRAMEWORKS="$APP/Contents/Frameworks"
  mkdir -p "$FRAMEWORKS"
  # Breadth first from the helpers: each library that is not part of macOS is
  # copied once, named by its install name, and its users are pointed at the
  # copy (helpers through @executable_path, libraries through @loader_path).
  queue=()
  for f in "$APP/Contents/Helpers/"*; do queue+=("$f"); done
  i=0
  while [ "$i" -lt "${#queue[@]}" ]; do
    bin="${queue[$i]}"
    i=$((i + 1))
    while IFS= read -r dep; do
      case "$dep" in /usr/lib/* | /System/* | @*) continue ;; esac
      name="$(basename "$dep")"
      if [ ! -f "$FRAMEWORKS/$name" ]; then
        cp -L "$dep" "$FRAMEWORKS/$name"
        chmod u+w "$FRAMEWORKS/$name"
        install_name_tool -id "@rpath/$name" "$FRAMEWORKS/$name" 2>/dev/null
        queue+=("$FRAMEWORKS/$name")
      fi
      case "$bin" in
        "$FRAMEWORKS"/*) install_name_tool -change "$dep" "@loader_path/$name" "$bin" 2>/dev/null ;;
        *) install_name_tool -change "$dep" "@executable_path/../Frameworks/$name" "$bin" 2>/dev/null ;;
      esac
    done < <(dependencies "$bin")
    # Search paths the linker recorded for the build tree mean nothing elsewhere.
    while IFS= read -r rpath; do
      install_name_tool -delete_rpath "$rpath" "$bin" 2>/dev/null
    done < <(otool -l "$bin" | sed -n 's/^ *path \(\/.*\) (offset [0-9]*)$/\1/p')
  done

  echo "== licences"
  LICENSES="$APP/Contents/Resources/Licenses"
  mkdir -p "$LICENSES"
  cp "$DEPS/licenses/"* "$LICENSES/"
  ASDCP_COPYING="$BUILD/_deps/asdcplib/src/asdcplib_ext/COPYING"
  if [ -f "$ASDCP_COPYING" ]; then cp "$ASDCP_COPYING" "$LICENSES/asdcplib-COPYING.txt"; fi
  JSON_LICENSE="$(brew --prefix nlohmann-json 2>/dev/null || true)/LICENSE.MIT"
  if [ -f "$JSON_LICENSE" ]; then cp "$JSON_LICENSE" "$LICENSES/nlohmann-json-LICENSE.MIT.txt"; fi
  built() { ls -a "$DEPS" | sed -n "s/^\.built-$1-//p" | head -n 1; }
  cat > "$LICENSES/THIRD-PARTY-NOTICES.txt" <<NOTICE
$NAME $VERSION contains the following third-party software. The licence of
each is in this folder.

  FFmpeg $(built ffmpeg)           LGPL-2.1-or-later   Contents/Frameworks/libav*.dylib, libsw*.dylib
  OpenSSL $(built openssl)        Apache-2.0          linked into dcpmaker and asdcp-info
  OpenJPEG $(built openjpeg)        BSD-2-Clause        linked into dcpmaker
  HarfBuzz $(built harfbuzz)       MIT                 linked into dcpmaker
  asdcplib                BSD-3-Clause        linked into dcpmaker; asdcp-info
  nlohmann/json           MIT                 linked into dcpmaker

FFmpeg
  This software uses libraries from the FFmpeg project (https://ffmpeg.org)
  under the LGPL version 2.1 or later. They are unmodified, built without
  --enable-gpl and without --enable-nonfree, and are separate dynamic
  libraries in Contents/Frameworks: they can be replaced by another build of
  the same version. The source code and the exact configuration are named in
  FFmpeg-build-info.txt; the script that built them is
  tools/build_macos_deps.sh in the source of this application.

XML schemas (Contents/share/dcpmaker/schemas)
  SMPTE ST 428-7, ST 429-7, ST 429-8, ST 429-9 and ST 429-16 schemas as
  published by SMPTE, and the W3C xml.xsd and xmldsig-core-schema.xsd (W3C
  Software License). They are used unmodified to validate DCP files.
NOTICE
fi

cat > "$APP/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleDevelopmentRegion</key><string>zh-Hant</string>
  <key>CFBundleExecutable</key><string>${NAME}</string>
  <key>CFBundleIdentifier</key><string>tw.edu.isu.dcpmaker</string>
  <key>CFBundleName</key><string>${NAME}</string>
  <key>CFBundleDisplayName</key><string>${NAME}</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>${VERSION}</string>
  <key>CFBundleVersion</key><string>${VERSION}</string>
  <key>CFBundleIconFile</key><string>AppIcon</string>
  <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
  <key>LSMinimumSystemVersion</key><string>${MIN_MACOS}</string>
  <key>LSApplicationCategoryType</key><string>public.app-category.video</string>
  <key>NSHighResolutionCapable</key><true/>
  <key>NSSupportsAutomaticTermination</key><false/>
  <key>CFBundleDocumentTypes</key>
  <array>
    <dict>
      <key>CFBundleTypeName</key><string>${NAME} Project</string>
      <key>CFBundleTypeRole</key><string>Editor</string>
      <key>LSHandlerRank</key><string>Owner</string>
      <key>LSItemContentTypes</key><array><string>tw.edu.isu.dcpmaker.project</string></array>
    </dict>
    <dict>
      <key>CFBundleTypeName</key><string>DCP Folder</string>
      <key>CFBundleTypeRole</key><string>Viewer</string>
      <key>LSHandlerRank</key><string>None</string>
      <key>LSItemContentTypes</key><array><string>public.folder</string></array>
    </dict>
  </array>
  <key>UTExportedTypeDeclarations</key>
  <array>
    <dict>
      <key>UTTypeIdentifier</key><string>tw.edu.isu.dcpmaker.project</string>
      <key>UTTypeDescription</key><string>${NAME} Project</string>
      <key>UTTypeConformsTo</key><array><string>public.json</string></array>
      <key>UTTypeIconFile</key><string>AppIcon</string>
      <key>UTTypeTagSpecification</key>
      <dict>
        <key>public.filename-extension</key><array><string>dcpmaker</string></array>
      </dict>
    </dict>
  </array>
</dict>
</plist>
PLIST
plutil -lint "$APP/Contents/Info.plist" >/dev/null
cat > "$APP/Contents/Resources/zh-Hant.lproj/InfoPlist.strings" <<STRINGS
"CFBundleDisplayName" = "${NAME}";
"CFBundleName" = "${NAME}";
"${NAME} Project" = "${NAME} 專案";
"DCP Folder" = "DCP 資料夾";
STRINGS

echo "== ad-hoc signature"
# Inside out: libraries, helpers, then the bundle. Changing install names
# above broke the signatures the linker made, and an arm64 Mac runs nothing
# unsigned.
while IFS= read -r f; do
  if [ "$f" != "$APP/Contents/MacOS/$NAME" ]; then codesign --force --sign - "$f" 2>/dev/null; fi
done < <(bundle_binaries)
codesign --force --sign - "$APP" 2>/dev/null
codesign --verify --strict "$APP"
# The app executable must still be the GUI, and the CLI must answer.
file "$APP/Contents/MacOS/$NAME" | grep -q "Mach-O" || { echo "$NAME executable missing" >&2; exit 1; }
[ "$(/usr/libexec/PlistBuddy -c 'Print :CFBundleName' "$APP/Contents/Info.plist")" = "$NAME" ]
"$APP/Contents/Helpers/dcpmaker" version >/dev/null

if [ -z "$DEPS" ]; then
  echo "built $APP (dcpmaker $VERSION; development bundle, links Homebrew libraries)"
  exit 0
fi

echo "== check that the bundle stands alone"
bad=0
while IFS= read -r f; do
  # Nothing may be loaded from outside the bundle except macOS itself.
  while IFS= read -r dep; do
    case "$dep" in
      /usr/lib/* | /System/* | @executable_path/* | @loader_path/* | @rpath/*) ;;
      *) echo "  ${f#"$APP/"} loads $dep" >&2; bad=1 ;;
    esac
  done < <(dependencies "$f")
  # Every binary must start on the oldest macOS the Info.plist promises.
  minos="$(vtool -show-build "$f" 2>/dev/null | awk '$1 == "minos" {print $2; exit}')"
  if [ -z "$minos" ] || [ "$(printf '%s\n%s\n' "$minos" "$MIN_MACOS" | sort -V | tail -n 1)" != "$MIN_MACOS" ]; then
    echo "  ${f#"$APP/"} needs macOS ${minos:-?}, the app promises $MIN_MACOS" >&2
    bad=1
  fi
  # No path of this machine may be left in what the loader reads.
  if otool -l "$f" | grep -E "path |name " | grep -q -E "/opt/homebrew|/usr/local|$ROOT"; then
    echo "  ${f#"$APP/"} still names a path of this machine" >&2
    bad=1
  fi
done < <(bundle_binaries)
[ "$bad" = 0 ] || { echo "the bundle is not self-contained" >&2; exit 1; }
[ "$(/usr/libexec/PlistBuddy -c 'Print :LSMinimumSystemVersion' "$APP/Contents/Info.plist")" = "$MIN_MACOS" ]

echo "built $APP (dcpmaker $VERSION; self-contained, LGPL FFmpeg, arm64, macOS $MIN_MACOS or later)"
