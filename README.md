# FCC · FactoryCC 工厂蓝图编译器

把 [Factory Planner](https://mods.factorio.com/mod/factoryplanner) 已经算好的生产计划变成可以粘贴的《异星工厂》蓝图。FCC 根据配方、设备、插件和目标产量安排机器，铺设传送带与管道，布置电杆，再检查连接与供需。你可以先在离线网页试用示例，也可以在单人游戏里直接拿取蓝图。

**Windows x64** · **Factorio 2.1.22+（2.1 系列）** · **Factory Planner 2.1.19+** · **中文 / English**

[下载后端](https://github.com/EZ4Chen/FCC/releases/latest) · [游戏 Mod](https://mods.factorio.com/mod/factorycc) · [从源码构建](#从源码构建) · [工程结构](docs/architecture.md) · [反馈问题](https://github.com/EZ4Chen/FCC/issues) · [English quick start](#english-quick-start)

**[0.2.7 更新说明](https://github.com/EZ4Chen/FCC/releases/tag/v0.2.7)**　多产物配方可共用混合带分拣，成品可按品质分带交付。支持选择中转箱、读取 Mod 修改后的堆叠上限，以及流体直连、易腐物流和概率库存评估。已经下载过 0.2.7 的玩家，请核对发布页上的完整构建号，同时更新两端并重新同步 FP 规划。

**中英文自动切换。** 游戏跟随每位玩家的 Factorio 语言，离线网页跟随浏览器，安装器和内置手册跟随 Windows 显示语言。中文环境显示简体中文，其他语言环境显示英文。

## 下载后端

[**FactoryCC 0.2.7 · Windows x64 · CPU 和可选 CUDA**](https://github.com/EZ4Chen/FCC/releases/download/v0.2.7/FactoryCC-Backend-0.2.7-win-x64.zip)

解压后让 **`FactoryCC.exe` 和 `factorycc.dll` 留在同一个文件夹**，请勿混用不同版本的文件。从旧版升级需要退出旧后端。使用 Steam 联动时，请在新目录重新运行 `.\FactoryCC.exe --install`。

同一个安装包可以在没有独立显卡的电脑上使用。在游戏的「搜索 → 粗布线」或网页的「计算」中可以关闭引导、选择 CPU 或选择 CUDA。仅在本机 NVIDIA 显卡和驱动能够加载内核时显示 CUDA 选项。CUDA 加速粗布线的批量反向距离计算，布局、详细布线和静态复核仍由 CPU 处理。小任务用 CPU 可能更快。

游戏内的 Mod 由 [Factorio 模组站](https://mods.factorio.com/mod/factorycc) 单独分发。只查看产线和导出计划时可以单独使用 Mod。要在游戏中编译蓝图，还需要运行本机后端。

## 一分钟试用

1. 解压后端包，在包含两个文件的目录打开 PowerShell。
2. 运行 `.\FactoryCC.exe --web`。浏览器会打开本机网页，默认地址是 [127.0.0.1:18432](http://127.0.0.1:18432/)。
3. 点击「编译蓝图」，试用内置示例。切换到「实体布局」，按物料查看路线，勾选「电网覆盖」检查供电。
4. 复核通过后，点击「复制蓝图」，在游戏中用「导入字符串」打开。退出后端前请先导出想保留的设计。

网页、示例和内置设备数据已打包在程序里。使用内置示例或已导出的计划时，无需启动游戏、安装 Python 或连接云服务。

## 在游戏中编译

### Steam

1. 在游戏模组管理器中启用 **Factory Planner** 和与后端同版本的 **FactoryCC**。安装后退出游戏。
2. 在后端解压目录打开 PowerShell，运行 `.\FactoryCC.exe --install`，确认安装到 `%LOCALAPPDATA%\FactoryCC`。完成后选择复制 Steam 启动选项。
3. 进入 Steam → 库 → 异星工厂 → 属性 → 通用 → 启动选项，粘贴完整一行。保留引号和 `%command%`。如果有自己的游戏启动参数，请保留在 `%command%` 后面。
4. 正常从 Steam 启动。启动器会同时启动本机服务，自动配置 Lua UDP，不会自动打开网页。游戏退出时，由本次启动器创建的后端也会退出。

### 独立版

启用相同的两个 Mod。在后端目录运行以下命令，将引号内的路径替换为游戏实际路径。

```powershell
.\FactoryCC.exe --launch "D:\Games\Factorio\bin\x64\factorio.exe"
```

### 从计划到蓝图

1. 在单人存档中打开 Factory Planner，选中已经求解的工厂。
2. 按 **Ctrl + Shift + F** 或输入 `/fcc`。点击「导入 FP 规划」查看输入、目标和副产物。切换工厂或更改计划后请点击「同步 FP 规划」再编译。
3. 点击「编译蓝图」。初次建议保留机数、配方和插件，选择自动外形与静态复核。按需要指定原料入口、传送带、机械臂和电杆。
4. 查看验收报告和一次性启动投料说明。清空光标，点击「拿取蓝图」，用游戏原生预览选择落点。程序不会自动施工。

想改在网页继续操作，可以点击「导出快照」，将游戏用户目录下 `script-output\factorycc` 中导出的 JSON 拖入网页。在网页中使用更改后的计划时，请重新导出并拖入新快照。

## 看懂结果

- **空间和费用**　综合主体面积和布局用料的标准采集工时推荐一张蓝图。物品入口专用的首对地下带和标识常量运算器不计入主体。预留用地与拼接请看完整尺寸。未估价项和额定功耗单列。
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

**游戏显示未连接。** 检查两个组件的版本。直接双击 EXE 只会启动本机服务。游戏需要通过启动器启动，或单独启用 `--enable-lua-udp 18434`。服务使用本机 UDP 18433。Planner 暂停地图时，若还在等待连接，可点击「刷新进度」。

**网页没打开。** 用 `.\FactoryCC.exe --web` 启动。网页和游戏接口分别按启动参数开启。

**如何更新或停用？** 退出游戏与后端，更新 Mod，并在新解压目录重新运行 `.\FactoryCC.exe --install`。安装位置不变时可保留 Steam 启动选项。停用时先移除 FCC 的启动命令，保留你原先的游戏参数，再移除本机程序并停用 Mod。

**如何反馈？** 请在 [Issues](https://github.com/EZ4Chen/FCC/issues) 提供后端版本、粗布线方式、游戏与模组版本、复现步骤和错误编号。可在出错界面导出本地报告，游戏端写入 `script-output/factorycc/reports/`。报告可能包含生产计划、模组清单和编译设置，分享前请核对内容并移除隐私信息。

## 从源码构建

在 Windows x64 上安装 Visual Studio 2022 的「使用 C++ 的桌面开发」工作负载、Windows SDK 和 CMake 3.24 或更高版本。在开发者 PowerShell 里运行下面的命令。首次配置会下载并校验 [三个开源依赖](THIRD_PARTY_NOTICES.md)。

```powershell
git clone https://github.com/EZ4Chen/FCC.git
cd FCC
cmake --preset cpu-dev
cmake --build --preset cpu-dev
ctest --preset cpu-dev
.\build\cpu-dev\bin\Release\FactoryCC.exe --web
```

这个预设可以直接编译和复核蓝图，不需要 Python 或 CUDA。构建结束会打印配套文件所在的目录 `build/cpu-dev/dist/Release/FactoryCC-<版本标识>/`。请从同一目录取用 `FactoryCC.exe`、`factorycc.dll` 和游戏 Mod 压缩包。要构建同时支持 CPU 和 CUDA 的后端，请安装带有 `nvcc` 和 `cuobjdump` 的 CUDA Toolkit。本项目在 CUDA 12.6 上验证过以下步骤。

```powershell
cmake --preset win-x64
cmake --build --preset win-x64
ctest --preset win-x64
cmake --build --preset win-x64 --target package
```

内部测试包位于 `build/win-x64/FactoryCC-<构建号>-win-x64.zip`，包含后端和配套 Mod。正式版的后端包为 `FactoryCC-Backend-<发布号>-win-x64.zip`，Mod 从 `dist/Release/FactoryCC-<发布号>/` 单独取得。游戏要求 Mod 压缩包名保持 `factorycc_<发布号>.zip`，请保留外层目录区分同号构建。

用 `.\FactoryCC.exe --version` 查看完整构建号和提交。游戏内悬停 FCC 标题或连接状态可核对构建号。发现不匹配时，先退出旧后端，再从同一个测试包更新两端。详见[版本与验收](CONTRIBUTING.md#版本与验收)、[工程结构](docs/architecture.md)和[操作手册](docs/guide.md)。

**源码归档**　[下载 0.2.7 完整源码](https://github.com/EZ4Chen/FCC/archive/refs/tags/v0.2.7.zip)，包含 C++ 后端、内嵌网页和[配套游戏 Mod](mods/factorycc)。

## English quick start

FCC turns a solved Factory Planner plan into a Factorio blueprint. FCC uses your Factorio language in the game, your browser language on the web and your Windows display language in the installer and bundled guide. Chinese locales use Simplified Chinese. Other locales use English.

Download the [Windows x64 backend for 0.2.7](https://github.com/EZ4Chen/FCC/releases/download/v0.2.7/FactoryCC-Backend-0.2.7-win-x64.zip). For in-game use, install the matching [FactoryCC mod](https://mods.factorio.com/mod/factorycc) separately. If you already downloaded 0.2.7, check the [current build ID](https://github.com/EZ4Chen/FCC/releases/tag/v0.2.7) and update both components together. Close the old backend before upgrading. To compare build IDs, run `.\FactoryCC.exe --version` and hover over the FCC title in the game.

- **Offline demo** — Extract the package. Open PowerShell in the extracted folder and run `.\FactoryCC.exe --web`. Click **Compile blueprint** to compile the example and **Copy blueprint** to copy the result.
- **In game** — Enable FactoryCC and Factory Planner. Run `.\FactoryCC.exe --install` and paste the generated line into Steam launch options. In single-player, select a solved factory, press **Ctrl + Shift + F** and click **Import FP plan**. Use **Sync FP plan** to pull later changes.
- **Help** — Read the [English guide](docs/guide-en.md) or run `.\FactoryCC.exe --readme`. Use `.\FactoryCC.exe --licenses` for third-party notices.

- **Build** — Use Visual Studio 2022, Windows SDK and CMake 3.24+. Run `cmake --preset cpu-dev`, `cmake --build --preset cpu-dev` and `ctest --preset cpu-dev`. The `win-x64` preset also requires the CUDA Toolkit.

## 许可证

Copyright © 2026 EZ4Chen. FCC 自有代码采用 [GNU GPL 第 3 版（GPL-3.0-only）](LICENSE)。第三方组件及外部工具见[第三方声明](THIRD_PARTY_NOTICES.md)。
