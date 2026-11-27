package com.consulationbei.app.platform

import android.Manifest
import android.annotation.SuppressLint
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.content.pm.ServiceInfo
import android.media.AudioFormat
import android.media.AudioRecord
import android.media.MediaRecorder
import android.media.audiofx.AutomaticGainControl
import android.media.audiofx.NoiseSuppressor
import android.os.Build
import android.os.IBinder
import android.os.PowerManager
import androidx.core.app.ServiceCompat
import androidx.core.content.ContextCompat
import com.consulationbei.app.MainActivity
import com.consulationbei.app.core.Core
import kotlin.concurrent.thread

/**
 * 前台服务录音（RE-2、AR-12）：一路麦克风 16 kHz 单声道 PCM，同时供存证和识别（RE-1、AR-58）。
 * 锁屏、切后台不中断；录音状态由主干维护，服务只负责采集。
 */
class RecordingService : Service() {
    @Volatile private var running = false
    private var wake: PowerManager.WakeLock? = null

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == ACTION_STOP) {
            running = false
            stopSelf()
            return START_NOT_STICKY
        }
        if (intent?.action == ACTION_RESTART) restartRequested = true
        startForegroundCompat()
        if (!running) start()
        return START_STICKY
    }

    private fun startForegroundCompat() {
        val nm = getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(NotificationChannel(CHANNEL, "录音", NotificationManager.IMPORTANCE_LOW))
        val open = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE)
        val n = Notification.Builder(this, CHANNEL)
            .setContentTitle("狈助手 正在录音")
            .setContentText("录音原件加密保存在本机")
            .setSmallIcon(android.R.drawable.ic_btn_speak_now)
            .setOngoing(true)
            .setContentIntent(open)
            .build()
        ServiceCompat.startForeground(this, 1, n, if (Build.VERSION.SDK_INT >= 30) ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE else 0)
    }

    @SuppressLint("MissingPermission", "WakelockTimeout")
    private fun start() {
        running = true
        if (wake == null) wake = getSystemService(PowerManager::class.java).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "bei:rec").apply { acquire() }
        thread(name = "bei-audio") {
            val rate = 16000
            val buf = ShortArray(rate / 10) // 100 ms 一块
            var failures = 0
            // RE-24：录音一旦开启就不因任何错误自己停下。采集失败（麦克风被占用、来电、权限被收回）就提醒并每秒重试。
            while (running) {
                if (ContextCompat.checkSelfPermission(this, Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
                    alert("缺少麦克风权限，录音无法进行。请到系统设置里允许麦克风。")
                    Thread.sleep(2000)
                    continue
                }
                val min = AudioRecord.getMinBufferSize(rate, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT)
                val rec = runCatching {
                    AudioRecord(MediaRecorder.AudioSource.VOICE_RECOGNITION, rate, AudioFormat.CHANNEL_IN_MONO,
                        AudioFormat.ENCODING_PCM_16BIT, maxOf(min, rate))
                }.getOrNull()
                if (rec == null || rec.state != AudioRecord.STATE_INITIALIZED) {
                    rec?.release()
                    failures++
                    alert("麦克风暂时打不开（可能被其他应用或通话占用），正在重试……")
                    Thread.sleep(1000)
                    continue
                }
                runCatching { rec.startRecording() }
                // DA-36：系统降噪/增益只作调试对比，默认关，避免和主干的音频前端叠两次
                val snap = Core.snapshot.value
                if (snap?.systemNs == true) runCatching { NoiseSuppressor.create(rec.audioSessionId)?.enabled = true }
                if (snap?.systemAgc == true) runCatching { AutomaticGainControl.create(rec.audioSessionId)?.enabled = true }
                if (failures > 0) { failures = 0; alert(null) }
                restartRequested = false
                while (running && !restartRequested) {
                    val n = rec.read(buf, 0, buf.size)
                    if (n > 0) Core.feedAudio(buf, n)
                    else if (n < 0) break // 采集出错：重建
                }
                runCatching { rec.stop() }
                rec.release()
            }
            wake?.release()
            wake = null
        }
    }

    @Volatile private var restartRequested = false

    /** 通知栏常驻提示；text 为空时恢复成普通的“正在录音”。 */
    private fun alert(text: String?) {
        val nm = getSystemService(NotificationManager::class.java)
        val open = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE)
        val b = Notification.Builder(this, CHANNEL).setSmallIcon(android.R.drawable.ic_btn_speak_now).setOngoing(true).setContentIntent(open)
        if (text == null) b.setContentTitle("狈助手 正在录音").setContentText("录音原件加密保存在本机")
        else {
            nm.createNotificationChannel(NotificationChannel(ALARM, "录音异常", NotificationManager.IMPORTANCE_HIGH))
            b.setChannelId(ALARM).setContentTitle("⚠ 录音中断").setContentText(text)
        }
        nm.notify(1, b.build())
    }

    override fun onTaskRemoved(rootIntent: Intent?) {
        // 划掉最近任务也不停录音（RE-21）
    }

    override fun onDestroy() {
        running = false
        super.onDestroy()
    }

    companion object {
        private const val CHANNEL = "bei_recording"
        private const val ACTION_STOP = "stop"
        private const val ACTION_RESTART = "restart"
        private const val ALARM = "bei_recording_alarm"

        fun start(ctx: Context) = ContextCompat.startForegroundService(ctx, Intent(ctx, RecordingService::class.java))
        fun stop(ctx: Context) = ctx.startService(Intent(ctx, RecordingService::class.java).setAction(ACTION_STOP))
        fun restart(ctx: Context) = runCatching {
            ContextCompat.startForegroundService(ctx, Intent(ctx, RecordingService::class.java).setAction(ACTION_RESTART))
        }
    }
}
