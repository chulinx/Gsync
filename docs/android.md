# Android 端

Android 与桌面共用同一套 Rust 核心和同一套配置页，只是多了一层壳：

```
Kotlin (WebView 配置页 + 前台服务)  ->  UniFFI  ->  gsync-core (Rust)
```

- 前台服务持有核心，核心监听 TCP `47110`、UDP 设备发现 `47111`，并在 `127.0.0.1:47120` 提供配置页。
- 界面直接用 WebView 加载 `http://127.0.0.1:47120`，添加游戏、冲突时人工选择、其他设备的显示与桌面完全一致。
- 其他设备无需手动添加：和桌面一样靠局域网 UDP 广播自动发现。

## 构建

环境要求：Android SDK + NDK，Rust 已安装 `aarch64-linux-android` 目标。

```bash
./scripts/build-android.sh          # 交叉编译 Rust 库 + 生成 Kotlin 绑定
cd android && ./gradlew assembleDebug
```

产物：`android/app/build/outputs/apk/debug/app-debug.apk`

安装：

```bash
adb install -r android/app/build/outputs/apk/debug/app-debug.apk
```

也可以直接用 Android Studio 打开 `android/` 目录运行。修改 Rust 代码后先重新执行 `./scripts/build-android.sh`，再在 Studio 里 Run。

脚本做的事情：

1. `cargo build -p gsync-mobile --release --target aarch64-linux-android`
2. 拷贝 `libgsync_mobile.so` 到 `android/app/src/main/jniLibs/arm64-v8a/`
3. 用 `uniffi-bindgen` 生成 Kotlin 绑定到 `android/app/src/main/java/uniffi/gsync_mobile/`
4. 生成 `android/local.properties`（指向本机 SDK）

## 使用

1. 首次打开会申请两个权限：
   - **通知**：前台服务常驻通知（Android 13+）。
   - **访问所有文件**（Android 11+）：同步 `/sdcard` 下的存档必须要有它；没给的话只能读 App 自己的目录。
2. 手机上会显示配置页，和桌面一样：
   - 添加游戏：填 id 和存档目录，例如 `game-id`、`/sdcard/Android/data/com.example.game/files`
   - 点「选择目录」会打开内置文件浏览器（系统选择器在 Android 11+ 不允许进入 `/sdcard/Android/data`）：顶部显示当前路径，「上一级」返回父目录，点「选这个目录」自动填入路径；需要「访问所有文件」权限。
   - 其他设备列表中会出现同一 Wi-Fi 下已运行的 macOS / Steam Deck / Windows / 其他手机，几秒内自动出现。
3. 手机与电脑需要在**同一个 Wi-Fi**、且路由器没有开启 AP 隔离（否则广播收不到）。
4. 冲突时（两端各自产生了新进度）在游戏卡片里选择以哪一份为准，系统会生成新版本并同步给所有设备。

## 存储位置

| 内容 | 路径 |
| --- | --- |
| 配置 | `/data/data/com.gsync.app/files/gsync/gsync.toml` |
| 状态与对象库 | `/data/data/com.gsync.app/files/gsync/state/` |

卸载 App 会连同配置与对象库一起删除，游戏存档本身不会被删（同步是单向写文件到游戏目录）。

## 已知限制

- 只打包了 `arm64-v8a`；x86_64 模拟器需要额外安装 Rust target 并在 `scripts/build-android.sh` 中补充。
- 切到后台后依赖前台服务保活；部分厂商 ROM 需要把 Gsync 加入电池优化白名单，否则可能被杀。
- 手机热点 / 访客 Wi-Fi 可能禁止客户端之间互访，自动发现会失效。
