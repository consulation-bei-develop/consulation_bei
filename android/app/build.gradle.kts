// 主干（core/）经 CMake 编进 libbei_jni.so；界面用 Compose + compose-cupertino（UI-55）
plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.plugin.compose")
}

val skipNative = project.hasProperty("bei.skipNative")

android {
    namespace = "com.consulationbei.app"
    compileSdk = 36
    ndkVersion = "29.0.14206865"

    defaultConfig {
        applicationId = "com.consulationbei.app"
        minSdk = 26 // AR-6、RQ-44：Android 8.0 起
        targetSdk = 36
        versionCode = 13 // 覆盖安装必须递增（AR-66）
        versionName = "0.3.10"
        ndk { abiFilters += listOf("arm64-v8a", "x86_64") }
        if (!skipNative) {
            externalNativeBuild { cmake { arguments += listOf("-DANDROID_STL=c++_shared") } }
        }
    }
    if (!skipNative) {
        externalNativeBuild { cmake { path = file("src/main/cpp/CMakeLists.txt"); version = "4.1.2" } }
    }
    buildFeatures { compose = true }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    buildTypes {
        release {
            isMinifyEnabled = false
        }
    }
    // 主干用的数据文件与 agent 包随 App 打包（AR-55）
    sourceSets["main"].assets.srcDirs("../../data", "../../core/agent-bundle")
    packaging { jniLibs { useLegacyPackaging = false } }
}

dependencies {
    val bom = platform("androidx.compose:compose-bom:2025.06.01")
    implementation(bom)
    implementation("androidx.compose.ui:ui")
    implementation("androidx.compose.foundation:foundation")
    implementation("androidx.compose.material:material-icons-core")
    implementation("androidx.activity:activity-compose:1.10.1")
    implementation("androidx.core:core-ktx:1.16.0")
    implementation("org.jetbrains.kotlinx:kotlinx-coroutines-android:1.10.2")
    // 类 iOS 组件库（UI-34、UI-55）；不用其 SF Symbols 图标模块（UI-35）
    implementation("io.github.alexzhirkevich:cupertino:0.1.0-alpha04")
    // 本地离线文字识别（AR-61、PI-27）：中文模型随 App 打包，不需要谷歌服务
    implementation("com.google.mlkit:text-recognition-chinese:16.0.1")
}
