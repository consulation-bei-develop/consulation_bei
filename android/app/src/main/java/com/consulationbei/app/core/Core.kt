package com.consulationbei.app.core

import android.content.Context
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.os.VibrationEffect
import android.os.Vibrator
import com.consulationbei.app.platform.Archive
import com.consulationbei.app.platform.DbKey
import com.consulationbei.app.platform.RecordingService
import com.consulationbei.app.platform.Ocr
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import org.json.JSONObject
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import java.util.concurrent.Executors

data class Toast(val text: String, val undo: Boolean = false)

/**
 * 腿与主干之间的唯一通道（AR-63）。
 * - 命令在单独线程里串行发给主干，结果回主线程；
 * - 主干推来的快照放进 [snapshot]，界面只按它重绘；
 * - 主干要发的 HTTPS 请求由这里用系统网络库发出（AR-59）；
 * - 本地 OCR 请求转给 ML Kit（AR-61）。
 */
object Core {
    lateinit var app: Context
        private set
    var handle = 0L
        private set
    var initError: String? = null
        private set

    val snapshot = MutableStateFlow<Snap?>(null)
    val partial = MutableStateFlow("")
    val toasts = MutableSharedFlow<Toast>(extraBufferCapacity = 16)

    private val cmd = Executors.newSingleThreadExecutor()
    private val io = Executors.newFixedThreadPool(4)
    private val speechDraftIo = Executors.newSingleThreadExecutor()
    private val speechReviewIo = Executors.newSingleThreadExecutor()
    private val writingOpeningIo = Executors.newFixedThreadPool(2)
    private val main = Handler(Looper.getMainLooper())

    private val listener = object : NativeCore.Listener {
        override fun onEvent(json: String) {
            val ev = runCatching { JSONObject(json) }.getOrNull() ?: return
            when (ev.optString("type")) {
                "snapshot" -> {
                    val s = runCatching { Snap.parse(ev.getJSONObject("data")) }.getOrNull() ?: return
                    snapshot.value = s
                    partial.value = s.partial
                }
                "partial" -> partial.value = ev.optString("text")
                "toast" -> toasts.tryEmit(Toast(ev.optString("text"), ev.optJSONObject("action")?.has("undo") == true))
                "vibrate" -> vibrate()
                // RE-25：主干写好的加密存档分段，放进卸载后仍保留的公共目录
                "archiveSegment" -> io.execute { Archive.store(app, ev.optString("path"), ev.optString("name"), ev.optString("day")) }
                // RE-24：录音断流，立刻提醒并让录音服务重启采集
                "recordingAlarm" -> {
                    toasts.tryEmit(Toast("录音中断！正在自动恢复。录音开关仍是开着的。"))
                    RecordingService.restart(app)
                }
                "recordingResumed" -> toasts.tryEmit(Toast("录音已恢复，中断约 ${ev.optLong("gapMs") / 1000} 秒，已在时间线上标出"))
            }
        }

        override fun onHttp(id: Long, request: String) {
            val queuedAt = SystemClock.elapsedRealtime()
            val parsed = runCatching { JSONObject(request) }.getOrNull()
            if (parsed == null) {
                NativeCore.httpDone(handle, id, 0, "invalid request")
                return
            }
            val executor = when (parsed.optString("lane")) {
                "stt" -> speechDraftIo
                "stt-review" -> speechReviewIo
                "writing-opening" -> writingOpeningIo
                else -> io
            }
            executor.execute { http(id, parsed, queuedAt) }
        }

        override fun onOcr(id: Long, imagePath: String) {
            Ocr.recognize(app, File(imagePath)) { text -> NativeCore.ocrDone(handle, id, text) }
        }
    }

    fun init(ctx: Context) {
        app = ctx.applicationContext
        if (handle != 0L) return
        if (!NativeCore.loaded) {
            initError = "原生库未加载（此安装包缺少主干）"
            return
        }
        try {
            val assets = File(app.filesDir, "assets")
            AssetCopier.copy(app, assets)
            val bundle = runCatching { app.assets.open("agent.js").bufferedReader().readText() }.getOrDefault("")
            val cfg = JSONObject()
                .put("dataDir", app.filesDir.absolutePath)
                .put("cacheDir", app.cacheDir.absolutePath)
                .put("assetsDir", assets.absolutePath)
                .put("dbKeyHex", DbKey.get(app))
                .put("agentBundleJs", bundle)
                // 同一签名的 App 卸载重装后 ANDROID_ID 不变，用它派生存档密钥（RE-25）；恢复出厂设置后会变
                .put("archiveSeed", android.provider.Settings.Secure.getString(app.contentResolver, android.provider.Settings.Secure.ANDROID_ID) ?: "")
            handle = NativeCore.create(cfg.toString(), listener)
            refresh()
        } catch (e: Throwable) {
            initError = e.message ?: e.toString()
        }
    }

    /** 同步调用（只在后台线程用）。 */
    fun call(method: String, params: JSONObject = JSONObject()): JSONObject {
        if (handle == 0L) return JSONObject().put("ok", false).put("error", initError ?: "主干未就绪")
        val req = JSONObject().put("method", method).put("params", params)
        return runCatching { JSONObject(NativeCore.call(handle, req.toString())) }
            .getOrElse { JSONObject().put("ok", false).put("error", it.message) }
    }

    /** 异步调用：结果回到主线程；失败时自动提示。 */
    fun send(method: String, params: JSONObject = JSONObject(), quiet: Boolean = false, done: (JSONObject) -> Unit = {}) {
        cmd.execute {
            val r = call(method, params)
            main.post {
                if (!r.optBoolean("ok") && !quiet) {
                    val err = r.optString("error")
                    if (err.isNotEmpty() && err != "need_warning" && err != "model_no_vision") toasts.tryEmit(Toast(err))
                }
                done(r)
            }
        }
    }

    fun send(method: String, vararg kv: Pair<String, Any?>, done: (JSONObject) -> Unit = {}) {
        val p = JSONObject()
        kv.forEach { (k, v) -> p.put(k, v) }
        send(method, p, done = done)
    }

    fun refresh() = send("snapshot", quiet = true) { r ->
        r.optJSONObject("data")?.let { snapshot.value = Snap.parse(it) }
    }

    fun feedAudio(pcm: ShortArray, n: Int) {
        if (handle != 0L) NativeCore.feedAudio(handle, pcm, n, 16000)
    }

    private fun http(id: Long, r: JSONObject, queuedAt: Long) {
        var status = 0
        var body: String
        try {
            val remaining = r.optInt("timeoutMs", 60000) - (SystemClock.elapsedRealtime() - queuedAt)
            if (remaining <= 0) {
                NativeCore.httpDone(handle, id, 0, "request expired in queue")
                return
            }
            val conn = URL(r.getString("url")).openConnection() as HttpURLConnection
            conn.requestMethod = r.optString("method", "POST")
            val timeout = remaining.toInt()
            conn.connectTimeout = minOf(timeout, 15000)
            conn.readTimeout = timeout
            r.optJSONObject("headers")?.let { h -> h.keys().forEach { k -> conn.setRequestProperty(k, h.getString(k)) } }
            val payload = r.optString("body")
            val parts = r.optJSONArray("multipart")
            if (parts != null) {
                // DA-34：语音转文字按表单上传（file + model）
                val boundary = "bei" + System.nanoTime()
                conn.setRequestProperty("Content-Type", "multipart/form-data; boundary=$boundary")
                conn.doOutput = true
                conn.outputStream.use { o ->
                    for (i in 0 until parts.length()) {
                        val p = parts.getJSONObject(i)
                        o.write("--$boundary\r\n".toByteArray())
                        if (p.has("filePath")) {
                            o.write("Content-Disposition: form-data; name=\"${p.getString("name")}\"; filename=\"${p.optString("filename", "audio.wav")}\"\r\n".toByteArray())
                            o.write("Content-Type: ${p.optString("contentType", "application/octet-stream")}\r\n\r\n".toByteArray())
                            java.io.File(p.getString("filePath")).inputStream().use { it.copyTo(o) }
                            o.write("\r\n".toByteArray())
                        } else {
                            o.write("Content-Disposition: form-data; name=\"${p.getString("name")}\"\r\n\r\n".toByteArray())
                            o.write(p.optString("value").toByteArray(Charsets.UTF_8))
                            o.write("\r\n".toByteArray())
                        }
                    }
                    o.write("--$boundary--\r\n".toByteArray())
                }
            } else if (payload.isNotEmpty()) {
                conn.doOutput = true
                conn.outputStream.use { it.write(payload.toByteArray(Charsets.UTF_8)) }
            }
            status = conn.responseCode
            val stream = if (status in 200..299) conn.inputStream else conn.errorStream
            body = stream?.bufferedReader(Charsets.UTF_8)?.use { it.readText() } ?: ""
            conn.disconnect()
        } catch (e: Exception) {
            status = 0
            body = e.message ?: "network error"
        }
        NativeCore.httpDone(handle, id, status, body)
    }

    private fun vibrate() {
        val v = app.getSystemService(Vibrator::class.java) ?: return
        v.vibrate(VibrationEffect.createOneShot(400, VibrationEffect.DEFAULT_AMPLITUDE))
    }
}

/** 主干读的是普通文件：首次启动把模板、医学小库、搜索来源从安装包复制到私有目录。 */
object AssetCopier {
    private val files = listOf(
        "emr-templates/emergency-default.json", "emr-templates/emergency-brief.json",
        "meddb/icd10-common.json", "meddb/phrases-default.json", "search-sources.json", "asr-models.json",
    )

    fun copy(ctx: Context, dir: File) {
        for (f in files) {
            val out = File(dir, f)
            out.parentFile?.mkdirs()
            runCatching { ctx.assets.open(f).use { input -> out.outputStream().use { input.copyTo(it) } } }
        }
    }
}
