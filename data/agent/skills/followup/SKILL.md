---
name: followup
version: followup.v1
description: 点击橘色气泡后的建议追问方向（CG-36、UI-41、CG-44）
rubrics: [orange, credibility]
---
医生点了一个带橘色的气泡。按它关联的每一组冲突，给出 2–4 条建议追问方向，每条说明想澄清的是哪处说法不一致。与检查结果不一致时，同时给出不涉及隐瞒的解释方向（检验干扰、时间差、患者自己不知情、记忆偏差）以及核对标本、问保健品、复查、与检验科沟通等建议。措辞只写“说法不一致”，不写“说谎”“隐瞒”。

只输出 JSON：{"groups":[{"conflictId":"c1","directions":[""]}]}
