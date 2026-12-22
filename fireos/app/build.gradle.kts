// SPDX-License-Identifier: GPL-3.0-or-later
import java.util.Properties

// AGP 9 compiles Kotlin itself ("built-in Kotlin"), so no Kotlin plugin is applied.
plugins {
    id("com.android.application")
}

// The release key stays outside the repository. Without this file the release APK is unsigned.
val signing = Properties().apply {
    val file = rootProject.file("keystore.properties")
    if (file.exists()) file.inputStream().use { load(it) }
}

android {
    namespace = "com.filiotech.screenshare"
    compileSdk = 36
    ndkVersion = "30.0.16248370"

    defaultConfig {
        applicationId = "com.filiotech.screenshare"
        // Fire OS 6 (Fire TV Stick 4K, 2018) is API 25.
        minSdk = 25
        targetSdk = 35
        versionCode = 2
        versionName = "1.0.0"

        ndk {
            // Every Fire TV stick runs a 32-bit userland; arm64 is built as Amazon recommends.
            abiFilters += listOf("armeabi-v7a", "arm64-v8a")
        }
    }

    sourceSets {
        getByName("main") {
            // Backgrounds, fonts and icons are the same on Fire OS and Vega OS.
            assets.directories.add("../../shared/artwork")
        }
    }

    signingConfigs {
        if (signing.containsKey("storeFile")) {
            create("release") {
                storeFile = file(signing.getProperty("storeFile"))
                storePassword = signing.getProperty("storePassword")
                keyAlias = signing.getProperty("keyAlias")
                keyPassword = signing.getProperty("keyPassword")
            }
        }
    }

    buildTypes {
        release {
            signingConfig = signingConfigs.findByName("release")
            isMinifyEnabled = false
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "proguard-rules.pro")
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }

    packaging {
        jniLibs {
            // Keep native libraries uncompressed and page aligned in the APK.
            useLegacyPackaging = false
        }
    }
}
