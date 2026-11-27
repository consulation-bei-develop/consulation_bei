package com.consulationbei.app.ui

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.consulationbei.app.core.Core
import com.consulationbei.app.core.Section
import com.consulationbei.app.core.Snap
import com.consulationbei.app.ui.theme.Tokens
import com.consulationbei.app.ui.theme.orangeColor

/**
 * 病历工作台（UI-49 ~ UI-57、UI-62）。
 * AI 赋能模式：上半为冲突区 / 疑似疾病 / 未归属症状 / 时间线条，下半为可编辑病历；基础模式没有 AI 内容时病历占满（UI-53）。
 */
@Composable
fun EmrWorkbench(s: Snap, onFocus: (String) -> Unit, focusSection: String) {
    var tool by remember { mutableStateOf<String?>(null) }
    var toolbarOpen by remember { mutableStateOf(false) }
    val hasAiArea = s.aiActive || s.suspects.isNotEmpty() || s.conflictGroups.isNotEmpty() || s.timePoints.isNotEmpty()
    // UI-75：正在操作的半区适当放大（上半 / 下半），松手后保持，直到碰另一半
    var focusHalf by remember { mutableStateOf("") }
    val upperW by animateFloatAsState(when (focusHalf) { "upper" -> 1.4f; "lower" -> 0.7f; else -> 1f }, tween(Tokens.motionColorFadeMs), label = "upper")
    Box(Modifier.fillMaxSize().padding(horizontal = 8.dp)) {
        Column(Modifier.fillMaxSize().padding(start = 37.dp)) {
            WritingOpening(s.writing["emr"], Modifier.padding(horizontal = 10.dp))
            if (hasAiArea) {
                Column(
                    Modifier.weight(upperW).fillMaxWidth().onTouch { focusHalf = "upper" }.background(Tokens.surface, RoundedCornerShape(Tokens.radiusCard.dp))
                        .verticalScroll(rememberScrollState()).padding(10.dp),
                    verticalArrangement = Arrangement.spacedBy(8.dp),
                ) { UpperArea(s) }
                Spacer(Modifier.height(8.dp))
            }
            LazyColumn(
                Modifier.weight(1f).fillMaxWidth().onTouch { focusHalf = "lower" }.background(Tokens.surface, RoundedCornerShape(Tokens.radiusCard.dp)).padding(10.dp),
                verticalArrangement = Arrangement.spacedBy(10.dp),
            ) {
                item { Txt("病历（${s.templateName}）", bold = true) }
                items(s.sections, key = { it.key }) { sec -> SectionEditor(sec, focused = sec.key == focusSection, onFocus = onFocus) }
                item { Spacer(Modifier.height(80.dp)) }
            }
        }
        // UI-54：左侧中段贴边的工具栏按钮，点开向右展开
        // UI-79：按钮在左侧竖向居中；展开、收起时按钮位置不动（Row 内部按中线对齐）
        Row(Modifier.align(Alignment.CenterStart), verticalAlignment = Alignment.CenterVertically) {
            Box(
                Modifier.width(33.dp).height(67.dp).background(Tokens.accent, RoundedCornerShape(topEnd = 10.dp, bottomEnd = 10.dp))
                    .clickable { toolbarOpen = !toolbarOpen },
                contentAlignment = Alignment.Center,
            ) { Txt(if (toolbarOpen) "◀" else "▶\n工\n具", size = 11, color = Color.White) }
            AnimatedVisibility(toolbarOpen) {
                Column(
                    Modifier.background(Tokens.surface, RoundedCornerShape(12.dp)).border(1.dp, Tokens.separator, RoundedCornerShape(12.dp)).padding(6.dp),
                    verticalArrangement = Arrangement.spacedBy(2.dp),
                ) {
                    for ((id, name) in TOOLS) {
                        Txt(name, size = 15, modifier = Modifier.clickable { tool = id; toolbarOpen = false }.padding(horizontal = 10.dp, vertical = 8.dp))
                    }
                }
            }
        }
    }
    tool?.let { t -> ToolDialog(t, s, focusSection, onClose = { tool = null }) }
}

private val TOOLS = listOf(
    "template" to "病历模板", "output" to "输出到电脑", "time" to "插入时间", "phrases" to "常用短语",
    "calc" to "评分 / 剂量计算", "icd" to "诊断编码", "check" to "完整性检查", "versions" to "修订记录",
    "notice" to "告知记录", "handover" to "交接摘要",
)

@Composable
private fun UpperArea(s: Snap) {
    // UI-56：未消解的冲突，按冲突组显示
    if (s.conflictGroups.isNotEmpty()) {
        Txt("⚠ 未消解的冲突", bold = true, color = Color(0xFFB34700))
        s.conflictGroups.forEach { g ->
            FlowRow(horizontalArrangement = Arrangement.spacedBy(4.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                Tag("${g.text} 橘${g.orange}", if (g.grey) Tokens.greyed else orangeColor(10))
                g.with.forEach { (r, lv) -> Txt(" ↔ ", size = 13); Tag("${r.text} 橘$lv", if (g.grey) Tokens.greyed else orangeColor(8)) }
            }
        }
    }
    // UI-51：疑似疾病 + 支撑症状
    if (s.suspects.isNotEmpty()) {
        Txt("疑似疾病", bold = true)
        s.suspects.forEach { sp ->
            Row(verticalAlignment = Alignment.Top) {
                Txt(if (sp.accepted) "●" else "○", color = if (sp.grey) Tokens.greyed else Tokens.accentAi)
                Spacer(Modifier.width(6.dp))
                Column(Modifier.weight(1f)) {
                    Txt("疑似 ${sp.disease}" + if (sp.fromSummary) "（AI 汇总）" else "", bold = true, color = if (sp.grey) Tokens.secondaryLabel else Tokens.label)
                    if (sp.supporting.isNotEmpty()) Txt("支撑症状：" + sp.supporting.joinToString("、") { it.text }, size = 14, color = Tokens.secondaryLabel)
                }
            }
        }
    } else if (s.aiActive) Txt("还没有疑似疾病（接受绿 7–10 的气泡后推出）", size = 13, color = Tokens.secondaryLabel)
    // UI-57：未归属 / 弱归属症状
    if (s.unassigned.isNotEmpty()) {
        Txt("未归属 / 弱归属症状", bold = true)
        Txt(s.unassigned.joinToString("、") { it.text }, size = 14, color = Tokens.secondaryLabel)
    }
    // UI-62：关键时间点
    if (s.timePoints.isNotEmpty()) {
        Txt("时间线", bold = true)
        s.timePoints.forEach { t -> Txt("${t.label}：${t.value}", size = 14, color = if (t.conflicting) Color(0xFFB34700) else Tokens.label) }
    }
}

/** UI-52、EM-9、EM-28：段落可编辑；AI 写的段落带“AI”标记；确认即锁定；AI 对医生改过段落的修改以建议形式出现。 */
@Composable
private fun SectionEditor(sec: Section, focused: Boolean, onFocus: (String) -> Unit) {
    var text by remember(sec.key, sec.text) { mutableStateOf(sec.text) }
    var dirty by remember(sec.key) { mutableStateOf(false) }
    LaunchedEffect(text, dirty) {
        if (dirty) {
            kotlinx.coroutines.delay(800)
            Core.send("emr.setSection", "key" to sec.key, "text" to text)
            dirty = false
        }
    }
    Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Txt(sec.title + if (sec.required) " *" else "", bold = true, size = 15)
            Spacer(Modifier.width(6.dp))
            when (sec.source) {
                "ai" -> Tag("AI", Tokens.greyed)
                "doctor" -> Tag("医生", Tokens.accent)
                "mixed", "bubble" -> Tag("医生 + AI", Tokens.accent)
            }
            if (sec.locked) Tag("已确认", Tokens.newSave)
            Spacer(Modifier.weight(1f))
            if (sec.locked) SmallButton("解锁", tinted = false) { Core.send("emr.unlock", "key" to sec.key) }
            else if (sec.text.isNotEmpty()) SmallButton("确认") { Core.send("emr.confirm", "key" to sec.key) }
        }
        BasicTextField(
            text, { if (!sec.locked) { text = it; dirty = true } },
            Modifier.fillMaxWidth().border(1.dp, if (focused) Tokens.accent else Tokens.separator, RoundedCornerShape(10.dp))
                .background(if (sec.locked) Tokens.background else Tokens.surface, RoundedCornerShape(10.dp)).padding(10.dp)
                .onFocusChanged { if (it.isFocused) onFocus(sec.key) },
            readOnly = sec.locked, minLines = sec.lines.coerceAtLeast(1), // UI-76：按段落内容多少给默认行数
            textStyle = TextStyle(fontSize = 16.sp, color = if (sec.source == "ai") Tokens.secondaryLabel else Tokens.label),
            cursorBrush = SolidColor(Tokens.accent),
        )
        sec.aiPending?.let { p ->
            Card(color = Tokens.accentAi.copy(alpha = 0.08f)) {
                Txt("AI 建议改为：", size = 13, color = Tokens.accentAi)
                Txt(p, size = 15)
                Row {
                    SmallButton("采用") { Core.send("emr.acceptAi", "key" to sec.key) }
                    SmallButton("忽略", tinted = false) { Core.send("emr.dismissAi", "key" to sec.key) }
                }
            }
        }
    }
}
