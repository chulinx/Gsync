# Gsync 线协议 v1

## 0. 设计原则

1. **存档是不透明字节**。协议不解析、不解密、不合并存档内容，只搬运目录/文件快照。
2. **每台设备只写自己的数据**。路径、策略、版本均由设备自己产出，因此配置不存在合并问题。
3. **线协议一律 JSON；TOML 只出现在桌面端本地文件**。PS5 的 C 端与 Android 端永远不解析 TOML。
4. **协议与语言无关**。Rust（桌面/Android 核心）、C（PS5 payload）、Kotlin（Android UI）实现同一份协议。

协议版本：`proto = 1`。主版本不匹配时直接拒绝连接，返回 `incompatible_proto`。

---

## 1. 传输与分帧

- 传输：TCP 长连接，默认端口 **47110**。
- 发现：UDP 广播，默认端口 **47111**（便利手段，静态 peer 列表才是主路径）。
- 下行/上行消息一律采用以下分帧：

```
u32  len      // 后续字节数（type + flags + req_id + body），小端
u8   type     // 消息类型，见第 2 节
u8   flags    // bit0 = body 已加密
u32  req_id   // 请求关联号；单向消息填 0
body[len-5]
```

约束：

- 单帧上限 **16 MiB**。分块上限 256 KiB，正常远小于此。
- `body` 为 UTF-8 JSON（不带 BOM），`CHUNK` 除外（纯二进制）。
- 长连接复用，`req_id` 关联请求与响应。允许实现侧串行处理（C 端可一次只处理一个未完成请求）。
- 空闲超过 30s 发 `PING`；3 次无 `PONG` 判定断线。

### 1.1 发现报文

UDP 广播，5 秒一次，收到即可回连：

```
"GSYNC1\0" ‖ device_id[16] ‖ proto(u8) ‖ tcp_port(u32 LE)
```

- Android 需要持有 `MulticastLock` 才能稳定收到广播。
- 广播只是便利；`addr` 失效时优先重试发现，再退化到用户手动修正。

---

## 2. 消息目录

| type | 名称 | 方向 | body |
|---|---|---|---|
| `0x01` | HELLO | C→S | `{"proto":1,"device":"…","pubkey":"base32…","platform":"macos","caps":["b3","fastcdc-v1","dial","listen"]}` |
| `0x02` | HELLO_ACK | S→C | 同上 |
| `0x03` | AUTH_CHALLENGE | 任一方 | `{"nonce":"hex32"}` |
| `0x04` | AUTH_RESPONSE | 任一方 | `{"eph":"base32…","sig":"hex…","mac":"hex…"}` |
| `0x10` | SYNC_STATE | 双向 | `{"games":[{"id":"elden-ring","vv":{"k7m2…":7},"root":"blake3:9c1f…","ts":1796800400}]}` |
| `0x11` | GET_MANIFEST | 拉取方 | `{"game":"elden-ring","root":"blake3:9c1f…"}` |
| `0x12` | MANIFEST | 提供方 | 见 4.2 |
| `0x13` | NEED_CHUNKS | 拉取方 | `{"game":"elden-ring","hashes":["blake3:ab…","blake3:cd…"]}` |
| `0x14` | CHUNK | 提供方 | **二进制**：`32B hash ‖ bytes` |
| `0x15` | CHUNK_END | 提供方 | `{"game":"elden-ring"}` |
| `0x16` | COMMIT | 任一方 | `{"game":"…","vv":{…},"root":"blake3:…","sig":"ed25519:…"}` |
| `0x20` | ERROR | 双向 | `{"code":"…","msg":"…","retry":false}` |
| `0x21` | PING | 双向 | 空 |
| `0x22` | PONG | 双向 | 空 |

`platform` 取值：`linux` | `windows` | `macos` | `android` | `ps5`。

`GameState.ts` 是最后版本的提交时间，**仅用于界面展示**，不参与任何新旧判定（判定只用 `vv`）。该字段可选，缺省为 0。

`caps` 当前定义：

| cap | 含义 |
|---|---|
| `b3` | 使用 BLAKE3-256 |
| `fastcdc-v1` | 使用第 6 节固定参数的 FastCDC |
| `dial` | 可主动发起连接 |
| `listen` | 可监听入站连接 |

连接方向不固定：**任一侧都可主动拨号**。Android 端通常只 `dial`（前台/充电时同步），因此对端必须容忍其长期离线。

---

## 3. 会话生命周期

```
拨号方                         应答方
  │  HELLO ──────────────────▶ │
  │ ◀────────────────── HELLO_ACK
  │  （mode=aead 时执行第 7 节握手）
  │  SYNC_STATE ──────────────▶ │
  │ ◀────────────── SYNC_STATE  │
  │  （第 4 节同步流程，双向独立进行）
  │  PING / PONG 维持           │
```

握手失败或 `HELLO.proto` 主版本不符 → 发 `ERROR{code:"incompatible_proto"}` 后断开。

---

## 4. 同步流程

### 4.1 版本向量

- `vv: {device_id → u64}`，**每设备每游戏的单调计数器，不是时间戳**。
- 计数器只在该设备**自己产生新快照**时 +1。采纳远端版本时**原样保留远端 vv，不自增**。
- 支配关系：
  - `A == B` → 相同
  - `∀d: A[d] >= B[d]` 且存在严格大于 → A 支配 B
  - 互不支配 → **并发冲突**

### 4.2 MANIFEST

```json
{
  "game": "elden-ring",
  "root": "blake3:9c1f…",
  "vv": { "k7m2p9x4q1s8v3z6": 7, "a3f8d2w6n1b5c9e4": 3 },
  "entries": [
    { "p": "ER0000.sl2", "s": 15728640, "c": ["blake3:ab…", "blake3:cd…"] }
  ]
}
```

字段：

| 字段 | 含义 |
|---|---|
| `p` | 相对路径，**统一用 `/` 分隔**，UTF-8，无前导 `/`，不含 `..` |
| `s` | 文件字节数 |
| `c` | 按顺序排列的分块哈希 |

不记录：权限位、mtime、所有者、空目录、符号链接（v1 遇到符号链接**跳过并告警**）。

### 4.3 root 规范化

必须两端逐字节一致：

```
entries 按 p 的 UTF-8 原始字节序升序（不是 locale 排序）
root = BLAKE3( 依次拼接每个 entry：
          p ‖ 0x00 ‖ u64le(s) ‖ c[0] ‖ c[1] … ‖ 0x0A )
```

### 4.4 流程

```
1. 连接 → HELLO/ACK →（aead 时握手）
2. 双方各发 SYNC_STATE（本机全部启用游戏）
3. 对每个 game 比较 vv：
   a. 相等            → 跳过
   b. 对方支配我       → 我拉取
   c. 我支配对方       → 不做（对方会来拉）
   d. 互不支配         → CONFLICT，本次不传；拉取双方 manifest，记录候选与差异，交给配置页
4. 拉取：
   GET_MANIFEST → 本地比对 entries
   → NEED_CHUNKS（单批 ≤ 2048 个哈希，分批）
   → CHUNK* → CHUNK_END
5. 校验：按 manifest 重组到 staging，重算 root，必须完全相等
6. 应用：staging → 目标路径（见 config.md「原子应用」）
7. 采纳远端 vv（不 +1），COMMIT 广播（携带 Ed25519 签名）
```

### 4.5 硬性规则

- **绝不自动合并目录**。并发一律保留双方。
- **不覆盖正在运行的游戏**。`while_running = "skip"` 时收到新版本只记录「待应用」，等进程退出后执行。
- **先校验再替换**。root 不一致 → 丢弃 staging，返回 `hash_mismatch`。
- **旧版本保留**。替换前把当前目录移入版本库，作为可回滚快照。
- **大小写冲突**：目标文件系统大小写不敏感、而 manifest 中存在仅大小写不同的路径 → 拒绝应用，返回 `case_collision`。

---

### 4.6 人工选择（冲突收敛）

用户在配置页选定「以 X 的版本为准」后，执行顺序是：

1. 若 X ≠ 本机：连到 X，按 `GET_MANIFEST` + `NEED_CHUNKS` 拉取该 root。
   **这一步绕过支配检查，是用户显式授权的唯一覆盖路径。**
2. 计算 `vv = max(本机 vv, 全部候选 vv, 选中 vv)`，再把本机计数 +1。
3. 写入新版本记录并广播。

这样新版本在因果上同时支配两个分支，其他设备下次同步时会被它支配并自动拉取，冲突在所有设备上消失。

前提：选择前**不得**产生新的本地版本（`commit_local` 在存在未完成的 resolution 时直接跳过），否则会把分叉推得更深。

---

## 5. 分块与哈希

- **BLAKE3-256**，线路上表示为 `blake3:<64 hex>`。
- **FastCDC** 固定参数：`min = 16 KiB`、`avg = 64 KiB`、`max = 256 KiB`。
- gear 表由 BLAKE3 派生，任何语言都能重建同一张表：

```
gear[i] = u64le( BLAKE3("gsync-fastcdc-v1" || [i])[0..8] )    i ∈ 0..255
边界判定：h = (h << 1) + gear[byte]，当 h & ((1<<16)-1) == 0 且已超过 min 时切分
```

- ⚠️ 分块器必须两端逐字节一致，否则去重率归零（正确性不受影响，只是退化为全量传输）。
- 仓库必须提供 `testdata/chunker-vectors.json`：20 组输入 → 期望分块边界与哈希。C / Kotlin / Rust 实现均须跑通。

---

## 6. 安全模式

| mode | 行为 | 用途 |
|---|---|---|
| `off` | 明文 JSON | MVP 打通链路，仅限可信内网 |
| `aead` | 见下 | 正式使用 |

`aead` 握手（简要）：

1. `HELLO` / `HELLO_ACK` 携带长期 Ed25519 公钥。
2. 应答方发 `AUTH_CHALLENGE{nonce}`。
3. 拨号方发 `AUTH_RESPONSE`：临时 X25519 公钥 `eph`、对 transcript 的 Ed25519 签名、以及确认 MAC。
4. 双方计算 `shared = X25519(eph_priv, eph_pub)`，`HKDF-SHA256(shared, transcript)` 得双向会话密钥。
5. 之后每帧 `flags.bit0 = 1`，`body = AEAD(counter, AAD=帧头, plaintext)`，每方向独立 nonce 计数器，带 64 位重放窗口。

实现建议：

- Rust：`ed25519-dalek` + `x25519-dalek` + `chacha20poly1305` + `hkdf` + `blake3`
- C（PS5）：单个 **Monocypher**（X25519 / ChaCha20-Poly1305 / BLAKE2b / Ed25519 全有）
- 不使用 TLS：PS5 payload 上起完整 TLS 栈收益极低、成本极高。

---

## 7. 错误码

| code | 含义 | 可重试 |
|---|---|---|
| `incompatible_proto` | 协议主版本不符 | 否 |
| `unknown_game` | 请求了未启用/不存在的 game | 否 |
| `path_missing` | 本机配置路径不存在 | 是 |
| `permission_denied` | 无权限读取/写入 | 否 |
| `busy` | 游戏运行中，策略为 skip | 是 |
| `hash_mismatch` | 数据校验失败 | 是 |
| `case_collision` | 大小写冲突，拒绝应用 | 否 |
| `too_large` | 超过大小/文件数上限 | 否 |
| `internal` | 未分类内部错误 | 视情况 |

---

## 8. 兼容与演进

- 新增字段：接收方必须忽略未知字段。
- 新增消息类型：未知 type 必须回 `ERROR{code:"unsupported"}` 而不是断开连接（`unsupported` 为保留错误码）。
- 改变语义：提升 `proto` 主版本。
- 能力协商：`caps` 取交集；`fastcdc-v1` 不一致时禁止同步（避免分块不一致导致无限重传）。

---

## 9. 本机回环测试

协议允许同一台机器跑两个实例，仅用于开发自测：

```bash
gsync --config ./test/a.toml --listen 127.0.0.1:47210
gsync --config ./test/b.toml --listen 127.0.0.1:47211
```

两个实例使用不同 `device.id`、不同 `state` 目录、不同监听端口即可互相同步，无需第二台设备。
