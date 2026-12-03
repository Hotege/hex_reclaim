plugins {
    id("com.android.application")
}

android {
    namespace = "io.github.hotege.hexreclaim"
    compileSdk = 36
    // r28 and later align native libraries for devices with 16 KB pages.
    ndkVersion = "28.2.13676358"

    defaultConfig {
        applicationId = "io.github.hotege.hexreclaim"
        minSdk = 24
        targetSdk = 36
        versionCode = 1
        versionName = "0.1.0"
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

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
        }
    }
}
