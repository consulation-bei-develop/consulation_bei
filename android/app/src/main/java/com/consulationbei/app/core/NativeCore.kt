package com.consulationbei.app.core

/** 主干 C 接口的 JNI 映射（AR-44、AR-56）。所有业务命令走 [call]。 */
object NativeCore {
    interface Listener {
        fun onEvent(json: String)
        fun onHttp(id: Long, request: String)
        fun onOcr(id: Long, imagePath: String)
    }

    val loaded: Boolean = try {
        System.loadLibrary("bei_jni")
        true
    } catch (e: UnsatisfiedLinkError) {
        false
    }

    @JvmStatic external fun create(config: String, listener: Listener): Long
    @JvmStatic external fun call(handle: Long, request: String): String
    @JvmStatic external fun feedAudio(handle: Long, pcm: ShortArray, n: Int, rate: Int)
    @JvmStatic external fun httpDone(handle: Long, id: Long, status: Int, body: String)
    @JvmStatic external fun ocrDone(handle: Long, id: Long, text: String)
}
