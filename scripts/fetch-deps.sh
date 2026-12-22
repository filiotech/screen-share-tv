#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Downloads the pinned third party sources into third_party/ (git-ignored).
# Runs on Linux, macOS, WSL or Git Bash on Windows. Needs git.
#
#   UxPlay    GPL-3.0      protocol library (lib/) only is compiled
#   libplist  LGPL-2.1+    property list parsing
#   OpenSSL   Apache-2.0   libcrypto, built by build-openssl-android.sh
#
# To update a pin, change it here and in BUILD.md, then retest.

set -euo pipefail

UXPLAY_URL="https://github.com/FDH2/UxPlay.git"
UXPLAY_COMMIT="05b0275cb1b726592700e47a6e0307544b3d3a52"   # 6 Nov 2026, after v1.73.7

LIBPLIST_URL="https://github.com/libimobiledevice/libplist.git"
LIBPLIST_TAG="2.8.1"

OPENSSL_URL="https://github.com/openssl/openssl.git"
OPENSSL_TAG="openssl-3.5.9"                                 # LTS, supported to April 2030

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEST="$ROOT/third_party"
mkdir -p "$DEST"

# fetch_ref <url> <ref> <directory>: shallow fetch of exactly one commit or tag.
fetch_ref() {
    local url="$1" ref="$2" dir="$3"
    if [ ! -d "$dir/.git" ]; then
        rm -rf "$dir"
        git init --quiet "$dir"
        git -C "$dir" remote add origin "$url"
    fi
    echo "Fetching $url at $ref"
    git -C "$dir" fetch --quiet --depth 1 origin "$ref"
    git -C "$dir" -c advice.detachedHead=false checkout --quiet --force FETCH_HEAD
}

fetch_ref "$UXPLAY_URL" "$UXPLAY_COMMIT" "$DEST/UxPlay"
actual="$(git -C "$DEST/UxPlay" rev-parse HEAD)"
if [ "$actual" != "$UXPLAY_COMMIT" ]; then
    echo "UxPlay is at $actual, expected $UXPLAY_COMMIT" >&2
    exit 1
fi

fetch_ref "$LIBPLIST_URL" "refs/tags/$LIBPLIST_TAG" "$DEST/libplist"
fetch_ref "$OPENSSL_URL" "refs/tags/$OPENSSL_TAG" "$DEST/openssl"

echo
echo "Sources ready in $DEST:"
echo "  UxPlay   $(git -C "$DEST/UxPlay" rev-parse --short HEAD)"
echo "  libplist $(git -C "$DEST/libplist" rev-parse --short HEAD) ($LIBPLIST_TAG)"
echo "  OpenSSL  $(git -C "$DEST/openssl" rev-parse --short HEAD) ($OPENSSL_TAG)"
echo
echo "Next: fireos/scripts/build-openssl-android.sh (Linux, macOS or WSL)"
