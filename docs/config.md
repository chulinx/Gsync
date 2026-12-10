# Gsync 配置格式 v1

## 0. 原则

- **每台设备只写自己的数据**：本地路径、本地策略、本地版本。因此配置无需合并，也没有冲突。
- **桌面端用 TOML**（可手改，Windows 路径写在单引号里不用转义）；**Android / PS5 用 JSON**（由 UI 生成，不手改）。
- 配置里的 `path` 是**本机**路径；远端路径由协议同步过来，只读缓存，不写进配置文件。

---

## 1. 文件位置

| 平台 | 配置文件 | 状态目录 |
|---|---|---|
| Linux / Steam Deck | `~/.config/gsync/gsync.toml` | `~/.local/share/gsync` |
| Windows | `%APPDATA%\gsync\gsync.toml` | `%LOCALAPPDATA%\gsync` |
| macOS | `~/Library/Application Support/gsync/config.toml` | `~/Library/Application Support/gsync/state` |
| Android | 应用私有目录 `files/config.json` | 应用私有目录 `files/state` |
| PS5 | `/data/gsync/config.json` | `/data/gsync/state` |

状态目录布局（各平台一致）：

```
<state>/
  identity.key          # Ed25519 私钥（桌面端 0600）
  lock                  # 单实例锁
  objects/ab/cdef…      # 内容寻址分块
  games/<game>/manifest/<root>.json
  games/<game>/versions.json
  games/<game>/staging/
  games/<game>/pending.json   # 因 busy 而待应用的远端版本
  logs/
```

---

## 2. TOML 结构（Linux / Windows / macOS）

```toml
# ~/.config/gsync/gsync.toml

[device]
id       = "k7m2p9x4q1s8v3z6"   # 配对时生成，永不变
label    = "Steam Deck"
platform = "linux"               # 可省略，自动探测

[network]
listen    = "0.0.0.0:47110"
discovery = true                 # UDP 广播，可选

[[peers]]
id    = "a3f8d2w6n1b5c9e4"
label = "Windows PC"
addr  = "192.168.1.20:47110"

[[peers]]
id    = "r6t0y4u8i2o7p3a5"
label = "PS5"
addr  = "192.168.1.30:47110"

[security]
mode = "off"                     # "off" | "aead"

# ---- 只写本机对每个游戏的路径 ----
[games.elden-ring]
name          = "艾尔登法环"
path          = '/home/deck/.local/share/Steam/steamapps/compatdata/1245620/pfx/drive_c/users/steamuser/AppData/Roaming/EldenRing'
kind          = "dir"            # 可省略，自动探测 dir/file
retain        = 10               # 本地保留版本数
while_running = "skip"           # skip | allow | sync_on_exit
enabled       = true
```

字段说明：

| 字段 | 必填 | 说明 |
|---|---|---|
| `device.id` | 是 | 16 字符 base32，配对生成 |
| `device.platform` | 否 | `linux`/`windows`/`macos`/`android`/`ps5`，仅用于展示与规则分支 |
| `network.listen` | 是 | 监听地址；Android 通常留空（只拨号） |
| `network.discovery` | 否 | 默认 `true` |
| `peers[].addr` | 是 | 静态地址；失效时回退到发现 |
| `security.mode` | 否 | 默认 `off` |
| `games.<id>.path` | 是 | **绝对路径**，本机视角，不做规范化 |
| `games.<id>.kind` | 否 | 省略时自动探测；显式指定可避免误判 |
| `games.<id>.retain` | 否 | 默认 `5`；本地保留的版本数（不含当前） |
| `games.<id>.while_running` | 否 | 默认 `skip` |
| `games.<id>.enabled` | 否 | 默认 `true` |

---

## 3. JSON 结构（Android / PS5）

```json
{
  "device": { "id": "r6t0y4u8i2o7p3a5", "label": "PS5", "platform": "ps5" },
  "network": { "listen": "0.0.0.0:47110", "discovery": true },
  "peers": [
    { "id": "k7m2p9x4q1s8v3z6", "label": "Steam Deck", "addr": "192.168.1.10:47110" }
  ],
  "security": { "mode": "off" },
  "games": {
    "elden-ring": {
      "name": "艾尔登法环",
      "path": "/data/gsync/elden-ring",
      "kind": "dir",
      "retain": 3,
      "while_running": "skip",
      "enabled": true
    }
  }
}
```

两种格式语义完全一致，只是载体不同。Android 的 `network.listen` 可留空字符串，表示只拨号不监听。

---

## 4. 路径规则（重要）

### 4.1 接受

- 必须是**绝对路径**；`~` 不展开（Linux/macOS 请写完整路径）。
- 不规范化：保留原始分隔符与大小写，Windows 反斜杠原样存储。
- `kind` 自动探测：是文件 → 单文件快照；是目录 → 目录快照。

### 4.2 拒绝（保存配置时校验，同步前再校验一次）

- 根目录/系统目录：`/`、`/proc`、`/sys`、`/dev`、`/system`、`/data`（PS5 根）、`C:\`、`C:\Windows`、`C:\Program Files`、`C:\Program Files (x86)`、`/sdcard`、`/storage/emulated`
- 用户主目录本身（如 `/home/user`、`C:\Users\user`、`/Users/user`）
- **配置目录或状态目录自身及其子目录**（防止自我同步死循环）
- 解析后是符号链接的顶层路径（v1 不支持顶层符号链接）

### 4.3 上限（默认值，可配置）

- 单个存档集 ≤ 2 GiB
- 文件数 ≤ 50,000
- 任一相对路径长度 ≤ 1024 字节

### 4.4 大小写

Windows / macOS 默认文件系统大小写不敏感。若 manifest 中存在仅大小写不同的路径，在写入这类目标时**拒绝应用**并返回 `case_collision`，由用户处理，不做自动改名。

---

## 5. 各平台差异

### 5.1 Linux / Steam Deck

- 自启用 `systemd --user`（`~/.config/systemd/user/gsync.service`）。
- **不要写入 `/usr`**：SteamOS 根分区只读，系统更新会覆盖。
- Deck 64GB 机型空间紧张：`retain` 建议 2–3，并把 `state` 留在 home 分区。
- 文件监听：`inotify`；休眠/唤醒用 `systemd-sleep` hook 触发一次扫描。

### 5.2 Windows

- 以**用户会话**运行（服务跑 SYSTEM 读不到用户 `AppData`）。
- 自启：启动项或计划任务（登录后）。
- 首次监听会弹防火墙授权，需提示用户放行。
- 原子替换用 `MoveFileEx(MOVEFILE_REPLACE_EXISTING)`；目录替换需「先移走旧目录再改名新目录」，存在极小窗口。
- 文件监听：`ReadDirectoryChangesW`。

### 5.3 macOS

- 非沙盒 + Developer ID 签名（个人使用可 ad-hoc 签名），Universal（arm64 + x86_64）。
- 自启：`~/Library/LaunchAgents/dev.gsync.agent.plist`。
- **macOS 15 (Sequoia) 起首次访问局域网会弹「本地网络」权限**，被拒绝后连接会静默失败，UI 必须明确提示去「系统设置 → 隐私与安全性 → 本地网络」放行。
- 存档一般在 `~/Library/Application Support/<Game>`；Steam 游戏的 Proton 前缀在 `~/Library/Application Support/Steam/steamapps/compatdata/<appid>/pfx/...`。
- 若目标路径位于其他应用的沙盒容器内，需要用户授予相应权限；普通 `~/Library/Application Support` 无需「完全磁盘访问」。
- 文件监听：FSEvents。

### 5.4 Android

- 复用 **Rust 核心**（`aarch64-linux-android`）通过 **UniFFI** 暴露给 Kotlin UI，不重复实现协议。
- 没有常驻守护进程：用**前台服务 + WorkManager**，在「打开 App / 充电且连 WiFi」时同步。对端必须容忍 Android 长期离线。
- 存储访问：v1 使用 `MANAGE_EXTERNAL_STORAGE`（全部文件访问）以获得真实路径，Rust 核心直接按路径读写。SAF（`content://`）留到 v2——它会让原子替换与哈希计算复杂化。
  - 侧载自用可行；若要上架应用商店，此权限会被审核拒绝，需改走 SAF。
- 模拟器类（PPSSPP / Dolphin / RetroArch）存档多在 `/sdcard/<App>/`，普通存储权限即可。
- 原生游戏的 `/sdcard/Android/data/<pkg>/` 在 Android 11+ 需要「全部文件访问」才能读。
- 发现：需要持有 `WifiManager.MulticastLock` 才能稳定收广播；Android 目前只需 `INTERNET` 权限。
- 原子替换：同目录内「写临时文件 → `rename`」；跨分区不可用。

### 5.5 PS5

- `config.json` 由 payload 启动的局域网网页（默认 `http://<ps5-ip>:47120`）写入，payload 启动时读取。
- 仅越狱环境可用；漏洞不持久，**重启后需重新注入**，无法做到真正开机自启。
- 目标路径必须落在越狱环境可访问的位置；加密容器也能同步（按不透明字节处理），但只有同一台主机能还原。
- 无 GUI 环境，配置与状态都通过网页查看。

---

## 6. 原子应用

| 平台 | 方式 | 备注 |
|---|---|---|
| Linux / macOS | 写 staging → 同分区 `rename` 交换 → 旧目录移入版本库 | 同分区是关键 |
| Windows | `MoveFileEx` 替换；目录先移走再改名 | 存在极小空窗 |
| Android | 同目录临时名 → `rename` | 仅真实路径可用 |
| PS5 | `rename` | payload 直接操作 |

任何平台都必须：**校验 root 一致 → 再替换**；替换失败必须回滚到旧目录。

---

## 7. 与游戏运行状态的关系

- `while_running = "skip"`：检测到该游戏进程在运行 → 不产生本地提交，也不应用远端版本，只记录 `pending.json`。
- `sync_on_exit`：运行中照常接收，进程退出后再应用。
- `allow`：不做运行检测（不推荐，落盘中的文件可能半写）。
- 检测手段：Linux 进程树 / Windows 进程枚举 / macOS `proc_listallpids` / PS5 payload 查询当前标题；**路径无法反推进程，所以进程检测只能靠游戏名或可执行名配置**，无法可靠时退化为「文件稳定性检测」（mtime+size 连续 N 秒不变）。

---

## 8. 校验错误呈现

配置保存时做一次全量校验，错误必须具体到字段，例如：

```
games.elden-ring.path: 拒绝：路径位于状态目录内 (/Users/zx/Library/Application Support/gsync/state)
games.hades.path: 不存在，且无法创建
device.id: 格式错误，期望 16 位 base32
```

同步前再校验一次（路径可能已被用户删除或移动），失败则跳过该游戏并在 UI 标注，不影响其它游戏。

---

## 9. 冲突处理与配置页

### 9.1 配置页

守护进程启动后，在本机 `127.0.0.1:47120` 提供配置页（只绑定回环地址，不需要认证）。

```bash
gsync --config <path> daemon   # 监听 + 配置页 + 周期同步
gsync --config <path> ui       # 只启动配置页
```

每款游戏显示：本机路径、当前 root、文件数与大小、最后提交时间、状态徽标。检测到并发版本时徽标变为「待选择」，下方直接列出候选设备。

macOS 上可以直接双击 `dist/Gsync.app`（由 `scripts/make-app.sh` 生成）：启动后自动打开浏览器，不需要任何命令。首次运行会在 `~/Library/Application Support/gsync/` 生成配置与状态目录，并可能弹出「本地网络」授权。

页面上可以直接完成：添加/修改/删除游戏与存档路径（macOS 支持系统目录选择器）、立即同步、冲突选择。**其他设备不需要手动添加**：开启 `network.discovery` 后，同一局域网内的设备通过 UDP 广播（47111）自动出现，移除过的设备会记入 `ignored` 不再自动加回。所有改动立即写回配置文件并对同步线程生效。

### 9.2 冲突记录

并发版本落盘到 `state/games/<game>/conflicts.json`，对端离线后也还在：

```json
{
  "game": "demo",
  "detected_at": 1796801748,
  "candidates": [
    { "device": "aaaa…", "label": "Device A", "root": "blake3:22…", "vv": {"aaaa…": 1},
      "ts": 1796801730, "files": 1, "bytes": 9, "added": 0, "removed": 0, "changed": 0 },
    { "device": "bbbb…", "label": "Device B", "root": "blake3:5d…", "vv": {"bbbb…": 1},
      "ts": 1796801730, "files": 1, "bytes": 9, "added": 0, "removed": 0, "changed": 1 }
  ]
}
```

远端候选的 `added / removed / changed` 是相对本机版本的差异，供页面展示。

### 9.3 选择后的行为

页面上的选择写入 `state/games/<game>/resolution.json`，随后触发一次同步：

| 选择 | 行为 |
|---|---|
| 本机 | 内容不动，仅合并 vv 后自增，生成新版本 |
| 对端 | 拉取该 root 覆盖本机，再合并 vv 后自增 |
| 完成 | 删除 `resolution.json` 与 `conflicts.json` |

覆盖前旧目录保留为同级隐藏目录 `.gsync-prev-<game>`，可手工回滚。

存在未完成的 `resolution.json` 时，该游戏**不会产生新的本地版本**，避免把分叉推得更深。

### 9.4 无浏览器环境

PS5 这类没有浏览器的设备可以直接调同一个 HTTP 接口：

```bash
curl http://127.0.0.1:47120/api/state
curl -X POST -d '{"game":"demo","choose":"<device_id>"}' http://127.0.0.1:47120/api/resolve
curl -X POST http://127.0.0.1:47120/api/sync
```
