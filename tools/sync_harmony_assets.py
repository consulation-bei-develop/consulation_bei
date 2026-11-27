#!/usr/bin/env python3
"""把主干要用的数据文件和 agent 包复制进鸿蒙腿的 rawfile（Android 腿由 Gradle 直接引用，不需要复制）。"""
import pathlib, shutil
root = pathlib.Path(__file__).resolve().parent.parent
raw = root / 'harmony/entry/src/main/resources/rawfile'
items = ['emr-templates/emergency-default.json', 'emr-templates/emergency-brief.json', 'meddb/icd10-common.json',
         'meddb/phrases-default.json', 'search-sources.json', 'asr-models.json']
for f in items:
    (raw / f).parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(root / 'data' / f, raw / f)
shutil.copy2(root / 'core/agent-bundle/agent.js', raw / 'agent.js')
print('rawfile 已同步：', len(items) + 1, '个文件')
