# FCC · FactoryCC 工厂蓝图编译器

把 [Factory Planner](https://mods.factorio.com/mod/factoryplanner) 已经算好的生产计划变成可以粘贴的《异星工厂》蓝图。FCC 根据配方、设备、插件和目标产量安排机器，铺设传送带与管道，布置电杆，再检查连接与供需。你可以先在离线网页试用示例，也可以在单人游戏里直接拿取蓝图。

**Windows x64 · Linux x64 · macOS arm64** · **Factorio 2.1.22+（2.1 系列）** · **Factory Planner 2.1.19+** · **中文 / English**

[下载后端](https://github.com/EZ4Chen/FCC/releases/latest) · [游戏 Mod](https://mods.factorio.com/mod/factorycc) · [从源码构建](#从源码构建) · [工程结构](docs/architecture.md) · [反馈问题](https://github.com/EZ4Chen/FCC/issues) · [English quick start](#english-quick-start)

**[0.2.9 正式版](https://github.com/EZ4Chen/FCC/releases/tag/v0.2.9)** · [更新说明与已知问题 / Release notes](docs/release-0.2.9.md)　从 0.2.8 升级时请同时更新后端和 Mod，重启游戏后重新同步 FP 规划。

**中英文自动切换。** 游戏跟随每位玩家的 Factorio 语言，离线网页跟随浏览器，Windows 安装器跟随显示语言，命令行手册跟随系统语言环境。中文环境显示简体中文，其他语言环境显示英文。

## 下载后端

[Windows x64 · ZIP](https://github.com/EZ4Chen/FCC/releases/download/v0.2.9/FactoryCC-Backend-0.2.9-win-x64.zip) · [Linux x64 · SH](https://github.com/EZ4Chen/FCC/releases/download/v0.2.9/FactoryCC-Backend-0.2.9-linux-x64.sh) · [macOS arm64 · SH](https://github.com/EZ4Chen/FCC/releases/download/v0.2.9/FactoryCC-Backend-0.2.9-macos-arm64.sh)

三个平台共用一份 [`factorycc_0.2.9.zip`](https://mods.factorio.com/mod/factorycc)。Windows 请将后端解压到新目录，无需复制旧版 `factorycc.dll`。Linux 和 macOS 直接在下载目录运行对应的脚本。

| 平台 | 游戏后端 | 离线网页命令 |
| --- | --- | --- |
| Windows x64 | 双击 `FactoryCC.exe` | `.\FactoryCC.exe --web` |
| Linux x64，glibc 2.35 起 | `sh FactoryCC-Backend-0.2.9-linux-x64.sh` | 同一命令加 `--web` |
| macOS 14+，仅 Apple 芯片 | `sh FactoryCC-Backend-0.2.9-macos-arm64.sh` | 同一命令加 `--web` |

Linux 和 macOS 使用 CPU。Windows 的 CUDA 构建也可在没有独立显卡的电脑上使用。在游戏的「搜索 → 粗布线」或网页的「计算」中可以关闭引导、选择 CPU 或选择 CUDA。仅在本机 NVIDIA 显卡和驱动能够加载内核时显示 CUDA 选项。CUDA 加速粗布线的批量反向距离计算，布局、详细布线和静态复核仍由 CPU 处理。小任务用 CPU 可能更快。

游戏内的 Mod 由 [Factorio 模组站](https://mods.factorio.com/mod/factorycc) 单独分发。只查看产线和导出计划时可以单独使用 Mod。要在游戏中编译蓝图，还需要运行本机后端。

## 交互终端

Windows 解压后双击后端。Linux x64 和 macOS 14+（仅 Apple 芯片）分别下载对应的单文件 `.sh`，在终端运行 `sh 文件名.sh`，无需解压。开场标题收至左上角后，在顶部菜单选择「总览」，点击「开启网页」或按 W 打开本地网页。关闭 HTTP 不影响游戏连接。「设置」可更改端口、语言、配色、开场动画、浏览器、编译通知、空闲退出、日志和蓝图保存选项。后端 UDP 端口默认 18433，修改后请重启后端，在游戏中把「每位玩家 → FactoryCC 后端 UDP 端口」改成同一个数再重新连接。游戏启动参数仍使用另一个端口。

Windows 双击打开独立窗口，默认使用内置像素字体，拖动厂标或顶栏空白处可移动窗口。运行 `FactoryCC.exe --window` 使用常规字体，`--pixel` 使用内置像素字体，`--tui` 留在原终端。「设置」中可切换默认字体、导出字体或检查正式版更新。开发版默认关闭自动检查。首次从旧握手升级到 API 1 时，请同时替换 Mod 和后端，重启游戏并刷新网页。此后 API 相同、所需功能齐全的不同构建可以连接。

总览下方可直接打开最近三份蓝图。编译时，进度条显示已用试排预算，缩略图显示目前通过检查的最小占地方案。最终交付使用原来的综合评价。30 秒内没有游戏请求时显示「连接状态未知」，暂停和空闲不会因此断开会话。

「蓝图历史」可以按名称、产物、日期或版本查找，打开蓝图与生产图、复制或导出。首次保存时在个人数据目录创建 `FCC-history`，更新后端或换启动位置都能继续读取。旧开发版用户可在「设置 → 保存目录」填入原 `FCC-history` 的完整路径。`--history-dir "目录"` 只对本次运行生效。详见[终端与蓝图历史](docs/guide.md#终端与蓝图历史)。

## 一分钟试用
1. 在下载目录打开终端。Windows 请先解压，再进入程序所在目录。
1. 解压后端包，在程序所在目录打开终端。
2. 运行上表对应的网页命令。浏览器会打开本机网页，默认地址是 [127.0.0.1:18432](http://127.0.0.1:18432/)。
3. 点击「编译蓝图」，试用内置示例。切换到「实体布局」，按物料查看路线，勾选「电网覆盖」检查供电。
4. 复核通过后，点击「复制蓝图」，在游戏中用「导入字符串」打开。退出后端前请先导出想保留的设计。

网页、示例和内置设备数据已打包在程序里。使用内置示例或已导出的计划时，无需启动游戏、安装 Python 或连接云服务。

## 在游戏中编译

### 一次设置，按需连接

启用 **Factory Planner** 和配套的 **FactoryCC**。查看规划、同步 FP 和导出快照可以离线进行。只有连接后端或主动导出快照时才会采集设备。

- **Steam**　打开「库 → 异星工厂 → 属性 → 通用 → 启动选项」，添加 `--enable-lua-udp 18434`，重启一次游戏。若原来有 `"...\FactoryCC.exe" --launch %command%`，请用这个 UDP 参数替换旧的 FCC 启动命令，保留其他游戏参数。
- **独立版**　在游戏快捷方式的目标路径后加一个空格和 `--enable-lua-udp 18434`。

日常游玩可以不开后端。关闭 FCC 窗口会保留已提交的编译任务。点「断开」会停止任务、清除本次编译缓存和结果，保留已导入的规划和设备偏好。在终端按 Ctrl+C 退出后端。macOS 桌面版从菜单栏退出。

### 从计划到蓝图

1. 在单人存档中打开 Factory Planner，选中已经求解的工厂。
2. 按 **Ctrl + Shift + F** 或输入 `/fcc`。点击「导入 FP 规划」查看输入、目标和副产物。切换工厂或更改计划后请点击「同步 FP 规划」再编译。
3. 需要编译时，按上表启动本机后端，点击 FCC 的「连接后端」。通过连接检查后，FCC 会自动采集设备并打开编译设置。选择设备和布局，点击「编译蓝图」。
4. 查看验收报告和一次性启动投料说明。清空光标，点击「拿取蓝图」，用游戏原生预览选择落点。程序不会自动施工。

想改在网页继续操作，可以点击「导出快照」，将游戏用户目录下 `script-output\factorycc` 中导出的 JSON 拖入网页。在网页中使用更改后的计划时，请重新导出并拖入新快照。

## 看懂结果

- **空间和费用**　综合主体面积和布局用料的采集、加工和回收工时推荐一张蓝图。物品入口专用的首对地下带和标识常量运算器不计入主体。预留用地与拼接请看完整尺寸。未估价项和额定功耗单列。
- **插件塔**　在 Factory Planner 中设置 Coverage、塔型和插件。打开「自动优化插件塔覆盖」后，不同配方的机器可以共用塔。选择「重算机数」还可以一起优化塔数和机数。报告分别列出塔数、实际覆盖和用电。
- **供料与信号**　FP 的规划用量表示达产所需的供料速度。原料上限留空即不限。默认「自动」在多种成品争用物品带时调节分配。还可选「无信号」「最少信号」或「强控制」。
- **发电与研究**　按接口方向、流体箱和温度选择直连、串联或管道，逐个网络核对供需。电动供煤臂需要启动电力，研究需要选中对应科技。报告对比计划值和实装产能。
- **地面工厂**　可以按星球条件选择场地。多产物设备可共用混合带和筛选分流器，品质产物可混合交付或按品质分带交付。火箭组件需在发射井内制造。换热和防冻需要外接热源。详见[地面工厂、回收与发射](docs/guide.md#地面工厂回收与发射)。
- **易腐物流**　可选填外供物品的新鲜度。农业科技包按有效研究量换算实际件数。请接走过滤清理口的过期物品。虫卵在停电或堵塞时仍可能孵化，停机前请清空。
- **搜索与评估**　自动搜索可选快速、标准、精细三档。概率配方保留联合产出分布，可指定自动积累首批原料的成功概率。易腐和概率产线另列事件模拟结果，实际达产仍需游戏验收。
- **副产物**　可选右上角或右下角集中外排，优先保留厂内回用量。厂外必须及时接走剩余物料。
- **堆叠与箱子**　进料页按物品显示游戏实测每格容量。可填相对基数的倍数，超过实测值会在试排前报错。带上层数单独设置。设备页可选择中转与缓冲箱的型号和品质。详见[堆叠、箱子与品质](docs/guide.md#堆叠箱子与品质)。
- **复杂产线**　持续接收成品和副产物，避免反向堵塞。回流按单批进出量单独展示。能自动积累的概率回路会按首批需求、掉率、堆叠和箱容安排缓冲，报告列出停料门限。需要外部投料时，按清单使用所选启动箱、独立机器人配送或启动液入口。网页的「定位启动投料」可以查看具体位置。
- **模组能力**　可选支持 [Bob’s Adjustable Inserters](https://mods.factorio.com/mod/bobinserters)。取放范围受原型与当前研究限制。其他模组的可用设备以本次采集结果为准。使用自定义取放坐标的蓝图需要相应的游戏环境。
- **静态复核**　检查计划流量、实体冲突、连接与供电。实际吞吐还受启动库存、输入供应和下游拥堵影响。请按计划提供原料、电力以及足够的成品出口。

## 常见问题

**一直未响应怎么办？** 默认「离线」时可以查看规划。点击「连接后端」后若未响应，检查程序是否已启动、两端版本是否匹配（0.2.8 核对构建号，支持 API 握手的版本核对接口及功能），以及游戏是否带有 `--enable-lua-udp 18434`。本机服务使用 UDP 18433。游戏暂停时可点「刷新进度」。

**网页没打开。** 用上表的 `--web` 命令启动，或在 交互终端按 W。浏览器未自动打开时访问 [127.0.0.1:18432](http://127.0.0.1:18432/)。修改过网页端口时请使用终端显示的地址。

**如何更新或停用？** 退出游戏与后端，从 0.2.8 升级时成套更新 Mod 和后端。使用过安装器的玩家可以从新目录运行 `.\FactoryCC.exe --install` 更新已安装的文件。停用时移除仅供 FCC 使用的启动选项，再按需移除本机程序和 Mod。

**如何反馈？** 请在 [Issues](https://github.com/EZ4Chen/FCC/issues) 提供后端版本、粗布线方式、游戏与模组版本、复现步骤和错误编号。可在出错界面导出本地报告，游戏端写入 `script-output/factorycc/reports/`。报告可能包含生产计划、模组清单和编译设置，分享前请核对内容并移除隐私信息。

## 从源码构建

准备 CMake 3.24+。默认测试需要 Python 3.9+，Lua 5.2 可运行游戏脚本测试。仅构建程序可加 `-DBUILD_TESTING=OFF`。首次配置会下载并校验[开源依赖](THIRD_PARTY_NOTICES.md)。使用完整 Git 历史和标签保持构建号一致。

| 预设 | 工具链 |
| --- | --- |
| `cpu-dev` | Windows x64，Visual Studio 2022 C++ 桌面开发和 Windows SDK |
| `win-x64` | 同上，另需含 `nvcc`、`cuobjdump` 的 CUDA Toolkit |
| `linux-x64` | Linux x64，Ninja，GCC 13+。打包基准为 Ubuntu 22.04 和 GCC 14 |
| `macos-arm64` | macOS，Ninja，支持 C++20 的 Xcode 26 工具链和 macOS SDK |

在项目根目录执行以下命令，按平台替换全部 `cpu-dev`。Linux 并存多个 GCC 版本时，先在终端设置 `export CC=gcc-14 CXX=g++-14`。

```sh
cmake --preset cpu-dev
cmake --build --preset cpu-dev
ctest --preset cpu-dev
cpack --config build/cpu-dev/CPackConfig.cmake -C Release -B build/artifacts/cpu-dev
```

从 `build/<预设>/dist/Release/FactoryCC-<版本标识>/` 取后端、Mod 与 `manifest.json`。开发版带六位短码，例如 `0.2.9-a13fc8`。正式版只显示发布号。完整构建号用于定位源码，API 和可用功能决定能否连接，悬停 FCC 标题或运行后端的 `--version` 可查看详情。Windows 内部测试 ZIP 附同构建的 Mod。Linux 和 macOS 的 `.sh` 只含后端，需另取同构建的 Mod。正式包按系统分发后端，Mod 另行提供。可用 `cmake -P cmake/BuildMod.cmake` 单独生成 Mod。跨系统打包见[开发与复核](CONTRIBUTING.md#共用一个-mod)。

**源码归档**　[下载 0.2.9 完整源码](https://github.com/EZ4Chen/FCC/archive/refs/tags/v0.2.9.zip)，包含 C++ 后端、内嵌网页和[配套游戏 Mod](mods/factorycc)。

## English quick start

FCC turns a solved Factory Planner plan into a Factorio blueprint. FCC uses your Factorio language in the game, your browser language on the web and your system locale for the bundled guide. Chinese locales use Simplified Chinese. Other locales use English.

Download FactoryCC 0.2.9 for [Windows x64 · ZIP](https://github.com/EZ4Chen/FCC/releases/download/v0.2.9/FactoryCC-Backend-0.2.9-win-x64.zip), [Linux x64 · SH](https://github.com/EZ4Chen/FCC/releases/download/v0.2.9/FactoryCC-Backend-0.2.9-linux-x64.sh) or [macOS arm64 · SH](https://github.com/EZ4Chen/FCC/releases/download/v0.2.9/FactoryCC-Backend-0.2.9-macos-arm64.sh). For in-game use, install the matching [FactoryCC mod](https://mods.factorio.com/mod/factorycc) separately. When upgrading from 0.2.8, replace both components, restart Factorio and sync your plan again. See the [release notes](docs/release-0.2.9.md#english).

- **Offline demo** — On Windows, extract the package and run `.\FactoryCC.exe --web` in PowerShell. On Linux and macOS, run `sh filename.sh --web` with the downloaded filename. Click **Compile blueprint** to compile the example and **Copy blueprint** to copy the result.
- **Interactive terminal** — Launch the interactive backend and press W to open the local web app. Search accepted blueprints under **History**, then view the production graph and layout together. On Windows, double-click to open a window with a unified title bar and the built-in pixel font by default. Use `--window` for the standard font, `--pixel` for the pixel font or `--tui` for your own terminal. Use Settings to check for stable releases. Upgrade both components once for API 1. Different builds can then connect if the API matches and all required features are present. History follows your user profile across upgrades. To use an older library, select its original `FCC-history` folder in Settings. See [Terminal and blueprint history](docs/guide-en.md#terminal-and-blueprint-history).
- **In game** — Enable FactoryCC and Factory Planner. Add `--enable-lua-udp 18434` to Factorio’s launch options once. Press **Ctrl + Shift + F** and select **Import FP plan** to browse offline. For compilation, start the local backend, then select **Connect** in FCC. **Disconnect** releases the session and keeps the imported plan.
- **Help** — Read the [English guide](docs/guide-en.md) or run `.\FactoryCC.exe --readme`. Use `.\FactoryCC.exe --licenses` for third-party notices.

- **Platforms** — All three backends use the same mod. On Linux x64 (glibc 2.35+) or macOS 14+ (Apple silicon only), run `sh filename.sh`. See the [English guide](docs/guide-en.md) for the commands.
- **Build** — Install CMake 3.24+ and Python 3.9+ for tests. Use preset `cpu-dev` or `win-x64` on Windows with Visual Studio 2022, `linux-x64` with GCC 13+ and Ninja, or `macos-arm64` with Xcode 26 and Ninja. Only `win-x64` needs the CUDA Toolkit. Configure, build and test with the [commands above](#从源码构建).

## 许可证

Copyright © 2026 EZ4Chen. FCC 自有代码采用 [GNU GPL 第 3 版（GPL-3.0-only）](LICENSE)。第三方组件及外部工具见[第三方声明](THIRD_PARTY_NOTICES.md)。
