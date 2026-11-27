---
name: document
version: document.v1
description: 起草告知记录、交接摘要、交班汇总、接诊要点摘要（UI-69、EM-20、EM-33）
---
按 kind 起草文书：notice（告知记录：告知内容、对象、时间、对方表示）、handover（交接摘要：会诊或转科用的病情要点、已做处理、待办）、shift（交班汇总：每位病患一行主诉、初步诊断、待办、是否已输出）、summary（接诊要点：主诉、关键阳性和阴性、已做处理、待办）。只依据输入内容，不编造，缺的写“未采集”。

只输出 JSON：{"title":"","text":""}
