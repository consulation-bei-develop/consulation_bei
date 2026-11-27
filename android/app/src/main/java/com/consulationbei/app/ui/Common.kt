package com.consulationbei.app.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.pointerInput
import com.consulationbei.app.core.WritingStatus
import com.consulationbei.app.ui.theme.Tokens
import io.github.alexzhirkevich.cupertino.CupertinoButton
import io.github.alexzhirkevich.cupertino.CupertinoButtonDefaults
import io.github.alexzhirkevich.cupertino.CupertinoButtonSize
import io.github.alexzhirkevich.cupertino.CupertinoText
import io.github.alexzhirkevich.cupertino.theme.CupertinoTheme

/** 小号文字。 */
@Composable
fun Txt(
    text: String, modifier: Modifier = Modifier, size: Int = Tokens.fontBody, color: Color = Color.Unspecified,
    bold: Boolean = false, maxLines: Int = Int.MAX_VALUE,
) = CupertinoText(text, modifier, color = color, fontSize = size.sp, fontWeight = if (bold) FontWeight.SemiBold else null, maxLines = maxLines)

/** 大按钮（UI-7：戴手套也能点准）。 */
@Composable
fun BigButton(text: String, color: Color, modifier: Modifier = Modifier, enabled: Boolean = true, onClick: () -> Unit) {
    CupertinoButton(
        onClick = onClick, modifier = modifier.heightIn(min = Tokens.layoutTopButtonMinHeight.dp), enabled = enabled,
        colors = CupertinoButtonDefaults.filledButtonColors(containerColor = color),
        shape = RoundedCornerShape(Tokens.radiusButton.dp), contentPadding = PaddingValues(horizontal = 6.dp, vertical = 8.dp),
    ) { Txt(text, size = 14, color = Color.White, bold = true, maxLines = 2) }
}

@Composable
fun SmallButton(text: String, modifier: Modifier = Modifier, tinted: Boolean = true, color: Color? = null, onClick: () -> Unit) {
    CupertinoButton(
        onClick = onClick, modifier = modifier, size = CupertinoButtonSize.Small,
        colors = if (tinted) CupertinoButtonDefaults.tintedButtonColors(contentColor = color ?: CupertinoTheme.colorScheme.accent)
        else CupertinoButtonDefaults.plainButtonColors(contentColor = color ?: CupertinoTheme.colorScheme.accent),
    ) { Txt(text, size = 14, color = color ?: CupertinoTheme.colorScheme.accent) }
}

@Composable
fun Card(modifier: Modifier = Modifier, color: Color = Tokens.surface, content: @Composable ColumnScope.() -> Unit) {
    Column(
        modifier.fillMaxWidth().background(color, RoundedCornerShape(Tokens.radiusCard.dp)).padding(Tokens.spacingM.dp),
        verticalArrangement = Arrangement.spacedBy(6.dp), content = content,
    )
}

/** 统一的弹窗外壳：标题 + 可滚动内容 + 底部按钮。 */
@Composable
fun Sheet(title: String, onDismiss: () -> Unit, buttons: @Composable () -> Unit = {}, content: @Composable ColumnScope.() -> Unit) {
    Dialog(onDismissRequest = onDismiss, properties = DialogProperties(usePlatformDefaultWidth = false)) {
        Column(
            Modifier.padding(16.dp).widthIn(max = 560.dp).fillMaxWidth()
                .background(Tokens.surface, RoundedCornerShape(Tokens.radiusSheet.dp)).padding(16.dp),
        ) {
            Txt(title, size = Tokens.fontTitle, bold = true)
            Spacer(Modifier.padding(4.dp))
            Column(Modifier.weight(1f, fill = false).verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(8.dp), content = content)
            Spacer(Modifier.padding(4.dp))
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.End, verticalAlignment = Alignment.CenterVertically) {
                buttons()
                Spacer(Modifier.width(8.dp))
                SmallButton("关闭", tinted = false, onClick = onDismiss)
            }
        }
    }
}

@Composable
fun Field(value: String, onChange: (String) -> Unit, modifier: Modifier = Modifier, hint: String = "", singleLine: Boolean = true, minLines: Int = 1) {
    Box(
        modifier.fillMaxWidth().border(1.dp, Tokens.separator, RoundedCornerShape(10.dp)).background(Tokens.surface, RoundedCornerShape(10.dp))
            .padding(horizontal = 10.dp, vertical = 8.dp),
    ) {
        if (value.isEmpty()) Txt(hint, color = Tokens.secondaryLabel, size = 15)
        BasicTextField(
            value, onChange, Modifier.fillMaxWidth(), singleLine = singleLine, minLines = minLines,
            textStyle = TextStyle(fontSize = 15.sp, color = Tokens.label), cursorBrush = SolidColor(Tokens.accent),
        )
    }
}

@Composable
fun Choice(label: String, selected: Boolean, onClick: () -> Unit) {
    Box(
        Modifier.background(if (selected) Tokens.accent else Tokens.background, RoundedCornerShape(10.dp))
            .clickable(onClick = onClick).padding(horizontal = 12.dp, vertical = 8.dp),
    ) { Txt(label, size = 14, color = if (selected) Color.White else Tokens.label) }
}

@Composable
fun Tag(text: String, color: Color, modifier: Modifier = Modifier) {
    Box(modifier.background(color.copy(alpha = 0.15f), RoundedCornerShape(6.dp)).padding(horizontal = 6.dp, vertical = 2.dp)) {
        Txt(text, size = 12, color = color)
    }
}

val sectionNames = mapOf(
    "chiefComplaint" to "主诉", "presentIllness" to "现病史", "pastHistory" to "既往史", "allergy" to "过敏史",
    "personalHistory" to "个人史", "physicalExam" to "体格检查", "auxExam" to "辅助检查", "diagnosis" to "初步诊断",
    "plan" to "处理意见", "communication" to "医患沟通", "informant" to "陈述者",
)

/** UI-75：记下“手指落在哪个区域”，不吃掉事件，子控件照常响应。 */
fun Modifier.onTouch(block: () -> Unit): Modifier = pointerInput(Unit) {
    awaitEachGesture {
        awaitFirstDown(requireUnconsumed = false, pass = PointerEventPass.Initial)
        block()
    }
}

/** UI-78：⋯ 菜单的大面板，从右侧滑出占约九成宽度、整屏高度；点左侧空白处关闭。 */
@Composable
fun MenuFrame(onClose: () -> Unit, content: @Composable () -> Unit) {
    Dialog(onDismissRequest = onClose, properties = DialogProperties(usePlatformDefaultWidth = false, decorFitsSystemWindows = false)) {
        Row(Modifier.fillMaxSize()) {
            Box(Modifier.weight(0.1f).fillMaxSize().background(Color(0x55000000)).clickable(onClick = onClose))
            Box(Modifier.weight(0.9f).fillMaxSize().background(Tokens.surface).padding(top = 28.dp)) { content() }
        }
    }
}

/** 面板里的一页：标题行（左“‹ 返回”）、可滚动内容、底部按钮。 */
@Composable
fun Panel(title: String, onBack: () -> Unit, buttons: @Composable () -> Unit = {}, content: @Composable ColumnScope.() -> Unit) {
    Column(Modifier.fillMaxSize().padding(16.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Txt("‹ 返回", color = Tokens.accent, modifier = Modifier.clickable(onClick = onBack).padding(end = 12.dp, top = 6.dp, bottom = 6.dp))
            Txt(title, size = Tokens.fontTitle, bold = true)
        }
        Spacer(Modifier.padding(4.dp))
        Column(Modifier.weight(1f).verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(10.dp), content = content)
        Row(Modifier.fillMaxWidth().padding(top = 8.dp), horizontalArrangement = Arrangement.End, verticalAlignment = Alignment.CenterVertically) { buttons() }
    }
}
@Composable
fun WritingOpening(job: WritingStatus?, modifier: Modifier = Modifier) {
    job ?: return
    val message = when (job.state) {
        "started" -> job.text
        "failed" -> job.text.ifBlank { "代写未生成正文，可重试。" }
        "timeout" -> "代写未在 6 秒内出字，可重试。"
        else -> return
    }
    Txt(message, color = if (job.state == "started") Tokens.label else Tokens.secondaryLabel, modifier = modifier)
}
