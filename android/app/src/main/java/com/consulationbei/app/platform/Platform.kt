package com.consulationbei.app.platform

import android.content.ContentValues
import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.media.MediaPlayer
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.provider.MediaStore
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import com.google.mlkit.vision.common.InputImage
import com.google.mlkit.vision.text.TextRecognition
import com.google.mlkit.vision.text.chinese.ChineseTextRecognizerOptions
import java.io.File
import java.security.KeyStore
import java.security.SecureRandom
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

/**
 * 数据库密钥（AR-57）：随机 32 字节，用 Android Keystore 里不可导出的 AES 密钥包裹后存本地。
 */
object DbKey {
    private const val ALIAS = "bei_db_wrap"
    private const val PREF = "bei_key"

    private fun wrapKey(): SecretKey {
        val ks = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
        (ks.getEntry(ALIAS, null) as? KeyStore.SecretKeyEntry)?.let { return it.secretKey }
        val gen = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore")
        gen.init(
            KeyGenParameterSpec.Builder(ALIAS, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                .setKeySize(256)
                .build(),
        )
        return gen.generateKey()
    }

    fun get(ctx: Context): String {
        val prefs = ctx.getSharedPreferences(PREF, Context.MODE_PRIVATE)
        val stored = prefs.getString("wrapped", null)
        val key = wrapKey()
        if (stored != null) {
            val raw = Base64.decode(stored, Base64.NO_WRAP)
            val c = Cipher.getInstance("AES/GCM/NoPadding")
            c.init(Cipher.DECRYPT_MODE, key, GCMParameterSpec(128, raw.copyOfRange(0, 12)))
            return c.doFinal(raw.copyOfRange(12, raw.size)).joinToString("") { "%02x".format(it) }
        }
        val db = ByteArray(32).also { SecureRandom().nextBytes(it) }
        val c = Cipher.getInstance("AES/GCM/NoPadding")
        c.init(Cipher.ENCRYPT_MODE, key)
        prefs.edit().putString("wrapped", Base64.encodeToString(c.iv + c.doFinal(db), Base64.NO_WRAP)).apply()
        return db.joinToString("") { "%02x".format(it) }
    }
}

/** 本地离线文字识别（PI-24、AR-61）：ML Kit 中文包，随 App 打包。 */
object Ocr {
    private val client by lazy { TextRecognition.getClient(ChineseTextRecognizerOptions.Builder().build()) }

    fun recognize(ctx: Context, file: File, done: (String) -> Unit) {
        val img = runCatching { InputImage.fromFilePath(ctx, Uri.fromFile(file)) }.getOrNull()
        if (img == null) {
            done("")
            return
        }
        client.process(img)
            .addOnSuccessListener { done(it.text) }
            .addOnFailureListener { done("") }
    }
}

/** 图片落盘：缩到长边 1600 像素以内、JPEG 85，存进私有目录 images/（随病患归档，UI-64）。 */
object Images {
    fun dir(ctx: Context) = File(ctx.filesDir, "images").apply { mkdirs() }

    fun importUri(ctx: Context, uri: Uri): File? = runCatching {
        val opts = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        ctx.contentResolver.openInputStream(uri)?.use { BitmapFactory.decodeStream(it, null, opts) }
        var sample = 1
        while (maxOf(opts.outWidth, opts.outHeight) / sample > 3200) sample *= 2
        val bmp = ctx.contentResolver.openInputStream(uri)?.use {
            BitmapFactory.decodeStream(it, null, BitmapFactory.Options().apply { inSampleSize = sample })
        } ?: return null
        val scale = 1600f / maxOf(bmp.width, bmp.height)
        val out = if (scale < 1f) Bitmap.createScaledBitmap(bmp, (bmp.width * scale).toInt(), (bmp.height * scale).toInt(), true) else bmp
        val f = File(dir(ctx), "img-${System.currentTimeMillis()}.jpg")
        f.outputStream().use { out.compress(Bitmap.CompressFormat.JPEG, 85, it) }
        f
    }.getOrNull()

    fun newCameraFile(ctx: Context) = File(dir(ctx), "cam-${System.currentTimeMillis()}.jpg")
}

/** “输出到电脑”复制页（CB-20）：写进手机的 Download/狈助手输出，电脑上经“文件传输”打开。 */
object Outbox {
    const val FOLDER = "狈助手输出"

    fun write(ctx: Context, base: String, html: String, text: String): String {
        if (Build.VERSION.SDK_INT >= 29) {
            for ((name, mime, data) in listOf(Triple("$base.html", "text/html", html), Triple("$base.txt", "text/plain", text))) {
                val v = ContentValues().apply {
                    put(MediaStore.Downloads.DISPLAY_NAME, name)
                    put(MediaStore.Downloads.MIME_TYPE, mime)
                    put(MediaStore.Downloads.RELATIVE_PATH, "${Environment.DIRECTORY_DOWNLOADS}/$FOLDER")
                }
                val uri = ctx.contentResolver.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, v) ?: continue
                ctx.contentResolver.openOutputStream(uri)?.use { it.write(data.toByteArray(Charsets.UTF_8)) }
            }
        } else {
            @Suppress("DEPRECATION")
            val dir = File(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS), FOLDER).apply { mkdirs() }
            File(dir, "$base.html").writeText(html, Charsets.UTF_8)
            File(dir, "$base.txt").writeText(text, Charsets.UTF_8)
        }
        return "${Environment.DIRECTORY_DOWNLOADS}/$FOLDER/$base.html"
    }
}

/** 电脑图像收件箱（CB-6）：医生在资源管理器里把图片复制进手机的 Pictures/狈助手收件箱。 */
object Inbox {
    const val FOLDER = "狈助手收件箱"

    fun ensureFolder(ctx: Context) {
        @Suppress("DEPRECATION")
        val dir = File(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_PICTURES), FOLDER)
        if (dir.exists() || dir.mkdirs()) return
        if (Build.VERSION.SDK_INT >= 29) {
            // 目录建不出来时放一张说明图，让文件夹在电脑上可见
            val v = ContentValues().apply {
                put(MediaStore.Images.Media.DISPLAY_NAME, "把图片复制到这里.png")
                put(MediaStore.Images.Media.MIME_TYPE, "image/png")
                put(MediaStore.Images.Media.RELATIVE_PATH, "${Environment.DIRECTORY_PICTURES}/$FOLDER")
            }
            val uri = ctx.contentResolver.insert(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, v) ?: return
            ctx.contentResolver.openOutputStream(uri)?.use {
                Bitmap.createBitmap(4, 4, Bitmap.Config.ARGB_8888).compress(Bitmap.CompressFormat.PNG, 100, it)
            }
        }
    }

    /** 返回还没导入过的新图片。 */
    fun newImages(ctx: Context): List<Uri> {
        val prefs = ctx.getSharedPreferences("bei_inbox", Context.MODE_PRIVATE)
        val since = prefs.getLong("lastAdded", System.currentTimeMillis() / 1000 - 600)
        val out = mutableListOf<Uri>()
        var maxAdded = since
        val proj = arrayOf(MediaStore.Images.Media._ID, MediaStore.Images.Media.DATE_ADDED, MediaStore.Images.Media.DISPLAY_NAME)
        val (sel, args) = if (Build.VERSION.SDK_INT >= 29)
            "${MediaStore.Images.Media.RELATIVE_PATH} LIKE ? AND ${MediaStore.Images.Media.DATE_ADDED} > ?" to arrayOf("%$FOLDER%", since.toString())
        else
            @Suppress("DEPRECATION")
            "${MediaStore.Images.Media.DATA} LIKE ? AND ${MediaStore.Images.Media.DATE_ADDED} > ?" to arrayOf("%/$FOLDER/%", since.toString())
        runCatching {
            ctx.contentResolver.query(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, proj, sel, args, null)?.use { c ->
                while (c.moveToNext()) {
                    if (c.getString(2) == "把图片复制到这里.png") continue
                    out += Uri.withAppendedPath(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, c.getLong(0).toString())
                    maxAdded = maxOf(maxAdded, c.getLong(1))
                }
            }
        }
        prefs.edit().putLong("lastAdded", maxAdded).apply()
        return out
    }
}

/** 单击转录只播这一句的原声（UI-47）；播完删除临时文件（RE-20）。 */
object Player {
    private var mp: MediaPlayer? = null
    var playingId: String? = null
        private set

    fun play(path: String, id: String, onDone: () -> Unit) {
        stop()
        val f = File(path)
        mp = MediaPlayer().apply {
            setDataSource(path)
            setOnCompletionListener { stop(); f.delete(); onDone() }
            prepare()
            start()
        }
        playingId = id
    }

    fun stop() {
        mp?.runCatching { stop(); release() }
        mp = null
        playingId = null
    }
}

/**
 * 录音存档（RE-25）：放在 Music/狈助手录音/日期/ 下，卸载 App 不会删除。
 * 文件是 WAV 容器，里面的音频用设备派生的密钥加密（别的设备、别的 App 解不开），元数据里带哈希链。
 */
object Archive {
    const val FOLDER = "狈助手录音"

    fun store(ctx: Context, tmpPath: String, name: String, day: String) {
        val src = File(tmpPath)
        if (!src.exists()) return
        runCatching {
            if (Build.VERSION.SDK_INT >= 29) {
                val v = ContentValues().apply {
                    put(MediaStore.Audio.Media.DISPLAY_NAME, name)
                    put(MediaStore.Audio.Media.MIME_TYPE, "audio/wav")
                    put(MediaStore.Audio.Media.RELATIVE_PATH, "${Environment.DIRECTORY_MUSIC}/$FOLDER/$day")
                    put(MediaStore.Audio.Media.IS_PENDING, 1)
                }
                val uri = ctx.contentResolver.insert(MediaStore.Audio.Media.EXTERNAL_CONTENT_URI, v) ?: return
                ctx.contentResolver.openOutputStream(uri)?.use { o -> src.inputStream().use { it.copyTo(o) } }
                ctx.contentResolver.update(uri, ContentValues().apply { put(MediaStore.Audio.Media.IS_PENDING, 0) }, null, null)
            } else {
                @Suppress("DEPRECATION")
                val dir = File(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_MUSIC), "$FOLDER/$day").apply { mkdirs() }
                src.copyTo(File(dir, name), overwrite = true)
            }
            src.delete()
        }
    }

    /** 删除重装后第一次启动：把公共目录里的旧存档复制出来交给主干校验、导入。返回复制出的目录。 */
    fun collect(ctx: Context): File? {
        val out = File(ctx.cacheDir, "archive-in").apply { deleteRecursively(); mkdirs() }
        var n = 0
        val proj = arrayOf(MediaStore.Audio.Media._ID, MediaStore.Audio.Media.DISPLAY_NAME)
        val (sel, args) = if (Build.VERSION.SDK_INT >= 29)
            "${MediaStore.Audio.Media.RELATIVE_PATH} LIKE ?" to arrayOf("%$FOLDER%")
        else
            @Suppress("DEPRECATION")
            "${MediaStore.Audio.Media.DATA} LIKE ?" to arrayOf("%/$FOLDER/%")
        runCatching {
            ctx.contentResolver.query(MediaStore.Audio.Media.EXTERNAL_CONTENT_URI, proj, sel, args, null)?.use { c ->
                while (c.moveToNext()) {
                    val uri = Uri.withAppendedPath(MediaStore.Audio.Media.EXTERNAL_CONTENT_URI, c.getLong(0).toString())
                    ctx.contentResolver.openInputStream(uri)?.use { i -> File(out, c.getString(1)).outputStream().use { i.copyTo(it) } }
                    n++
                }
            }
        }
        return if (n > 0) out else null
    }
}

/** UI-83：录音总开关关着时，长按底栏说话要临时开一次麦克风；录音开着时由录音服务送音频，这里不开。 */
object VoiceCapture {
    @Volatile private var running = false

    @android.annotation.SuppressLint("MissingPermission")
    fun start() {
        if (running) return
        running = true
        kotlin.concurrent.thread(name = "bei-voice") {
            val rate = 16000
            val min = android.media.AudioRecord.getMinBufferSize(rate, android.media.AudioFormat.CHANNEL_IN_MONO, android.media.AudioFormat.ENCODING_PCM_16BIT)
            val rec = runCatching {
                android.media.AudioRecord(android.media.MediaRecorder.AudioSource.VOICE_RECOGNITION, rate, android.media.AudioFormat.CHANNEL_IN_MONO,
                    android.media.AudioFormat.ENCODING_PCM_16BIT, maxOf(min, rate))
            }.getOrNull()
            if (rec == null || rec.state != android.media.AudioRecord.STATE_INITIALIZED) { rec?.release(); running = false; return@thread }
            val buf = ShortArray(rate / 10)
            runCatching { rec.startRecording() }
            while (running) {
                val n = rec.read(buf, 0, buf.size)
                if (n > 0) com.consulationbei.app.core.Core.feedAudio(buf, n) else if (n < 0) break
            }
            runCatching { rec.stop() }
            rec.release()
            running = false
        }
    }

    fun stop() { running = false }
}

