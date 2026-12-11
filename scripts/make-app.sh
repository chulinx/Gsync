#!/usr/bin/env bash
# 打包成可双击的 macOS 应用：dist/Gsync.app
# 原生窗口（WKWebView）承载配置页，不再拉起系统浏览器。
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

cargo build --release -p gsync-cli

APP="$ROOT/dist/Gsync.app"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"

# 后台守护进程放进 App 内，由原生外壳按需拉起
cp "$ROOT/target/release/gsync" "$APP/Contents/Resources/gsync"
cp "$ROOT/assets/icon/Gsync.icns" "$APP/Contents/Resources/AppIcon.icns"

# 编译原生外壳
xcrun swiftc -O "$ROOT/desktop/macos/GsyncHost.swift" \
  -o "$APP/Contents/MacOS/Gsync" \
  -framework Cocoa -framework WebKit

cat > "$APP/Contents/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleName</key><string>Gsync</string>
  <key>CFBundleDisplayName</key><string>Gsync</string>
  <key>CFBundleIdentifier</key><string>dev.gsync.app</string>
  <key>CFBundleVersion</key><string>0.3.0</string>
  <key>CFBundleShortVersionString</key><string>0.3.0</string>
  <key>CFBundleExecutable</key><string>Gsync</string>
  <key>CFBundleIconFile</key><string>AppIcon</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>LSMinimumSystemVersion</key><string>12.0</string>
  <key>NSHighResolutionCapable</key><true/>
  <key>NSLocalNetworkUsageDescription</key><string>用于在局域网内同步游戏存档</string>
  <key>NSAppTransportSecurity</key>
  <dict>
    <key>NSAllowsLocalNetworking</key><true/>
  </dict>
</dict>
</plist>
PLIST

echo "已生成：$APP"
echo "双击打开即可，配置页在原生窗口内显示"
echo "要退出后台服务：pkill -f 'Gsync.app/Contents/Resources/gsync'"
