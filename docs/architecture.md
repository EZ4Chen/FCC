# 从生产计划到蓝图

FCC 的输入是已经求解的生产计划。物理搜索需要决定机组怎样摆放、物流怎样送达、控制条件和供电怎样落地。交付前，编译器把选中的布局决策重新执行一次，并按实际装进蓝图的设备复核。

## 一次编译经过什么

| 阶段 | 输入与结果 | 入口 |
| --- | --- | --- |
| 准备 | 将 Planner 快照降为 `factorycc.production.v1`，核对生产目标、物料流、插件、机数、设备和初始投料 | [planner.cpp](../src/compiler/planner/planner.cpp)、[contract.cpp](../src/model/contract.cpp) |
| 决策 | 根据设备目录和用户设置生成候选分组、相对朝向、接口和机位 | [mapping.hpp](../src/compiler/placement/mapping.hpp)、[floorplan.hpp](../src/compiler/placement/floorplan.hpp) |
| 布线与修复 | 为候选分配供需、机械臂、带、管、电网和控制实体。把布线压力反馈给下一轮分组和排布 | [fit.hpp](../src/compiler/search/fit.hpp)、[routing](../src/compiler/routing)、[power.hpp](../src/compiler/placement/power.hpp) |
| 选择 | 比较满足约束的完整候选，记录主体面积、物流计价、完整尺寸和塔数 | [state.hpp](../src/compiler/search/state.hpp)、[engine.cpp](../src/compiler/engine.cpp) |
| 输出 | 重建设计，核对实装流量与覆盖，生成蓝图原串、报告及 `factorycc.synthesis.v1` | [pipeline.cpp](../src/compiler/pipeline.cpp)、[blueprint.cpp](../src/compiler/emit/blueprint.cpp)、[audit.cpp](../src/bench/audit.cpp) |

可以从 [示例快照](../web/example.json) 跟踪这条路径。`Compiler::prepare` 构建生产中间表示和设置表单。`Compiler::compile` 发起搜索。`Compiler::verify` 固定生产合同和物理决策，检查签名、重放并比较完整设计。改变计划或设置后要重新编译。

## 决策与约束

[FactoryState](../src/compiler/search/state.hpp) 记录一次候选的物理状态。外层搜索改变分组、朝向和相对位置。内部试排利用占格、物流和供电的实际结果判断候选是否可行。某一条线路变短，并不能保证整厂计价降低。候选集合和搜索预算有限，结果没有全局最优保证。

**插件塔**　[覆盖搜索](../src/compiler/placement/beacons.hpp)依照计划要求生成塔位，布局阶段可以共享符合条件的塔。复核从导出的实体中心、尺寸、品质和插件重新计算每台机器得到的覆盖。覆盖次数与塔数分别计量。同一座塔覆盖四台生产机器计四次覆盖。计划中没有分配塔的机器也要检查。

**粗布线**　[CPU 路径](../src/compiler/routing/channel.cpp)与 [CUDA 内核](../src/compiler/cuda/guide.cu)都可以计算反向距离场。设置 `off` 会跳过这一步。选择 `cpu` 或 `cuda` 后，详细布线、布局和结果复核仍在 CPU 上运行。

## 构建目标与运行边界

- `fcc_model` 提供生产约束、设备目录和编码。[公共头文件](../include/fcc)定义模块之间使用的类型。
- `fcc_engine` 构建物理搜索引擎 `factorycc.dll`。`fcc_compiler` 负责将快照转换为生产 IR、调用引擎、重放、复核和交付。当前 DLL 边界使用序列化请求。应用在加载引擎前核对随构建生成的 DLL 摘要。
- `fcc_bench` 执行 FCC 自带的静态复核。它能比对物流分配、生产合同、实装插件与插件塔覆盖。静态通过不能证明实际吞吐量。
- `fcc_factorio` 是[独立 FactoryBench 的进程接口](../src/factorio/evaluation.cpp)。游戏实测需要另外配置开发环境和游戏。完整的 FactoryBench 建图、动态仿真与隔离游戏验收尚未迁入本仓库。普通编译和静态复核都不调用它。
- `FactoryCC` 负责入口、[本机服务](../app/service)和 [Windows 生命周期](../app/windows)。[离线网页](../web)走 HTTP，[游戏 Mod](../mods/factorycc)走 Lua UDP，两端使用同一套任务和编译逻辑。程序默认只启动游戏服务。

构建方法见 [README](../README.md#从源码构建)。游戏内使用、验收口径和排障见[操作手册](guide.md)。
