<p align="center"><img src="icon.png" width="128" alt="狈助手"></p>

# 狈助手（consulation_bei）

急诊医生用的问诊助手，同时支持 Android 与 HarmonyOS NEXT。把医患对话（含方言）实时转成文字，按需由 AI 提示该追问的地方、起草急诊病历，再经数据线生成"复制页"粘贴进医院的病历系统；录音全程加密留存。

> 状态：v0（2026-11）。共享主干在电脑上测试通过；Android 调试包可以编译，尚未在真机上系统验证；鸿蒙腿尚未编译。

## 两种模式

| 模式 | 做什么 | 数据去向 |
|---|---|---|
| 基础模式 | 端侧语音转录（断网可用，不区分说话人）、录音加密留存与校验、医生自己写病历、复制页输出、快捷搜索 | 不出手机（搜索词除外） |
| AI 赋能模式 | 在基础模式之上：按声纹和内容区分说话人、关键词气泡与绿/橘评级、疑似与检查建议、追问方向、自动撰写病历、自动分病患、图片识读 | 文字去标识化后发往所配置的大模型服务（默认 DeepSeek，需自己填密钥） |

## 代码结构（倒 Y 形：一份主干，两条平台腿）

| 目录 | 内容 |
|---|---|
| `core/` | 共享主干，C++17：对外 C 接口（`core/api/bei_core.h`）、加密存储（SQLite3 Multiple Ciphers）、录音分段与哈希链、端侧识别与说话人分离（运行时加载 sherpa-onnx）、出网关口、内嵌 QuickJS 的 agent 宿主、病历与复制页、计算器 |
| `agent/` | AI agent 插件（编排、模型适配、视觉桥、skill 执行），`node tools/build_agent.js` 打包成 `core/agent-bundle/agent.js` |
| `data/` | skill 与评分标准、病历模板、ICD 小表、搜索来源、识别模型清单、设计令牌 |
| `android/` | Android 腿：Kotlin + Jetpack Compose + compose-cupertino，JNI 绑定主干 |
| `harmony/` | 鸿蒙腿：ArkTS + ArkUI，Node-API 绑定主干 |
| `tools/` | 构建与生成脚本；`tools/dialog_tts/` 把问诊剧本合成多人录音并评估识别与说话人区分 |
| `third_party/` | sherpa-onnx C 接口头文件；DeepSeek Harness 定制分支的锁定版本与拉取说明 |

## 构建

```powershell
# 主干单元测试（Windows，需要 VS 2022+ C++ 生成工具与 Ninja；首次会自动下载依赖源码）
tools\build-core-tests.bat

# agent 包（改了 agent/ 或 data/agent/ 之后）
node tools\build_agent.js

# 识别库（两条腿共用的 sherpa-onnx 预编译库，放进各自的打包目录）
powershell -ExecutionPolicy Bypass -File tools\fetch-sherpa.ps1

# Android（JDK 17+，ANDROID_HOME 指向 SDK；需要 NDK 29 与 CMake 4.1）
cd android
.\gradlew.bat :app:assembleDebug

# 鸿蒙：先同步资源，再用 DevEco Studio 打开 harmony/
python tools\sync_harmony_assets.py
```

识别模型和说话人模型不随安装包分发，在 App 的 ⋯ → 本地缓存 里下载（默认经 hf-mirror.com）。

## 设计手册

完整设计手册在团队的私有仓库里。代码注释中的 `RE-24`、`DA-30` 这类编号就是手册条目编号。

## 第三方组件

主要依赖（各自的许可见其仓库）：sherpa-onnx（Apache-2.0）、SQLite3 Multiple Ciphers（MIT）、quickjs-ng（MIT）、nlohmann/json（MIT）、compose-cupertino（Apache-2.0）、Google ML Kit 中文文字识别（ML Kit 条款）。模型：pyannote segmentation-3.0（MIT）、3D-Speaker 声纹模型、流式 Paraformer 三语识别模型。
