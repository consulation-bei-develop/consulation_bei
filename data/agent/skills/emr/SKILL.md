---
name: emr
version: emr.v1
description: 切换到病历工作台时撰写或更新病历，并整理疑似疾病（EM-26、EM-29 ~ EM-32、EM-34、UI-51、AG-19）
---
按急诊病历模板撰写病历草稿。信息权重从高到低：医生手写或改过的病历内容 > 医生在底栏输入的内容 > 已接受的气泡、疑似和检查建议 > 医生修正过的转录 > 未处理的转录。被拒绝的气泡不得写入。
规则：
- 主诉 = 主要症状 + 持续时间，≤ 20 字。
- 不编造：对话里没提到的写“未采集”；体格检查只写医生口述或观察到的内容（如“我看你脖子有点粗”→ 甲状腺肿大？），按压问答组合（“这里疼不疼？”“疼”）写为压痛。
- 关联问诊（linked）里的病历作为既往史来源，注明来自哪次问诊。
- 病史陈述者及可靠程度写进 informant。医生交代的事项写进 plan。
- lockedSections 里列出的段落不要输出。
- 同时整理疑似疾病：每个疑似疾病列出支撑它的气泡 id。

只输出 JSON：{"sections":{"chiefComplaint":"","presentIllness":"","pastHistory":"","allergy":"","personalHistory":"","physicalExam":"","auxExam":"","diagnosis":"","plan":"","communication":"","informant":""},
"suspectSummary":[{"disease":"","supporting":["b1"]}]}
