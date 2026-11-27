# JS 运行时（AR-55、AR-62）

- 引擎：quickjs-ng v0.18.0（MIT），由 `core/CMakeLists.txt` 在配置时下载并编进主干。
- 宿主接口：`core/src/agent_host.cpp` 只向 JS 提供 `__bei.call / request / setTimer / clearTimer / log / now`；没有文件写入、子进程、任意联网（AG-37 第 2、3 条）。
- dsh 打包跑通后（AG-41），它需要的 Node 能力替代层放在这个目录。
