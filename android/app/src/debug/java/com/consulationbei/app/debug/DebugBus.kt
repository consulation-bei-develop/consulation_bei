package com.consulationbei.app.debug

import android.app.Application
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.graphics.PixelFormat
import android.os.Handler
import android.os.Looper
import android.os.StrictMode
import android.os.SystemClock
import android.provider.Settings
import android.view.Choreographer
import android.view.Gravity
import android.view.WindowManager
import android.widget.TextView
import com.consulationbei.app.core.Core
import org.json.JSONObject
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlin.concurrent.thread

/**
 * 调试包的卡顿度量（AR-67、AR-68）。只记耗时和帧数，不记转录或任何病人信息。
 * 正式包用 src/release 里的空实现。
 */
object DebugBus {
    @Volatile var perf = false
    @Volatile var hud = false
    private lateinit var app: Application
    private val main = Handler(Looper.getMainLooper())
    private var frames = 0
    private var jank = 0
    private var beat = 0L
    private var view: TextView? = null
    private var logging = false

    fun install(application: Application) {
        app = application
        StrictMode.setThreadPolicy(StrictMode.ThreadPolicy.Builder().detectAll().penaltyLog().build())
        StrictMode.setVmPolicy(StrictMode.VmPolicy.Builder().detectAll().penaltyLog().build())
        thread(name = "bei-watchdog", isDaemon = true) {
            while (true) {
                val seen = beat
                Thread.sleep(300)
                if (!perf || beat != seen || seen == 0L) continue
                val stack = Looper.getMainLooper().thread.stackTrace.joinToString(" | ") { it.toString() }.take(500)
                write(JSONObject().put("kind", "stall").put("stack", stack))
            }
        }
    }

    fun enablePerf(on: Boolean) {
        perf = on
        if (on) main.post { watchFrames() }
        if (on && !logging) {
            logging = true
            main.postDelayed({ flush() }, 2000)
        }
    }

    fun enableHud(on: Boolean) {
        hud = on
        main.post {
            if (!on) {
                view?.let { runCatching { wm().removeView(it) } }
                view = null
                return@post
            }
            if (!Settings.canDrawOverlays(app) || view != null) return@post
            val tv = TextView(app).apply {
                setBackgroundColor(0xCC000000.toInt())
                setTextColor(0xFFFFFFFF.toInt())
                textSize = 12f
                text = "狈助手调试"
            }
            val lp = WindowManager.LayoutParams(
                WindowManager.LayoutParams.WRAP_CONTENT, WindowManager.LayoutParams.WRAP_CONTENT,
                WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY,
                WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE, PixelFormat.TRANSLUCENT,
            )
            lp.gravity = Gravity.TOP or Gravity.END
            runCatching { wm().addView(tv, lp) }.onSuccess { view = tv }
        }
    }

    private fun wm() = app.getSystemService(WindowManager::class.java)

    private fun watchFrames() {
        Choreographer.getInstance().postFrameCallback(object : Choreographer.FrameCallback {
            var last = 0L
            override fun doFrame(t: Long) {
                beat = SystemClock.uptimeMillis()
                if (last != 0L) {
                    frames++
                    if ((t - last) / 1_000_000 > 32) jank++
                }
                last = t
                if (perf) Choreographer.getInstance().postFrameCallback(this)
            }
        })
    }

    private fun flush() {
        if (!perf) {
            logging = false
            return
        }
        val snap = Core.snapshot.value
        write(JSONObject()
            .put("kind", "frame")
            .put("frames", frames)
            .put("jank", jank)
            .put("view", if (snap == null) "" else "workbench")
            .put("recording", snap?.recordingOn == true)
            .put("ai", snap?.modeState ?: "")
            .put("backlogMs", snap?.asrBacklogMs ?: 0)
            .put("utterances", snap?.utterances?.size ?: 0))
        frames = 0
        jank = 0
        view?.text = "帧 ${snap?.utterances?.size ?: 0} 句  积压 ${snap?.asrBacklogMs ?: 0}ms"
        main.postDelayed({ flush() }, 2000)
    }

    private fun write(o: JSONObject) {
        runCatching {
            val dir = File(app.filesDir, "debug").apply { mkdirs() }
            val name = "perf-" + SimpleDateFormat("yyyyMMdd", Locale.US).format(Date()) + ".jsonl"
            File(dir, name).appendText(o.put("t", System.currentTimeMillis()).toString() + "\n")
        }
    }
}

class DebugReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        when (intent.getStringExtra("cmd")) {
            "hud" -> DebugBus.enableHud(intent.getStringExtra("value") != "off")
            "perf" -> DebugBus.enablePerf(intent.getStringExtra("value") != "off")
            "stress" -> Core.send("debug.stress", JSONObject().put("n", intent.getStringExtra("n")?.toIntOrNull() ?: 200))
            "inject" -> feedWav(intent.getStringExtra("path").orEmpty())
            "stats" -> Core.send("debug.stats") { Core.toasts.tryEmit(com.consulationbei.app.core.Toast(it.toString())) }
            "call", "peek" -> {
                val pending = goAsync()
                val method = if (intent.getStringExtra("cmd") == "peek") "debug.feedback" else intent.getStringExtra("method") ?: "debug.feedback"
                val raw = intent.getStringExtra("b64").orEmpty()
                thread(name = "bei-silent") {
                    val params = runCatching {
                        if (raw.isEmpty()) JSONObject()
                        else JSONObject(String(android.util.Base64.decode(raw, android.util.Base64.DEFAULT), Charsets.UTF_8))
                    }.getOrElse { JSONObject() }
                    val result = Core.call(method, params)
                    val state = if (method == "debug.feedback") result else Core.call("debug.feedback")
                    writeJson(context, "last.json", result)
                    writeJson(context, "state.json", state)
                    pending.resultCode = if (result.optBoolean("ok")) 1 else 0
                    pending.resultData = JSONObject().put("ok", result.optBoolean("ok")).put("method", method).toString()
                    pending.finish()
                }
            }
        }
    }

    private fun writeJson(context: Context, name: String, o: JSONObject) {
        runCatching {
            val dir = File(context.filesDir, "debug").apply { mkdirs() }
            File(dir, name).writeText(o.toString())
        }
    }

    private fun feedWav(path: String) {
        thread(name = "bei-inject") {
            val f = File(path)
            if (!f.isFile || f.length() <= 44) {
                Core.toasts.tryEmit(com.consulationbei.app.core.Toast("读不到音频"))
                return@thread
            }
            val bytes = f.readBytes()
            val n = (bytes.size - 44) / 2
            val pcm = ShortArray(n)
            for (i in 0 until n) {
                val o = 44 + i * 2
                pcm[i] = ((bytes[o].toInt() and 0xff) or (bytes[o + 1].toInt() shl 8)).toShort()
            }
            Core.send("recording.set", JSONObject().put("on", true))
            var i = 0
            while (i < pcm.size) {
                val take = minOf(1600, pcm.size - i)
                Core.feedAudio(pcm.copyOfRange(i, i + take), take)
                i += take
                Thread.sleep(100) // 按实时速度喂
            }
        }
    }
}
