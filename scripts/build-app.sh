#!/bin/bash
# Crea dist/LiteCast.app
set -euo pipefail
cd "$(dirname "$0")/.."
swift build -c release --product LiteCast
APP=dist/LiteCast.app
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS"
cp .build/release/LiteCast "$APP/Contents/MacOS/LiteCast"
cat > "$APP/Contents/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
    <key>CFBundleIdentifier</key><string>local.litecast.receiver</string>
    <key>CFBundleName</key><string>LiteCast</string>
    <key>CFBundleExecutable</key><string>LiteCast</string>
    <key>CFBundlePackageType</key><string>APPL</string>
    <key>CFBundleShortVersionString</key><string>0.1</string>
    <key>CFBundleVersion</key><string>1</string>
    <key>LSMinimumSystemVersion</key><string>14.0</string>
    <key>LSApplicationCategoryType</key><string>public.app-category.games</string>
    <key>NSHighResolutionCapable</key><true/>
    <key>NSLocalNetworkUsageDescription</key><string>LiteCast se conecta a tu consola por la red local para mostrar su imagen.</string>
</dict></plist>
PLIST
codesign --force --sign - "$APP"
echo "Listo: $PWD/$APP"
