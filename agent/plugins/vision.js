// 视觉桥插件（AG-45 ~ AG-47）：照 @liustack/modlens 的做法，给纯文本主模型“装上眼睛”。
// - 读图工具 read(imageId)：图片 → 结构化证据（modlens 输出契约 v2）；
// - 多条识图通道组成故障转移链，每条可有多把密钥：鉴权失败 / 限流 / 额度用完换下一把，其他失败换下一条；
// - 证据结构不合格也换下一条；每次尝试记进执行轨迹（不记图片内容）；
// - 同一张图读过就缓存，后续直接引用。
'use strict';

const { systemPrompt } = require('./skills');
const { parseJsonLoose } = require('./model');

const KEY_ERRORS = new Set([401, 403, 429]);
const REQUIRED = ['summary', 'ocr', 'layout', 'semantics', 'visual', 'uncertainty'];

// 校验并清理证据：必填字段齐全、类型对；可选字段为 null 的删掉（与 modlens 一致）
function normalize(e) {
  if (!e || typeof e !== 'object') return null;
  for (const k of REQUIRED) if (!(k in e)) return null;
  if (typeof e.summary !== 'string') return null;
  if (!e.ocr || typeof e.ocr.full_text !== 'string') return null;
  if (!Array.isArray(e.uncertainty)) e.uncertainty = [];
  const strip = (o) => {
    if (Array.isArray(o)) return o.filter((x) => x !== null).map(strip);
    if (o && typeof o === 'object') {
      const out = {};
      for (const k of Object.keys(o)) if (o[k] !== null) out[k] = strip(o[k]);
      return out;
    }
    return o;
  };
  return strip(e);
}

function apply(ctx) {
  const host = ctx.get('host');
  const cache = new Map();

  async function attempt(route, key, dataUrl) {
    const body = {
      messages: [
        { role: 'system', content: systemPrompt('lens') },
        {
          role: 'user',
          content: [
            { type: 'text', text: '读出这张图片，按要求输出 JSON。' },
            { type: 'image_url', image_url: { url: dataUrl } },
          ],
        },
      ],
      temperature: 0,
      response_format: { type: 'json_object' },
    };
    return host.request({ target: 'vision', route, key, skill: 'lens', body, timeoutMs: 90000 });
  }

  ctx.provide('lens', {
    async read(imageId) {
      if (cache.has(imageId)) return cache.get(imageId);
      const img = host.call('image.data', { id: imageId });
      if (!img.ok) throw new Error(img.error || '读不到图片');
      const routes = (host.call('vision.routes', {}).routes) || [];
      if (!routes.length) throw new Error('没有可用的识图通道');
      const attempts = [];
      for (let r = 0; r < routes.length; r++) {
        for (let k = 0; k < Math.max(1, routes[r].keys); k++) {
          const t0 = host.now();
          let ok = false;
          let error = '';
          let next = 'route';
          try {
            const resp = await attempt(r, k, img.dataUrl);
            if (resp.status >= 200 && resp.status < 300) {
              const j = JSON.parse(resp.body);
              const msg = j && j.choices && j.choices[0] && j.choices[0].message;
              const ev = normalize(parseJsonLoose(msg ? msg.content : ''));
              if (ev) {
                ok = true;
                attempts.push({ route: routes[r].name, model: routes[r].model, key: k + 1, ok: true, ms: host.now() - t0 });
                host.call('trace', { skill: 'lens', ms: host.now() - t0, ok: true, error: routes[r].name });
                const out = { evidence: ev, meta: { route: routes[r].name, model: routes[r].model, attempts } };
                cache.set(imageId, out);
                return out;
              }
              error = '证据结构不合格';
            } else {
              error = `HTTP ${resp.status}`;
              if (KEY_ERRORS.has(resp.status)) next = 'key';
            }
          } catch (e) {
            error = String((e && e.message) || e);
          }
          if (!ok) {
            attempts.push({ route: routes[r].name, model: routes[r].model, key: k + 1, ok: false, error, ms: host.now() - t0 });
            host.call('trace', { skill: 'lens', ms: host.now() - t0, ok: false, error: `${routes[r].name}: ${error}` });
          }
          if (next === 'route') break; // 非密钥类失败：直接换下一条通道
        }
      }
      const err = new Error('所有识图通道都失败了');
      err.attempts = attempts;
      throw err;
    },
    forget(imageId) {
      cache.delete(imageId);
    },
  });
  ctx.on('reset', () => cache.clear());
}

module.exports = { name: 'vision', inject: ['host'], apply, normalize };
