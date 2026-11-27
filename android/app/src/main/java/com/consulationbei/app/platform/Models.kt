package com.consulationbei.app.platform

import android.content.Context
import com.consulationbei.app.core.Core
import kotlinx.coroutines.flow.MutableStateFlow
import org.json.JSONObject
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import kotlin.concurrent.thread

/**
 * 端侧识别模型包（AR-60、DA-3）：在 ⋯ → 本地缓存 下载到私有目录 models/，下载完由主干加载。
 * 识别库本身（libsherpa-onnx-c-api.so）随安装包提供，见 tools/fetch-sherpa.ps1。
 */
object Models {
    data class State(val downloading: Boolean = false, val progress: String = "", val error: String = "")

    val state = MutableStateFlow(State())

    private fun manifest(ctx: Context) = JSONObject(File(ctx.filesDir, "assets/asr-models.json").readText())
    private fun dir(ctx: Context, id: String) = File(ctx.filesDir, "models/$id")

    private fun has(ctx: Context, o: JSONObject): Boolean {
        val files = o.getJSONObject("files")
        return files.keys().asSequence().all { File(dir(ctx, o.getString("id")), files.getString(it)).length() > 0 }
    }

    /** 识别模型齐了就算就绪；分角色用的模型（DA-30）有就一起加载，没有不影响转录。 */
    fun present(ctx: Context): Boolean = runCatching {
        val m = manifest(ctx).getJSONArray("models")
        (0 until m.length()).map { m.getJSONObject(it) }.filter { it.getString("kind") == "online-paraformer" }.all { has(ctx, it) }
    }.getOrDefault(false)

    /** 模型齐全就让主干加载。 */
    fun loadIfPresent(ctx: Context) {
        if (!present(ctx)) return
        val m = manifest(ctx).getJSONArray("models")
        val cfg = JSONObject().put("name", "paraformer-trilingual").put("threads", 2)
        for (i in 0 until m.length()) {
            val o = m.getJSONObject(i)
            if (!has(ctx, o)) continue
            val d = dir(ctx, o.getString("id"))
            val files = o.getJSONObject("files")
            when (o.getString("kind")) {
                "online-paraformer" -> {
                    cfg.put("encoder", File(d, files.getString("encoder")).absolutePath)
                    cfg.put("decoder", File(d, files.getString("decoder")).absolutePath)
                    cfg.put("tokens", File(d, files.getString("tokens")).absolutePath)
                }
                "speaker-embedding" -> cfg.put("speakerModel", File(d, files.getString("model")).absolutePath)
                "speaker-segmentation" -> cfg.put("segmentationModel", File(d, files.getString("model")).absolutePath) // DA-30
            }
        }
        Core.send("asr.load", cfg)
    }

    fun download(ctx: Context, mirror: String?) {
        if (state.value.downloading) return
        state.value = State(true, "准备下载……")
        thread(name = "bei-model-dl") {
            try {
                val man = manifest(ctx)
                val mirrors = buildList {
                    if (!mirror.isNullOrBlank()) add(mirror)
                    val arr = man.getJSONArray("mirrors")
                    for (i in 0 until arr.length()) add(arr.getString(i))
                }.distinct()
                val models = man.getJSONArray("models")
                for (i in 0 until models.length()) {
                    val o = models.getJSONObject(i)
                    val d = dir(ctx, o.getString("id")).apply { mkdirs() }
                    val files = o.getJSONObject("files")
                    for (k in files.keys()) {
                        val name = files.getString(k)
                        val out = File(d, name)
                        if (out.length() > 0) continue
                        val urls = if (o.has("url")) listOf(o.getString("url"))
                        else mirrors.map { "$it/${o.getString("repo")}/resolve/main/$name" }
                        var ok = false
                        for (u in urls) {
                            if (fetch(u, out, "${o.getString("name")}：$name")) { ok = true; break }
                        }
                        if (!ok) throw IllegalStateException("下载失败：$name")
                    }
                }
                state.value = State(false, "下载完成")
                loadIfPresent(ctx)
            } catch (e: Exception) {
                state.value = State(false, "", e.message ?: "下载失败")
            }
        }
    }

    private fun fetch(url: String, out: File, label: String): Boolean = runCatching {
        val tmp = File(out.parentFile, out.name + ".part")
        var conn = URL(url).openConnection() as HttpURLConnection
        conn.instanceFollowRedirects = true
        conn.connectTimeout = 15000
        conn.readTimeout = 60000
        var code = conn.responseCode
        var hops = 0
        while (code in 300..399 && hops++ < 5) {
            val loc = conn.getHeaderField("Location") ?: break
            conn.disconnect()
            conn = URL(URL(url), loc).openConnection() as HttpURLConnection
            code = conn.responseCode
        }
        if (code !in 200..299) return false
        val total = conn.contentLengthLong
        conn.inputStream.use { input ->
            tmp.outputStream().use { o ->
                val buf = ByteArray(256 * 1024)
                var done = 0L
                while (true) {
                    val n = input.read(buf)
                    if (n < 0) break
                    o.write(buf, 0, n)
                    done += n
                    val pct = if (total > 0) " ${done * 100 / total}%" else " ${done / 1048576} MB"
                    state.value = State(true, "$label$pct")
                }
            }
        }
        tmp.renameTo(out)
    }.getOrDefault(false)
}
