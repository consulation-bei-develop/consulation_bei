// 模型适配器插件（AG-14、AG-31）：OpenAI 兼容接口。
// 地址、密钥、模型名不在 JS 里出现，由出网关口按 tier/target 填入（AR-59）。
'use strict';

function parseJsonLoose(text) {
  if (typeof text !== 'string') return text;
  let t = text.trim();
  const fence = t.match(/```(?:json)?\s*([\s\S]*?)```/);
  if (fence) t = fence[1].trim();
  try {
    return JSON.parse(t);
  } catch (e) {
    const a = t.indexOf('{');
    const b = t.lastIndexOf('}');
    if (a >= 0 && b > a) return JSON.parse(t.slice(a, b + 1));
    throw new Error('模型输出不是 JSON');
  }
}

function apply(ctx) {
  const host = ctx.get('host');
  const caps = { text: true, json: true, vision: false };
  ctx.on('config', (settings) => {
    caps.vision = !!(settings && settings.modelVision);
  });
  ctx.provide('model', {
    caps,
    async chat({ skill, system, user, tier = 'main', images = [], target = 'llm', timeoutMs, maxTokens }) {
      const content = images.length
        ? [{ type: 'text', text: user }].concat(images.map((url) => ({ type: 'image_url', image_url: { url } })))
        : user;
      const body = {
        messages: [
          { role: 'system', content: system },
          { role: 'user', content },
        ],
        temperature: 0.2,
        response_format: { type: 'json_object' },
      };
      if (maxTokens) body.max_tokens = maxTokens;
      const r = await host.request({ target, tier, skill, body, timeoutMs });
      if (r.status < 200 || r.status >= 300) throw new Error(`HTTP ${r.status}`);
      const j = JSON.parse(r.body);
      const msg = j && j.choices && j.choices[0] && j.choices[0].message;
      const out = parseJsonLoose(msg ? msg.content : '');
      if (!out || typeof out !== 'object') throw new Error('模型输出结构不对');
      return out;
    },
  });
}

module.exports = { name: 'model', inject: ['host'], apply, parseJsonLoose };
