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
#   gui/macos/build_app.sh [build-dir]        (default: build/dev)
#
# Build dcpmaker first (cmake --build --preset dev). The CLI still links the
# Homebrew libraries it was built against, including a GPL FFmpeg, so this is
# a development bundle for this machine: do not distribute it.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
BUILD="$(cd "${1:-$ROOT/build/dev}" && pwd)"
CLI="$BUILD/dcpmaker"
ASDCP_INFO="$BUILD/_deps/asdcplib-install/bin/asdcp-info"
NAME="ISU DCP"
APP="$BUILD/$NAME.app"
# The bundle was DCPMaker.app before it was renamed.
OLD_APP="$BUILD/DCPMaker.app"

[ -x "$CLI" ] || { echo "no $CLI: build dcpmaker first (cmake --build --preset dev)" >&2; exit 1; }
[ -d "$ROOT/schemas" ] || { echo "no schemas/: run tools/fetch_schemas.py first" >&2; exit 1; }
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
  <key>LSMinimumSystemVersion</key><string>14.0</string>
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
for x in dcpmaker asdcp-info; do
  if [ -f "$APP/Contents/Helpers/$x" ]; then codesign --force --sign - "$APP/Contents/Helpers/$x"; fi
done
codesign --force --sign - "$APP"
codesign --verify --strict "$APP"
# The app executable must still be the GUI, and the CLI must answer.
file "$APP/Contents/MacOS/$NAME" | grep -q "Mach-O" || { echo "$NAME executable missing" >&2; exit 1; }
[ "$(/usr/libexec/PlistBuddy -c 'Print :CFBundleName' "$APP/Contents/Info.plist")" = "$NAME" ]
"$APP/Contents/Helpers/dcpmaker" version >/dev/null

echo "built $APP (dcpmaker $VERSION; development bundle, links Homebrew libraries)"
