plugins {
    id("com.android.application")
}

// The native side is the repository's CMakeLists.txt (target `main`). The DWM decomp's converted C
// is compiled in from DWM_DECOMP_DIR (by default ref/dwm-decomp, a clone of the decomp).
val decomp: String = System.getenv("DWM_DECOMP_DIR") ?: file("../../ref/dwm-decomp").absolutePath

android {
    namespace = "org.dwmthor"
    compileSdk = 35
    ndkVersion = "27.2.12479018"

    defaultConfig {
        applicationId = "org.dwmthor"
        minSdk = 26
        targetSdk = 35
        versionCode = 1
        versionName = "0.1.0"
        ndk {
            abiFilters += "arm64-v8a"
        }
        externalNativeBuild {
            cmake {
                // the emulator core is too slow unoptimised, so debug APKs build it as Release too
                arguments += "-DCMAKE_BUILD_TYPE=Release"
                arguments += "-DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON"
                arguments += "-DDWM_DECOMP_DIR=$decomp"
                targets += "main"
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
        }
        // a second copy of the app beside the real one (its own files: no ROM, no saves), for testing
        // a fresh install: `gradlew assembleFresh`, package org.dwmthor.fresh
        create("fresh") {
            initWith(getByName("debug"))
            applicationIdSuffix = ".fresh"
        }
    }

    externalNativeBuild {
        cmake {
            path = file("../../CMakeLists.txt")
            version = "3.31.6"
        }
    }

    lint {
        abortOnError = false
    }
}
