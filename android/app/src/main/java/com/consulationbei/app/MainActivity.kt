package com.consulationbei.app

import android.Manifest
import android.app.Application
import android.database.ContentObserver
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.provider.MediaStore
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import com.consulationbei.app.core.Core
import com.consulationbei.app.debug.DebugBus
import com.consulationbei.app.platform.Archive
import com.consulationbei.app.platform.Images
import com.consulationbei.app.platform.Inbox
import com.consulationbei.app.platform.Models
import com.consulationbei.app.ui.Workbench
import com.consulationbei.app.ui.theme.BeiTheme
import org.json.JSONObject
import kotlin.concurrent.thread

class BeiApp : Application() {
    override fun onCreate() {
        super.onCreate()
        Core.init(this)
        DebugBus.install(this)
        thread { Models.loadIfPresent(this) }
    }
}

/** UI-1：打开 App 直接进入主界面工作台。 */
class MainActivity : ComponentActivity() {
    private val askPerms = registerForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) { importArchiveOnce() }
    private val inboxObserver = object : ContentObserver(Handler(Looper.getMainLooper())) {
        override fun onChange(selfChange: Boolean) = importInbox()
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        // UI-80：权限只在第一次启动时统一请求一次；已经拿到的不再请求（系统收回时由录音服务提醒）
        val prefs = getSharedPreferences("bei_app", MODE_PRIVATE)
        val perms = mutableListOf(Manifest.permission.RECORD_AUDIO)
        if (Build.VERSION.SDK_INT >= 33) perms += listOf(Manifest.permission.POST_NOTIFICATIONS, Manifest.permission.READ_MEDIA_IMAGES, Manifest.permission.READ_MEDIA_AUDIO)
        else perms += Manifest.permission.READ_EXTERNAL_STORAGE
        if (Build.VERSION.SDK_INT <= 28) perms += Manifest.permission.WRITE_EXTERNAL_STORAGE
        val missing = perms.filter { androidx.core.content.ContextCompat.checkSelfPermission(this, it) != android.content.pm.PackageManager.PERMISSION_GRANTED }
        if (missing.isNotEmpty() && !prefs.getBoolean("permsAsked", false)) {
            prefs.edit().putBoolean("permsAsked", true).apply()
            askPerms.launch(missing.toTypedArray())
        } else importArchiveOnce()
        thread { runCatching { Inbox.ensureFolder(this) } }
        contentResolver.registerContentObserver(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, true, inboxObserver)
        setContent {
            val snap by Core.snapshot.collectAsState()
            BeiTheme(ai = snap?.aiActive == true) { Workbench() }
        }
    }

    override fun onResume() {
        super.onResume()
        importInbox()
    }

    override fun onDestroy() {
        contentResolver.unregisterContentObserver(inboxObserver)
        super.onDestroy()
    }

    /** RE-25：删除重装后第一次启动时，从公共目录的存档恢复旧录音（覆盖安装时标记还在，不会重复导入）。 */
    private fun importArchiveOnce() {
        val prefs = getSharedPreferences("bei_app", MODE_PRIVATE)
        if (prefs.getBoolean("archiveChecked", false)) return
        thread {
            val dir = Archive.collect(this)
            prefs.edit().putBoolean("archiveChecked", true).apply()
            if (dir != null) Core.send("evidence.import", JSONObject().put("dir", dir.absolutePath)) { r ->
                val n = r.optInt("imported")
                if (n > 0) Core.toasts.tryEmit(com.consulationbei.app.core.Toast("已恢复重装前的录音 $n 段（${r.optJSONObject("archive")?.optLong("seconds")?.div(60) ?: 0} 分钟）"))
                dir.deleteRecursively()
            }
        }
    }

    /** CB-6、CB-24：电脑复制进收件箱的图片 3 秒内出现在手机上，归入当前病患。 */
    private fun importInbox() {
        thread {
            for (uri in runCatching { Inbox.newImages(this) }.getOrDefault(emptyList())) {
                val f = Images.importUri(this, uri) ?: continue
                Core.send("image.add", JSONObject().put("path", f.absolutePath).put("source", "inbox"))
            }
        }
    }
}
