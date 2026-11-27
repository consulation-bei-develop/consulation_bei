// agent 内核兼容层（AG-44、AR-62）
// 只实现 dsh / Cordis 的四样基础能力：上下文、插件、服务、事件，外加“卸载即撤销”。
// 不做插件安装、不做热替换、不做配置协调。AG-41 验证通过后，换成裁剪后的 dsh（含 Cordis），插件写法不变。
'use strict';

let pluginSeq = 0;

class Context {
  constructor(parent, name) {
    this.parent = parent || null;
    this.root = parent ? parent.root : this;
    this.name = name || (parent ? 'anonymous' : 'root');
    this.services = parent ? parent.services : new Map();
    this.listeners = parent ? parent.listeners : new Map();
    this.disposables = [];
    this.errors = 0;
    this.disposed = false;
    this.id = ++pluginSeq;
  }

  // 副作用登记：插件卸载时按相反顺序全部撤销（时间可组合）
  effect(dispose) {
    this.disposables.push(dispose);
    return dispose;
  }

  plugin(plugin, config) {
    const name = plugin.name || 'plugin';
    const fork = new Context(this, name);
    fork.config = config || {};
    this.effect(() => fork.dispose());
    const deps = plugin.inject || [];
    for (const d of deps) {
      if (!this.services.has(d)) throw new Error(`插件 ${name} 需要服务 ${d}`);
    }
    const apply = typeof plugin === 'function' ? plugin : plugin.apply;
    try {
      apply(fork, fork.config);
    } catch (e) {
      this.root.log('error', `插件 ${name} 启动失败：${e && e.message}`);
      fork.dispose();
    }
    return fork;
  }

  provide(name, value) {
    this.services.set(name, value);
    this.effect(() => {
      if (this.services.get(name) === value) this.services.delete(name);
      this.emit('internal/service', name, false);
    });
    this.emit('internal/service', name, true);
    return value;
  }

  get(name) {
    const s = this.services.get(name);
    if (!s) throw new Error(`服务不存在：${name}`);
    return s;
  }

  has(name) {
    return this.services.has(name);
  }

  // 监听器出错只影响所属插件：累计 3 次即停用该插件（AG-36 第 4 点）
  on(event, fn) {
    const owner = this;
    const wrapped = (...args) => {
      if (owner.disposed) return undefined;
      try {
        const r = fn(...args);
        if (r && typeof r.then === 'function') {
          return r.catch((e) => owner.fault(event, e));
        }
        return r;
      } catch (e) {
        owner.fault(event, e);
        return undefined;
      }
    };
    let list = this.listeners.get(event);
    if (!list) this.listeners.set(event, (list = []));
    list.push(wrapped);
    return this.effect(() => {
      const l = this.listeners.get(event);
      if (!l) return;
      const i = l.indexOf(wrapped);
      if (i >= 0) l.splice(i, 1);
    });
  }

  fault(event, e) {
    this.errors++;
    this.root.log('error', `插件 ${this.name} 处理 ${event} 出错：${(e && (e.stack || e.message)) || e}`);
    if (this.errors >= 3 && this !== this.root) {
      this.root.log('error', `插件 ${this.name} 连续出错，已停用`);
      this.dispose();
    }
  }

  emit(event, ...args) {
    const list = this.listeners.get(event);
    if (!list) return;
    for (const fn of list.slice()) fn(...args);
  }

  async parallel(event, ...args) {
    const list = this.listeners.get(event);
    if (!list) return;
    await Promise.all(list.slice().map((fn) => fn(...args)));
  }

  // 插件自己的计时器：触发或清除后即移除，插件卸载时全部清掉
  setTimeout(fn, ms) {
    if (!this.timers) {
      this.timers = new Set();
      this.effect(() => {
        for (const id of this.timers) clearTimeout(id);
        this.timers.clear();
      });
    }
    const id = setTimeout(() => {
      this.timers.delete(id);
      if (!this.disposed) fn();
    }, ms);
    this.timers.add(id);
    return id;
  }

  clearTimeout(id) {
    if (this.timers) this.timers.delete(id);
    clearTimeout(id);
  }

  log(level, msg) {
    const host = this.services.get('host');
    if (host) host.log(level, msg);
  }

  dispose() {
    if (this.disposed) return;
    this.disposed = true;
    while (this.disposables.length) {
      const d = this.disposables.pop();
      try {
        d();
      } catch (e) {
        /* 撤销阶段的错误不再向外抛 */
      }
    }
  }
}

module.exports = { Context };
