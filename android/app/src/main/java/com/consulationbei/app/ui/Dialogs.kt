package com.consulationbei.app.ui

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Row
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import com.consulationbei.app.ui.theme.Tokens
import io.github.alexzhirkevich.cupertino.CupertinoAlertDialog
import io.github.alexzhirkevich.cupertino.CupertinoText
import io.github.alexzhirkevich.cupertino.cancel
import io.github.alexzhirkevich.cupertino.default
import io.github.alexzhirkevich.cupertino.destructive

private val TARGETS = listOf("本人", "监护人", "近亲属", "陪同人") // UI-70

@Composable
private fun TargetPicker(target: String, onPick: (String) -> Unit) {
    Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) { TARGETS.forEach { Choice(it, it == target) { onPick(it) } } }
}

/** UI-48：每次切到 AI 赋能模式都弹出警告，勾选“我已知悉”才能开启。 */
@Composable
fun AiWarningDialog(onCancel: () -> Unit, onConfirm: (String) -> Unit) {
    var ack by remember { mutableStateOf(false) }
    var target by remember { mutableStateOf("本人") }
    Sheet("切换到 AI 赋能模式", onCancel, buttons = {
        SmallButton("开启", color = if (ack) Tokens.accentAi else Tokens.greyed) { if (ack) onConfirm(target) }
    }) {
        Txt("1. AI 可能出错，包括遗漏、误判和编造。")
        Txt("2. AI 输出只是参考，医生必须有自己的判断，并对病历和诊疗决定负责。")
        Txt("3. 问诊内容会去标识化后发送到 AI 服务端处理，需已告知患者。")
        Txt("4. 网络中断时自动退回基础模式显示。")
        Txt("告知对象：", size = 14, bold = true)
        TargetPicker(target) { target = it }
        Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.clickable { ack = !ack }) {
            Txt(if (ack) "☑" else "☐", size = 20)
            Txt(" 我已知悉", bold = true)
        }
    }
}

/** RE-6、UI-10、UI-70：录音知情提示，记录告知对象。 */
@Composable
fun RecordingNoticeDialog(onDismiss: () -> Unit, onDone: (String) -> Unit) {
    var target by remember { mutableStateOf("本人") }
    Sheet("录音提示", onDismiss, buttons = { SmallButton("已告知") { onDone(target) } }) {
        Txt("本次问诊正在录音，录音加密保存在本机，用于病历核对和证据留存。")
        Txt("告知对象：", size = 14, bold = true)
        TargetPicker(target) { target = it }
    }
}

@Composable
fun ConfirmDialog(title: String, message: String, confirm: String, onCancel: () -> Unit, onConfirm: () -> Unit) {
    CupertinoAlertDialog(
        onDismissRequest = onCancel,
        title = { CupertinoText(title) },
        message = { CupertinoText(message) },
    ) {
        cancel(onClick = onCancel) { CupertinoText("取消") }
        destructive(onClick = onConfirm) { CupertinoText(confirm) }
    }
}

/** UI-72：第一次用 AI 识图时的隐私警告。 */
@Composable
fun VisionWarningDialog(onCancel: () -> Unit, onConfirm: () -> Unit) {
    var ack by remember { mutableStateOf(false) }
    Sheet("AI 识图", onCancel, buttons = { SmallButton("继续", color = if (ack) Tokens.accentAi else Tokens.greyed) { if (ack) onConfirm() } }) {
        Txt("图片会发送到 AI 服务处理，请不要上传包含患者姓名、证件号、电话等个人隐私的图片。")
        Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.clickable { ack = !ack }) {
            Txt(if (ack) "☑" else "☐", size = 20)
            Txt(" 我已知悉", bold = true)
        }
    }
}

/** UI-73：模型不支持识图，且没有配置视觉插件。 */
@Composable
fun NoVisionDialog(onClose: () -> Unit) {
    CupertinoAlertDialog(
        onDismissRequest = onClose,
        title = { CupertinoText("当前模型不支持识图") },
        message = { CupertinoText("可以在 ⋯ → API 换成支持识图的模型，或配置视觉插件（识图服务地址、密钥、模型）。") },
    ) {
        default(onClick = onClose) { CupertinoText("知道了") }
    }
}
