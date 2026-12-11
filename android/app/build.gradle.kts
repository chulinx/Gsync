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
        versionCode = 2
        versionName = "0.3.0"
        ndk {
            abiFilters += listOf("arm64-v8a")
        }
    }

    signingConfigs {
        // 通过环境变量传入固定签名密钥，避免每次 CI 构建签名都变。
        val keystorePath = System.getenv("GSYNC_KEYSTORE")
        if (!keystorePath.isNullOrBlank() && file(keystorePath).exists()) {
            create("release") {
                storeFile = file(keystorePath)
                storePassword = System.getenv("GSYNC_KEYSTORE_PASSWORD")
                keyAlias = System.getenv("GSYNC_KEY_ALIAS") ?: "gsync"
                keyPassword = System.getenv("GSYNC_KEY_PASSWORD")
                    ?: System.getenv("GSYNC_KEYSTORE_PASSWORD")
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            // 有固定 keystore 时用它签名，保证后续版本可以覆盖安装；
            // 否则退回 debug keystore（这样仍是非 debuggable 的 release 包）。
            signingConfig = signingConfigs.findByName("release")
                ?: signingConfigs.getByName("debug")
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
    // 5.15+ 才带 16KB 页对齐的 libjnidispatch.so。
    implementation("net.java.dev.jna:jna:5.19.1@aar")
}
