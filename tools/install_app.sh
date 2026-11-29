#!/bin/zsh
# ビルド済みアプリを /Applications に入れる。
#   tools/install_app.sh            ビルド → テスト → インストール
#   tools/install_app.sh --no-test  テストを省く
# 起動中のアプリは終了させてから置き換える。置き換え後に LaunchServices へ登録し直し、
# Dock や Finder のアイコンを新しいものに更新する
set -euo pipefail

ROOT="${0:A:h:h}"
BUILD="$ROOT/build"
SRC_APP="$BUILD/EasyEQAssistant_artefacts/Release/EasyEQAssistant.app"
DEST_APP="/Applications/EasyEQAssistant.app"

cd "$ROOT"
[[ -f "$BUILD/CMakeCache.txt" ]] || cmake -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD"

if [[ "${1:-}" != "--no-test" ]]; then
    ctest --test-dir "$BUILD" --output-on-failure -j4
fi

if pgrep -x EasyEQAssistant >/dev/null; then
    echo "起動中の Easy EQ assistant を終了します"
    osascript -e 'tell application id "com.ryuto.easyeqassistant" to quit' 2>/dev/null || true
    for _ in {1..20}; do pgrep -x EasyEQAssistant >/dev/null || break; sleep 0.25; done
    pkill -x EasyEQAssistant 2>/dev/null || true
fi

TMP_APP="/Applications/.EasyEQAssistant.app.installing"
rm -rf "$TMP_APP"
ditto "$SRC_APP" "$TMP_APP"
codesign --force --deep --sign - "$TMP_APP"
rm -rf "$DEST_APP"
mv "$TMP_APP" "$DEST_APP"
xattr -dr com.apple.quarantine "$DEST_APP" 2>/dev/null || true

LSREGISTER=/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister
"$LSREGISTER" -f "$DEST_APP" >/dev/null 2>&1 || true
touch "$DEST_APP"

echo "インストールしました: $DEST_APP"
/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$DEST_APP/Contents/Info.plist" | sed 's/^/version /'
