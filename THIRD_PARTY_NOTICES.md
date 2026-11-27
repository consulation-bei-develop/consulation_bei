# 第三方许可与归属

本仓库采用复合许可：项目原创内容采用 [BSD 3-Clause](LICENSE)，下表列出的上游材料沿用各自的上游许可。分发上游材料及其改编时，按相应许可保留版权声明、许可全文和适用的 NOTICE。

Original material in this repository with no upstream source is licensed under the [BSD 3-Clause License](LICENSE). Material from upstream sources remains subject to its respective upstream terms, as listed below.

## 适用范围速查

| 路径 | 许可 |
|---|---|
| [`third_party/sherpa-onnx/`](third_party/sherpa-onnx/) | Apache-2.0 |
| [`android/gradlew`](android/gradlew)、[`android/gradlew.bat`](android/gradlew.bat)、[`android/gradle/wrapper/gradle-wrapper.jar`](android/gradle/wrapper/gradle-wrapper.jar) | Apache-2.0 |
| [`data/meddb/icd10-common.json`](data/meddb/icd10-common.json) | 上游数据沿用原权利人的条款，见下表 |
| 其余所有文件 | BSD-3-Clause |

“其余所有文件”包括：主干、agent、Android 与鸿蒙两条腿的源码，构建出的 [`core/agent-bundle/agent.js`](core/agent-bundle/agent.js)，病历模板、常用语、搜索来源、设计令牌等数据文件，[`tools/dialog_tts/scripts/`](tools/dialog_tts/scripts/) 下的虚构问诊剧本，以及应用图标 [`icon.png`](icon.png) 和由它生成的各尺寸图标。

## 仓库中的上游材料

| 材料 | 仓库路径 | 许可与来源 |
|---|---|---|
| sherpa-onnx v2.0.3 C API 头文件 | [`c-api.h`](third_party/sherpa-onnx/include/sherpa-onnx/c-api/c-api.h) | Apache-2.0。头文件保留 Xiaomi Corporation 的原版权声明。[许可全文](third_party/sherpa-onnx/LICENSE) · [上游文件](https://github.com/k2-fsa/sherpa-onnx/blob/v2.0.3/sherpa-onnx/c-api/c-api.h) |
| Gradle Wrapper | [`android/gradlew`](android/gradlew)、[`android/gradlew.bat`](android/gradlew.bat)、[`gradle-wrapper.jar`](android/gradle/wrapper/gradle-wrapper.jar) | Apache-2.0。脚本保留原作者声明，JAR 内含 `META-INF/LICENSE`。[许可全文](android/gradle/wrapper/LICENSE) · [Gradle 官方校验值](https://gradle.org/release-checksums/#9.3.1) |
| 急诊常用 ICD-10 编码与中文条目 | [`icd10-common.json`](data/meddb/icd10-common.json) | 文件是人工整理的 91 条急诊常用编码小表，不是完整编码库。上游数据沿用原权利人的条款，具体版本、中文条目来源及再分发授权待核实。WHO 的 ICD-10 第六版（2019）采用 CC BY-ND 3.0 IGO，翻译或改编须获许可。[WHO 第六版版权页](https://icd.who.int/browse10/Content/statichtml/ICD10Volume2_en_2019.pdf) |

Gradle Wrapper JAR 的 SHA-256 与 Gradle 9.3.0 和 9.3.1 的官方记录一致。项目的 [`gradle-wrapper.properties`](android/gradle/wrapper/gradle-wrapper.properties) 配置下载并运行 Gradle 9.6.0。[Gradle 官方校验值](https://gradle.org/release-checksums/#9.3.0)

## 构建依赖

分发 APK、HAP 或其他二进制时，按产物实际包含的组件保留适用的版权声明、许可证全文及 NOTICE，包括传递依赖的声明。

| 组件 | 使用位置 | 上游许可 |
|---|---|---|
| nlohmann/json 3.12.0 | 共享 C++ 主干 | [MIT](https://github.com/nlohmann/json/blob/v3.12.0/LICENSE.MIT) |
| SQLite3 Multiple Ciphers 2.7.1 | 共享主干加密存储 | [MIT](https://github.com/utelle/SQLite3MultipleCiphers/blob/v2.7.1/LICENSE)。其中 SQLite 本体为[公有领域](https://sqlite.org/copyright.html)，合并源码中的其他部分沿用各自的文件声明。 |
| QuickJS-NG 0.18.0 | 共享主干的 JS 运行时 | [MIT](https://github.com/quickjs-ng/quickjs/blob/v0.18.0/LICENSE) |
| sherpa-onnx 2.0.3 和 ONNX Runtime | [`tools/fetch-sherpa.ps1`](tools/fetch-sherpa.ps1) 下载的 Android、HarmonyOS 原生库 | sherpa-onnx [Apache-2.0](https://github.com/k2-fsa/sherpa-onnx/blob/v2.0.3/LICENSE)，ONNX Runtime [MIT](https://onnxruntime.ai/docs/api/c/onnxruntime__cxx__api_8h_source.html)。预编译库所含其他组件以发行包的声明为准。 |
| AndroidX、Jetpack Compose 与 Material Icons Core | Android 界面和平台集成 | [Apache-2.0](https://android.googlesource.com/platform/frameworks/support/+/androidx-main/LICENSE.txt) |
| Kotlin Coroutines Android 1.10.2 | Android 协程 | [Apache-2.0](https://github.com/Kotlin/kotlinx.coroutines/blob/1.10.2/LICENSE.txt) |
| Compose Cupertino 0.1.0-alpha04 | Android 界面 | [Apache-2.0](https://github.com/alexzhirkevich/compose-cupertino/blob/master/LICENSE.txt) |
| Google ML Kit 中文文字识别 16.0.1 | Android 端侧 OCR | [Google ML Kit 服务条款](https://developers.google.com/ml-kit/terms) |
| NumPy、sherpa-onnx Python | `tools/dialog_tts/` 离线合成工具 | NumPy [BSD-3-Clause](https://github.com/numpy/numpy/blob/main/LICENSE.txt)，sherpa-onnx [Apache-2.0](https://github.com/k2-fsa/sherpa-onnx/blob/v2.0.3/LICENSE) |

## 运行时下载的模型

[`data/asr-models.json`](data/asr-models.json) 记录下载地址。模型权重及其配套文件沿用各模型来源的许可与使用条件。

| 模型 | 来源与许可 |
|---|---|
| 流式 Paraformer 三语识别 | [ONNX 转换版模型卡](https://huggingface.co/csukuangfj/sherpa-onnx-streaming-paraformer-trilingual-zh-cantonese-en) 指向 [ModelScope 原始模型](https://modelscope.cn/models/dengcunqin/speech_paraformer-large_asr_nat-zh-cantonese-en-16k-vocab8501-online/summary)。下载文件的具体许可待核实。 |
| 3D-Speaker ERes2Net 声纹识别 | [`data/asr-models.json`](data/asr-models.json) 指向 sherpa-onnx 发布的 ONNX 文件。[3D-Speaker 项目](https://github.com/modelscope/3D-Speaker)的代码采用 Apache-2.0，并提供原模型信息。模型权重的许可可能与代码不同，下载权重的具体许可待核实。 |
| pyannote segmentation-3.0 | [原始模型卡](https://huggingface.co/pyannote/segmentation-3.0) 标注 MIT。[ONNX 转换版](https://huggingface.co/csukuangfj/sherpa-onnx-pyannote-segmentation-3-0) 由该模型转换。 |

## 离线工具使用的模型

[`tools/dialog_tts/`](tools/dialog_tts/) 是开发用的离线合成工具，不随 App 分发。它用的模型由使用者自行下载，仓库不含这些模型，也不含合成出的测试录音。

| 模型 | 来源与许可 |
|---|---|
| vits-zh-hf-fanchen-C（多音色普通话） | [sherpa-onnx 语音合成模型发布页](https://github.com/k2-fsa/sherpa-onnx/releases/tag/tts-models) · [模型列表](https://k2-fsa.github.io/sherpa/onnx/tts/pretrained_models/vits.html)。sherpa-onnx 项目本身采用 Apache-2.0，但这不适用于各模型权重。模型的具体许可待核实。 |
| vits-cantonese-hf-xiaomaiiwn（粤语） | 同上，具体许可待核实。 |

## 设计参考

以下项目只借鉴了做法或接口约定，仓库中没有复制它们的源码。

- Agent 兼容层参考 DeepSeek Harness 和 Cordis 的插件约定。锁定提交见 [`third_party/deepseek-harness/README.md`](third_party/deepseek-harness/README.md)。[DeepSeek Harness 的 MIT 许可](https://github.com/deepseek-ai/deepseek-harness/blob/4b399c39a6d1479cd84ca591b4d7c88e24d38a96/LICENSE) · [Cordis](https://github.com/cordiverse/cordis)
- 视觉桥参考 modlens 的结构化输出契约和故障转移设计。[modlens](https://github.com/liustack/modlens)
- 说话人标记修正参考 DiarizationLM 的 TPST 方法，在主干里用 C++ 重新实现。[Google DiarizationLM](https://github.com/google/speaker-id/tree/master/DiarizationLM)（Apache-2.0）
- 分角色流程参考 pyannote 的“分段 + 声纹 + 聚类”流程、WhisperX 的“按时间重叠分配”和 diart 的滚动窗口编号对齐。[pyannote-audio](https://github.com/pyannote/pyannote-audio)（MIT） · [WhisperX](https://github.com/m-bain/whisperX)（BSD-2-Clause） · [diart](https://github.com/juanmc2005/diart)（MIT）
- 调研过 noScribe（GPL-3.0），只看做法，没有使用它的代码。[noScribe](https://github.com/kaixxx/noScribe)
