#!/usr/bin/env bash
# 构建 Android 端所需的 Rust 动态库与 Kotlin 绑定。
# 之后用 Android Studio 打开 android/ 目录，或执行 `cd android && ./gradlew assembleDebug`。
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SDK="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Library/Android/sdk}}"

if [[ -n "${ANDROID_NDK_HOME:-}" ]]; then
  NDK="$ANDROID_NDK_HOME"
elif [[ -d "$SDK/ndk" ]]; then
  NDK="$(ls -d "$SDK"/ndk/* | sort -V | tail -1)"
else
  echo "找不到 Android NDK，请安装后设置 ANDROID_NDK_HOME" >&2
  exit 1
fi

case "$(uname)" in
  Darwin) HOST_TAG=darwin-x86_64 ;;
  Linux) HOST_TAG=linux-x86_64 ;;
  *) echo "暂不支持的主机系统: $(uname)" >&2; exit 1 ;;
esac

TOOLCHAIN="$NDK/toolchains/llvm/prebuilt/$HOST_TAG/bin"
API=26
TARGET=aarch64-linux-android
CLANG="$TOOLCHAIN/aarch64-linux-android$API-clang"

if [[ ! -x "$CLANG" ]]; then
  echo "找不到 $CLANG，请检查 NDK: $NDK" >&2
  exit 1
fi

export CC_aarch64_linux_android="$CLANG"
export CXX_aarch64_linux_android="$TOOLCHAIN/aarch64-linux-android$API-clang++"
export AR_aarch64_linux_android="$TOOLCHAIN/llvm-ar"
export RANLIB_aarch64_linux_android="$TOOLCHAIN/llvm-ranlib"
export CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER="$CLANG"
# Android 15/16 的 16KB 页设备要求 ELF LOAD 段按 16KB 对齐，
# 否则系统会弹「应用不兼容」警告。
export CARGO_TARGET_AARCH64_LINUX_ANDROID_RUSTFLAGS="-C link-arg=-Wl,-z,max-page-size=16384"

cd "$ROOT"
rustup target add "$TARGET" >/dev/null 2>&1 || true

echo "==> 编译 Rust 核心 (aarch64-linux-android)"
cargo build -p gsync-mobile --release --target "$TARGET"

JNI="$ROOT/android/app/src/main/jniLibs/arm64-v8a"
KOTLIN_OUT="$ROOT/android/app/src/main/java"
mkdir -p "$JNI" "$KOTLIN_OUT"
cp "$ROOT/target/$TARGET/release/libgsync_mobile.so" "$JNI/"

echo "==> 生成 Kotlin 绑定"
cargo run -q -p gsync-mobile --features cli --bin uniffi-bindgen -- generate \
  --library "$ROOT/target/$TARGET/release/libgsync_mobile.so" \
  --language kotlin \
  --out-dir "$KOTLIN_OUT" >/dev/null

printf 'sdk.dir=%s\n' "$SDK" > "$ROOT/android/local.properties"

echo
echo "完成："
echo "  jniLibs: $JNI/libgsync_mobile.so"
echo "  Kotlin : $KOTLIN_OUT/uniffi/gsync_mobile/gsync_mobile.kt"
echo "构建 APK：cd android && ./gradlew assembleDebug"
echo "产物位置：android/app/build/outputs/apk/debug/app-debug.apk"
