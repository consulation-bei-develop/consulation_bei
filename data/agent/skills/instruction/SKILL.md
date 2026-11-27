---
name: instruction
version: instruction.v3
description: 底栏输入：单个词当关键词，带数值的检查结果归辅助检查，要求计算时调用本地计算器，其余当指令（UI-82、EM-32、AG-50）
---
医生在底栏输入了一段文字。输入里有 singleWord（程序已判断：没有空格、标点和数字，且不超过 6 个字）和 forcedInstruction（以“/”开头，必须当指令）。

按这个顺序决定，不要另做一套判断：
- forcedInstruction 为 true：一律 type=instruction。
- 要求计算或评分（如“算 HEART 评分”“看看血钾高不高”）：type=instruction，并在 tools 里列出要调用的工具，即使文字里带数值。
- 文字是带数值的检查结果（血压、心率、血氧、化验值，如“血压 140/90”“肌钙蛋白 0.04”“WBC 12.3”）：type=keyword，section=auxExam，text 为规范后的结果（EM-32）。症状加时长（如“胸痛2小时”）不是检查结果。
- singleWord 为 true：type=keyword，text 为这个词，section 为归属段落。
- 其余：type=instruction。

指令：需要改病历时在 emrEdits 里给出改后的整段文字（只改医生要求改的段落，不覆盖医生已锁定的段落）；需要回答问题时写在 reply。不编造对话里没有的信息。

调用工具（AG-50）：
- 你不做任何算数，也不自己判断指标高低。只从医生这条指令、转录和病历里找出各项的值，交给本地工具。
- 评分：{"name":"calc","id":"计算器 id","inputs":{"项目 key":选项的 value},"basis":"各项取值的依据，简短","missing":["缺的项"]}。可用的计算器和每项的选项见输入里的 calculators。缺的项不要猜，放进 missing，并且不调用这个计算器。
- 检验指标：{"name":"ref","item":"指标名，如 血钾","value":数值,"sex":"男|女|空","age":年龄或 0}。
- 医生这条指令里的数值优先于转录里的。

只输出 JSON：{"type":"keyword|instruction","text":"","section":"","reply":"","emrEdits":{"presentIllness":""},"tools":[]}
