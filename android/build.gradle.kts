plugins {
    id("com.android.application") version "9.5.3" apply false
    // AGP 9 内置 Kotlin 支持；这里只把 Kotlin 插件版本统一到 2.3.20（与 Compose 编译器插件一致）
    id("org.jetbrains.kotlin.android") version "2.3.20" apply false
    id("org.jetbrains.kotlin.plugin.compose") version "2.3.20" apply false
}
