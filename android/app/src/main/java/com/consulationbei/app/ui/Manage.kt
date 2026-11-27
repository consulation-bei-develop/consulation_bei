package com.consulationbei.app.ui

import androidx.compose.foundation.clickable
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.background
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import com.consulationbei.app.core.Core
import com.consulationbei.app.core.Snap
import com.consulationbei.app.core.Utterance
import com.consulationbei.app.platform.Models
import com.consulationbei.app.ui.theme.Tokens
import io.github.alexzhirkevich.cupertino.CupertinoSwitch
import org.json.JSONArray
import org.json.JSONObject
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

private val dayFmt = SimpleDateFormat("MM-dd HH:mm", Locale.CHINA)

/** ⋯ 菜单（UI-5、UI-78：不弹窗，打开占大半屏的菜单面板）：管理详情、本地缓存、API、其他设置；另含证据校验、记忆文件、影像模式占位。 */
@Composable
fun ManageMenu(page: String, s: Snap, onNavigate: (String) -> Unit, onClose: () -> Unit) {
    val back = { onNavigate("root") }
    when (page) {
        "root" -> Panel("更多", onClose) {
            // 大块菜单：两列大按钮，戴手套也好点
            val items = listOf(
                Triple("records", "管理详情", "病患记录、继续记录、关联、交班汇总"), Triple("cache", "本地缓存", "录音占用、识别模型下载、清理"),
                Triple("api", "API", "主模型与视觉桥识图通道"), Triple("settings", "其他设置", "搜索引擎、自动分病患、开发者选项"),
                Triple("memory", "AI 长期记忆", "查看、修改、回滚"), Triple("evidence", "录音证据校验", "重算哈希链"),
                Triple("imaging", "辅助医学影像学模式", "暂未开放"),
            )
            items.chunked(2).forEach { row ->
                Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                    row.forEach { (id, name, sub) ->
                        Column(
                            Modifier.weight(1f).heightIn(min = 96.dp).background(Tokens.background, RoundedCornerShape(Tokens.radiusCard.dp))
                                .clickable { onNavigate(id) }.padding(14.dp),
                            verticalArrangement = Arrangement.spacedBy(4.dp),
                        ) {
                            Txt(name, size = 17, bold = true)
                            Txt(sub, size = 13, color = Tokens.secondaryLabel)
                        }
                    }
                    if (row.size == 1) Spacer(Modifier.weight(1f))
                }
            }
        }
        "records" -> RecordsPage(back)
        "cache" -> CachePage(back)
        "api" -> ApiPage(back)
        "settings" -> SettingsPage(s, back)
        "memory" -> MemoryPage(back)
        "evidence" -> EvidencePage(back)
        "imaging" -> Panel("辅助医学影像学模式", back) {
            Txt("暂未开放（PI-22）。普通图片可在底栏“图片”里拍照或从相册选，再用“本地识字”或“AI 识图”。", color = Tokens.secondaryLabel)
        }
    }
}

/** 管理详情（OQ-23 按“病患记录列表”先行）：查看、继续记录（UI-61）、关联到当前（UI-45）、交班汇总（UI-69）。 */
@Composable
private fun RecordsPage(onClose: () -> Unit) {
    var q by remember { mutableStateOf("") }
    var items by remember { mutableStateOf(JSONArray()) }
    var viewing by remember { mutableStateOf<JSONObject?>(null) }
    LaunchedEffect(q) { Core.send("encounter.list", "q" to q) { items = it.optJSONArray("items") ?: JSONArray() } }
    Panel("病患记录", onClose, buttons = { SmallButton("交班汇总") { Core.send("doc.draft", "kind" to "shift") } }) {
        Field(q, { q = it }, hint = "按主诉、诊断筛选")
        val snap by Core.snapshot.collectAsState()
        WritingOpening(snap?.writing?.get("doc:shift"))
        snap?.documents?.firstOrNull { it.kind == "shift" }?.let { d -> Card(color = Tokens.background) { Txt(d.title, bold = true); Txt(d.text, size = 14) } }
        for (i in 0 until items.length()) {
            val e = items.getJSONObject(i)
            val b = e.optJSONObject("brief") ?: JSONObject()
            Card(color = Tokens.background) {
                Txt("#${e.optInt("seq")} ${b.optString("name")}  ${dayFmt.format(Date(e.optLong("startedAt")))}", bold = true)
                Txt("主诉：${b.optString("chief").ifEmpty { "未填" }}　诊断：${b.optString("dx").ifEmpty { "未填" }}", size = 14)
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    SmallButton("查看") { Core.send("encounter.view", "id" to e.optString("id")) { viewing = it } }
                    SmallButton("继续记录") { Core.send("encounter.resume", "id" to e.optString("id")); onClose() }
                    SmallButton("关联到当前") { Core.send("link.add", "id" to e.optString("id")) }
                }
            }
        }
    }
    viewing?.let { v -> EncounterView(v) { viewing = null } }
}

@Composable
private fun EncounterView(v: JSONObject, onClose: () -> Unit) {
    val enc = v.optJSONObject("encounter") ?: JSONObject()
    Sheet("病患 #${enc.optInt("seq")}（只读）", onClose) {
        val emr = v.optJSONArray("emr") ?: JSONArray()
        for (i in 0 until emr.length()) {
            val sec = emr.getJSONObject(i)
            if (sec.optString("text").isNotEmpty()) Txt("${sec.optString("title")}：${sec.optString("text")}", size = 14)
        }
        Txt("转录", bold = true)
        val us = v.optJSONArray("utterances") ?: JSONArray()
        for (i in 0 until us.length()) {
            val u = us.getJSONObject(i)
            Txt("${u.optString("revised", u.optString("text"))}", size = 14, color = Tokens.secondaryLabel)
        }
        val m = enc.optJSONObject("manifest")
        if (m != null) Txt("证据清单：${m.optInt("segments")} 段，摘要 ${m.optString("sha256").take(16)}…", size = 12, color = Tokens.secondaryLabel)
    }
}

/** UI-5 第 2 项：本地缓存。录音原件不在一键清理范围内（RE-16）。 */
@Composable
private fun CachePage(onClose: () -> Unit) {
    val ctx = LocalContext.current
    var stats by remember { mutableStateOf<JSONObject?>(null) }
    val model by Models.state.collectAsState()
    var mirror by remember { mutableStateOf("") }
    fun load() = Core.send("cache.stats") { stats = it }
    LaunchedEffect(Unit) { load() }
    fun mb(k: String) = "%.1f MB".format((stats?.optLong(k) ?: 0) / 1048576.0)
    Panel("本地缓存", onClose) {
        Txt("录音原件：${mb("recordingsBytes")}（默认永久保留，不在清理范围内）", size = 14)
        Txt("图片：${mb("imagesBytes")}", size = 14)
        Row(verticalAlignment = Alignment.CenterVertically) {
            Txt("临时文件：${mb("cacheBytes")}", size = 14, modifier = Modifier.weight(1f))
            SmallButton("清理") { Core.send("cache.clear", "kind" to "cache") { load() } }
        }
        Row(verticalAlignment = Alignment.CenterVertically) {
            Txt("搜索记录", size = 14, modifier = Modifier.weight(1f))
            SmallButton("清除") { Core.send("cache.clear", "kind" to "searchHistory") }
        }
        Txt("语音识别模型：${mb("modelsBytes")}${if (Models.present(ctx)) "（已就绪）" else "（未下载）"}", size = 14, bold = true)
        Txt("普通话 / 粤语 / 英语流式识别 + 说话人区分，约 280 MB，建议连 Wi-Fi 下载。", size = 13, color = Tokens.secondaryLabel)
        Field(mirror, { mirror = it }, hint = "下载镜像（可空，默认 hf-mirror.com）")
        Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            SmallButton(if (model.downloading) "下载中…" else "下载模型") { Models.download(ctx, mirror.ifBlank { null }) }
            SmallButton("删除模型", tinted = false) { Core.send("cache.clear", "kind" to "models") { load() } }
        }
        if (model.progress.isNotEmpty()) Txt(model.progress, size = 13)
        if (model.error.isNotEmpty()) Txt(model.error, size = 13, color = Tokens.danger)
    }
}

/** UI-5 第 3 项、AG-14、AG-46、AG-48：主模型（默认 DeepSeek，只差密钥）与视觉桥识图通道。密钥不回显。 */
private class RouteEdit(name: String, base: String, model: String, val hasKey: Boolean, val useMainKey: Boolean) {
    var name by mutableStateOf(name)
    var base by mutableStateOf(base)
    var model by mutableStateOf(model)
    var key by mutableStateOf("")
}

@Composable
private fun ApiPage(onClose: () -> Unit) {
    var base by remember { mutableStateOf("") }
    var key by remember { mutableStateOf("") }
    var model by remember { mutableStateOf("") }
    var fast by remember { mutableStateOf("") }
    var vision by remember { mutableStateOf(false) }
    var limit by remember { mutableStateOf("600") }
    var hasKey by remember { mutableStateOf(false) }
    var sttBase by remember { mutableStateOf("") }
    var sttKey by remember { mutableStateOf("") }
    var sttModel by remember { mutableStateOf("") }
    var sttHasKey by remember { mutableStateOf(false) }
    var reviewBase by remember { mutableStateOf("") }
    var reviewKey by remember { mutableStateOf("") }
    var reviewModel by remember { mutableStateOf("") }
    var reviewHasKey by remember { mutableStateOf(false) }
    val routes = remember { androidx.compose.runtime.mutableStateListOf<RouteEdit>() }
    LaunchedEffect(Unit) {
        Core.send("settings.get") { r ->
            val a = r.optJSONObject("data")?.optJSONObject("api") ?: return@send
            base = a.optString("baseUrl"); model = a.optString("model"); fast = a.optString("fastModel")
            vision = a.optBoolean("modelVision"); limit = a.optInt("hourlyLimit", 600).toString(); hasKey = a.optBoolean("hasKey")
            a.optJSONObject("stt")?.let { t -> sttBase = t.optString("baseUrl"); sttModel = t.optString("model"); sttHasKey = t.optBoolean("hasKey") }
            a.optJSONObject("sttReview")?.let { t -> reviewBase = t.optString("baseUrl"); reviewModel = t.optString("model"); reviewHasKey = t.optBoolean("hasKey") }
            routes.clear()
            val rs = a.optJSONObject("vision")?.optJSONArray("routes") ?: JSONArray()
            for (i in 0 until rs.length()) {
                val o = rs.getJSONObject(i)
                routes += RouteEdit(o.optString("name"), o.optString("baseUrl"), o.optString("model"), o.optBoolean("hasKey"), o.optBoolean("useMainKey"))
            }
        }
    }
    Panel("API", onClose, buttons = {
        SmallButton("保存") {
            val rs = JSONArray()
            routes.filter { it.base.isNotBlank() && it.model.isNotBlank() }.forEach {
                rs.put(JSONObject().put("name", it.name.ifBlank { it.model }).put("baseUrl", it.base.trim()).put("model", it.model.trim())
                    .put("apiKey", it.key.trim()).put("useMainKey", it.useMainKey))
            }
            val api = JSONObject().put("baseUrl", base.trim()).put("apiKey", key.trim()).put("model", model.trim())
                .put("fastModel", fast.trim()).put("modelVision", vision).put("hourlyLimit", limit.toIntOrNull() ?: 600)
                .put("vision", JSONObject().put("routes", rs))
                .put("stt", JSONObject().put("baseUrl", sttBase.trim()).put("model", sttModel.trim()).put("apiKey", sttKey.trim()))
                .put("sttReview", JSONObject().put("baseUrl", reviewBase.trim()).put("model", reviewModel.trim()).put("apiKey", reviewKey.trim()))
            Core.send("settings.set", JSONObject().put("patch", JSONObject().put("api", api))) { if (it.optBoolean("ok")) onClose() }
        }
    }) {
        Txt("主模型（OpenAI 兼容接口）。默认已按 DeepSeek 填好，只需填密钥。", size = 13, color = Tokens.secondaryLabel)
        Field(base, { base = it }, hint = "服务地址")
        Field(key, { key = it }, hint = if (hasKey) "密钥已保存（留空不修改）" else "密钥（必填）")
        Field(model, { model = it }, hint = "主模型（病历、推断）")
        Field(fast, { fast = it }, hint = "快速模型（关键词与评级）")
        Row(verticalAlignment = Alignment.CenterVertically) {
            Txt("主模型能直接看图", modifier = Modifier.weight(1f))
            CupertinoSwitch(vision, { vision = it })
        }
        Field(limit, { limit = it }, hint = "每小时调用上限")
        // DA-34：语音转文字。默认按硅基流动的格式填好，只差密钥
        Txt("语音转文字（AI 赋能模式下优先用它，失败或没填密钥时用本地识别）", bold = true, size = 14)
        Txt("默认是硅基流动：表单上传录音，返回文字。发出去的是录音本身。", size = 12, color = Tokens.secondaryLabel)
        Field(sttBase, { sttBase = it }, hint = "服务地址，如 https://api.siliconflow.cn/v1")
        Field(sttKey, { sttKey = it }, hint = if (sttHasKey) "密钥已保存（留空不修改）" else "密钥")
        Field(sttModel, { sttModel = it }, hint = "模型，如 FunAudioLLM/SenseVoiceSmall")
        Txt("复核转写（同一句在 8 秒内用第二套模型回填；留空则只用上面这一套）", bold = true, size = 14)
        Txt("建议首遍用 SenseVoice 粤语增强，复核用 FireRedASR2。地址只填你自己的服务，不要填本机临时端口。", size = 12, color = Tokens.secondaryLabel)
        Field(reviewBase, { reviewBase = it }, hint = "复核服务地址")
        Field(reviewKey, { reviewKey = it }, hint = if (reviewHasKey) "密钥已保存（留空不修改）" else "复核密钥")
        Field(reviewModel, { reviewModel = it }, hint = "复核模型")
        Txt("视觉桥识图通道（主模型只认文字时，由它把图片读成文字证据）", bold = true, size = 14)
        Txt("按顺序尝试：密钥失效或限流换下一把密钥，其他失败换下一条通道。同一通道可填多把密钥，用逗号隔开。", size = 12, color = Tokens.secondaryLabel)
        routes.forEachIndexed { i, r ->
            Card(color = Tokens.background) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Txt("通道 ${i + 1}", bold = true, size = 14, modifier = Modifier.weight(1f))
                    SmallButton("删除", tinted = false) { routes.removeAt(i) }
                }
                Field(r.name, { r.name = it }, hint = "名称")
                Field(r.base, { r.base = it }, hint = "服务地址")
                Field(r.model, { r.model = it }, hint = "识图模型")
                Field(r.key, { r.key = it }, hint = when {
                    r.hasKey -> "密钥已保存（留空不修改）"
                    r.useMainKey -> "留空 = 用主模型的密钥"
                    else -> "密钥"
                })
            }
        }
        if (routes.size < 4) SmallButton("添加识图通道") { routes += RouteEdit("", "", "", false, false) }
    }
}

@Composable
private fun SettingsPage(s: Snap, onClose: () -> Unit) {
    val ctx = LocalContext.current
    var engine by remember { mutableStateOf("bing") }
    var dev by remember { mutableStateOf(s.devTools) }
    var autoSplit by remember { mutableStateOf(s.autoSplit) }
    var denoise by remember { mutableStateOf(s.denoise) }
    var voice by remember { mutableStateOf(s.voiceEnhance) }
    var systemNs by remember { mutableStateOf(s.systemNs) }
    var systemAgc by remember { mutableStateOf(s.systemAgc) }
    var inject by remember { mutableStateOf("") }
    var speaker by remember { mutableStateOf("1") }
    LaunchedEffect(Unit) { Core.send("settings.get") { engine = it.optJSONObject("data")?.optString("searchEngine") ?: "bing" } }
    fun save(patch: JSONObject) = Core.send("settings.set", JSONObject().put("patch", patch))
    Panel("其他设置", onClose) {
        Txt("搜索引擎（快捷搜索的普通结果）", bold = true, size = 14)
        Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            listOf("bing" to "必应", "baidu" to "百度", "sogou" to "搜狗").forEach { (id, n) ->
                Choice(n, engine == id) { engine = id; save(JSONObject().put("searchEngine", id)) }
            }
        }
        Row(verticalAlignment = Alignment.CenterVertically) {
            Txt("自动分病患（AI 赋能）", modifier = Modifier.weight(1f))
            CupertinoSwitch(autoSplit, { autoSplit = it; save(JSONObject().put("autoSplit", it)) })
        }
        Txt("降噪（只用于识别，录音原件不变）", bold = true, size = 14)
        Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            listOf("strong" to "强", "weak" to "弱", "off" to "关").forEach { (id, n) ->
                Choice(n, denoise == id) {
                    denoise = id
                    save(JSONObject().put("audioFront", JSONObject().put("denoise", id)))
                }
            }
        }
        Row(verticalAlignment = Alignment.CenterVertically) {
            Txt("人声增强", modifier = Modifier.weight(1f))
            CupertinoSwitch(voice, {
                voice = it
                save(JSONObject().put("audioFront", JSONObject().put("voiceEnhance", it)))
            })
        }
        Txt("系统自带处理（调试对比，默认关，避免和上面叠两次）", size = 13, color = Tokens.secondaryLabel)
        Row(verticalAlignment = Alignment.CenterVertically) {
            Txt("系统降噪", modifier = Modifier.weight(1f))
            CupertinoSwitch(systemNs, {
                systemNs = it
                save(JSONObject().put("audioFront", JSONObject().put("systemNs", it)))
                if (s.recordingOn) com.consulationbei.app.platform.RecordingService.restart(ctx)
            })
        }
        Row(verticalAlignment = Alignment.CenterVertically) {
            Txt("系统增益", modifier = Modifier.weight(1f))
            CupertinoSwitch(systemAgc, {
                systemAgc = it
                save(JSONObject().put("audioFront", JSONObject().put("systemAgc", it)))
                if (s.recordingOn) com.consulationbei.app.platform.RecordingService.restart(ctx)
            })
        }
        Row(verticalAlignment = Alignment.CenterVertically) {
            Txt("开发者选项", modifier = Modifier.weight(1f))
            CupertinoSwitch(dev, { dev = it; save(JSONObject().put("devTools", it)) })
        }
        if (dev) {
            Txt("演示：没有麦克风或识别模型时，手动注入一句转录", size = 13, color = Tokens.secondaryLabel)
            Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) { (1..4).forEach { n -> Choice("角色$n", speaker == "$n") { speaker = "$n" } } }
            Field(inject, { inject = it }, hint = "这一句的内容")
            SmallButton("注入") {
                if (inject.isNotBlank()) Core.send("debug.inject", JSONObject().put("text", inject).put("speaker", speaker.toInt()))
                inject = ""
            }
            SmallButton("AI 运行状态") { Core.send("agent.stats") { Core.toasts.tryEmit(com.consulationbei.app.core.Toast(it.optJSONObject("agent").toString())) } }
        }
    }
}

/** MB-22、MB-23：查看、修改、回滚 AI 长期记忆文件；不得包含患者信息。 */
@Composable
private fun MemoryPage(onClose: () -> Unit) {
    var text by remember { mutableStateOf("") }
    var versions by remember { mutableStateOf(JSONArray()) }
    fun load() = Core.send("memory.get") { text = it.optString("text"); versions = it.optJSONArray("versions") ?: JSONArray() }
    LaunchedEffect(Unit) { load() }
    Panel("AI 长期记忆文件", onClose, buttons = { SmallButton("保存") { Core.send("memory.set", "text" to text) { if (it.optBoolean("ok")) load() } } }) {
        Txt("只记医生层面的习惯（表述偏好、识别纠错、常用检查组合等），不记患者信息。", size = 13, color = Tokens.secondaryLabel)
        Field(text, { text = it }, singleLine = false, minLines = 8)
        if (versions.length() > 0) Txt("历史版本（点击回滚）", bold = true, size = 14)
        for (i in versions.length() - 1 downTo 0) {
            val v = versions.getJSONObject(i)
            Txt("${dayFmt.format(Date(v.optLong("at")))}  ${if (v.optString("by") == "ai") "AI 更新前" else "医生修改前"}", size = 14,
                modifier = Modifier.fillMaxWidth().clickable { Core.send("memory.rollback", "index" to i) { load() } }.padding(6.dp))
        }
    }
}

/** RE-4、RE-10：重算整条哈希链。 */
@Composable
private fun EvidencePage(onClose: () -> Unit) {
    var r by remember { mutableStateOf<JSONObject?>(null) }
    LaunchedEffect(Unit) { Core.send("evidence.verify") { r = it.optJSONObject("data") } }
    Panel("录音证据校验", onClose) {
        val d = r
        if (d == null) Txt("校验中……") else {
            Txt(if (d.optBoolean("ok")) "完整：哈希链连续，没有被改动的分段。" else "发现异常分段：${d.optJSONArray("badSegments")}", bold = true,
                color = if (d.optBoolean("ok")) Tokens.newSave else Tokens.danger)
            Txt("共 ${d.optInt("segments")} 段，约 ${d.optLong("seconds") / 60} 分钟", size = 14)
            Txt("链尾哈希：${d.optString("head").take(24)}…", size = 12, color = Tokens.secondaryLabel)
        }
    }
}

/** UI-45：在之前的问诊里选一次关联（按时间倒序，可筛选）。 */
@Composable
fun LinkPicker(onClose: () -> Unit) {
    var q by remember { mutableStateOf("") }
    var items by remember { mutableStateOf(JSONArray()) }
    LaunchedEffect(q) { Core.send("encounter.list", "q" to q) { items = it.optJSONArray("items") ?: JSONArray() } }
    Sheet("关联之前的问诊（作既往史）", onClose) {
        Field(q, { q = it }, hint = "按主诉、诊断筛选")
        for (i in 0 until items.length()) {
            val e = items.getJSONObject(i)
            val b = e.optJSONObject("brief") ?: JSONObject()
            Txt("#${e.optInt("seq")} ${dayFmt.format(Date(e.optLong("startedAt")))}  ${b.optString("chief")} ${b.optString("dx")}",
                modifier = Modifier.fillMaxWidth().clickable { Core.send("link.add", "id" to e.optString("id")); onClose() }.padding(8.dp))
        }
    }
}

/** UI-47、UI-60、EM-25：长按转录的菜单。 */
@Composable
fun UtteranceMenu(s: Snap, u: Utterance, onClose: () -> Unit) {
    var mode by remember { mutableStateOf("menu") }
    var text by remember { mutableStateOf(u.text) }
    var label by remember { mutableStateOf(u.label) }
    var others by remember { mutableStateOf(JSONArray()) }
    Sheet(u.text.take(30), onClose) {
        when (mode) {
            "menu" -> {
                listOf("edit" to "修改文字", "role" to "改角色 / 角色改名", "emr" to "加入病历段落", "split" to "从这一句开始属于新病患", "assign" to "属于之前的病患……")
                    .filter { it.first != "role" || s.aiActive } // DA-29：基础模式不分角色
                    .forEach { (id, n) -> Txt(n, modifier = Modifier.fillMaxWidth().clickable {
                        if (id == "split") { Core.send("split.at", "utteranceId" to u.uid); onClose() }
                        else { mode = id; if (id == "assign") Core.send("encounter.list") { others = it.optJSONArray("items") ?: JSONArray() } }
                    }.padding(10.dp)) }
            }
            "edit" -> {
                Txt("修改保存为修订层，原文和录音不变（TR-5）。", size = 13, color = Tokens.secondaryLabel)
                Field(text, { text = it }, singleLine = false, minLines = 2)
                SmallButton("保存") { Core.send("utterance.revise", "id" to u.uid, "text" to text); onClose() }
            }
            "role" -> {
                Txt("这一句归到：", size = 14, bold = true)
                Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    (1..6).forEach { n -> Choice("角色$n", u.speaker == n) { Core.send("utterance.setSpeaker", "id" to u.uid, "speaker" to n); onClose() } }
                }
                Txt("给“${u.label}”改名（对该角色全部条目生效）：", size = 14, bold = true)
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) { listOf("医1", "护1", "患1", "家属1").forEach { Choice(it, label == it) { label = it } } }
                Field(label, { label = it })
                SmallButton("改名") { Core.send("role.rename", "speaker" to u.speaker, "label" to label); onClose() }
            }
            "emr" -> Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                sectionNames.forEach { (k, n) ->
                    Txt(n, modifier = Modifier.fillMaxWidth().clickable { Core.send("utterance.toEmr", "id" to u.uid, "section" to k); onClose() }.padding(8.dp))
                }
            }
            "assign" -> {
                for (i in 0 until others.length()) {
                    val e = others.getJSONObject(i)
                    Txt("#${e.optInt("seq")}  ${e.optJSONObject("brief")?.optString("chief") ?: ""}", modifier = Modifier.fillMaxWidth().clickable {
                        Core.send("split.assignTo", "utteranceId" to u.uid, "encounterId" to e.optString("id")); onClose()
                    }.padding(8.dp))
                }
            }
        }
    }
}
