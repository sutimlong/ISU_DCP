#!/bin/bash
# Builds DCPMaker.app: the SwiftUI front end with a copy of the dcpmaker CLI,
# asdcp-info (for ClairMeta), the XML schemas and the ClairMeta helper.
# The command line tools go in Contents/Helpers, not Contents/MacOS: on a
# case-insensitive volume "dcpmaker" would overwrite "DCPMaker".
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
APP="$BUILD/DCPMaker.app"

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
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Helpers" "$APP/Contents/Resources/zh-Hant.lproj" "$APP/Contents/share/dcpmaker/tools"
cp "$BIN" "$APP/Contents/MacOS/DCPMaker"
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
  <key>CFBundleExecutable</key><string>DCPMaker</string>
  <key>CFBundleIdentifier</key><string>tw.edu.isu.dcpmaker</string>
  <key>CFBundleName</key><string>DCPMaker</string>
  <key>CFBundleDisplayName</key><string>DCPMaker</string>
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
      <key>CFBundleTypeName</key><string>DCPMaker Project</string>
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
      <key>UTTypeDescription</key><string>DCPMaker Project</string>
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
cat > "$APP/Contents/Resources/zh-Hant.lproj/InfoPlist.strings" <<'STRINGS'
"CFBundleDisplayName" = "DCPMaker";
"DCPMaker Project" = "DCPMaker 專案";
"DCP Folder" = "DCP 資料夾";
STRINGS

echo "== ad-hoc signature"
for x in dcpmaker asdcp-info; do
  if [ -f "$APP/Contents/Helpers/$x" ]; then codesign --force --sign - "$APP/Contents/Helpers/$x"; fi
done
codesign --force --sign - "$APP"
codesign --verify --strict "$APP"
# The app executable must still be the GUI, and the CLI must answer.
file "$APP/Contents/MacOS/DCPMaker" | grep -q "Mach-O" || { echo "DCPMaker executable missing" >&2; exit 1; }
"$APP/Contents/Helpers/dcpmaker" version >/dev/null

echo "built $APP (dcpmaker $VERSION; development bundle, links Homebrew libraries)"
