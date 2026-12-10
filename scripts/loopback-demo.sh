#!/usr/bin/env bash
# 本机回环演示：两个实例，A 有存档，B 拉取。
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="${BIN:-$ROOT/target/debug/gsync}"
BASE="/tmp/gsync-demo"

if [ ! -x "$BIN" ]; then
  echo "找不到 $BIN，请先运行: cargo build" >&2
  exit 1
fi

rm -rf "$BASE"
mkdir -p "$BASE/a/saves/profile" "$BASE/b/saves"
printf 'slot-one-initial\n' > "$BASE/a/saves/slot1.sav"
printf 'nested\n' > "$BASE/a/saves/profile/notes.txt"

echo "== 1. A 提交本地快照 =="
"$BIN" --config "$ROOT/examples/loopback/a.toml" once 2>/dev/null | grep -v '同步失败' || true

echo "== 2. A 开始监听 =="
"$BIN" --config "$ROOT/examples/loopback/a.toml" serve &
A_PID=$!
trap 'kill "$A_PID" 2>/dev/null || true' EXIT
sleep 0.5

echo "== 3. B 拉取 =="
"$BIN" --config "$ROOT/examples/loopback/b.toml" once 2>/dev/null | grep -v '同步失败' || true

echo "== 4. B 收到的文件 =="
find "$BASE/b/saves" -type f | sort
echo "== 内容校验 =="
cat "$BASE/b/saves/slot1.sav"
cat "$BASE/b/saves/profile/notes.txt"

echo "== 5. 反向：B 修改后 A 拉取 =="
printf 'slot-one-updated-on-B\n' > "$BASE/b/saves/slot1.sav"
"$BIN" --config "$ROOT/examples/loopback/b.toml" once 2>/dev/null | grep -v '同步失败' || true
"$BIN" --config "$ROOT/examples/loopback/b.toml" serve &
B_PID=$!
trap 'kill "$A_PID" "$B_PID" 2>/dev/null || true' EXIT
sleep 0.5
"$BIN" --config "$ROOT/examples/loopback/a.toml" once 2>/dev/null | grep -v '同步失败' || true
echo "A 现在的内容: $(cat "$BASE/a/saves/slot1.sav")"

echo "== 完成 =="
