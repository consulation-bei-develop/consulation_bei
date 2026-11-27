package com.consulationbei.app.ui

import android.Manifest
import androidx.compose.animation.core.tween
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.rememberInfiniteTransition
import kotlinx.coroutines.withTimeoutOrNull
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.foundation.gestures.waitForUpOrCancellation
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.ui.input.pointer.pointerInput
import android.content.pm.PackageManager
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.MoreVert
import androidx.compose.material.icons.filled.Search
import androidx.compose.material.icons.filled.Send
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.core.content.ContextCompat
import androidx.core.content.FileProvider
import com.consulationbei.app.core.Core
import com.consulationbei.app.core.Snap
import com.consulationbei.app.platform.Images
import com.consulationbei.app.platform.RecordingService
import com.consulationbei.app.ui.theme.Tokens
import io.github.alexzhirkevich.cupertino.CupertinoIcon
import io.github.alexzhirkevich.cupertino.CupertinoSwitch
import io.github.alexzhirkevich.cupertino.theme.CupertinoTheme
import kotlinx.coroutines.delay
import org.json.JSONObject
import java.io.File
import kotlin.concurrent.thread

/** 主界面工作台（UI-2 ~ UI-74）。状态全部来自主干快照；这里只保存“当前打开了哪个面板”这类界面状态。 */
@Composable
fun Workbench() {
    val snap by Core.snapshot.collectAsState()
    val ctx = LocalContext.current
    var view by remember { mutableStateOf("transcript") } // transcript | emr（UI-49）
    var searchOpen by remember { mutableStateOf(false) }
    var searchResult by remember { mutableStateOf<JSONObject?>(null) }
    var showResult by remember { mutableStateOf(false) }
    var menu by remember { mutableStateOf<String?>(null) } // ⋯ 菜单中的页面
    var dialog by remember { mutableStateOf<String?>(null) }
    var toast by remember { mutableStateOf<Pair<String, Boolean>?>(null) }
    var focusSection by remember { mutableStateOf("") }
    var pendingRecording by remember { mutableStateOf(false) }

    LaunchedEffect(Unit) {
        Core.toasts.collect { t ->
            toast = t.text to t.undo
            delay(Tokens.motionToastMs.toLong())
            if (toast?.first == t.text) toast = null
        }
    }
    val s = snap
    if (s == null) {
        Box(Modifier.fillMaxSize().background(Tokens.background), contentAlignment = Alignment.Center) {
            Txt(Core.initError?.let { "启动失败：$it" } ?: "正在启动……", color = Tokens.secondaryLabel)
        }
        return
    }
    // 录音开着、且当前病患还没做录音知情提示时，弹出提示（RE-6、UI-10）
    LaunchedEffect(s.needsNotice) { if (s.needsNotice) dialog = "recNotice" } // RE-22：只在第一次弹
    // RE-21：录音不自动关。主干记着“录音开着”，App 重开或进程被系统重启后自动接着录
    LaunchedEffect(s.recordingOn) {
        if (s.recordingOn && ContextCompat.checkSelfPermission(ctx, Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED)
            RecordingService.start(ctx)
    }

    val micPerm = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { ok ->
        if (ok && pendingRecording) {
            Core.send("recording.set", "on" to true)
            RecordingService.start(ctx)
        }
        pendingRecording = false
    }
    fun toggleRecording() {
        if (s.recordingOn) {
            Core.send("recording.set", "on" to false)
            RecordingService.stop(ctx)
        } else if (ContextCompat.checkSelfPermission(ctx, Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED) {
            Core.send("recording.set", "on" to true)
            RecordingService.start(ctx)
            askBatteryOnce(ctx)
        } else {
            pendingRecording = true
            micPerm.launch(Manifest.permission.RECORD_AUDIO)
        }
    }

    Box(Modifier.fillMaxSize().background(Tokens.background)) {
        Column(Modifier.fillMaxSize().statusBarsPadding().navigationBarsPadding().imePadding()) {
            // 第一行：左 AI 开关，右 ⋯（UI-3、UI-5、UI-12）
            Row(Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 6.dp), verticalAlignment = Alignment.CenterVertically) {
                CupertinoSwitch(checked = s.aiEnabled, onCheckedChange = { on ->
                    if (on) dialog = "aiWarning" else Core.send("mode.setAi", "on" to false)
                })
                Spacer(Modifier.width(8.dp))
                val modeText = when (s.modeState) { "ai" -> "AI 赋能"; "degraded" -> "AI 暂不可用"; else -> "基础模式" }
                Txt(modeText, bold = true, color = if (s.modeState == "ai") Tokens.accentAi else Tokens.label)
                if (s.busy.isNotEmpty() && s.aiActive) Txt("  · AI 处理中", size = 13, color = Tokens.secondaryLabel)
                if (s.recordingOn) { Spacer(Modifier.width(10.dp)); RecordingDot(s) }
                Spacer(Modifier.weight(1f))
                Txt(s.title, size = 14, bold = true, color = Tokens.secondaryLabel) // UI-16、UI-77
                Box(Modifier.size(44.dp).clickable { menu = "root" }, contentAlignment = Alignment.Center) {
                    CupertinoIcon(Icons.Default.MoreVert, contentDescription = "更多")
                }
            }
            // 顶栏：四个按钮 / 搜索框（UI-6 ~ UI-11、QS-2）
            if (searchOpen) {
                SearchBar(onSubmit = { q ->
                    Core.send("search.build", "q" to q) { r -> if (r.optBoolean("ok")) { searchResult = r; showResult = true } }
                }, onClose = { searchOpen = false; showResult = false })
            } else {
                Row(Modifier.fillMaxWidth().padding(horizontal = 12.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    BigButton("不保存并新建病患", Tokens.newDiscard, Modifier.weight(1f)) { dialog = "discard" }
                    BigButton("保存并新建病患", Tokens.newSave, Modifier.weight(1f)) {
                        Core.send("encounter.new", "save" to true); view = "transcript"
                    }
                    RecordButton(s, Modifier.weight(1f), onClick = { toggleRecording() }, onLong = {
                        Core.send("mark.add") // UI-63：长按 = 标记此刻
                        Core.toasts.tryEmit(com.consulationbei.app.core.Toast("已标记此刻"))
                    })
                    Box(
                        Modifier.weight(0.7f).height(Tokens.layoutTopButtonMinHeight.dp)
                            .background(Tokens.surface, RoundedCornerShape(Tokens.radiusButton.dp))
                            .clickable { searchOpen = true; if (searchResult != null) showResult = true },
                        contentAlignment = Alignment.Center,
                    ) { CupertinoIcon(Icons.Default.Search, contentDescription = "快捷搜索") }
                }
            }
            Banners(s, onRetry = { Core.send("mode.retry") })
            // 内容区
            Box(Modifier.weight(1f).fillMaxWidth().padding(top = 6.dp)) {
                when {
                    searchOpen && showResult && searchResult != null -> SearchPane(searchResult!!)
                    view == "emr" -> EmrWorkbench(s, onFocus = { focusSection = it }, focusSection = focusSection)
                    else -> TranscriptAndBubbles(s)
                }
                // 悬浮切换按钮（UI-28 调整、UI-49）
                if (!(searchOpen && showResult)) {
                    Box(Modifier.align(Alignment.BottomEnd).padding(12.dp)) {
                        BigButton(if (view == "emr") "切换到转录工作台" else "切换到病历工作台", CupertinoTheme.colorScheme.accent) {
                            if (view == "emr") view = "transcript" else { view = "emr"; Core.send("emr.open") }
                        }
                    }
                }
            }
            InputBar(s, focusSection = if (view == "emr") focusSection else "")
        }
        toast?.let { (text, undo) ->
            Row(
                Modifier.align(Alignment.BottomCenter).padding(bottom = 90.dp, start = 16.dp, end = 16.dp)
                    .background(Color(0xE61C1C1E), RoundedCornerShape(14.dp)).padding(horizontal = 14.dp, vertical = 10.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Txt(text, color = Color.White, size = 14, modifier = Modifier.weight(1f, fill = false))
                if (undo) SmallButton("撤销", tinted = false, color = Color(0xFF64D2FF)) { Core.send("split.undo"); toast = null }
            }
        }
    }

    when (dialog) {
        "aiWarning" -> AiWarningDialog(onCancel = { dialog = null }) { target ->
            Core.send("mode.setAi", JSONObject().put("on", true).put("acknowledged", true).put("noticeTarget", target))
            dialog = null
        }
        "recNotice" -> RecordingNoticeDialog(onDismiss = { dialog = null }) { target ->
            Core.send("notice.record", JSONObject().put("kind", "recording").put("target", target)); dialog = null
        }
        "discard" -> ConfirmDialog(
            "不保存并新建病患？",
            "当前病患的病历草稿、气泡和图片会被丢弃。录音和原始转写照常封存进证据库（UI-8）。",
            "丢弃并新建", onCancel = { dialog = null },
        ) { Core.send("encounter.new", "save" to false); view = "transcript"; dialog = null }
    }
    menu?.let { m -> MenuFrame(onClose = { menu = null }) { ManageMenu(m, s, onNavigate = { menu = it }, onClose = { menu = null }) } }
}

@Composable
private fun RecordingDot(s: Snap) {
    var now by remember { mutableLongStateOf(System.currentTimeMillis()) }
    LaunchedEffect(s.recordingOn) { while (s.recordingOn) { delay(1000); now = System.currentTimeMillis() } }
    val sec = ((now - s.recordingSince) / 1000).coerceAtLeast(0)
    Box(Modifier.size(10.dp).background(Tokens.recording, CircleShape))
    Spacer(Modifier.width(4.dp))
    Txt("%02d:%02d".format(sec / 60, sec % 60), size = 13, color = Tokens.recording)
}

@Composable
private fun RecordButton(s: Snap, modifier: Modifier, onClick: () -> Unit, onLong: () -> Unit) {
    Box(
        modifier.height(Tokens.layoutTopButtonMinHeight.dp)
            .background(if (s.recordingOn) Tokens.recording else Tokens.surface, RoundedCornerShape(Tokens.radiusButton.dp))
            .combinedClickable(onClick = onClick, onLongClick = onLong),
        contentAlignment = Alignment.Center,
    ) {
        Txt(if (s.recordingOn) "● 录音中" else "○ 录音", bold = true, size = 14, color = if (s.recordingOn) Color.White else Tokens.label)
    }
}

/** QS-2、QS-3：搜索框盖住整个顶栏，最右侧 ✕，回车搜索。 */
@Composable
private fun SearchBar(onSubmit: (String) -> Unit, onClose: () -> Unit) {
    var q by remember { mutableStateOf("") }
    val focus = remember { FocusRequester() }
    LaunchedEffect(Unit) { focus.requestFocus() }
    Row(
        Modifier.fillMaxWidth().padding(horizontal = 12.dp).height(Tokens.layoutTopButtonMinHeight.dp)
            .background(Tokens.surface, RoundedCornerShape(Tokens.radiusButton.dp)).padding(horizontal = 10.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        CupertinoIcon(Icons.Default.Search, contentDescription = null, tint = Tokens.secondaryLabel)
        Spacer(Modifier.width(8.dp))
        Box(Modifier.weight(1f)) {
            if (q.isEmpty()) Txt("输入关键词，回车搜索（请勿输入患者姓名等身份信息）", size = 14, color = Tokens.secondaryLabel, maxLines = 1)
            BasicTextField(
                q, { q = it }, Modifier.fillMaxWidth().focusRequester(focus), singleLine = true,
                textStyle = TextStyle(fontSize = 16.sp, color = Tokens.label), cursorBrush = SolidColor(Tokens.accent),
                keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search),
                keyboardActions = KeyboardActions(onSearch = { if (q.isNotBlank()) onSubmit(q.trim()) }),
            )
        }
        Box(Modifier.size(44.dp).clickable(onClick = onClose), contentAlignment = Alignment.Center) {
            CupertinoIcon(Icons.Default.Close, contentDescription = "收起搜索")
        }
    }
}

/** 危险信号横幅（UI-66）、模式状态（UI-74 第 5 条）、分病患建议（UI-59、PS-3）、识别未就绪提示。 */
@Composable
private fun Banners(s: Snap, onRetry: () -> Unit) {
    Column(Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 4.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
        // RE-24：录音开着却断流——醒目红条，直到恢复
        if (s.recordingOn && !s.recordingHealthy) Row(
            Modifier.fillMaxWidth().background(Tokens.recording, RoundedCornerShape(10.dp)).padding(10.dp),
        ) { Txt("⚠ 录音中断，正在自动恢复。录音开关仍开着；中断时段会在时间线上标出。", color = Color.White, bold = true) }
        if (s.recordingGaps > 0) Txt("本病患录音中断过 ${s.recordingGaps} 次（时间线上有标记）", size = 13, color = Tokens.danger)
        if (s.asrGaps > 0) Txt("有 ${s.asrGaps} 段音频没来得及转写（录音原件完好）", size = 13, color = Tokens.danger)
        s.redFlags.forEachIndexed { i, f ->
            if (!f.ack) Row(
                Modifier.fillMaxWidth().background(if (s.aiActive) Tokens.danger else Tokens.greyed, RoundedCornerShape(10.dp)).padding(10.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Txt("⚠ ${f.text}", color = Color.White, bold = true, modifier = Modifier.weight(1f))
                SmallButton("已知悉", tinted = false, color = Color.White) { Core.send("redflag.ack", "index" to i) }
            }
        }
        if (s.redFlags.any { it.ack }) Txt("● 危险信号 ${s.redFlags.count { it.ack }} 条已知悉", size = 12, color = Tokens.danger)
        if (s.modeState == "degraded") Row(verticalAlignment = Alignment.CenterVertically) {
            Txt("AI 暂不可用：已有 AI 内容保留并灰显，网络恢复后点重试。", size = 13, color = Tokens.secondaryLabel, modifier = Modifier.weight(1f))
            SmallButton("重试", onClick = onRetry)
        }
        if (s.aiEnabled && !s.apiConfigured) Txt("还没有配置 AI 服务：⋯ → API", size = 13, color = Tokens.danger)
        if (s.recordingOn && !s.asrReady) Txt("语音识别未就绪（⋯ → 本地缓存 下载识别模型）。录音照常保存。", size = 13, color = Tokens.secondaryLabel)
        s.splitSuggestion?.let { sug ->
            Row(Modifier.fillMaxWidth().background(Tokens.surface, RoundedCornerShape(10.dp)).padding(10.dp), verticalAlignment = Alignment.CenterVertically) {
                val back = sug.optString("decision") == "back"
                Txt(if (back) "这段对话像是回到了病患 #${sug.optInt("targetSeq")}，并回去？" else "是否从这一句开始算新病患？",
                    size = 14, modifier = Modifier.weight(1f))
                SmallButton(if (back) "并回" else "切分") { Core.send("split.accept") }
                SmallButton("不用", tinted = false) { Core.send("split.dismiss") }
            }
        }
    }
}

/** 底栏（UI-82、UI-64）：基础模式不能打字；AI 可用时输入当指令，一个词由 AI 收成关键词。图片按钮始终可用。 */
@Composable
private fun InputBar(s: Snap, focusSection: String) {
    val ctx = LocalContext.current
    var text by remember { mutableStateOf("") }
    var pick by remember { mutableStateOf(false) }
    var camFile by remember { mutableStateOf<File?>(null) }
    val camera = rememberLauncherForActivityResult(ActivityResultContracts.TakePicture()) { ok ->
        val f = camFile
        if (ok && f != null) thread {
            val small = Images.importUri(ctx, android.net.Uri.fromFile(f)) ?: f
            if (small != f) f.delete()
            Core.send("image.add", JSONObject().put("path", small.absolutePath).put("source", "camera"))
        }
    }
    val gallery = rememberLauncherForActivityResult(ActivityResultContracts.PickVisualMedia()) { uri ->
        if (uri != null) thread {
            Images.importUri(ctx, uri)?.let { Core.send("image.add", JSONObject().put("path", it.absolutePath).put("source", "gallery")) }
        }
    }
    val canType = s.aiActive && s.apiHasKey
    val hint = when {
        canType -> "指挥AI工作"
        s.aiEnabled && !s.apiHasKey && s.modeState != "degraded" -> "先配置 API"
        else -> "开启 AI 赋能后可用"
    }
    // UI-83：长按输入框或发送键直接说话，松开发送，上滑取消
    var voice by remember { mutableStateOf(false) }
    var voiceCancel by remember { mutableStateOf(false) }
    var voiceToken by remember { mutableStateOf(0) }
    fun voiceStart() {
        if (!canType) { Core.toasts.tryEmit(com.consulationbei.app.core.Toast(hint)); return }
        if (ContextCompat.checkSelfPermission(ctx, Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            Core.toasts.tryEmit(com.consulationbei.app.core.Toast("需要麦克风权限才能语音输入")); return
        }
        val token = voiceToken + 1
        voiceToken = token
        voice = true
        voiceCancel = false
        Core.send("voice.begin") { r ->
            if (!r.optBoolean("ok")) voice = false
            else if (r.optBoolean("needCapture") && voice && voiceToken == token) com.consulationbei.app.platform.VoiceCapture.start()
        }
    }
    fun voiceStop() {
        if (!voice) return
        voice = false
        com.consulationbei.app.platform.VoiceCapture.stop()
        Core.send("voice.end", JSONObject().put("cancel", voiceCancel))
    }
    val density = androidx.compose.ui.platform.LocalDensity.current
    val voiceGesture = Modifier.pointerInput(canType) {
        awaitEachGesture {
            val down = awaitFirstDown(requireUnconsumed = false, pass = PointerEventPass.Initial)
            val up = withTimeoutOrNull(viewConfiguration.longPressTimeoutMillis) { waitForUpOrCancellation(PointerEventPass.Initial) }
            if (up != null) return@awaitEachGesture
            voiceStart()
            val limit = with(density) { 80.dp.toPx() }
            while (true) {
                val ev = awaitPointerEvent(PointerEventPass.Initial)
                val ch = ev.changes.firstOrNull { it.id == down.id } ?: break
                ch.consume()
                voiceCancel = down.position.y - ch.position.y > limit
                if (!ch.pressed) break
            }
            voiceStop()
        }
    }
    fun submit() {
        val t = text.trim()
        if (!canType || t.isEmpty()) return
        Core.send("input.submit", JSONObject().put("text", t).put("focusSection", focusSection))
        text = ""
    }
    Column(Modifier.fillMaxWidth().background(Tokens.surface)) {
        AnimatedVisibility(pick) {
            Row(Modifier.fillMaxWidth().padding(8.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                SmallButton("拍照") {
                    pick = false
                    val f = Images.newCameraFile(ctx); camFile = f
                    camera.launch(FileProvider.getUriForFile(ctx, "${ctx.packageName}.files", f))
                }
                SmallButton("从相册选") { pick = false; gallery.launch(PickVisualMediaRequest(ActivityResultContracts.PickVisualMedia.ImageOnly)) }
            }
        }
        AnimatedVisibility(voice) {
            val wave by rememberInfiniteTransition(label = "wave").animateFloat(0f, 1f, infiniteRepeatable(tween(900), RepeatMode.Reverse), label = "w")
            Column(Modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 6.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                Row(horizontalArrangement = Arrangement.spacedBy(3.dp), verticalAlignment = Alignment.CenterVertically, modifier = Modifier.height(36.dp)) {
                    repeat(24) { k ->
                        val h = 6f + 26f * kotlin.math.abs(kotlin.math.sin(k * 0.7f + wave * 3.1f))
                        Box(Modifier.width(4.dp).height(h.dp).background(if (voiceCancel) Tokens.danger else Tokens.accentAi, RoundedCornerShape(2.dp)))
                    }
                }
                Txt(if (voiceCancel) "松开取消" else "松开发送，上滑取消", size = 13, color = if (voiceCancel) Tokens.danger else Tokens.secondaryLabel)
            }
        }
        val last = s.instructions.lastOrNull()
        val writing = s.writing["instruction"]
        if (writing?.state == "started" || writing?.state == "timeout" || (writing?.state == "failed" && last?.reply.isNullOrEmpty())) {
            WritingOpening(writing, Modifier.padding(horizontal = 12.dp, vertical = 4.dp))
        } else if (last != null && last.status != "keyword" && last.reply.isNotEmpty() || last?.status == "pending")
            Txt(if (last.status == "pending") "AI 判断中：${last.text}" else "AI：${last.reply}", size = 13,
                color = Tokens.secondaryLabel, modifier = Modifier.padding(horizontal = 12.dp, vertical = 4.dp), maxLines = 3)
        Row(Modifier.fillMaxWidth().padding(8.dp), verticalAlignment = Alignment.CenterVertically) {
            SmallButton("图片", tinted = false) { pick = !pick }
            Box(
                Modifier.weight(1f).then(voiceGesture)
                    .background(if (voice) Tokens.accentAi else Tokens.background, RoundedCornerShape(18.dp)).padding(horizontal = 12.dp, vertical = 10.dp),
            ) {
                if (voice) Txt(if (voiceCancel) "松开 取消" else "松开 发送", size = 15, bold = true, color = Color.White, maxLines = 1,
                    modifier = Modifier.align(Alignment.Center))
                else if (text.isEmpty()) Row(verticalAlignment = Alignment.CenterVertically) {
                    Txt(hint, size = 15, color = Tokens.secondaryLabel, maxLines = 1)
                    if (canType) Txt("按住向AI口述指令", size = 13, color = Tokens.secondaryLabel, maxLines = 1,
                        modifier = Modifier.padding(start = 8.dp))
                }
                BasicTextField(
                    text, { if (canType) text = it }, Modifier.fillMaxWidth(), enabled = canType, singleLine = true,
                    textStyle = TextStyle(fontSize = 16.sp, color = if (canType) Tokens.label else Tokens.secondaryLabel),
                    cursorBrush = SolidColor(Tokens.accent),
                    keyboardOptions = KeyboardOptions(imeAction = ImeAction.Send), keyboardActions = KeyboardActions(onSend = { submit() }),
                )
            }
            Box(Modifier.size(44.dp).then(voiceGesture).clickable { submit() }, contentAlignment = Alignment.Center) {
                CupertinoIcon(Icons.Default.Send, contentDescription = "发送",
                    tint = if (canType) CupertinoTheme.colorScheme.accent else Tokens.secondaryLabel)
            }
        }
    }
}

/** RE-24：第一次开录音时请求一次“不受省电限制”，避免锁屏后被系统杀掉。 */
private fun askBatteryOnce(ctx: android.content.Context) {
    val prefs = ctx.getSharedPreferences("bei_app", android.content.Context.MODE_PRIVATE)
    if (prefs.getBoolean("batteryAsked", false)) return
    prefs.edit().putBoolean("batteryAsked", true).apply()
    val pm = ctx.getSystemService(android.os.PowerManager::class.java)
    if (pm.isIgnoringBatteryOptimizations(ctx.packageName)) return
    runCatching {
        ctx.startActivity(android.content.Intent(android.provider.Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS,
            android.net.Uri.parse("package:${ctx.packageName}")).addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK))
    }
}
