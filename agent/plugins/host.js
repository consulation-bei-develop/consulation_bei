// 宿主插件：把 C++ 主干提供的 __bei 包装成服务（AG-37 第 2、3 条）
// 能力只有：调主干命令（读上下文、写提议）、经出网关口发请求、计时器、日志。没有文件写入、子进程、任意联网。
'use strict';

const bei = globalThis.__bei;
const pending = new Map();
let nextReq = 1;
const timers = new Map();
let nextTimer = 1;

globalThis.__beiResolve = (id, status, body) => {
  const p = pending.get(id);
  if (!p) return;
  pending.delete(id);
  p.resolve({ status, body });
};

globalThis.__beiTimer = (id) => {
  const fn = timers.get(id);
  timers.delete(id);
  if (fn) fn();
};

if (typeof globalThis.setTimeout !== 'function') {
  globalThis.setTimeout = (fn, ms) => {
    const id = nextTimer++;
    timers.set(id, fn);
    bei.setTimer(id, ms || 0);
    return id;
  };
  globalThis.clearTimeout = (id) => {
    timers.delete(id);
    bei.clearTimer(id);
  };
}
if (typeof globalThis.console === 'undefined') {
  globalThis.console = {
    log: (...a) => bei.log('info', a.join(' ')),
    warn: (...a) => bei.log('warn', a.join(' ')),
    error: (...a) => bei.log('error', a.join(' ')),
  };
}

const host = {
  call(method, params) {
    const r = JSON.parse(bei.call(method, JSON.stringify(params || {})));
    return r;
  },
  request(spec) {
    return new Promise((resolve, reject) => {
      const id = nextReq++;
      pending.set(id, { resolve, reject });
      const err = bei.request(id, JSON.stringify(spec));
      if (err) {
        pending.delete(id);
        reject(new Error(err));
      }
    });
  },
  log(level, msg) {
    bei.log(level, String(msg));
  },
  now() {
    return bei.now();
  },
};

function apply(ctx) {
  ctx.provide('host', host);
  ctx.effect(() => {
    for (const [, p] of pending) p.reject(new Error('agent 已停止'));
    pending.clear();
    timers.clear();
  });
}

module.exports = { name: 'host', apply, host };
