package com.consulationbei.app.ui

import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import com.consulationbei.app.core.Core
import com.consulationbei.app.core.Snap
import com.consulationbei.app.platform.Outbox
import com.consulationbei.app.ui.theme.Tokens
import org.json.JSONArray
import org.json.JSONObject
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlin.concurrent.thread

/** 把文字补到当前段落末尾（没选段落时用默认段落）。 */
fun insertInto(s: Snap, focus: String, fallback: String, add: String) {
    val key = focus.ifEmpty { fallback }
    val sec = s.sections.firstOrNull { it.key == key } ?: return
    if (sec.locked) {
        Core.toasts.tryEmit(com.consulationbei.app.core.Toast("“${sec.title}”已确认锁定，先解锁"))
        return
    }
    val t = if (sec.text.isEmpty()) add else sec.text.trimEnd() + (if (sec.text.trimEnd().endsWith("。")) "" else "。") + add
    Core.send("emr.setSection", "key" to key, "text" to t)
}

/** 病历工作台工具栏的各个工具（UI-54、UI-67、UI-69）。全部不依赖 AI，两种模式都能用（告知记录、交接摘要在 AI 赋能模式由 AI 起草）。 */
@Composable
fun ToolDialog(tool: String, s: Snap, focus: String, onClose: () -> Unit) {
    when (tool) {
        "template" -> TemplateTool(onClose)
        "output" -> OutputTool(s, onClose)
        "time" -> {
            LaunchedEffect(Unit) {
                insertInto(s, focus, "presentIllness", SimpleDateFormat("yyyy-MM-dd HH:mm", Locale.CHINA).format(Date()))
                onClose()
            }
        }
        "phrases" -> PhrasesTool(s, focus, onClose)
        "calc" -> CalcTool(s, focus, onClose)
        "icd" -> IcdTool(s, onClose)
        "check" -> CheckTool(onClose)
        "versions" -> VersionsTool(onClose)
        "notice", "handover" -> DocTool(tool, s, onClose)
    }
}

@Composable
private fun TemplateTool(onClose: () -> Unit) {
    var items by remember { mutableStateOf(JSONArray()) }
    LaunchedEffect(Unit) { Core.send("templates.list") { items = it.optJSONArray("items") ?: JSONArray() } }
    Sheet("病历模板", onClose) {
        for (i in 0 until items.length()) {
            val t = items.getJSONObject(i)
            Txt(t.optString("name"), modifier = Modifier.fillMaxWidth().clickable { Core.send("emr.setTemplate", "id" to t.optString("id")); onClose() }.padding(8.dp))
        }
    }
}

/** CB-20：只用数据线的复制页。只能输出已确认的段落（EM-9）。 */
@Composable
private fun OutputTool(s: Snap, onClose: () -> Unit) {
    val ctx = LocalContext.current
    val chosen = remember { mutableStateMapOf<String, Boolean>().apply { s.sections.filter { it.text.isNotEmpty() }.forEach { put(it.key, true) } } }
    var done by remember { mutableStateOf<String?>(null) }
    Sheet("输出到电脑", onClose, buttons = {
        SmallButton("全部确认", tinted = false) { Core.send("emr.confirm", "all" to true) }
        SmallButton("生成复制页") {
            val keys = JSONArray(chosen.filterValues { it }.keys.toList())
            Core.send("output.copyPage", JSONObject().put("keys", keys)) { r ->
                if (r.optBoolean("ok")) thread {
                    val path = runCatching { Outbox.write(ctx, r.getString("fileBase"), r.getString("html"), r.getString("text")) }.getOrElse { "写入失败：${it.message}" }
                    done = path
                }
            }
        }
    }) {
        Txt("勾选要输出的段落（需先“确认”）：", size = 14, color = Tokens.secondaryLabel)
        s.sections.filter { it.text.isNotEmpty() }.forEach { sec ->
            Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.clickable { chosen[sec.key] = !(chosen[sec.key] ?: false) }) {
                Txt(if (chosen[sec.key] == true) "☑" else "☐", size = 18)
                Txt(" ${sec.title}", modifier = Modifier.weight(1f))
                if (!sec.confirmed) Tag("未确认", Tokens.danger)
            }
        }
        done?.let {
            Card(color = Tokens.background) {
                Txt("已生成：$it", size = 14, bold = true)
                Txt("1. 用数据线连电脑，手机选“文件传输”。", size = 14)
                Txt("2. 在电脑“此电脑”里打开手机 → Download → ${Outbox.FOLDER}，双击这份网页。", size = 14)
                Txt("3. 每段点“复制”，到 HIS 里粘贴。用完点“清空剪贴板”。", size = 14)
                Txt("网页打不开时，用记事本打开同名 .txt 文件，全选复制。", size = 13, color = Tokens.secondaryLabel)
            }
        }
    }
}

@Composable
private fun PhrasesTool(s: Snap, focus: String, onClose: () -> Unit) {
    var items by remember { mutableStateOf(JSONArray()) }
    var add by remember { mutableStateOf("") }
    LaunchedEffect(Unit) { Core.send("phrases.list") { items = it.optJSONArray("items") ?: JSONArray() } }
    Sheet("常用短语（点一下插入）", onClose) {
        for (i in 0 until items.length()) {
            val p = items.getString(i)
            Row(verticalAlignment = Alignment.CenterVertically) {
                Txt(p, size = 15, modifier = Modifier.weight(1f).clickable { insertInto(s, focus, "physicalExam", p); onClose() }.padding(6.dp))
                SmallButton("删", tinted = false) { Core.send("phrases.remove", "text" to p) { items = it.optJSONArray("items") ?: JSONArray() } }
            }
        }
        Field(add, { add = it }, hint = "新增短语")
        SmallButton("添加") { if (add.isNotBlank()) Core.send("phrases.add", "text" to add.trim()) { items = it.optJSONArray("items") ?: JSONArray(); add = "" } }
    }
}

/** 评分计算器与剂量计算（CG-5、UI-67）：按主干给的定义渲染表单。 */
@Composable
private fun CalcTool(s: Snap, focus: String, onClose: () -> Unit) {
    var defs by remember { mutableStateOf(JSONArray()) }
    var cur by remember { mutableStateOf<JSONObject?>(null) }
    val inputs = remember { mutableStateMapOf<String, String>() }
    var result by remember { mutableStateOf<JSONObject?>(null) }
    LaunchedEffect(Unit) { Core.send("calc.list") { defs = it.optJSONArray("items") ?: JSONArray() } }
    val c = cur
    Sheet(c?.optString("name") ?: "评分 / 剂量计算", onClose, buttons = {
        if (c != null) {
            SmallButton("计算") {
                val p = JSONObject()
                inputs.forEach { (k, v) -> p.put(k, v) }
                Core.send("calc.compute", JSONObject().put("id", c.optString("id")).put("inputs", p)) { result = it }
            }
            result?.takeIf { it.optBoolean("ok") }?.let { r ->
                SmallButton("插入病历") { insertInto(s, focus, "auxExam", r.optString("text")); onClose() }
            }
        }
    }) {
        if (c == null) {
            for (i in 0 until defs.length()) {
                val d = defs.getJSONObject(i)
                Txt(d.optString("name"), modifier = Modifier.fillMaxWidth().clickable { cur = d; inputs.clear(); result = null }.padding(8.dp))
            }
        } else {
            val fields = c.optJSONArray("fields") ?: JSONArray()
            for (i in 0 until fields.length()) {
                val f = fields.getJSONObject(i)
                val key = f.optString("key")
                Txt(f.optString("label") + (f.optString("unit").takeIf { it.isNotEmpty() }?.let { "（$it）" } ?: ""), size = 14, bold = true)
                when (f.optString("type")) {
                    "choice" -> FlowRow(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                        val opts = f.getJSONArray("options")
                        for (j in 0 until opts.length()) {
                            val o = opts.getJSONObject(j)
                            val v = o.optInt("value").toString()
                            Choice(o.optString("label"), inputs[key] == v) { inputs[key] = v }
                        }
                    }
                    else -> Field(inputs[key] ?: "", { inputs[key] = it })
                }
            }
            result?.let { r -> Txt(if (r.optBoolean("ok")) r.optString("text") else r.optString("error"), bold = true, color = Tokens.accent) }
            SmallButton("返回列表", tinted = false) { cur = null }
        }
    }
}

@Composable
private fun IcdTool(s: Snap, onClose: () -> Unit) {
    var q by remember { mutableStateOf("") }
    var items by remember { mutableStateOf(JSONArray()) }
    LaunchedEffect(q) { Core.send("icd.search", "q" to q) { items = it.optJSONArray("items") ?: JSONArray() } }
    Sheet("诊断编码（ICD-10）", onClose) {
        Field(q, { q = it }, hint = "输入诊断名称或编码")
        for (i in 0 until items.length()) {
            val it = items.getJSONObject(i)
            Txt("${it.optString("name")}  ${it.optString("code")}", modifier = Modifier.fillMaxWidth().clickable {
                insertInto(s, "", "diagnosis", "${it.optString("name")}（${it.optString("code")}）"); onClose()
            }.padding(6.dp))
        }
    }
}

@Composable
private fun CheckTool(onClose: () -> Unit) {
    var issues by remember { mutableStateOf<JSONArray?>(null) }
    LaunchedEffect(Unit) { Core.send("emr.check") { issues = it.optJSONArray("issues") } }
    Sheet("完整性检查", onClose) {
        val list = issues
        when {
            list == null -> Txt("检查中……")
            list.length() == 0 -> Txt("必填项都已填写。", color = Tokens.newSave)
            else -> for (i in 0 until list.length()) Txt("• " + list.getJSONObject(i).optString("issue"))
        }
    }
}

@Composable
private fun VersionsTool(onClose: () -> Unit) {
    var versions by remember { mutableStateOf(JSONArray()) }
    var open by remember { mutableStateOf(-1) }
    LaunchedEffect(Unit) { Core.send("emr.versions") { versions = it.optJSONArray("versions") ?: JSONArray() } }
    val fmt = SimpleDateFormat("MM-dd HH:mm:ss", Locale.CHINA)
    Sheet("修订记录", onClose) {
        if (versions.length() == 0) Txt("还没有版本。确认段落或 AI 撰写后会留下版本。", color = Tokens.secondaryLabel)
        for (i in versions.length() - 1 downTo 0) {
            val v = versions.getJSONObject(i)
            Txt("${fmt.format(Date(v.optLong("at")))}  ${if (v.optString("by") == "ai") "AI 撰写" else "医生确认"}",
                modifier = Modifier.fillMaxWidth().clickable { open = if (open == i) -1 else i }.padding(6.dp))
            if (open == i) {
                val secs = v.optJSONObject("sections") ?: JSONObject()
                secs.keys().forEach { k -> val t = secs.optString(k); if (t.isNotEmpty()) Txt("${sectionNames[k] ?: k}：$t", size = 14) }
            }
        }
    }
}

/** UI-69：告知记录、交接摘要。AI 赋能模式由 AI 起草，基础模式给空白模板；医生改好后插入病历。 */
@Composable
private fun DocTool(kind: String, s: Snap, onClose: () -> Unit) {
    LaunchedEffect(kind) { Core.send("doc.draft", "kind" to kind) }
    val doc = s.documents.firstOrNull { it.kind == kind }
    var text by remember(doc?.text) { mutableStateOf(doc?.text ?: "") }
    Sheet(doc?.title?.ifEmpty { null } ?: if (kind == "notice") "告知记录" else "交接摘要", onClose, buttons = {
        SmallButton("插入病历") { insertInto(s, "", if (kind == "notice") "communication" else "plan", text); onClose() }
    }) {
        if (doc?.source == "ai") Tag("AI 起草，请审核", Tokens.accentAi)
        WritingOpening(s.writing["doc:$kind"])
        Field(text, { text = it }, singleLine = false, minLines = 6)
    }
}
