// 主控 agent（编排器，AG-2 ~ AG-4、AG-8、AG-15、AG-19 ~ AG-26、AG-42）
// 事件驱动：新转录句、气泡操作、底栏指令、切到病历工作台等；决定调用哪个 skill，把结果作为“提议”交回主干校验。
'use strict';

const MAX_LINES_FULL = 60; // 超过就压缩较早的转录（AG-42）
const KEEP_RECENT = 30;

function apply(ctx) {
  const host = ctx.get('host');
  const skills = ctx.get('skills');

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
    if (st.timer) ctx.clearTimeout(st.timer);
    st.timer = ctx.setTimeout(() => {
      st.timer = null;
      analyze();
    }, ms);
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
      const input = {
        earlierSummary: summary,
        lines,
        newLineIds: lines.slice(-6).map((l) => l.id),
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

  ctx.on('utterance', () => {
    scheduleAnalyze(600);
    if (++st.sinceIdentity >= 3) identity();
    if (++st.sinceSplit >= 4) splitCheck();
    // 较长停顿后再查一次是否换了病患（PS-2 第 3 条）
    if (st.splitTimer) ctx.clearTimeout(st.splitTimer);
    st.splitTimer = ctx.setTimeout(() => splitCheck(), 20000);
  });
  ctx.on('bubble', () => scheduleAnalyze(150)); // CG-35：点选/拒绝/已问即刷新
  ctx.on('regrade', () => {
    scheduleAnalyze(100);
    identity(); // 切回 AI 赋能模式或换病患后先判断一次身份
  });
  ctx.on('ocrText', () => scheduleAnalyze(100));
  ctx.on('diarized', () => identity()); // 声纹分离刚更新：按内容复核一遍（DA-31）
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

  ctx.on('instruction', (ev) =>
    task(
      'instruction',
      async () => {
        const c = context();
        const result = await skills.run('instruction', {
          text: ev.text,
          forcedInstruction: !!ev.forced,
          focusSection: ev.focusSection,
          emr: c.emr,
          lockedSections: Object.keys(c.emr || {}).filter((k) => c.emr[k].locked),
          bubbles: keyBubbles(c),
          lines: linesFor(c).lines.slice(-KEEP_RECENT),
        });
        if (ev.forced && result.type === 'keyword') result.type = 'instruction';
        host.call('propose.instruction', { encounterId: c.encounterId, text: ev.text, result });
      },
      (e) => host.call('propose.failed', { encounterId: st.encounterId, kind: 'instruction', error: `AI 暂不可用：${e.message}` })
    )
  );

  // EM-26：切到病历工作台即撰写；权重由输入的组织方式体现
  ctx.on('emr', () =>
    task('emr', async () => {
      const c = context();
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
      if (c.encounterId === st.encounterId) host.call('propose.emr', { encounterId: c.encounterId, result });
    })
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
        const result = await skills.run('document', {
          kind: ev.kind,
          lines: linesFor(c),
          emr: c.emr,
          bubbles: keyBubbles(c),
          encounters: ev.encounters,
        });
        host.call('propose.document', { encounterId: c.encounterId, kind: ev.kind, result });
      },
      () => host.call('propose.failed', { encounterId: st.encounterId, kind: 'document', docKind: ev.kind })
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

module.exports = { name: 'orchestrator', inject: ['host', 'skills'], apply };
