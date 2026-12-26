# 开发与复核

先按 [README](README.md#从源码构建) 配置 CMake。只改生产约束或布局时，可选当前平台的 CPU 预设。修改 CUDA 或打包时，额外运行 `win-x64` 的构建、测试和打包目标。

## 定位代码

请从[工程结构](docs/architecture.md)定位负责这项决策的模块。生产目标、设备限制和供需的语义在 C++ 侧统一处理。网页和游戏 Mod 负责采集、交互和展示。

在数据阶段，提供自定义常量运算器的 Mod 可以将 `data.raw["mod-data"]["factorycc-constant-signals"].data[实体原型名]` 设为 `true`。只有支持蓝图写入信号分区且运行中能保持这些值的设备才适用。标牌只需保留信号，限产控制还要满足实测接线距离。

## 提交前

1. 在 `tests/` 添加能重现问题的最小用例。使用合成输入或仓库内置示例。玩家快照、报告和存档可能含个人信息，请勿直接提交。
2. 执行 `cmake --build --preset cpu-dev` 和 `ctest --preset cpu-dev`。改变布局搜索时，同时给出输入、搜索设置、面积、物流计价以及验收方式。只在做过实测时报告游戏吞吐。
3. 修改游戏协议或设置时，在两端确认相同的计划和设置产生一致的结果。版本检查要覆盖配套构建和发布号相同的另一构建。
4. 检查 `git diff --check` 和 `git status --short`。构建输出留在 `build/`，不提交依赖缓存、二进制包或本机路径。

## 分支与验收

FCC 只保留两条分支。

| 分支 | 用途 |
| --- | --- |
| [`main`](https://github.com/EZ4Chen/FCC/tree/main) | 已验收的稳定版本，作为发布基线 |
| [`dev`](https://github.com/EZ4Chen/FCC/tree/dev) | 所有日常开发、缺陷修复、测试和文档修改 |

开始工作前用 `git worktree list` 找到 `dev` 所在的工作树，再用 `git status -sb` 核对跟踪分支和已有改动。多个任务共用 `dev`，按任务分别提交，不再创建短期分支。仓库同时连接多个远端时，先核对仓库地址。

玩家反馈、需要协调或留待以后处理的问题可开 [Issue](https://github.com/EZ4Chen/FCC/issues)，附上版本、复现步骤、预期和实际结果。小改动可以直接做。提交前移除私有快照、路径与密钥。

准备稳定版本时，从 `dev` 向 `main` 提交 [PR](.github/pull_request_template.md)，汇总本次改动、验证结果和未测范围。[PR 检查](.github/workflows/check.yml) 在 Linux 上构建 CPU 后端，运行 Mod 和通信测试、算法单测与固定规划回归。验收通过并获授权后合入 `main`，保留 `dev` 继续开发。发布另行决定。

FactoryBench 独立开发，FCC 只维护采集、请求、进程与报告复核。需要对照当前版本的预测和实装结果时，使用[同一蓝图的独立验收流程](docs/factorybench.md)。该流程显式启动隔离游戏，不在常规 CTest 中运行。

## 固定历史回归

完成 CPU 构建后，可单独执行 `ctest --preset cpu-dev -R '^compiler\.history$'`。报告位于 `build/cpu-dev/tests/history-Release.json`。测试只在回环地址上启动本次构建，使用隔离配置，不启动游戏。它读取 [9 份固定输入](tests/history/plans.json)和对应的设备、科技、供料、工时、种子与预算，经过准备、确认参数、编译、蓝图导出、静态复核并再次导出，检查物理签名和蓝图串是否一致。报告逐项保留物理签名与蓝图串的 SHA-256，便于跨构建核对。

`cases` 记录每份结果，`changes` 按历史构建记录当前值减去历史值。只有双方重放通过时才比较数值。`bill` 按原型与品质统计，包括插件。`variable_us` 是计价模型中的可变采集工时，未提供价格时留空。`routes` 为寻路次数，`expansions` 为寻路展开量，旧版未记录的字段留空。`total_ms` 为一次编译耗时，只供排查。结果分类、复核、预算或已有面积和成本上限不符会使测试失败。单项用料或耗时增加应结合其他指标判断。

需要补录历史构建时运行 `python -B tests/history.py --app <后端程序> --report build/history-candidate.json --capture`。测量曾单独携带引擎的历史版本时，保留其原配 DLL。采集模式保留该版本实际的拒绝和失败，仅写指定报告。经人工复查后才可作为历史记录加入 `tests/history/baseline-*.json`。输入文件的 SHA-256 必须与基线一致，修改输入后应重新采集，不能混用两套数据。

## 版本与验收

- 发布号只在 [Mod 清单](mods/factorycc/info.json) 的 `version` 维护。更新日志和下载链接对应实际发布记录。只有干净工作区的 HEAD 位于同号 `vX.Y.Z` 标签时构建正式版。
- [构建脚本](cmake/BuildIdentity.cmake)生成的开发版显示为 `0.2.9-a13fc8` 这样的短版本号。后六位是十六进制识别码，只用来区分构建，没有先后顺序。代码、提交和发布号不变时重复编译会得到相同的短码。未提交的源码改动和新文件也计入标识。正式版只显示发布号。
- `generated/build.json` 的 `version` 用于界面、外层包名和导出文件名。完整 `build` 由发布号和 16 位十六进制标识组成，`commit` 记录完整源码提交。打包时须验证程序、Mod、清单来自同一构建。连接时允许构建不同，双方必须提交有效标识，API 必须一致，所需功能必须齐全。0.2.8 没有声明 API，首次升级需成套替换。
- 测试从同一份 `dist/Release/FactoryCC-<版本标识>/` 取程序和 Mod，保留完整构建号。Windows、Linux 与 macOS 使用相同的源码标识。`manifest.json` 记录平台、架构、编译选项和两个文件的 SHA-256。不要把未构建的 Mod 源目录直接放入游戏。
- `cmake/BuildIdentity.cmake` 统一生成 `api`。网页和游戏分别用 `web_version`、`mod_version` 提交完整 `build`，并声明 `api` 和必需的操作 `requires`。构建号用于追溯。破坏请求或结果语义时递增 API，新增可选能力通过握手声明。UDP 分片协议、快照与历史记录的格式版本独立维护。同一发行包仍须通过完整构建标识和摘要核对。设计的 `compiler` 记录生成者，验收记录的 `compiler` 记录复核者。原始生产合同、物理签名与蓝图字符串不随构建标识改变。

## 共用一个 Mod

在项目根目录执行 `cmake -P cmake/BuildMod.cmake` 即可单独生成 `build/mod/<构建号>/`。目录中包含 ZIP、`build.json` 和 `SHA256SUMS.txt`。本地后端构建会自动执行并复用这一步。需要在另一台机器打包时，传递整个目录，使用 `cmake --preset cpu-dev -DFCC_MOD_BUNDLE=<目录绝对路径>` 指定已有产物，输入有误会停止构建。回到本地构建时将该参数置空。

`ctest --preset cpu-dev -R "app.identity|mod.package"` 会核对已暂存程序的实际版本、源码构建号、文件摘要和 ZIP 内的每个文件。Python 3.9+ 运行 `app.version`、`compiler.history` 和 `app.transport`，它只使用本机临时端口和独立目录。可用 Lua 时，`mod.idle`、`mod.hardware` 和 `mod.transport` 分别核对休眠、设备采集和通信重试。

## 三平台构建与复核

[三平台完整工作流](.github/workflows/build.yml)仅允许手动触发，权限为仓库只读。它只生成构建产物。正式发布仍需单独执行。Windows 的 `win-x64` 包含 CUDA，Linux 在 Ubuntu 22.04 上用 GCC 14 构建，macOS 使用 [Xcode](https://developer.apple.com/xcode/cpp/) 和 Ninja 同时构建两种架构。两种 Mac 分别运行同一份解压后的应用。每个平台的测试只读取仓库内的固定规划，使用临时用户目录与回环端口。

1. 用同一提交生成一次 Mod。正式构建需要对应标签，内部联测使用未标记的提交。将输出目录的三个文件复制到各机的 `build/artifacts/mod/`，用 `-DFCC_MOD_BUNDLE:PATH=<本机 build/artifacts/mod 的绝对路径>` 配置对应预设。执行 README 的构建、CTest 和 CPack 命令。打包目录为 `build/artifacts/<预设>/`。
2. 在各自系统运行 `python -B tests/packages.py --stage <预设>`，写入清单、回归记录与可重放设计。交换各预设目录下的压缩包、校验文件与 JSON，保持目录结构。macOS 使用相同的 `macos-universal` 目录。
3. 在每个目标平台使用 `python -B tests/packages.py --test <预设> --replay win-x64 linux-x64 macos-universal`。仅本机联测时可只列出已有设计。脚本解压到临时目录，检查文件清单、摘要、执行权限、程序报告的平台、HTTP 和 UDP。Windows 静默安装到临时目录。Linux 核对动态库及 glibc 版本。macOS 核对双架构、应用信息和临时签名。
4. 各机独立搜索保持同一规划、预算、拒绝理由、面积与用料约束。搜索路径允许不同。同一份已保存设计跨平台重放时，生产合同和决策必须通过后端复核，物理签名及蓝图字符串的 SHA-256 必须一致。该检查只覆盖生成和静态复核。冷启动与持续达产需另做游戏验收。
5. 全部通过后，用 `python -B tests/packages.py --collect build/verified` 汇总三个后端、同一份 Mod 与 `SHA256SUMS.txt`。输出目录必须是新目录，避免混入旧包。内部包附带相同的 Mod，正式版后端包只含本机程序。

仅验收 Windows 和 Linux 时，在两台系统上分别使用 `--replay win-x64 linux-x64`。两端通过后执行 `python -B tests/packages.py --collect build/verified --platforms win-x64 linux-x64`。省略 `--platforms` 时仍要求三个平台齐全。GitHub Actions 保持三平台验证。

`macos-universal` 生成带菜单栏入口的 `FactoryCC.app`。临时签名用于本地测试，发布前仍需在真实 Apple 芯片和 Intel 环境核查 Finder 首次启动、退出、网页与游戏连接，确认签名和公证安排。CI 不访问开发者证书或 Mod 站密钥。

## 发布到 Factorio Mod Portal

1. 在干净的 `vX.Y.Z` 标签构建并测试要发布的后端。按 [Factorio 官方上传协议](https://wiki.factorio.com/Mod_upload_API)申请具有 `ModPortal: Upload Mods` 权限的密钥。将密钥单独一行保存在系统桌面的 `factorio api.txt`，不要复制到仓库、构建目录或命令行。
2. 在项目根目录运行 `powershell.exe -NoProfile -File .\cmake\Publish-Mod.ps1`。默认预检 `win-x64` 的清单、文件摘要、实际程序和 Mod 内容，也可用 `-Preset cpu-dev` 指定相应构建。预检只显示版本、ZIP 路径和校验信息，不读取密钥或连接发布站。
3. 确认要公开该版本时，运行 `powershell.exe -NoProfile -File .\cmake\Publish-Mod.ps1 -Publish`。脚本要求当前提交、发布标签、版本及配套构建一致，执行版本和包内容测试后才读取密钥。密钥只用于初始化上传。上传地址及响应正文不会写到输出，遇到不确定的结果请先到站点确认。

脚本仅向已有的 `factorycc` 页面上传 Mod。Git 标签、推送和 GitHub Release 仍由发布者管理。离线测试 `mod.upload_contract` 使用内存中的模拟请求。
