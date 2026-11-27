#!/usr/bin/env node
// 把 agent/ 下的 CommonJS 模块、data/agent 下的 skill 与评分标准打成单个 JS 文件（AG-37 第 1 条）
// 输出 core/agent-bundle/agent.js，两条腿用同一个文件（AR-40）。不依赖任何 npm 包。
'use strict';
const fs = require('fs');
const path = require('path');

const root = path.resolve(__dirname, '..');
const agentDir = path.join(root, 'agent');
const out = path.join(root, 'core', 'agent-bundle', 'agent.js');

function walk(dir) {
  return fs.readdirSync(dir, { withFileTypes: true }).flatMap((e) => {
    const p = path.join(dir, e.name);
    if (e.isDirectory()) return e.name === 'tests' ? [] : walk(p);
    return e.name.endsWith('.js') ? [p] : [];
  });
}

function parseSkill(text) {
  const m = text.match(/^---\n([\s\S]*?)\n---\n/);
  const meta = {};
  if (m) {
    for (const line of m[1].split('\n')) {
      const k = line.indexOf(':');
      if (k > 0) meta[line.slice(0, k).trim()] = line.slice(k + 1).trim();
    }
  }
  const rubrics = (meta.rubrics || '').replace(/[\[\]]/g, '').split(',').map((s) => s.trim()).filter(Boolean);
  return { name: meta.name, version: meta.version || '', rubrics, text: text.replace(/\r\n/g, '\n') };
}

const skillsDir = path.join(root, 'data', 'agent', 'skills');
const rubricsDir = path.join(root, 'data', 'agent', 'rubrics');
const skills = {};
for (const d of fs.readdirSync(skillsDir)) {
  const f = path.join(skillsDir, d, 'SKILL.md');
  if (!fs.existsSync(f)) continue;
  const s = parseSkill(fs.readFileSync(f, 'utf8').replace(/\r\n/g, '\n'));
  skills[s.name || d] = s;
}
const rubrics = {};
for (const f of fs.readdirSync(rubricsDir)) {
  if (!f.endsWith('.json')) continue;
  const j = JSON.parse(fs.readFileSync(path.join(rubricsDir, f), 'utf8'));
  rubrics[j.id] = j;
}

const modules = {};
for (const f of walk(agentDir)) {
  const id = './' + path.relative(agentDir, f).split(path.sep).join('/').replace(/\.js$/, '');
  modules[id] = fs.readFileSync(f, 'utf8');
}
modules['./skills-data'] = 'module.exports = ' + JSON.stringify({ skills, rubrics }) + ';';

let src = '// 狈助手 agent 包（自动生成，勿手改）。源码：agent/、data/agent/。生成工具：tools/build_agent.js\n';
src += '(function () {\n"use strict";\nvar __defs = {};\n';
for (const [id, code] of Object.entries(modules)) {
  src += `__defs[${JSON.stringify(id)}] = function (module, exports, require) {\n${code}\n};\n`;
}
src += `
var __cache = {};
function __resolve(from, name) {
  if (name.charAt(0) !== '.') throw new Error('agent 包里不允许外部依赖：' + name);
  var base = from.split('/'); base.pop();
  name.split('/').forEach(function (p) { if (p === '..') base.pop(); else if (p !== '.') base.push(p); });
  var id = base.join('/');
  if (id.charAt(0) !== '.') id = './' + id;
  return id.slice(-3) === '.js' ? id.slice(0, -3) : id;
}
function __load(id) {
  if (__cache[id]) return __cache[id].exports;
  var def = __defs[id];
  if (!def) throw new Error('模块不存在：' + id);
  var module = { exports: {} };
  __cache[id] = module;
  def(module, module.exports, function (name) { return __load(__resolve(id, name)); });
  return module.exports;
}
__load('./index');
})();
`;
fs.mkdirSync(path.dirname(out), { recursive: true });
fs.writeFileSync(out, src);
console.log(`agent bundle: ${out} (${(src.length / 1024).toFixed(1)} KB, ${Object.keys(skills).length} skills, ${Object.keys(rubrics).length} rubrics)`);
