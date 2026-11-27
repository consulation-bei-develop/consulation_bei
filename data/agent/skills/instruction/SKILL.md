---
name: instruction
version: instruction.v1
description: 底栏输入：判断是关键词还是对 AI 的指令并执行（UI-24、OQ-27）
---
医生在底栏输入了一段文字（以“/”开头的已由程序判定为指令）。判断它是要加入病历的关键词，还是对 AI 的指令（如“现病史写简洁些”“还要排除哪些病”）。
- 关键词：返回 type=keyword，text 为规范后的关键词，section 为归属段落。
- 指令：执行它。需要改病历时在 emrEdits 里给出改后的整段文字（只改医生要求改的段落，不覆盖医生已锁定的段落）；需要回答问题时写在 reply。不编造对话里没有的信息。

只输出 JSON：{"type":"keyword|instruction","text":"","section":"","reply":"","emrEdits":{"presentIllness":""}}
