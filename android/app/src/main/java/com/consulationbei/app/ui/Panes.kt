package com.consulationbei.app.ui

import android.annotation.SuppressLint
import android.graphics.BitmapFactory
import android.webkit.WebView
import android.webkit.WebViewClient
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.ui.text.TextStyle
import kotlinx.coroutines.launch
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontStyle
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import com.consulationbei.app.core.Bubble
import com.consulationbei.app.core.Core
import com.consulationbei.app.core.Snap
import com.consulationbei.app.core.Utterance
import com.consulationbei.app.platform.Player
import com.consulationbei.app.ui.theme.Tokens
import com.consulationbei.app.ui.theme.greenColor
import com.consulationbei.app.ui.theme.orangeColor
import com.consulationbei.app.ui.theme.roleColor
import io.github.alexzhirkevich.cupertino.CupertinoText
import org.json.JSONObject
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/** UI-17、UI-43：左侧转录区 + 右侧关键词气泡区；基础模式下没有气泡时转录区占满宽度。 */
@Composable
fun TranscriptAndBubbles(s: Snap) {
    val showBubbles = s.aiActive || s.bubbles.isNotEmpty()
    var followFor by remember { mutableStateOf<String?>(null) }
    // UI-75：手指在哪一栏，哪一栏适当放大（默认 6:4，操作气泡时约 4.5:5.5，操作转录时约 7:3）
    var focus by remember { mutableStateOf("") }
    val tw by androidx.compose.animation.core.animateFloatAsState(
        when (focus) { "bubbles" -> 4.5f; "transcript" -> 7f; else -> Tokens.layoutTranscriptWeight.toFloat() },
        tween(Tokens.motionColorFadeMs), label = "tw",
    )
    Row(Modifier.fillMaxSize().padding(horizontal = 8.dp)) {
        TranscriptPane(s, Modifier.weight(tw).fillMaxHeight().onTouch { focus = "transcript" })
        if (showBubbles) {
            Spacer(Modifier.width(8.dp))
            Box(Modifier.weight(10f - tw).fillMaxHeight().onTouch { focus = "bubbles" }) {
                BubblePane(s, onOrange = { id -> followFor = id; Core.send("bubble.followups", "id" to id) })
                followFor?.let { id -> FollowupPanel(s, id, onClose = { followFor = null }) }
            }
        }
    }
}

// ---------------------------------------------------------------- 转录区
@Composable
fun TranscriptPane(s: Snap, modifier: Modifier) {
    val partial by Core.partial.collectAsState()
    val list = rememberLazyListState()
    val scope = rememberCoroutineScope()
    var menuFor by remember { mutableStateOf<Utterance?>(null) }
    var linkPicker by remember { mutableStateOf(false) }
    val atBottom by remember { derivedStateOf { list.layoutInfo.visibleItemsInfo.lastOrNull()?.index ?: 0 >= list.layoutInfo.totalItemsCount - 2 } }
    // UI-18：新内容自动滚到底；医生往上翻时暂停，显示“回到最新”
    LaunchedEffect(s.utterances.size, partial) { if (atBottom && s.utterances.isNotEmpty()) list.scrollToItem(s.utterances.size + 1) }
    Box(modifier.background(Tokens.surface, RoundedCornerShape(Tokens.radiusCard.dp))) {
        LazyColumn(state = list, modifier = Modifier.fillMaxSize().padding(8.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            item {
                // UI-45：时间线顶端“+”关联之前的问诊（既往史）
                Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.horizontalScroll(rememberScrollState())) {
                    SmallButton("＋ 关联问诊") { linkPicker = true }
                    s.links.forEach { l ->
                        Spacer(Modifier.width(6.dp))
                        Tag("#${l.seq} ${l.chief.ifEmpty { "未填主诉" }}", Tokens.accent, Modifier.clickable { Core.send("link.remove", "id" to l.id) })
                    }
                }
            }
            items(s.utterances, key = { it.id }) { u -> UtteranceRow(s, u, onLong = { menuFor = u }) }
            item { if (partial.isNotEmpty()) CupertinoText(partial, color = Tokens.greyed, fontSize = 15.sp, fontStyle = FontStyle.Italic) }
        }
        if (!atBottom && s.utterances.size > 5) Box(Modifier.align(Alignment.BottomCenter).padding(8.dp)) {
            SmallButton("回到最新") { scope.launch { list.scrollToItem(s.utterances.size + 1) } }
        }
        if (s.utterances.isEmpty() && partial.isEmpty()) Txt(
            if (s.recordingOn) "正在听……" else "打开“录音”开始转录",
            color = Tokens.secondaryLabel, modifier = Modifier.align(Alignment.Center),
        )
    }
    menuFor?.let { u -> UtteranceMenu(s, u) { menuFor = null } }
    if (linkPicker) LinkPicker(onClose = { linkPicker = false })
}

private val timeFmt = SimpleDateFormat("HH:mm:ss", Locale.CHINA)

@Composable
private fun UtteranceRow(s: Snap, u: Utterance, onLong: () -> Unit) {
    val ctx = LocalContext.current
    var playing by remember { mutableStateOf(false) }
    when (u.kind) {
        "mark" -> Row(verticalAlignment = Alignment.CenterVertically) {
            Tag("⚑ 标记 ${timeFmt.format(Date(u.start))}", Tokens.danger)
        }
        "image" -> ImageRow(s, u)
        else -> {
            val bg by animateColorAsState(if (playing) Tokens.accent.copy(alpha = 0.10f) else Color.Transparent, label = "play")
            Row(
                Modifier.fillMaxWidth().background(bg, RoundedCornerShape(8.dp)).combinedClickable(
                    // UI-47：单击只播这一句的原声
                    onClick = {
                        // 拆开的段只播这一段（DA-30）
                        val p = org.json.JSONObject().put("utteranceId", u.uid)
                        if (u.part) p.put("from", u.start).put("to", u.end)
                        Core.send("audio.clip", p) { r ->
                            if (r.optBoolean("ok")) runCatching {
                                playing = true
                                Player.play(r.getString("path"), u.id) { playing = false }
                            }.onFailure { playing = false }
                        }
                    },
                    onLongClick = onLong,
                ).padding(4.dp),
            ) {
                // DA-29：基础模式没有角色标识，整行给文字
                if (u.label.isNotEmpty()) {
                    val color = roleColor(u.label, u.speaker)
                    Tag(u.label, if (u.labelGrey) Tokens.greyed else color, Modifier.width(54.dp))
                    Spacer(Modifier.width(6.dp))
                }
                val text = buildAnnotatedString {
                    append(u.text)
                    // UI-22：关键词高亮，颜色与气泡同步；灰显时用灰色（UI-74）
                    for (h in u.highlights) {
                        val i = u.text.indexOf(h.quote)
                        if (i < 0 || h.quote.isEmpty()) continue
                        val c = when {
                            h.grey -> Tokens.greyed.copy(alpha = 0.3f)
                            h.orange > 0 -> orangeColor(h.orange)
                            h.green > 0 -> greenColor(h.green)
                            else -> Tokens.accent.copy(alpha = 0.12f)
                        }
                        addStyle(SpanStyle(background = c), i, i + h.quote.length)
                    }
                    if (u.revised) withStyle(SpanStyle(color = Tokens.secondaryLabel, fontSize = 11.sp)) { append("（已修改）") }
                }
                Column(Modifier.weight(1f)) {
                    BasicText(text, style = TextStyle(color = if (u.low) Tokens.greyed else Tokens.label, fontSize = 16.sp))
                    if (u.low) Tag("听不清", Tokens.greyed) // UI-65
                    if (u.cloud) Txt("云端转写", size = 11, color = Tokens.secondaryLabel)
                }
            }
        }
    }
}

@Composable
private fun ImageRow(s: Snap, u: Utterance) {
    val img = s.images.firstOrNull { it.id == u.id } ?: return
    val bmp = remember(img.path) {
        runCatching { BitmapFactory.decodeFile(img.path, BitmapFactory.Options().apply { inSampleSize = 4 })?.asImageBitmap() }.getOrNull()
    }
    var warn by remember { mutableStateOf<String?>(null) }
    Card(color = Tokens.background) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            if (bmp != null) Image(bmp, null, Modifier.size(72.dp).clip(RoundedCornerShape(8.dp)), contentScale = ContentScale.Crop)
            Spacer(Modifier.width(8.dp))
            Column(Modifier.weight(1f)) {
                Txt("图片 ${timeFmt.format(Date(u.start))}", size = 13, color = Tokens.secondaryLabel)
                Row {
                    // UI-71：本地识字两种模式都有；AI 识图只在 AI 赋能模式
                    SmallButton(if (img.ocrStatus == "running") "识字中…" else "本地识字") { Core.send("image.ocr", "id" to img.id) }
                    if (s.aiActive) SmallButton(if (img.aiStatus == "running") "识图中…" else "AI 识图") {
                        Core.send("image.vision", JSONObject().put("id", img.id), quiet = true) { r ->
                            when (r.optString("error")) {
                                "need_warning" -> warn = "warning"
                                "model_no_vision" -> warn = "novision"
                                "" -> {}
                                else -> Core.toasts.tryEmit(com.consulationbei.app.core.Toast(r.optString("error")))
                            }
                        }
                    }
                }
            }
        }
        if (img.ocr.isNotEmpty()) Txt("识别文字：${img.ocr}", size = 14)
        if (img.ai.isNotEmpty()) Txt("AI 识图：${img.ai}", size = 14, color = if (s.aiActive) Tokens.label else Tokens.greyed)
    }
    when (warn) {
        "warning" -> VisionWarningDialog(onCancel = { warn = null }) {
            warn = null
            Core.send("image.visionAck") { Core.send("image.vision", JSONObject().put("id", img.id), quiet = true) { r -> if (r.optString("error") == "model_no_vision") warn = "novision" } }
        }
        "novision" -> NoVisionDialog { warn = null }
    }
}

// ---------------------------------------------------------------- 气泡区
@Composable
fun BubblePane(s: Snap, onOrange: (String) -> Unit) {
    var showAccepted by remember { mutableStateOf(false) }
    var showRejected by remember { mutableStateOf(false) }
    val pending = s.bubbles.filter { it.status == "pending" }
    val keyword = pending.filter { it.kind != "suspect" && it.kind != "exam" }
    val suspects = pending.filter { it.kind == "suspect" }.sortedByDescending { it.level }
    val exams = pending.filter { it.kind == "exam" }
    val accepted = s.bubbles.filter { it.status == "accepted" }
    val rejected = s.bubbles.filter { it.status == "rejected" }
    LazyColumn(
        Modifier.fillMaxSize().background(Tokens.surface, RoundedCornerShape(Tokens.radiusCard.dp)).padding(8.dp),
        verticalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        if (!s.coloringActive && keyword.isNotEmpty()) item { Txt("关键词超过 3 个后开始上色", size = 12, color = Tokens.secondaryLabel) }
        items(suspects, key = { it.id }) { b -> BubbleChip(s, b, onOrange) }
        items(exams, key = { it.id }) { b -> BubbleChip(s, b, onOrange) }
        items(keyword, key = { it.id }) { b -> BubbleChip(s, b, onOrange) }
        if (accepted.isNotEmpty()) item {
            Txt("已加入病历（${accepted.size}）${if (showAccepted) "▲" else "▼"}", size = 13, color = Tokens.secondaryLabel,
                modifier = Modifier.clickable { showAccepted = !showAccepted }.padding(vertical = 4.dp))
        }
        if (showAccepted) items(accepted, key = { it.id }) { b -> BubbleChip(s, b, onOrange) }
        if (rejected.isNotEmpty()) item {
            Txt("已拒绝（${rejected.size}）${if (showRejected) "▲" else "▼"}", size = 13, color = Tokens.secondaryLabel,
                modifier = Modifier.clickable { showRejected = !showRejected }.padding(vertical = 4.dp))
        }
        if (showRejected) items(rejected, key = { it.id }) { b ->
            Row(verticalAlignment = Alignment.CenterVertically) {
                Txt(b.text, size = 14, color = Tokens.greyed, modifier = Modifier.weight(1f))
                SmallButton("撤销", tinted = false) { Core.send("bubble.restore", "id" to b.id) }
            }
        }
        item { Spacer(Modifier.heightIn(min = 70.dp)) }
    }
}

/** UI-25、UI-26、UI-27：气泡上色、级数角标与图标（色弱友好）、两色流动；疑似虚线边框、检查建议另一样式。 */
@Composable
private fun BubbleChip(s: Snap, b: Bubble, onOrange: (String) -> Unit) {
    val g = b.green
    val o = b.orange
    val both = g > 0 && o > 0
    val gc by animateColorAsState(if (b.grey) Tokens.background else greenColor(g), tween(Tokens.motionColorFadeMs), label = "g")
    val oc by animateColorAsState(if (b.grey) Tokens.background else orangeColor(o), tween(Tokens.motionColorFadeMs), label = "o")
    val reduceMotion = remember { android.provider.Settings.Global.getFloat(Core.app.contentResolver, android.provider.Settings.Global.ANIMATOR_DURATION_SCALE, 1f) == 0f }
    val shift by rememberInfiniteTransition(label = "flow").animateFloat(
        0f, 1f, infiniteRepeatable(tween(Tokens.motionFlowCycleMs, easing = LinearEasing), RepeatMode.Reverse), label = "shift",
    )
    val brush = when {
        both && !reduceMotion -> Brush.horizontalGradient(listOf(gc, oc, gc), startX = -300f + 600f * shift, endX = 300f + 600f * shift)
        both -> Brush.horizontalGradient(0.5f to gc, 0.5f to oc) // 减少动态效果：左右分色静态
        o > 0 -> Brush.horizontalGradient(listOf(oc, oc))
        g > 0 -> Brush.horizontalGradient(listOf(gc, gc))
        else -> Brush.horizontalGradient(listOf(Tokens.background, Tokens.background))
    }
    val accepted = b.status == "accepted"
    val border = when (b.kind) {
        "suspect" -> Modifier.border(1.5.dp, Tokens.accentAi, RoundedCornerShape(Tokens.radiusBubble.dp))
        "exam" -> Modifier.border(1.dp, Tokens.accent, RoundedCornerShape(Tokens.radiusBubble.dp))
        else -> Modifier
    }
    var menu by remember { mutableStateOf(false) }
    Box(
        Modifier.fillMaxWidth().then(border).background(brush, RoundedCornerShape(Tokens.radiusBubble.dp)).combinedClickable(
            onClick = {
                when {
                    accepted -> {}
                    o > 0 && !b.grey -> onOrange(b.id) // UI-41：点橘色只弹追问方向，不加入病历（OQ-31）
                    else -> Core.send("bubble.accept", "id" to b.id) // 灰显也能手动接受（UI-74 调整）
                }
            },
            onLongClick = { menu = true },
        ).padding(start = 10.dp, end = 30.dp, top = 8.dp, bottom = 8.dp),
    ) {
        Column {
            val prefix = when (b.kind) { "suspect" -> "◇ "; "exam" -> "⚗ "; "manual" -> "✎ "; "image" -> "▣ "; else -> "" }
            Txt(prefix + b.text, size = 15, bold = b.kind == "suspect", color = if (b.grey) Tokens.secondaryLabel else Tokens.label)
            Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                if (g > 0) Tag("◆绿$g", if (b.grey) Tokens.greyed else Color(0xFF1E8536))
                if (o > 0) Tag("⚠橘$o", if (b.grey) Tokens.greyed else Color(0xFFB34700))
                if (b.mustExclude) Tag("治疗前须排除", Tokens.danger)
                if (b.reappeared && o == 0) Tag("已追问", Tokens.secondaryLabel)
                if (b.credibility.isNotEmpty() && b.credibility != "可靠") Tag(b.credibility, Tokens.secondaryLabel)
                if (accepted) Tag("已加入", Tokens.newSave)
            }
            if (b.kind == "exam" && b.basis.isNotEmpty()) Txt("依据：${b.basis}", size = 12, color = Tokens.secondaryLabel)
        }
        if (!accepted) Box(Modifier.align(Alignment.TopEnd).size(28.dp).clickable { Core.send("bubble.reject", "id" to b.id) }
            .padding(end = 0.dp), contentAlignment = Alignment.Center) { Txt("✕", size = 14, color = Tokens.secondaryLabel) }
    }
    if (menu) Sheet(b.text, onDismiss = { menu = false }) {
        b.detail.forEach { d -> Txt("${d.disease}：绿${d.level}  ${d.reason}", size = 14) }
        b.conflictsWith.forEach { c ->
            Txt("与“${s.bubble(c.id)?.text ?: ""}”说法不一致（橘${c.level}）：${c.reason}", size = 14)
        }
        if (b.origin.isNotEmpty()) Txt("信息来源：${b.origin}", size = 13, color = Tokens.secondaryLabel)
        Txt("归入病历段落：", size = 14, bold = true)
        Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            sectionNames.forEach { (k, v) -> Choice(v, b.section == k) { Core.send("bubble.move", "id" to b.id, "section" to k) } }
        }
    }
}

/** UI-41：从气泡区底部弹出建议追问方向，按冲突分组；“已问”后相关气泡回到无色（CG-39）。 */
@Composable
private fun FollowupPanel(s: Snap, bubbleId: String, onClose: () -> Unit) {
    val b = s.bubble(bubbleId)
    val groups = s.followups[bubbleId]
    Box(Modifier.fillMaxSize().background(Color(0x33000000)).clickable(onClick = onClose)) {
        Column(
            Modifier.align(Alignment.BottomCenter).fillMaxWidth().background(Tokens.surface, RoundedCornerShape(topStart = 20.dp, topEnd = 20.dp))
                .clickable(enabled = false) {}.padding(12.dp),
            verticalArrangement = Arrangement.spacedBy(6.dp),
        ) {
            Txt("建议追问方向：${b?.text ?: ""}", bold = true)
            if (groups == null) Txt("AI 生成中……", color = Tokens.secondaryLabel)
            groups?.forEach { g ->
                val other = b?.conflictsWith?.firstOrNull { it.conflictId == g.conflictId }
                Card(color = Tokens.background) {
                    if (other != null) Txt("与“${s.bubble(other.id)?.text ?: ""}”说法不一致", size = 13, color = Color(0xFFB34700))
                    g.directions.forEach { Txt("• $it", size = 15) }
                    SmallButton("已问") { Core.send("conflict.asked", "id" to g.conflictId) }
                }
            }
            if (groups != null && groups.isEmpty()) Txt("没有需要追问的方向", color = Tokens.secondaryLabel)
            SmallButton("收起", tinted = false, onClick = onClose)
        }
    }
}

// ---------------------------------------------------------------- 快捷搜索（QS-6、QS-18 ~ QS-22）
@SuppressLint("SetJavaScriptEnabled")
@Composable
fun SearchPane(r: JSONObject) {
    var url by remember(r) { mutableStateOf(r.optString("engineUrl")) }
    val pinned = r.optJSONArray("pinned")
    Column(Modifier.fillMaxSize()) {
        Row(Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()).padding(horizontal = 12.dp, vertical = 4.dp),
            horizontalArrangement = Arrangement.spacedBy(6.dp), verticalAlignment = Alignment.CenterVertically) {
            Txt("置顶：", size = 13, color = Tokens.secondaryLabel)
            for (i in 0 until (pinned?.length() ?: 0)) {
                val p = pinned!!.getJSONObject(i)
                Choice((if (p.optInt("tier") == 1) "★ " else "") + p.optString("name"), url == p.optString("url")) { url = p.optString("url") }
            }
            Choice("全部结果", url == r.optString("engineUrl")) { url = r.optString("engineUrl") }
        }
        AndroidView(
            factory = { c ->
                WebView(c).apply {
                    settings.javaScriptEnabled = true
                    settings.domStorageEnabled = true
                    webViewClient = WebViewClient()
                }
            },
            update = { if (it.url != url) it.loadUrl(url) },
            modifier = Modifier.fillMaxSize(),
        )
    }
}
