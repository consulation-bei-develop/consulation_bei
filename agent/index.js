// agent 包入口：创建根上下文，按固定顺序装入插件（AG-28 调整：插件在构建时固定，不提供安装）
'use strict';

const { Context } = require('./kernel/context');
const hostPlugin = require('./plugins/host');
const modelPlugin = require('./plugins/model');
const skillsPlugin = require('./plugins/skills');
const visionPlugin = require('./plugins/vision');
const orchestrator = require('./plugins/orchestrator');

const root = new Context(null, 'root');
root.plugin(hostPlugin);
root.plugin(modelPlugin);
root.plugin(skillsPlugin);
root.plugin(visionPlugin); // 唯一预装的视觉插件：modlens 式视觉桥（AG-45）
root.plugin(orchestrator);

// 主干 → agent 的事件入口
globalThis.__beiDispatch = (json) => {
  let ev;
  try {
    ev = JSON.parse(json);
  } catch (e) {
    root.log('error', '事件不是 JSON');
    return;
  }
  if (ev.type === 'config') root.emit('config', ev.settings || {});
  else root.emit(ev.type, ev);
};

// 停止时撤销全部副作用（计时器、未完成请求、监听器）
globalThis.__beiDispose = () => root.dispose();

module.exports = { root };
