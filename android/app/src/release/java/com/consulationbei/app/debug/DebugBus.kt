package com.consulationbei.app.debug

import android.app.Application

/** 正式包里的空实现（AR-67）：不监控、不写性能日志。 */
object DebugBus {
    fun install(app: Application) = Unit
}
