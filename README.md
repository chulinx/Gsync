# Gsync

局域网内的游戏存档同步工具：同一个网络里的设备互相发现，把同一款游戏的存档双向同步。不需要云、不需要账号，也不用敲命令。

[![macOS App](https://github.com/chulinx/Gsync/actions/workflows/macos.yml/badge.svg)](https://github.com/chulinx/Gsync/actions/workflows/macos.yml)
[![Android APK](https://github.com/chulinx/Gsync/actions/workflows/android.yml/badge.svg)](https://github.com/chulinx/Gsync/actions/workflows/android.yml)
[![Steam Deck Plugin](https://github.com/chulinx/Gsync/actions/workflows/steamdeck.yml/badge.svg)](https://github.com/chulinx/Gsync/actions/workflows/steamdeck.yml)
[![PS5 Payload](https://github.com/chulinx/Gsync/actions/workflows/ps5.yml/badge.svg)](https://github.com/chulinx/Gsync/actions/workflows/ps5.yml)

## 特性

- **自动发现**：同一局域网内的设备自动出现（UDP 广播 + /24 单播扫描），无需手动添加
- **增量同步**：BLAKE3 内容寻址 + FastCDC 分块，只传输变化的块
- **冲突处理**：版本向量检测并发修改，在界面上选择保留哪一份，系统生成新版本同步给所有设备
- **多端一致界面**：macOS 原生窗口、Android App、Steam Deck 插件共用同一套界面（游戏 / 设备 / 设置）
- **远程存档提示**：其他设备有、本机没有的存档会在游戏页顶部提示，点击即可设置本地路径并拉取
- **纯本地**：配置与状态都在本机，存档不经过任何服务器

## 平台支持

| 平台 | 形态 | 说明 |
| --- | --- | --- |
| macOS | `Gsync.app`（WKWebView 原生窗口） | 双击启动，后台自动拉起同步守护进程 |
| Android | APK（WebView + 前台服务） | 沉浸式状态栏，内置目录选择器（可新建文件夹） |
| Steam Deck | Decky Loader 插件 | 游戏模式侧边栏启动/停止同步服务 |
| PS5 | payload `gsync-ps5.elf` | 网页配置：浏览器访问 PS5 的 `47120` 端口；支持完整同步协议 |
| Windows | WinForms + WebView2 外壳 | CI 构建（需 .NET 8 Desktop Runtime），尚未实机验证 |

## 快速开始

从 [Releases](https://github.com/chulinx/Gsync/releases) 下载对应平台的产物。

### macOS

1. 解压 `Gsync-v0.3.0-macOS-arm64.zip`，把 `Gsync.app` 拖进「应用程序」
2. 首次打开若被 Gatekeeper 拦截，右键「打开」或在系统设置里允许
3. 打开后进入「游戏」页，点击「＋ 添加游戏」填写游戏 ID 与存档目录

### Android

1. 安装 `Gsync-v0.3.0-android.apk`
2. 按提示授予「访问所有文件」权限（同步 `/sdcard` 下的存档需要）
3. 打开 App，在「游戏」页添加游戏；选择目录时可使用内置的文件浏览器，并支持新建文件夹

### Steam Deck

1. 安装 [Decky Loader](https://github.com/SteamDeckHomebrew/decky-loader)
2. 解压 `Gsync-v0.3.0-decky.zip` 到 `~/homebrew/plugins/gsync`（或在 Decky 设置里从 zip 安装）
3. 重启 Decky，在游戏模式的快捷面板中打开 Gsync，点击「启动同步服务」
4. 配置请在桌面模式访问 `http://127.0.0.1:47120`

### PS5（实验性）

加载 `gsync-ps5.elf` 后，payload 会在后台启动同步服务（TCP `47110`）、局域网发现（UDP `47111`）和配置页（`47120`），并弹出系统通知。PS5 没有可用的浏览器，请在手机或电脑上访问 `http://<PS5 的局域网 IP>:47120`，使用与 macOS / Android 相同的网页界面查看状态、添加游戏。

PS5 端与 Rust 端使用完全相同的协议：BLAKE3 + FastCDC 分块、内容寻址存储、版本向量与清单、增量拉取；并发修改会在配置页显示冲突，选择一份后自动收敛。

payload 的源码是跨平台的：`make -C ps5/payload host` 可以在 macOS / Linux 上直接编译运行，便于本地联调。联调时可用环境变量覆盖端口，避免与本机服务冲突：

```bash
GSYNC_DATA_DIR=/tmp/gsync-ps5 \
GSYNC_UI_PORT=47130 GSYNC_SYNC_PORT=47140 GSYNC_DISCOVER_PORT=47141 \
./ps5/payload/gsync-ps5-host
```

## 使用说明

1. 每台设备为同一款游戏设置**相同的游戏 ID**（如 `elden`，仅限字母、数字、`-`、`_`）和各自的本地存档目录
2. 设备自动发现后，默认每 30 秒自动同步一次；也可在「游戏」页点「立即同步」
3. 两台设备都有新进度时，游戏卡片内会出现冲突选择，选中一份后点「以此为准」
4. 其他设备有、本机没有的存档会在游戏页顶部提示，点击条目填写本地目录即可拉取

## 架构

```text
crates/
  proto/   线协议：JSON 分帧、HELLO / SYNC_STATE / MANIFEST / CHUNK 等
  core/    配置、分块、内容寻址存储、版本向量、同步、设备发现、配置页
  cli/     gsync 二进制：app / daemon / once / scan / status / serve / ui
  mobile/  UniFFI 绑定（Android 通过 JNI 复用同一套 Rust 核心）
android/   Android 应用（Kotlin + WebView + 前台服务）
desktop/   macOS（Swift）与 Windows（WinForms）原生外壳
steamdeck/ Decky Loader 插件（Python 后端 + TypeScript 前端）
ps5/       PS5 payload（ps5-payload-sdk）
```

- 同步端口：TCP `47110`
- 设备发现：UDP 广播/单播 `47111`
- 配置页：`http://127.0.0.1:47120`（仅本机可访问）
- 配置与状态：macOS 在 `~/Library/Application Support/gsync`，Linux 在 `~/.config/gsync` 与 `~/.local/share/gsync`，Android 在应用私有目录

详细设计见 [协议说明](docs/protocol.md)、[配置说明](docs/config.md)、[Android 说明](docs/android.md)。

## 从源码构建

要求 Rust stable；各平台额外依赖如下。

```bash
# 公共：命令行与配置页
cargo build --release -p gsync-cli

# macOS 应用（需要 Xcode 命令行工具）
bash scripts/make-app.sh        # 产物：dist/Gsync.app

# Android APK（需要 Android SDK + NDK）
bash scripts/build-android.sh
cd android && ./gradlew assembleDebug

# Steam Deck 插件（需要 Node.js 20）
cd steamdeck && npm install && npm run build
cp ../target/release/gsync bin/gsync
zip -r ../gsync-decky.zip plugin.json main.py dist bin

# PS5 payload（需要 ps5-payload-sdk）
export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
make -C ps5/payload             # 产物：ps5/payload/gsync-ps5.elf
make -C ps5/payload host        # 本机联调用：ps5/payload/gsync-ps5-host
```

## CI

推送到 `main` 时按修改路径触发对应工作流，也可在 Actions 页面手动运行：

- `macos.yml`：构建并打包 `Gsync.app`
- `android.yml`：交叉编译 Rust 库、生成 Kotlin 绑定并构建 APK
- `steamdeck.yml`：构建 Linux 版 `gsync` 与插件前端，打包插件 zip
- `ps5.yml`：下载 ps5-payload-sdk 并编译 ELF
