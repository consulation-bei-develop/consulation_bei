package com.consulationbei.app.ui.theme

import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color
import io.github.alexzhirkevich.cupertino.theme.CupertinoTheme
import io.github.alexzhirkevich.cupertino.theme.lightColorScheme

/** 类苹果风格（UI-33）：compose-cupertino 主题 + 设计令牌；AI 赋能模式用另一主题色区分（UI-3、RQ-52）。 */
@Composable
fun BeiTheme(ai: Boolean, content: @Composable () -> Unit) {
    CupertinoTheme(colorScheme = lightColorScheme(accent = if (ai) Tokens.accentAi else Tokens.accent), content = content)
}

fun greenColor(level: Int): Color = Tokens.green[level.coerceIn(0, 10)]
fun orangeColor(level: Int): Color = Tokens.orange[level.coerceIn(0, 10)]

/** UI-46：医蓝、护青、患紫、家属棕、其他灰；数字占位用灰阶色。 */
fun roleColor(label: String, speaker: Int): Color = when {
    label.startsWith("医") -> Tokens.roleDoctor
    label.startsWith("护") -> Tokens.roleNurse
    label.startsWith("患") -> Tokens.rolePatient
    label.startsWith("家属") -> Tokens.roleFamily
    label.startsWith("外放") || label.startsWith("其他") || label == "未知" -> Tokens.roleOther
    else -> Tokens.roleNumbered[(speaker - 1).coerceAtLeast(0) % Tokens.roleNumbered.size]
}
