# FCC · FactoryCC 工厂蓝图编译器

代码在哪？代码Coming Soon

把 [Factory Planner](https://mods.factorio.com/mod/factoryplanner) 已经算好的生产计划变成可以粘贴的《异星工厂》蓝图。FCC 根据配方、设备、插件和目标产量安排机器，铺设传送带与管道，布置电杆，再检查连接与供需。你可以先在离线网页试用示例，也可以在单人游戏里直接拿取蓝图。

**Windows x64** · **Factorio 2.1.22+（2.1 系列）** · **Factory Planner 2.1.19+** · **中文界面**

[下载最新版](https://github.com/EZ4Chen/FCC/releases/latest) · [反馈问题](https://github.com/EZ4Chen/FCC/issues) · [English quick start](#english-quick-start)

**0.2.4 更新**　修复 Factory Planner 2.1.20 起部分成品被列为副产物、编译提示“计划没有交付目标”的问题。请将游戏 Mod 和后端一起更新到 0.2.4，重启后端并重新导入原计划。通过 `--install` 安装的玩家，请退出游戏后在新目录重新执行 `.\FactoryCC.exe --install`。

## 选一个后端

| 0.2.4 发行包 | 适用场景 |
| --- | --- |
| [CPU 版](https://github.com/EZ4Chen/FCC/releases/download/v0.2.4/FactoryCC-Backend-CPU-0.2.4-win-x64.zip) | 推荐大多数玩家使用。无需独立显卡。 |
| [CUDA 版](https://github.com/EZ4Chen/FCC/releases/download/v0.2.4/FactoryCC-Backend-CUDA-0.2.4-win-x64.zip) | 适合具有 NVIDIA 计算能力 [8.9](https://developer.nvidia.com/cuda/gpus) 和相应驱动的设备。本版只包含 `sm_89` 内核，在「计算」中可选择 GPU 辅助寻路。 |

两个版本的布局和复核功能相同。CUDA 只加速寻路中的反向距离计算，小型计划用 CPU 可能更快。解压后让 **`FactoryCC.exe` 和 `factorycc.dll` 留在同一个文件夹**，请勿混用不同版本的文件。

游戏内的 Mod 由 [Factorio 模组站](https://mods.factorio.com/mod/factorycc) 单独分发。只查看产线和导出计划时可以单独使用 Mod。要在游戏中编译蓝图，还需要运行本机后端。

## 一分钟试用

1. 解压其中一个后端包，在包含两个文件的目录打开 PowerShell。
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
2. 按 **Ctrl + Shift + F** 或输入 `/fcc`，选择「导入 Planner 规划」。产线图会显示输入、目标和副产物。
3. 点击「编译蓝图」。初次建议保留机数、配方和插件，选择自动外形与静态复核。按需要指定原料入口、传送带、机械臂和电杆。
4. 查看验收报告和一次性启动投料说明。清空光标，点击「拿取蓝图」，用游戏原生预览选择落点。程序不会自动施工。

想改在网页继续操作，可以点击「导出快照」，将游戏用户目录下 `script-output\factorycc` 中导出的 JSON 拖入网页。更换配方、模组、研究或计划后请重新导入。

## 看懂结果

- **空间和费用**　主体面积用于优选，排除了物品入口专用的首对地下带和标识常量运算器。预留用地与拼接时请看完整尺寸。物流计价用于方案间比较。
- **复杂产线**　持续接收成品和副产物，避免反向堵塞。部分闭合配方需要启动料，报告会列出木箱、独立机器人配送或启动液入口。网页的「定位启动投料」可以查看具体位置。
- **模组能力**　可选支持 [Bob’s Adjustable Inserters](https://mods.factorio.com/mod/bobinserters)。取放范围受原型与当前研究限制。其他模组的可用设备以本次采集结果为准。使用自定义取放坐标的蓝图需要相应的游戏环境。
- **静态复核**　检查计划流量、实体冲突、连接与供电。实际吞吐还受启动库存、输入供应和下游拥堵影响。请按计划提供原料、电力以及足够的成品出口。

## 常见问题

**游戏显示未连接。** 检查两个组件的版本。直接双击 EXE 只会启动本机服务。游戏需要通过启动器启动，或单独启用 `--enable-lua-udp 18434`。服务使用本机 UDP 18433。Planner 暂停地图时，若还在等待连接，可点击「刷新进度」。

**网页没打开。** 用 `.\FactoryCC.exe --web` 启动。网页和游戏接口分别按启动参数开启。

**如何更新或停用？** 退出游戏与后端，更新 Mod，并在新解压目录重新运行 `.\FactoryCC.exe --install`。安装位置不变时可保留 Steam 启动选项。停用时先移除 FCC 的启动命令，保留你原先的游戏参数，再移除本机程序并停用 Mod。

**如何反馈？** 请在 [Issues](https://github.com/EZ4Chen/FCC/issues) 提供后端版本、CPU 或 CUDA、游戏与模组版本、最小复现步骤和错误提示。提交前请移除个人路径、存档名等隐私信息。

## English quick start

FCC turns a solved Factory Planner plan into a Factorio blueprint. The current interface is in Chinese. Use Windows x64 and choose the CPU package unless you have a compatible NVIDIA GPU (this CUDA build targets `sm_89`).

- **Offline demo** — Extract both files together. Open PowerShell in that directory and run `.\FactoryCC.exe --web`. Click **编译蓝图** to compile the bundled example and **复制蓝图** to copy the result.
- **In game** — Enable Factory Planner and the matching FactoryCC mod from the Factorio Mod Portal. Run `.\FactoryCC.exe --install` and paste the generated line into Steam launch options. In single player, select a solved factory and press **Ctrl + Shift + F**.
- **Help** — Use `.\FactoryCC.exe --readme` for the bundled manual and `.\FactoryCC.exe --licenses` for third-party notices.

本仓库提供使用说明和 Windows 二进制发行包。FactoryCC 编译器源码未公开。GitHub 自动生成的源码归档只包含本仓库中的说明文件。
