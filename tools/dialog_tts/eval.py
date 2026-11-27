#!/usr/bin/env python3
"""对照标准答案评估端侧识别（TT-5）：逐句字错误率、说话人区分是否一致、各病患的分界。

用法：python eval.py 标准答案.json 转写结果.json
转写结果由 build/core/bei_transcribe 生成（主干的同一套识别与说话人聚类）。
"""
import json
import re
import sys
from collections import Counter, defaultdict

PUNCT = re.compile(r'[\s，。！？、；：“”‘’（）,.!?;:"\'()\-—…]')


def norm(s):
    return PUNCT.sub('', s)


def edit(a, b):
    d = list(range(len(b) + 1))
    for i in range(1, len(a) + 1):
        prev, d[0] = d[0], i
        for j in range(1, len(b) + 1):
            cur = d[j]
            d[j] = min(d[j] + 1, d[j - 1] + 1, prev + (a[i - 1] != b[j - 1]))
            prev = cur
    return d[len(b)]


def main():
    truth = json.load(open(sys.argv[1], encoding='utf-8'))
    hyp = json.load(open(sys.argv[2], encoding='utf-8'))
    segs = truth['segments']
    utts = hyp['utterances']
    # 按时间把每句识别结果归到重叠最多的那句标准答案
    assigned = defaultdict(list)
    for u in utts:
        best, ov = None, 0.0
        for i, s in enumerate(segs):
            o = min(u['end'], s['end'] + 0.3) - max(u['start'], s['start'] - 0.3)
            if o > ov:
                best, ov = i, o
        if best is not None:
            assigned[best].append(u)
    tot_err = tot_len = 0
    rows = []
    by_dialect = defaultdict(lambda: [0, 0])
    spk_votes = defaultdict(Counter)
    for i, s in enumerate(segs):
        ref = norm(s['text'])
        got = ''.join(norm(u['text']) for u in sorted(assigned[i], key=lambda u: u['start']))
        e = edit(ref, got)
        tot_err += e
        tot_len += len(ref)
        by_dialect[s['dialect']][0] += e
        by_dialect[s['dialect']][1] += len(ref)
        for u in assigned[i]:
            spk_votes[s['speaker']][u['speaker']] += 1
        rows.append((s['speaker'], s['text'], got, e / max(1, len(ref))))
    print(f'音频 {truth["seconds"]} 秒，标准答案 {len(segs)} 句，识别出 {len(utts)} 句，识别耗时 {hyp.get("ms", 0)} ms')
    print(f'总字错误率 CER = {tot_err / max(1, tot_len):.1%}')
    for d, (e, n) in by_dialect.items():
        print(f'  {d}：CER {e / max(1, n):.1%}（{n} 字）')
    # 说话人：每个真实说话人取得票最多的聚类编号；不同的人应落在不同编号上
    owner = {}
    print('说话人区分（真实说话人 → 识别出的编号及句数）：')
    for spk, votes in spk_votes.items():
        top, cnt = votes.most_common(1)[0]
        total = sum(votes.values())
        owner.setdefault(top, []).append(spk)
        print(f'  {spk:8s} → 编号 {top}（{cnt}/{total} 句一致）  {dict(votes)}')
    merged = {k: v for k, v in owner.items() if len(v) > 1}
    print('  不同的人被合成同一编号：' + ('无' if not merged else '；'.join(f'编号{k}: {"、".join(v)}' for k, v in merged.items())))
    print('逐句（字错误率高于 15% 的）：')
    for spk, ref, got, r in rows:
        if r > 0.15:
            print(f'  [{spk}] {r:.0%}\n    原文：{ref}\n    识别：{got}')


if __name__ == '__main__':
    main()
