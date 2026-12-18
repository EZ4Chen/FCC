# 开发与复核

先按 [README](README.md#从源码构建) 配置 CMake。只改生产约束或布局时，用 `cpu-dev` 就可以验证。修改 CUDA 或打包时，额外运行 `win-x64` 的构建、测试和打包目标。

## 定位代码

请从[工程结构](docs/architecture.md)定位负责这项决策的模块。生产目标、设备限制和供需的语义在 C++ 侧统一处理。网页和游戏 Mod 负责采集、交互和展示。

## 提交前

1. 在 `tests/` 添加能重现问题的最小用例。使用合成输入或仓库内置示例。玩家快照、报告和存档可能含个人信息，请勿直接提交。
2. 执行 `cmake --build --preset cpu-dev` 和 `ctest --preset cpu-dev`。改变布局搜索时，同时给出输入、搜索设置、面积、物流计价以及验收方式。只在做过实测时报告游戏吞吐。
3. 修改游戏协议或设置时，在两端确认相同的计划和设置产生一致的结果。版本检查要覆盖配套构建和发布号相同的另一构建。
4. 检查 `git diff --check` 和 `git status --short`。构建输出留在 `build/`，不提交依赖缓存、二进制包或本机路径。

发现问题可以直接开 [Issue](https://github.com/EZ4Chen/FCC/issues)。提供版本、操作步骤、预期结果和实际结果。报告建议先在本机查看并去掉无关内容。

## 版本与验收

- 发布号只在 [Mod 清单](mods/factorycc/info.json) 的 `version` 维护。更新日志和下载链接对应实际发布记录。只有干净工作区的 HEAD 位于同号 `vX.Y.Z` 标签时构建正式版。
- [构建脚本](cmake/BuildIdentity.cmake)每次生成时读取 Git。内部标识如 `0.2.6-9-ge17b654`，第二段表示距发布标签的提交数，末段标识具体提交。无标签的检出只显示提交。未提交改动附加 `dirty` 和源码摘要，无 Git 的源码包使用 `src` 和摘要。具体值可查构建目录中的 `generated/build.json`。
- 测试从同一份 `dist/Release/FactoryCC-<版本标识>/` 取程序和 Mod，保留完整构建号。CPU 与 CUDA 预设取相同的源码标识，EXE 另行校验配套 DLL 的 SHA-256。不要把未构建的 Mod 源目录直接放入游戏。
- 网页和游戏分别用 `web_version`、`mod_version` 提交完整的 `build`。后端、客户端及启动器均校验构建身份。传输协议号独立维护。设计的 `compiler` 记录生成者，验收记录的 `compiler` 记录复核者。原始生产合同、物理签名与蓝图字符串不随构建标识改变。
