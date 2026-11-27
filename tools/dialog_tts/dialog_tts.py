#!/usr/bin/env python3
"""对话发声部件（TT-1 ~ TT-6）：把问诊剧本（纯文本）合成成多人对话录音，并输出“谁在什么时候说了什么”的标准答案。

用途：公开的中文问诊语料只有文字没有录音，用它合成测试音频，检验端侧识别、说话人区分、自动分病患、称呼识别。
合成引擎：sherpa-onnx 离线语音合成（与识别同一家，离线运行，不联网）。

剧本格式（UTF-8 文本，一行一句）：
    # 注释
    @标题 胸痛 2 小时
    医：哪里不舒服？
    患：胸口痛，两个钟头了。
    家属：他昨天晚上就说不舒服。
    护：血压一百六十，九十五。
    患(粤)：我头晕咗成个礼拜。        ← 用粤语音色（需要 --yue-model）
    [停顿 8]                          ← 停 8 秒（测长停顿）
    [换病患]                          ← 后面是下一位病患：患者、家属换新音色，答案里记下切分点
同一角色在同一病患里始终是同一个音色；医生、护士全程不换。

用法：
    python dialog_tts.py 剧本.txt -o 输出.wav --model <vits-zh-hf-fanchen-C 目录> [--yue-model <粤语模型目录>]
输出：输出.wav（16 kHz 单声道 16 位，与 App 采集格式一致）和 输出.json（标准答案）。
"""
import argparse
import glob
import json
import os
import random
import re
import sys
import wave

import numpy as np

RATE = 16000
LINE = re.compile(r'^(医|护|患|家属)(\((粤)\)|（(粤)）)?[：:](.+)$')


def load_tts(model_dir, threads):
    import sherpa_onnx
    onnx = [f for f in glob.glob(os.path.join(model_dir, '*.onnx'))]
    if not onnx:
        sys.exit(f'模型目录里没有 .onnx：{model_dir}')
    fsts = ','.join(sorted(glob.glob(os.path.join(model_dir, '*.fst'))))
    vits = sherpa_onnx.OfflineTtsVitsModelConfig(
        model=onnx[0],
        lexicon=os.path.join(model_dir, 'lexicon.txt') if os.path.exists(os.path.join(model_dir, 'lexicon.txt')) else '',
        tokens=os.path.join(model_dir, 'tokens.txt'),
        dict_dir=os.path.join(model_dir, 'dict') if os.path.isdir(os.path.join(model_dir, 'dict')) else '',
    )
    cfg = sherpa_onnx.OfflineTtsConfig(
        model=sherpa_onnx.OfflineTtsModelConfig(vits=vits, num_threads=threads, provider='cpu'),
        rule_fsts=fsts, max_num_sentences=1)
    if not cfg.validate():
        sys.exit(f'语音合成配置不完整：{model_dir}')
    return sherpa_onnx.OfflineTts(cfg)


def voice_embeddings(tts, n, model_dir, spk_model, threads):
    """每个音色合成同一句话、算一次声纹，结果缓存在模型目录里。"""
    import sherpa_onnx
    cache = os.path.join(model_dir, f'voice-embeddings-{os.path.basename(spk_model)}.npy')
    if os.path.exists(cache):
        return np.load(cache)
    ex = sherpa_onnx.SpeakerEmbeddingExtractor(sherpa_onnx.SpeakerEmbeddingExtractorConfig(model=spk_model, num_threads=threads))
    out = []
    for sid in range(n):
        a = tts.generate('您好，请问您哪里不舒服？我昨天晚上开始头痛，还有点发烧。', sid=sid, speed=1.0)
        st = ex.create_stream()
        st.accept_waveform(a.sample_rate, np.array(a.samples, dtype=np.float32))
        st.input_finished()
        e = np.array(ex.compute(st), dtype=np.float32)
        out.append(e / (np.linalg.norm(e) + 1e-9))
        if sid % 20 == 0:
            print(f'测音色声纹 {sid}/{n}', file=sys.stderr)
    arr = np.stack(out)
    np.save(cache, arr)
    return arr


def resample(x, src):
    if src == RATE:
        return x
    n = int(len(x) * RATE / src)
    return np.interp(np.linspace(0, len(x) - 1, n), np.arange(len(x)), x).astype(np.float32)


def parse(path):
    items, title = [], ''
    for raw in open(path, encoding='utf-8'):
        s = raw.strip()
        if not s or s.startswith('#'):
            continue
        if s.startswith('@标题'):
            title = s[3:].strip()
            continue
        m = re.match(r'^\[停顿\s*([\d.]+)\]$', s)
        if m:
            items.append(('pause', float(m.group(1))))
            continue
        if s == '[换病患]':
            items.append(('split', None))
            continue
        m = LINE.match(s)
        if not m:
            sys.exit(f'看不懂这一行：{s}')
        items.append(('say', (m.group(1), bool(m.group(3) or m.group(4)), m.group(5).strip())))
    return title, items


def main():
    ap = argparse.ArgumentParser(description='问诊剧本 → 多人对话录音 + 标准答案')
    ap.add_argument('script')
    ap.add_argument('-o', '--out', required=True)
    ap.add_argument('--model', required=True, help='普通话多音色 VITS 模型目录（如 vits-zh-hf-fanchen-C）')
    ap.add_argument('--yue-model', default='', help='粤语模型目录（剧本里有“患(粤)”时需要）')
    ap.add_argument('--seed', type=int, default=7)
    ap.add_argument('--threads', type=int, default=2)
    ap.add_argument('--speaker-model', default='', help='说话人声纹模型（如 3dspeaker .onnx）。给了就按实测声纹挑彼此差异大的音色（TT-11）')
    ap.add_argument('--max-sim', type=float, default=0.3, help='不同角色音色之间允许的最大声纹相似度')
    args = ap.parse_args()

    rnd = random.Random(args.seed)
    title, items = parse(args.script)
    tts = load_tts(args.model, args.threads)
    yue = load_tts(args.yue_model, args.threads) if args.yue_model else None
    n_voices = max(1, tts.num_speakers)

    used = set()
    embs = voice_embeddings(tts, n_voices, args.model, args.speaker_model, args.threads) if args.speaker_model else None

    def pick():
        if embs is not None:
            # TT-11：按实测声纹挑——和已选音色的最大相似度最小的那个（且尽量低于 --max-sim）
            cands = [v for v in range(n_voices) if v not in used]
            rnd.shuffle(cands)
            best = min(cands, key=lambda v: max([float(embs[v] @ embs[u]) for u in used] or [0.0]))
            worst = max([float(embs[best] @ embs[u]) for u in used] or [0.0])
            if worst > args.max_sim:
                print(f'提示：找不到与已选音色相似度低于 {args.max_sim} 的音色，最低为 {worst:.2f}', file=sys.stderr)
            used.add(best)
            return best
        for _ in range(200):  # 没有声纹模型时：尽量拉开编号（编号隔得远不等于声音不像）
            v = rnd.randrange(n_voices)
            if all(abs(v - u) > 3 for u in used) or len(used) > n_voices // 4:
                used.add(v)
                return v
        return rnd.randrange(n_voices)

    fixed = {'医': pick(), '护': pick()}  # 医生、护士全程同一音色
    patient_idx = 1
    voices = {}
    out = []
    segs, splits = [], []
    t = 0.6  # 开头留一点空白
    out.append(np.zeros(int(t * RATE), dtype=np.float32))
    last_role = None
    for kind, val in items:
        if kind == 'pause':
            out.append(np.zeros(int(val * RATE), dtype=np.float32))
            t += val
            last_role = None
            continue
        if kind == 'split':
            patient_idx += 1
            voices = {}
            splits.append(round(t, 3))
            continue
        role, cantonese, text = val
        key = role if role in fixed else f'{role}#{patient_idx}'
        if role in fixed:
            sid = fixed[role]
        else:
            sid = voices.setdefault(role, pick())
        engine = yue if (cantonese and yue) else tts
        if cantonese and not yue:
            print(f'提示：没有粤语模型，这一句用普通话音色合成：{text}', file=sys.stderr)
        speed = 1.0 + rnd.uniform(-0.08, 0.08)
        audio = engine.generate(text, sid=0 if engine is yue else sid, speed=speed)
        x = resample(np.array(audio.samples, dtype=np.float32), audio.sample_rate)
        gap = rnd.uniform(0.25, 0.4) if role == last_role else rnd.uniform(0.45, 0.9)
        out.append(np.zeros(int(gap * RATE), dtype=np.float32))
        t += gap
        start = t
        out.append(x)
        t += len(x) / RATE
        segs.append({'role': role, 'speaker': key, 'patient': patient_idx, 'voice': ('粤' if cantonese and yue else sid),
                     'dialect': '粤语' if cantonese else '普通话', 'text': text, 'start': round(start, 3), 'end': round(t, 3)})
        last_role = role
    out.append(np.zeros(int(1.5 * RATE), dtype=np.float32))
    pcm = np.clip(np.concatenate(out), -1, 1)
    pcm = (pcm * 0.9 * 32767).astype(np.int16)
    with wave.open(args.out, 'wb') as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(pcm.tobytes())
    truth = {'title': title, 'script': os.path.basename(args.script), 'sampleRate': RATE,
             'seconds': round(len(pcm) / RATE, 2), 'patients': patient_idx, 'splits': splits, 'segments': segs,
             'generator': 'tools/dialog_tts/dialog_tts.py', 'seed': args.seed}
    base = os.path.splitext(args.out)[0]
    json.dump(truth, open(base + '.json', 'w', encoding='utf-8'), ensure_ascii=False, indent=1)
    print(f'{args.out}：{truth["seconds"]} 秒，{len(segs)} 句，{patient_idx} 位病患')


if __name__ == '__main__':
    main()
