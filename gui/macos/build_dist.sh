#!/bin/bash
# Makes the disk image of ISU DCP that can be given to other people:
# a self-contained app for Apple Silicon Macs with macOS 14 or later.
#
#   gui/macos/build_dist.sh [--skip-tests]
#
#   1. tools/build_macos_deps.sh   OpenSSL, OpenJPEG, HarfBuzz and an LGPL
#                                  FFmpeg from pinned sources (build/deps)
#   2. cmake preset "dist"         dcpmaker against those, release, macOS 14
#   3. ctest                       the whole test suite on that build
#   4. build_app.sh --self-contained
#   5. build/dist/ISU-DCP-<version>-arm64.dmg
#
# The app is signed ad hoc, not with a Developer ID, and is not notarized:
# macOS asks the person who downloads it to allow it once (the image carries
# a note that says how). Signing and notarizing need an Apple Developer
# account and are not done here.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
NAME="ISU DCP"
DEPS="$ROOT/build/deps/macos-arm64"
BUILD="$ROOT/build/dist"
RUN_TESTS=1
for a in "$@"; do
  case "$a" in
    --skip-tests) RUN_TESTS=0 ;;
    *) echo "usage: build_dist.sh [--skip-tests]" >&2; exit 2 ;;
  esac
done

cd "$ROOT"
[ -d schemas ] || python3 -I tools/fetch_schemas.py

echo "=== 1/5 libraries"
tools/build_macos_deps.sh "$DEPS"

echo "=== 2/5 dcpmaker (preset dist)"
cmake --preset dist >/dev/null
cmake --build --preset dist

if [ "$RUN_TESTS" = 1 ]; then
  echo "=== 3/5 tests"
  ctest --preset dist
else
  echo "=== 3/5 tests skipped"
fi

echo "=== 4/5 app"
"$HERE/build_app.sh" "$BUILD" --self-contained "$DEPS"
APP="$BUILD/$NAME.app"
VERSION="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$APP/Contents/Info.plist")"

echo "=== 5/5 disk image"
DMG="$BUILD/ISU-DCP-$VERSION-arm64.dmg"
STAGE="$(mktemp -d)"
trap 'rm -rf -- "${STAGE:?}"' EXIT
# ditto keeps the signature's extended attributes and symlinks intact.
ditto "$APP" "$STAGE/$NAME.app"
ln -s /Applications "$STAGE/Applications"
cat > "$STAGE/請先讀我.txt" <<NOTE
$NAME $VERSION

需求
  Apple Silicon（M 系列）的 Mac，macOS 14 或更新版本。

安裝
  把「$NAME」拖到旁邊的「Applications」（應用程式）資料夾。

第一次開啟
  這個 App 沒有經過 Apple 公證，第一次開啟時 macOS 會擋下來。請這樣做一次：
  1. 先在「應用程式」中打開 $NAME，看到警告後按「完成」。
  2. 打開「系統設定 → 隱私權與安全性」，往下捲到「安全性」，
     在「已阻擋 $NAME…」旁邊按「仍要打開」，再輸入密碼確認。
  之後就能正常開啟。

  熟悉終端機的話，也可以改用這一行指令：
    xattr -dr com.apple.quarantine "/Applications/$NAME.app"

授權
  本程式使用 FFmpeg（LGPL 2.1 或更新版本）等第三方軟體，
  各元件的授權條款在 App 裡面：
    $NAME.app/Contents/Resources/Licenses
NOTE
rm -f -- "$DMG"
hdiutil create -volname "$NAME" -srcfolder "$STAGE" -fs HFS+ -format UDZO -imagekey zlib-level=9 -quiet "$DMG"
hdiutil verify -quiet "$DMG"

echo "disk image: $DMG ($(du -h "$DMG" | cut -f1 | tr -d ' '))"
shasum -a 256 "$DMG" | awk '{print "sha256: " $1}'
