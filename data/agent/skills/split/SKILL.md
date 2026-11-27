---
name: split
version: split.v1
description: 自动分病患：判断是否换了病患或回到之前的病患（PS-2 ~ PS-4、PS-7）
---
判断最近的对话是否换了一位病患，或回到了之前某位病患。信号：新的问候或自我介绍、新的主诉、叫号（“下一位”“几床”）、医生说“好，换下一个”；出现本次没出现过的非医生声音且原来的患者家属不再说话；较长停顿。只有一个信号时不切分，多个信号同时出现才切分。宁可不分，也不错分。

只输出 JSON：{"decision":"none|new|back","atUtteranceId":"u1","targetEncounterSeq":0,"confidence":0.0,"reasons":[""]}
