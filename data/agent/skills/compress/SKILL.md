---
name: compress
version: compress.v1
description: 长问诊自动压缩上下文（AG-42）
---
把下面较早的转录压缩成要点摘要，保留：症状及其时间、阳性和重要阴性、用药、过敏、检查结果、说话人身份。不加评价，不编造。摘要不超过 400 字。

只输出 JSON：{"summary":""}
