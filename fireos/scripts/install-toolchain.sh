#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Installs a pinned Android build toolchain into ~/android-toolchain on Linux
# or WSL, without root:
#   Temurin JDK 17, Android command-line tools, NDK r30, CMake 3.22.1,
#   Android platform 36, build tools 36.0.0, platform tools (adb), Gradle 9.6.0
# Every direct download is checked against its published SHA-256.
#
# Installing the SDK packages requires accepting Google's Android SDK License
# Agreement. sdkmanager shows it and asks, unless ACCEPT_ANDROID_SDK_LICENSE=yes
# is set by someone who has read and accepted it.
#
# Afterwards, in each new shell:  source ~/android-toolchain/env.sh

set -euo pipefail

TOOLCHAIN="${ANDROID_TOOLCHAIN_DIR:-$HOME/android-toolchain}"
DOWNLOADS="$TOOLCHAIN/downloads"

JDK_FILE="OpenJDK17U-jdk_x64_linux_hotspot_17.0.21_9.tar.gz"
JDK_URL="https://github.com/adoptium/temurin17-binaries/releases/download/jdk-17.0.21%2B9/$JDK_FILE"
JDK_SHA256="8b9b611d917e3dfd8419d3566b5949226f69b052fed7e109c1368add1dfe8711"

CLT_FILE="commandlinetools-linux-15859902_latest.zip"
CLT_URL="https://dl.google.com/android/repository/$CLT_FILE"
CLT_SHA256="4e4c464f145a7512b57d088ac6c278c03c9eea610886b35a5e0804e74eedf583"

GRADLE_VERSION="9.6.0"
GRADLE_FILE="gradle-$GRADLE_VERSION-bin.zip"
GRADLE_URL="https://services.gradle.org/distributions/$GRADLE_FILE"
GRADLE_SHA256="bbaeb2fef8710818cf0e261201dab964c572f92b942812df0c3620d62a529a01"

NDK_VERSION="30.0.16248370"
SDK_PACKAGES=(
    "platform-tools"
    "platforms;android-36"
    "build-tools;36.0.0"
    "ndk;$NDK_VERSION"
    "cmake;3.22.1"
)

[ "$(uname -s)" = "Linux" ] && [ "$(uname -m)" = "x86_64" ] || {
    echo "This script supports Linux x86_64 (including WSL) only" >&2
    exit 1
}

mkdir -p "$DOWNLOADS"

# download <url> <file> <sha256>: fetch once, verify every time.
download() {
    local url="$1" file="$DOWNLOADS/$2" sha="$3"
    if [ ! -f "$file" ] || ! echo "$sha  $file" | sha256sum --check --status; then
        echo "Downloading $url"
        curl --fail --location --retry 3 --output "$file.part" "$url"
        mv "$file.part" "$file"
    fi
    echo "$sha  $file" | sha256sum --check
}

# unzip_to <zip> <directory>: extract with Python, keeping file modes and
# symbolic links, and refusing entries that would land outside the directory.
unzip_to() {
    python3 - "$1" "$2" <<'PY'
import os, shutil, stat, sys, zipfile
archive, dest = sys.argv[1], os.path.realpath(sys.argv[2])
with zipfile.ZipFile(archive) as z:
    for info in z.infolist():
        path = os.path.realpath(os.path.join(dest, info.filename))
        if path != dest and not path.startswith(dest + os.sep):
            sys.exit(f"Unsafe path in archive: {info.filename}")
        mode = info.external_attr >> 16
        if info.is_dir():
            os.makedirs(path, exist_ok=True)
            continue
        os.makedirs(os.path.dirname(path), exist_ok=True)
        if stat.S_ISLNK(mode):
            if os.path.lexists(path):
                os.remove(path)
            os.symlink(z.read(info).decode(), path)
            continue
        with z.open(info) as src, open(path, "wb") as dst:
            shutil.copyfileobj(src, dst)
        if mode:
            os.chmod(path, stat.S_IMODE(mode))
PY
}

# JDK
download "$JDK_URL" "$JDK_FILE" "$JDK_SHA256"
if [ ! -x "$TOOLCHAIN/jdk-17/bin/java" ]; then
    rm -rf "$TOOLCHAIN/jdk-17"
    mkdir -p "$TOOLCHAIN/jdk-17"
    tar -xzf "$DOWNLOADS/$JDK_FILE" -C "$TOOLCHAIN/jdk-17" --strip-components=1
fi

# Android command-line tools
download "$CLT_URL" "$CLT_FILE" "$CLT_SHA256"
if [ ! -x "$TOOLCHAIN/sdk/cmdline-tools/latest/bin/sdkmanager" ]; then
    rm -rf "$TOOLCHAIN/sdk/cmdline-tools" "$TOOLCHAIN/tmp-clt"
    mkdir -p "$TOOLCHAIN/tmp-clt" "$TOOLCHAIN/sdk/cmdline-tools"
    unzip_to "$DOWNLOADS/$CLT_FILE" "$TOOLCHAIN/tmp-clt"
    mv "$TOOLCHAIN/tmp-clt/cmdline-tools" "$TOOLCHAIN/sdk/cmdline-tools/latest"
    rm -rf "$TOOLCHAIN/tmp-clt"
fi

# Gradle
download "$GRADLE_URL" "$GRADLE_FILE" "$GRADLE_SHA256"
if [ ! -x "$TOOLCHAIN/gradle-$GRADLE_VERSION/bin/gradle" ]; then
    rm -rf "$TOOLCHAIN/gradle-$GRADLE_VERSION"
    unzip_to "$DOWNLOADS/$GRADLE_FILE" "$TOOLCHAIN"
fi

cat > "$TOOLCHAIN/env.sh" <<EOF
export JAVA_HOME="$TOOLCHAIN/jdk-17"
export ANDROID_HOME="$TOOLCHAIN/sdk"
export ANDROID_SDK_ROOT="$TOOLCHAIN/sdk"
export ANDROID_NDK_ROOT="$TOOLCHAIN/sdk/ndk/$NDK_VERSION"
export PATH="$TOOLCHAIN/jdk-17/bin:$TOOLCHAIN/sdk/cmdline-tools/latest/bin:$TOOLCHAIN/sdk/platform-tools:$TOOLCHAIN/gradle-$GRADLE_VERSION/bin:\$PATH"
EOF
# shellcheck disable=SC1091
source "$TOOLCHAIN/env.sh"

# SDK packages (Google's licence applies)
if [ "${ACCEPT_ANDROID_SDK_LICENSE:-}" = "yes" ]; then
    # "yes" ends with SIGPIPE when sdkmanager stops reading; that is expected.
    (yes || true) | sdkmanager --licenses > /dev/null
else
    sdkmanager --licenses
fi
sdkmanager "${SDK_PACKAGES[@]}"

echo
java -version 2>&1 | head -1
gradle --version | grep -E '^Gradle '
echo "NDK: $(grep Pkg.Revision "$ANDROID_NDK_ROOT/source.properties")"
echo
echo "Toolchain ready. In each new shell: source $TOOLCHAIN/env.sh"
