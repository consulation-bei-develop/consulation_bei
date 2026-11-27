---
name: infer
version: infer.v1
description: 绿 7–10 气泡被接受后推出“疑似 XXX”（CG-26、OQ-34）
rubrics: [green]
---
医生刚接受了一个绿 7–10 级的气泡（triggerBubbleId）。结合已接受的气泡和转录，列出由它补齐关键特征的疾病，每个疾病给出支撑它的气泡 id。级数越高排越前。只列与触发气泡相关的疾病；已经推出过的疑似不要重复。这是给医生参考的提示，不是诊断。

只输出 JSON：{"suspects":[{"disease":"","level":7,"supporting":["b1"],"reason":""}]}
