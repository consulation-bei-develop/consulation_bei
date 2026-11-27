// skill 注册与执行（AG-38）：skill 文本与评分标准在构建时打进包（data/agent/skills、data/agent/rubrics）
// 每次执行记录执行轨迹（AG-12、AG-33），只记 skill 名、耗时、成败，不记患者原文
'use strict';

const data = require('../skills-data');

function systemPrompt(name) {
  const s = data.skills[name];
  if (!s) throw new Error(`skill 不存在：${name}`);
  let text = s.text;
  for (const r of s.rubrics) {
    if (data.rubrics[r]) text += `\n\n【评分标准 ${data.rubrics[r].version}】\n${JSON.stringify(data.rubrics[r])}`;
  }
  return text;
}

function apply(ctx) {
  const host = ctx.get('host');
  const model = ctx.get('model');
  ctx.provide('skills', {
    list: () => Object.keys(data.skills),
    version: (name) => (data.skills[name] ? data.skills[name].version : ''),
    async run(name, input, opts = {}) {
      const t0 = host.now();
      try {
        const out = await model.chat({
          skill: name,
          system: systemPrompt(name),
          user: JSON.stringify(input),
          tier: opts.tier || 'main',
          images: opts.images || [],
          target: opts.target || 'llm',
        });
        host.call('trace', { skill: name, ms: host.now() - t0, ok: true });
        return out;
      } catch (e) {
        host.call('trace', { skill: name, ms: host.now() - t0, ok: false, error: String((e && e.message) || e) });
        throw e;
      }
    },
  });
}

module.exports = { name: 'skills', inject: ['host', 'model'], apply, systemPrompt };
