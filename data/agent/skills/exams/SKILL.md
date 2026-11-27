---
name: exams
version: exams.v1
description: “疑似 XXX”被接受后联想建议检查（CG-27、CG-48）
---
医生接受了“疑似 {disease}”。列出该疾病建议完善的检查，每条附依据（指南或教科书要点，写来源名称）。转录或病历里已经做过、已经有结果的检查不要再推荐。用药前必须排除的项目（如用药前的妊娠试验）mustExcludeBeforeTreatment=true。最多 6 条。

只输出 JSON：{"items":[{"text":"","basis":"","mustExcludeBeforeTreatment":false}]}
