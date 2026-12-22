# Building the Fire OS app

The app is a standard Gradle project with a native (NDK) part. Third party sources are not committed. Scripts fetch and prepare them at pinned versions, so every build uses the same code.

## Option 1: build on a PC (Linux, or Windows with WSL)

Everything runs inside Linux. On Windows, open your WSL Ubuntu terminal and work in the repository through `/mnt/c/...`. Nothing needs root, and no system packages are installed.

1. Install the pinned toolchain into `~/android-toolchain`: Temurin JDK 17, Android command-line tools, NDK r30, CMake, platform 36, build tools, platform tools and Gradle 9.6.0. Every direct download is checked against its published SHA-256. `sdkmanager` asks you to accept Google's Android SDK License Agreement.

   ```bash
   bash fireos/scripts/install-toolchain.sh
   ```

   Then load it, here and in every new terminal:

   ```bash
   source ~/android-toolchain/env.sh
   ```

2. Fetch the pinned sources (UxPlay, libplist, OpenSSL) into `third_party/`:

   ```bash
   bash scripts/fetch-deps.sh
   ```

3. Build OpenSSL's `libcrypto` for both ABIs. It uses the NDK's own `make` if the system has none. On WSL, keep the intermediate files on the Linux side, which is much faster than `/mnt/c`:

   ```bash
   OPENSSL_WORK_DIR="$HOME/android-toolchain/build" bash fireos/scripts/build-openssl-android.sh
   ```

4. Tell Gradle where the SDK is (this file is ignored by git):

   ```bash
   echo "sdk.dir=$ANDROID_HOME" > fireos/local.properties
   ```

5. Build:

   ```bash
   cd fireos
   ./gradlew :app:assembleDebug
   ```

   The APK is written to `fireos/app/build/outputs/apk/debug/app-debug.apk`. It runs on all Fire TV sticks (`armeabi-v7a`) and also contains `arm64-v8a`.

**Timings on the reference PC:** toolchain about 5 minutes, OpenSSL about 2 minutes for both ABIs, first app build about 1.5 minutes.

### Tip for Windows

If you run WSL commands from PowerShell or another Windows shell rather than an Ubuntu terminal, use `wsl --exec bash -lc '...'`. Without `--exec`, WSL passes the command through a login shell first, which expands `$VARIABLES` too early.

## Option 2: build on GitHub

1. Push this repository to GitHub.
2. Open **Actions → Build APK → Run workflow**.
3. When it finishes, download the `screen-share-tv-fireos-debug-apk` artifact. It contains `app-debug.apk`.

The workflow is in [`.github/workflows/build.yml`](.github/workflows/build.yml). It installs NDK r30 and CMake, runs the fetch and OpenSSL scripts, then builds with the Gradle wrapper.

## Pinned versions

| Component | Pin | Where it is set |
|---|---|---|
| UxPlay | `05b0275cb1b726592700e47a6e0307544b3d3a52` | `scripts/fetch-deps.sh` |
| libplist | `2.8.1` | `scripts/fetch-deps.sh`, `fireos/app/src/main/cpp/CMakeLists.txt` |
| OpenSSL | `openssl-3.5.9` | `scripts/fetch-deps.sh` |
| Android Gradle plugin | 9.5.1 | `fireos/build.gradle.kts` |
| Gradle | 9.6.0, distribution SHA-256 checked by the wrapper | `fireos/gradle/wrapper/gradle-wrapper.properties` |
| NDK | 30.0.16248370 | `fireos/app/build.gradle.kts`, `fireos/scripts/install-toolchain.sh` |
| JDK | Temurin 17.0.21+9 | `fireos/scripts/install-toolchain.sh` |

## Checks done on the first build

- Both native libraries link with no undefined symbols. Only `JNI_OnLoad` and the `Java_…` entry points are exported, and nothing from UxPlay, OpenSSL or libplist leaks out.
- The `arm64-v8a` library uses 16 KB page alignment.
- The project's own C and C++ files compile without warnings under `-Wall -Wextra` for both ABIs.
- The Gradle wrapper JAR matches Gradle's published checksum for 9.6.0.

## Notes

- **Reproducibility:** the app is built with `-ffile-prefix-map` and without a build ID, and OpenSSL is built from a copy in the work folder. Local paths do not end up in the binaries, and the OpenSSL script stops if they do.
- **Release signing:** put `storeFile`, `storePassword`, `keyAlias` and `keyPassword` in `fireos/keystore.properties`, which git ignores, then run `./gradlew :app:assembleRelease`. Without that file the release APK is unsigned.
- **GPL:** whoever distributes an APK must also offer the complete corresponding source, which means this repository at the matching commit plus the pinned third party versions above.
