# 开发与复核

先按 [README](README.md#从源码构建) 配置 CMake。只改生产约束或布局时，用 `cpu-dev` 就可以验证。修改 CUDA 或打包时，额外运行 `win-x64` 的构建、测试和打包目标。

## 定位代码

请从[工程结构](docs/architecture.md)定位负责这项决策的模块。生产目标、设备限制和供需的语义在 C++ 侧统一处理。网页和游戏 Mod 负责采集、交互和展示。

## 提交前

1. 在 `tests/` 添加能重现问题的最小用例。使用合成输入或仓库内置示例。玩家快照、报告和存档可能含个人信息，请勿直接提交。
2. 执行 `cmake --build --preset cpu-dev` 和 `ctest --preset cpu-dev`。改变布局搜索时，同时给出输入、搜索设置、面积、物流计价以及验收方式。只在做过实测时报告游戏吞吐。
3. 修改游戏协议或设置时，在两端确认相同的计划和设置产生一致的结果。版本号在根目录 `CMakeLists.txt` 与 `mods/factorycc/info.json` 中保持一致。
4. 检查 `git diff --check` 和 `git status --short`。构建输出留在 `build/`，不提交依赖缓存、二进制包或本机路径。

发现问题可以直接开 [Issue](https://github.com/EZ4Chen/FCC/issues)。提供版本、操作步骤、预期结果和实际结果。报告建议先在本机查看并去掉无关内容。
