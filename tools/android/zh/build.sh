#!/usr/bin/env bash
# Repackage a matching 0.43 launcher, keeping artwork and signing material local.
set -euo pipefail
BASE=${1:?需要原版 0.43 APK}
CACHE=${2:?需要已收集的 shareable 缓存目录}
OUT=${3:?需要输出 APK 文件名}
: "${ANDROID_NDK_HOME:?请指定 Android NDK 目录}"
: "${ANDROID_BUILD_TOOLS:?请指定 Android build-tools 版本目录}"
: "${HARMONY_KEYSTORE:?请指定签名文件}"
: "${HARMONY_KEYSTORE_PASS_FILE:?请指定签名密码文件}"
[[ ! -e "$OUT" ]] || { echo "输出文件已经存在" >&2; exit 1; }
HERE=$(cd "$(dirname "$0")" && pwd)
PYTHON=${PYTHON:-python3}
case "$(uname -s)" in
    Darwin) HOST=darwin-x86_64 ;;
    Linux) HOST=linux-x86_64 ;;
    *) echo "构建环境需要 macOS 或 Linux" >&2; exit 1 ;;
esac
export PATH="$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/$HOST/bin:$ANDROID_BUILD_TOOLS:$PATH"
unset PYTHONOPTIMIZE
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
"$PYTHON" "$HERE/seed.py" "$CACHE" "$TMP/seed.h"
"$PYTHON" "$HERE/font.py" "$BASE" "$TMP"
aarch64-linux-android29-clang++ -std=c++17 -O2 -fPIC -fvisibility=hidden -shared \
    -I"$TMP" "$HERE/prewarm.cpp" -L"$TMP" -lrexruntime -llog \
    -Wl,-z,max-page-size=16384,-z,defs,-soname,libhodwarm.so -o "$TMP/libhodwarm.so"
"$PYTHON" "$HERE/package.py" "$TMP/zh-unsigned.apk" "$TMP"
zipalign -f -P 16 4 "$TMP/unsigned.apk" "$TMP/aligned.apk"
extra=()
if [[ -n "${HARMONY_KEY_PASS_FILE:-}" && "$HARMONY_KEY_PASS_FILE" != "$HARMONY_KEYSTORE_PASS_FILE" ]]; then
    extra=(--key-pass "file:$HARMONY_KEY_PASS_FILE")
fi
apksigner sign --ks "$HARMONY_KEYSTORE" --ks-key-alias "${HARMONY_KEY_ALIAS:-harmony}" \
    --ks-pass "file:$HARMONY_KEYSTORE_PASS_FILE" ${extra[@]+"${extra[@]}"} \
    --out "$TMP/signed.apk" "$TMP/aligned.apk"
apksigner verify "$TMP/signed.apk"
zipalign -c -P 16 4 "$TMP/signed.apk"
cp "$TMP/signed.apk" "$OUT"
