// 主控 agent（编排器，AG-2 ~ AG-4、AG-8、AG-15、AG-19 ~ AG-26、AG-42）
// 事件驱动：新转录句、气泡操作、底栏指令、切到病历工作台等；决定调用哪个 skill，把结果作为“提议”交回主干校验。
'use strict';

const MAX_LINES_FULL = 60; // 超过就压缩较早的转录（AG-42）
const KEEP_RECENT = 30;

function apply(ctx) {
  const host = ctx.get('host');
  const skills = ctx.get('skills');
  const model = ctx.get('model');

  const st = {
    encounterId: '',
    analyzing: false,
    rerun: false,
    lastApplied: 0,
    timer: null,
    sinceIdentity: 0,
    sinceSplit: 0,
    splitTimer: null,
    summary: '',
    summarizedUpTo: 0,
    compressing: false,
    busy: {},
    unseen: [],
  };

  function setBusy(k, v) {
    if (v) st.busy[k] = true;
    else delete st.busy[k];
    host.call('status', { busy: st.busy });
  }

  function context(extra) {
    const c = host.call('context', extra || {});
    if (c.encounterId !== st.encounterId) {
      st.encounterId = c.encounterId;
      st.summary = '';
      st.summarizedUpTo = 0;
      st.unseen = [];
    }
    return c;
  }

  // 长问诊：较早的转录换成摘要，引用原文时仍回到本地原始转录（AG-9、AG-42）
  function linesFor(c) {
    const lines = c.lines || [];
    if (lines.length <= MAX_LINES_FULL || !st.summary) return { summary: '', lines };
    return { summary: st.summary, lines: lines.slice(st.summarizedUpTo) };
  }

  async function maybeCompress(c) {
    const lines = c.lines || [];
    if (lines.length <= MAX_LINES_FULL || st.compressing) return;
    const upTo = lines.length - KEEP_RECENT;
    if (upTo <= st.summarizedUpTo + 10) return;
    st.compressing = true;
    try {
      const r = await skills.run('compress', { previousSummary: st.summary, lines: lines.slice(st.summarizedUpTo, upTo) }, { tier: 'fast' });
      if (c.encounterId === st.encounterId && r && typeof r.summary === 'string') {
        st.summary = r.summary;
        st.summarizedUpTo = upTo;
      }
    } catch (e) {
      host.log('warn', `压缩失败：${e.message}`);
    } finally {
      st.compressing = false;
    }
  }

  function keyBubbles(c) {
    return (c.bubbles || []).filter((b) => b.status !== 'rejected');
  }

  // ---------------- 关键词 + 评级 + 冲突（合并为一次调用，AG-15）
  function scheduleAnalyze(ms) {
    if (st.analyzing) { st.rerun = true; return; }
    if (st.timer) return; // 连续说话不再把已排定的分析无限后推
    st.timer = ctx.setTimeout(() => {
      st.timer = null;
      analyze();
    }, Math.min(ms, 800));
  }

  async function analyze() {
    if (st.analyzing) {
      st.rerun = true;
      return;
    }
    st.analyzing = true;
    st.rerun = false;
    setBusy('analyze', true);
    try {
      const c = context();
      const { summary, lines } = linesFor(c);
      if (!lines.length) return;
      const fresh = st.unseen.splice(0, st.unseen.length);
      const ids = [];
      const seen = {};
      for (const id of fresh.concat(lines.slice(-6).map((l) => l.id))) {
        if (id && !seen[id]) { seen[id] = true; ids.push(id); }
      }
      const input = {
        earlierSummary: summary,
        lines,
        newLineIds: ids.slice(-12),
        bubbles: keyBubbles(c),
        rejectedTexts: (c.bubbles || []).filter((b) => b.status === 'rejected').map((b) => b.text),
        openConflicts: (c.conflicts || []).filter((x) => x.status === 'open'),
        askedConflicts: (c.conflicts || []).filter((x) => x.status === 'asked'),
        emr: c.emr,
        linkedHistory: c.linked,
      };
      const result = await skills.run('analyze', input, { tier: 'fast' });
      // AG-8：结果过期（期间又来了新事件）且上次应用不久，丢弃并以最新状态重算；否则先应用再重算，避免持续说话时永远刷不出颜色
      const stale = st.rerun && host.now() - st.lastApplied < 5000;
      if (!stale && c.encounterId === st.encounterId) {
        host.call('propose.analyze', { encounterId: c.encounterId, result });
        st.lastApplied = host.now();
      }
      maybeCompress(c);
    } catch (e) {
      host.log('warn', `analyze 失败：${e.message}`);
    } finally {
      st.analyzing = false;
      setBusy('analyze', false);
      if (st.rerun) scheduleAnalyze(50);
    }
  }

  // ---------------- 身份判断（DA-24）
  async function identity() {
    st.sinceIdentity = 0;
    try {
      const c = context();
      const lines = (c.lines || []).filter((l) => l.speaker !== undefined && l.speaker > 0).slice(-40);
      if (lines.length < 2) return;
      // DA-31：交给模型的是带说话人标记的文本，它只改标记不改字
      const result = await skills.run('identity', { lines: lines.map((l) => ({ id: l.id, tagged: l.tagged || `<${l.speaker}>${l.text}` })) }, { tier: 'fast' });
      if (c.encounterId === st.encounterId) host.call('propose.identity', { encounterId: c.encounterId, result });
    } catch (e) {
      host.log('warn', `identity 失败：${e.message}`);
    }
  }

  // ---------------- 自动分病患（PS、AG-23）
  async function splitCheck() {
    st.sinceSplit = 0;
    try {
      const c = context({ withRecent: true });
      const lines = c.lines || [];
      if (lines.length < 6) return;
      const result = await skills.run(
        'split',
        {
          recentLines: lines.slice(-14).map((l) => ({ id: l.id, speaker: l.speaker, role: l.role, text: l.text })),
          currentChief: c.emr && c.emr.chiefComplaint ? c.emr.chiefComplaint.text : '',
          currentSeq: c.seq,
          recentEncounters: c.recentEncounters,
        },
        { tier: 'fast' }
      );
      if (c.encounterId === st.encounterId && result && result.decision && result.decision !== 'none')
        host.call('propose.split', { encounterId: c.encounterId, result });
    } catch (e) {
      host.log('warn', `split 失败：${e.message}`);
    }
  }

  // ---------------- 单次任务
  async function task(kind, fn, onFail) {
    setBusy(kind, true);
    try {
      await fn();
    } catch (e) {
      host.log('warn', `${kind} 失败：${e.message}`);
      if (onFail) onFail(e);
    } finally {
      setBusy(kind, false);
    }
  }

  function openWriting(ev, c, kind) {
    const left = ev.deadline - host.now();
    if (!ev.writeId || left <= 0) return;
    const recent = (c.lines || []).slice(-8).map((line) => String(line.text || '').slice(0, 150));
    const confirmed = Object.entries(c.emr || {}).filter(([, value]) => value.confirmed || value.source === 'doctor')
      .slice(0, 6).map(([key, value]) => [key, String(value.text || '').slice(0, 180)]);
    model.chat({
      skill: 'writing-opening', tier: 'fast', timeoutMs: left, maxTokens: 120,
      system: '根据医生指令和可见证据，立即写一条可读、可独立审核的正文。保留否定、时间、数字与英文术语。只引用已有事实，不能把问句当事实。不要输出进度、标题、解释或复述指令。证据不足时返回空字符串。只返回 JSON 对象 {"text":"正文"}。',
      user: JSON.stringify({ kind, instruction: ev.text || '', confirmed, recent,
        accepted: keyBubbles(c).filter((b) => b.status === 'accepted').slice(-8).map((b) => b.text) }),
    }).then((result) => {
      if (typeof result.text === 'string' && result.text.trim())
        host.call('propose.writingStart', { encounterId: c.encounterId, writeId: ev.writeId, result: { text: result.text.trim() } });
    }).catch(() => {}); // 正式结果和主干的首字时限不依赖快速请求返回。
  }

  function writingFailed(ev, kind, error) {
    host.call('propose.failed', { encounterId: ev.encounterId, writeId: ev.writeId, kind, docKind: ev.kind,
      error: `AI 暂不可用：${error.message}` });
  }

  ctx.on('utterance', (ev) => {
    if (ev && ev.id) st.unseen.push(ev.id);
    scheduleAnalyze(600);
    if (++st.sinceIdentity >= 3) identity();
    if (++st.sinceSplit >= 4) splitCheck();
    // 较长停顿后再查一次是否换了病患（PS-2 第 3 条）
    if (st.splitTimer) ctx.clearTimeout(st.splitTimer);
    st.splitTimer = ctx.setTimeout(() => splitCheck(), 20000);
  });
  ctx.on('transcript.revised', (ev) => {
    if (ev && ev.id) st.unseen.push(ev.id);
    scheduleAnalyze(200);
  });
  ctx.on('bubble', () => scheduleAnalyze(150)); // CG-35：点选/拒绝/已问即刷新
  ctx.on('diarized', () => identity());
  ctx.on('regrade', () => {
    scheduleAnalyze(100);
    identity(); // 切回 AI 赋能模式或换病患后先判断一次身份
  });
  ctx.on('ocrText', () => scheduleAnalyze(100));
  // DA-38、DA-39：声纹只提供时间线。分句由这一事件交给大模型；分析要等句子入库之后。
  ctx.on('segment', (ev) =>
    task(
      'segment',
      async () => {
        const c = context();
        const result = await skills.run('segment', { draftId: ev.draftId, text: ev.text, voice: ev.voice || [] });
        if (c.encounterId === st.encounterId)
          host.call('propose.segment', { encounterId: c.encounterId, draftId: ev.draftId, result: result || { sentences: [] } });
      },
      () => {
        const c = context();
        host.call('propose.segment', { encounterId: c.encounterId, draftId: ev.draftId, result: { sentences: [] } });
      }
    )
  );
  ctx.on('reset', () => {
    st.summary = '';
    st.summarizedUpTo = 0;
    st.sinceIdentity = 0;
    st.sinceSplit = 0;
  });

  ctx.on('infer', (ev) =>
    task('infer', async () => {
      const c = context();
      const result = await skills.run('infer', {
        triggerBubbleId: ev.bubbleId,
        bubbles: keyBubbles(c),
        lines: linesFor(c).lines.slice(-KEEP_RECENT),
      });
      host.call('propose.suspects', { encounterId: c.encounterId, triggerBubbleId: ev.bubbleId, result });
    })
  );

  ctx.on('exams', (ev) =>
    task('exams', async () => {
      const c = context();
      const result = await skills.run('exams', {
        disease: ev.disease,
        bubbles: keyBubbles(c),
        auxExam: c.emr && c.emr.auxExam ? c.emr.auxExam.text : '',
        lines: linesFor(c).lines.slice(-KEEP_RECENT),
      });
      host.call('propose.exams', { encounterId: c.encounterId, suspectBubbleId: ev.bubbleId, result });
    })
  );

  ctx.on('followup', (ev) =>
    task('followup', async () => {
      const c = context();
      const conflicts = (c.conflicts || []).filter((x) => x.status === 'open' && (x.a === ev.bubbleId || x.b === ev.bubbleId));
      const ids = new Set();
      conflicts.forEach((x) => (x.evidence || []).forEach((i) => ids.add(i)));
      const result = await skills.run('followup', {
        bubble: (c.bubbles || []).find((b) => b.id === ev.bubbleId),
        conflicts,
        related: (c.bubbles || []).filter((b) => conflicts.some((x) => x.a === b.id || x.b === b.id)),
        evidenceLines: (c.lines || []).filter((l) => ids.has(l.id)),
      });
      host.call('propose.followups', { encounterId: c.encounterId, bubbleId: ev.bubbleId, result });
    })
  );

  // AG-50：一条指令调用本地计算工具。算数只在主干里做，结果带出处，作为 AI 建议写进辅助检查
  function calculatorsBrief() {
    const r = host.call('calc.list', {});
    return (r.items || []).map((c) => ({
      id: c.id,
      name: c.name,
      fields: (c.fields || []).map((f) => ({ key: f.key, label: f.label, type: f.type, options: (f.options || []).map((o) => ({ label: o.label, value: o.value })) })),
    }));
  }
  function runTools(result) {
    const tools = Array.isArray(result.tools) ? result.tools.slice(0, 6) : [];
    if (!tools.length) return;
    const lines = [];
    const called = [];
    for (const t of tools) {
      if (t && t.name === 'calc' && t.id) {
        if (Array.isArray(t.missing) && t.missing.length) {
          lines.push(`${t.id.toUpperCase()} 待补：${t.missing.join('、')}`);
          continue;
        }
        const r = host.call('calc.compute', { id: t.id, inputs: t.inputs || {} });
        if (r && r.ok) {
          called.push(r.text.split(' ')[0] + ' 评分');
          lines.push(`${r.text}${r.source ? `（${r.source}）` : ''}${t.basis ? `；依据：${t.basis}` : ''}`);
        }
      } else if (t && t.name === 'ref' && t.item) {
        const r = host.call('ref.lookup', { item: String(t.item), value: Number(t.value) || 0, sex: t.sex || '', age: Number(t.age) || 0 });
        if (r && r.ok) {
          called.push('参考区间');
          lines.push(r.text);
        }
      }
    }
    if (!lines.length) return;
    lines.push('算数由本地计算器完成');
    result.type = 'instruction';
    result.toolLines = lines;
    const head = called.length ? `调用：${[...new Set(called)].join(' · ')} ✓。` : '';
    result.reply = `${head}${result.reply || '结果已写成辅助检查的建议，请审核'}`;
  }

  ctx.on('instruction', (ev) =>
    task(
      'instruction',
      async () => {
        const c = context();
        const oneWord = (text) => {
          const t = String(text || '').trim();
          if (!t || [...t].length > 6) return false;
          return !/[\s\d，。！？、；：,.!?;:/]/.test(t);
        };
        if (ev.forced || !(typeof ev.singleWord === 'boolean' ? ev.singleWord : oneWord(ev.text))) openWriting(ev, c, 'instruction');
        const result = await skills.run('instruction', {
          text: ev.text,
          forcedInstruction: !!ev.forced,
          singleWord: typeof ev.singleWord === 'boolean' ? ev.singleWord : oneWord(ev.text),
          focusSection: ev.focusSection,
          emr: c.emr,
          lockedSections: Object.keys(c.emr || {}).filter((k) => c.emr[k].locked),
          bubbles: keyBubbles(c),
          lines: linesFor(c).lines.slice(-KEEP_RECENT),
          calculators: calculatorsBrief(),
        });
        if (ev.forced && result.type === 'keyword') result.type = 'instruction';
        runTools(result);
        host.call('propose.instruction', { encounterId: c.encounterId, writeId: ev.writeId, text: ev.text, result });
      },
      (e) => writingFailed(ev, 'instruction', e)
    )
  );

  // EM-26：切到病历工作台即撰写；权重由输入的组织方式体现
  ctx.on('emr', (ev) =>
    task('emr', async () => {
      const c = context();
      openWriting(ev, c, 'emr');
      const emr = c.emr || {};
      const doctorWritten = {};
      for (const k of Object.keys(emr)) if (['doctor', 'mixed', 'bubble', 'manual'].includes(emr[k].source) && emr[k].text) doctorWritten[k] = emr[k].text;
      const bubbles = c.bubbles || [];
      const result = await skills.run('emr', {
        priority1_doctorWrittenSections: doctorWritten,
        priority2_doctorInputs: c.doctorInputs,
        priority3_accepted: bubbles.filter((b) => b.status === 'accepted'),
        priority4_revisedLines: (c.lines || []).filter((l) => l.revisedByDoctor),
        priority5_transcript: linesFor(c),
        pendingBubbles: bubbles.filter((b) => b.status === 'pending'),
        rejectedTexts: bubbles.filter((b) => b.status === 'rejected').map((b) => b.text),
        lockedSections: Object.keys(emr).filter((k) => emr[k].locked),
        linked: c.linked,
        memory: c.memory,
      });
      if (c.encounterId === st.encounterId) host.call('propose.emr', { encounterId: c.encounterId, writeId: ev.writeId, result });
    }, (e) => writingFailed(ev, 'emr', e))
  );

  ctx.on('vision', (ev) =>
    task(
      'vision',
      async () => {
        const c = context();
        let result;
        if (ev.source === 'model') {
          // 主模型自带识图：直接看图（PI-25）
          const img = host.call('image.data', { id: ev.imageId });
          if (!img.ok) throw new Error(img.error);
          result = await skills.run('vision', { note: '急诊问诊中医生上传的图片' }, { images: [img.dataUrl], target: 'llm' });
        } else {
          // 纯文本主模型：视觉桥先把图变成结构化证据，主模型读证据（AG-46 第 2 条）
          const lens = ctx.get('lens');
          const read = await lens.read(ev.imageId);
          result = await skills.run('vision', { note: '急诊问诊中医生上传的图片（下面是视觉桥读出的证据）', evidence: read.evidence });
          result.evidence = read.evidence;
          result.meta = read.meta;
        }
        host.call('propose.vision', { encounterId: c.encounterId, imageId: ev.imageId, result });
      },
      () => host.call('propose.failed', { encounterId: st.encounterId, kind: 'vision', imageId: ev.imageId })
    )
  );

  ctx.on('document', (ev) =>
    task(
      'document',
      async () => {
        const c = context();
        openWriting(ev, c, ev.kind);
        const result = await skills.run('document', {
          kind: ev.kind,
          lines: linesFor(c),
          emr: c.emr,
          bubbles: keyBubbles(c),
          encounters: ev.encounters,
        });
        host.call('propose.document', { encounterId: c.encounterId, writeId: ev.writeId, kind: ev.kind, result });
      },
      (e) => writingFailed(ev, 'document', e)
    )
  );

  // MB-22：接诊结束后对比 AI 草稿与医生最终版本，维护长期记忆文件
  ctx.on('encounterEnd', (ev) =>
    task('memory', async () => {
      const fin = ev.final || {};
      const changed = Object.keys(fin).some((k) => fin[k].source !== 'ai' && fin[k].text);
      if (!changed) return;
      const c = host.call('context', {});
      const result = await skills.run('memory', { aiVersion: ev.aiVersion || {}, finalVersion: fin, currentMemory: c.memory }, { tier: 'fast' });
      host.call('propose.memory', { result });
    })
  );
}

module.exports = { name: 'orchestrator', inject: ['host', 'skills', 'model'], apply };
