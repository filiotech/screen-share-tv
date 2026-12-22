#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Builds a static OpenSSL libcrypto for each Android ABI with the NDK, using
# OpenSSL's own Configure script (see NOTES-ANDROID.md in the OpenSSL sources).
#
# Host: Linux, macOS or WSL (OpenSSL does not support building for Android
# from native Windows). Needs perl; uses the NDK's bundled make if there is
# no system make.
#
# Usage:
#   export ANDROID_NDK_ROOT=/path/to/android-sdk/ndk/30.0.16248370
#   fireos/scripts/build-openssl-android.sh
#
# Output: third_party/openssl-android/<abi>/{include,lib/libcrypto.a}

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
SRC="$ROOT/third_party/openssl"
OUT="$ROOT/third_party/openssl-android"
# Intermediate files. On WSL, a directory in the Linux file system is much faster than /mnt/c.
WORK="${OPENSSL_WORK_DIR:-$ROOT/third_party/build}"
API="${ANDROID_MIN_API:-25}"
ABIS="${ABIS:-armeabi-v7a arm64-v8a}"

: "${ANDROID_NDK_ROOT:?Set ANDROID_NDK_ROOT to the NDK r30 directory}"
[ -f "$SRC/Configure" ] || { echo "OpenSSL sources missing: run scripts/fetch-deps.sh first" >&2; exit 1; }

case "$(uname -s)" in
    Linux)  HOST_TAG="linux-x86_64" ;;
    Darwin) HOST_TAG="darwin-x86_64" ;;
    *) echo "Build OpenSSL on Linux, macOS or WSL" >&2; exit 1 ;;
esac
export PATH="$ANDROID_NDK_ROOT/toolchains/llvm/prebuilt/$HOST_TAG/bin:$PATH"
JOBS="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"
# Use the system make if there is one, otherwise the GNU make bundled with the NDK.
MAKE_BIN="$(command -v make || true)"
[ -n "$MAKE_BIN" ] || MAKE_BIN="$ANDROID_NDK_ROOT/prebuilt/$HOST_TAG/bin/make"
[ -x "$MAKE_BIN" ] || { echo "No make found (install make, or check the NDK path)" >&2; exit 1; }

# Build from a copy next to the build folders. OpenSSL records source paths and
# compiler flags in the library, and this way both are free of local folder names.
SRC_COPY="$WORK/openssl-src"
rm -rf "$SRC_COPY"
mkdir -p "$SRC_COPY"
tar -C "$SRC" --exclude=./.git -cf - . | tar -C "$SRC_COPY" -xf -

for ABI in $ABIS; do
    case "$ABI" in
        armeabi-v7a) TARGET="android-arm" ;;
        arm64-v8a)   TARGET="android-arm64" ;;
        x86_64)      TARGET="android-x86_64" ;;
        *) echo "Unknown ABI $ABI" >&2; exit 1 ;;
    esac
    echo "==> OpenSSL for $ABI ($TARGET, API $API)"
    BUILD="$WORK/openssl-$ABI"
    rm -rf "$BUILD" "$OUT/$ABI"
    mkdir -p "$BUILD"
    (
        cd "$BUILD"
        "$SRC_COPY/Configure" "$TARGET" -D__ANDROID_API__="$API" \
            no-shared no-apps no-tests no-docs no-module no-engine no-dso no-ui-console \
            --prefix=/usr --openssldir=/etc/ssl --libdir=lib
        "$MAKE_BIN" -j"$JOBS" build_libs
        "$MAKE_BIN" install_dev DESTDIR="$BUILD/install"
    )
    mkdir -p "$OUT"
    cp -R "$BUILD/install/usr" "$OUT/$ABI"
    if grep -qaF -e "$ROOT" -e "$WORK" "$OUT/$ABI/lib/libcrypto.a"; then
        echo "libcrypto.a for $ABI still contains this computer's folder path" >&2
        exit 1
    fi
done

echo
echo "libcrypto built for: $ABIS"
echo "Next: build the app (BUILD.md)"
