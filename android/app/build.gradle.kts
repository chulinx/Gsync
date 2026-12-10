plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "com.gsync.app"
    compileSdk = 36

    defaultConfig {
        applicationId = "com.gsync.app"
        minSdk = 26
        // 保持 34：Android 15 对 targetSdk 35 的 dataSync 前台服务有 6 小时限制。
        targetSdk = 34
        versionCode = 1
        versionName = "0.1.0"
        ndk {
            abiFilters += listOf("arm64-v8a")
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
    // UniFFI 生成的 Kotlin 绑定依赖 JNA 做 FFI 调用。
    implementation("net.java.dev.jna:jna:5.14.0@aar")
}
