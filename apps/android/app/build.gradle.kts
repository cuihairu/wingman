plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

// vcpkg root (wingmanVcpkgRoot in gradle.properties, see README "Environment setup")
val wingmanVcpkgRoot: String =
    (project.findProperty("wingmanVcpkgRoot") as String? ?: "").trimEnd('/')

android {
    namespace = "com.wingman.agent"
    compileSdk = 34

    defaultConfig {
        applicationId = "com.wingman.agent"
        // A2: OpenCV 4.12's OpenCVConfig requires android-28 or higher (below that
        // OpenCV_FOUND=FALSE), 26 -> 28 (Android 9, 2018)
        minSdk = 28
        targetSdk = 34
        versionCode = 2
        versionName = "0.1.2"

        // Align explicitly with the version preinstalled on CI runners (AGP's default
        // NDK 26.1 is too old and its detection/combination behavior diverges from the
        // latest vcpkg toolchain)
        ndkVersion = "27.3.13750724"

        ndk {
            // A1 ships arm64 physical devices only; add x86_64 for emulators as needed
            abiFilters += listOf("x86_64")  // local emulator verification build (not committed)
        }
        externalNativeBuild {
            cmake {
                // vcpkg toolchain overlaying the NDK toolchain (§6.2): cpp/vcpkg-android.cmake
                // explicitly chainloads the NDK android.toolchain.cmake — vcpkg does not
                // auto-load the NDK toolchain, and pointing straight at vcpkg.cmake would
                // break all ANDROID_* variables
                arguments += listOf(
                    "-DCMAKE_TOOLCHAIN_FILE=" + file("../cpp/vcpkg-android.cmake").absolutePath,
                    "-DWINGMAN_VCPKG_ROOT=$wingmanVcpkgRoot",
                    "-DVCPKG_TARGET_TRIPLET=x64-android",
                    "-DANDROID_STL=c++_static",
                )
            }
        }
    }

    externalNativeBuild {
        cmake {
            // The C++ project lives at apps/android/cpp in the repo (layered from the
            // Kotlin shell, see §5.2)
            path = file("../cpp/CMakeLists.txt")
            // CMake 3.22.1's File API reply combined with AGP 8.5 + the latest vcpkg
            // toolchain trips an AGP readCmakeFileApiReply parse failure; bump to the
            // SDK 3.31 component
            version = "3.31.1"
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions {
        jvmTarget = "17"
    }
}

dependencies {
    implementation("androidx.core:core-ktx:1.13.1")
    implementation("androidx.appcompat:appcompat:1.7.0")
    implementation("com.google.android.material:material:1.12.0")
    // A3-P2: serverToken uses the Keystore-backed encrypted store (EncryptedSharedPreferences)
    implementation("androidx.security:security-crypto:1.0.0")

    // A3: JVM unit tests for the pure reliability logic (RestartPolicy/BootStartGate/WatchdogPolicy).
    // android.jar implements org.json only partially (optBoolean is a stub that throws),
    // so the tests overlay the real Maven org.json onto the test classpath
    testImplementation("junit:junit:4.13.2")
    testImplementation("org.json:json:20240303")
}
