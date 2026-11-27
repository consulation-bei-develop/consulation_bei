# DeepSeek Harness（dsh）定制分支占位（AG-36 ~ AG-41、AG-43、AR-55）

- 上游：https://github.com/deepseek-ai/deepseek-harness （MIT）
- 锁定：提交 `4b399c39a6d1479cd84ca591b4d7c88e24d38a96`（2026-11-22，包版本 0.2.3-alpha.2）
- 当前状态：**尚未拉取源码**。v0 的 agent 插件运行在 `agent/kernel/` 兼容层上（AG-44），写法按 dsh/Cordis 的插件约定。

## 拉取（只取需要的包，sparse checkout）

```powershell
git clone --filter=blob:none --no-checkout https://github.com/deepseek-ai/deepseek-harness.git third_party/deepseek-harness/src
cd third_party/deepseek-harness/src
git sparse-checkout init --no-cone
git sparse-checkout set LICENSE THIRD_PARTY_NOTICES.md package.json pnpm-workspace.yaml `
  packages/core/agent packages/core/agent-loop packages/core/tools packages/core/system-prompt `
  packages/llm/llm packages/llm/llm-retry packages/llm/llm-deepseek-api-key `
  packages/skill/skill packages/skill/tool-skill packages/compaction/compaction-basic `
  packages/subagent/subagent packages/subagent/subagent-fork-in-process packages/guard/timeout-policy packages/util `
  vendor
git checkout 4b399c39a6d1479cd84ca591b4d7c88e24d38a96
```

## 下一步（AG-41 第 1 步剩余部分）

1. 写一个只含上述包的打包配置（参照 `packages/bundle/sdk-minimal`，去掉 shell、终端、子进程、文件系统、沙箱）。
2. 用 esbuild 打成单文件，放进 `core/js-runtime/` 的 Node 能力替代层（网络只走出网关口）后在 QuickJS 里运行。
3. 列出缺的 Node 接口，测体积、内存、每轮编排耗时（通过标准见 AG-41）。
4. 通过后把 `agent/index.js` 的内核入口换成 dsh；`agent/plugins/*` 与 `data/agent/skills/*` 不改。

安装依赖时用 `pnpm install --ignore-scripts`，不运行第三方安装脚本。
