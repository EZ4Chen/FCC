# 从生产计划到蓝图

游戏按玩家读取 `LuaPlayer.locale`，在 `on_player_locale_changed` 时刷新已打开的界面。网页读取浏览器语言，将选定语言写入 `Accept-Language`。游戏完成构建号握手后，每个通信页在包头附带 `locale`，连传输错误也能按玩家语言显示。语言仅跟随当前请求与它启动的工作线程，独立于供需数据、搜索决策和设备 ID。

`factorycc.synthesis.v1` 的签名包含实体和接线，实体含固定中文标记。导出时按同一组结构化入口、贯通和启动数据生成玩家语言的标记。复核原图沿用其生成语言，确保蓝图字符串逐字节一致。重新导入设计则按当前语言生成说明。

FCC 的输入是已经求解的生产计划。物理搜索需要决定机组怎样摆放、物流怎样送达、控制条件和供电怎样落地。交付前，编译器把选中的布局决策重新执行一次，并按实际装进蓝图的设备复核。

## 一次编译经过什么

| 阶段 | 输入与结果 | 入口 |
| --- | --- | --- |
| 准备 | 将 Planner 快照降为 `factorycc.production.v1`，核对生产目标、物料流、插件、机数、设备和初始投料 | [planner.cpp](../src/compiler/planner/planner.cpp)、[contract.cpp](../src/model/contract.cpp) |
| 决策 | 根据设备目录和用户设置生成候选分组、相对朝向、接口和机位 | [mapping.hpp](../src/compiler/placement/mapping.hpp)、[floorplan.hpp](../src/compiler/placement/floorplan.hpp) |
| 布线与修复 | 为候选分配供需、机械臂、带、管、电网和控制实体。把布线压力反馈给下一轮分组和排布 | [fit.hpp](../src/compiler/search/fit.hpp)、[routing](../src/compiler/routing)、[power.hpp](../src/compiler/placement/power.hpp) |
| 选择 | 比较同等约束下的主体面积和布局采集工时，易腐和概率生产链再复核候选的启动、库存与恢复 | [economy.cpp](../src/model/economy.cpp)、[engine.cpp](../src/compiler/engine.cpp)、[事件模拟](../src/compiler/assessment/events.cpp) |
| 输出 | 重建设计，核对实装流量与覆盖，生成蓝图原串、报告及 `factorycc.synthesis.v1` | [pipeline.cpp](../src/compiler/pipeline.cpp)、[blueprint.cpp](../src/compiler/emit/blueprint.cpp)、[audit.cpp](../src/bench/audit.cpp) |

可以从 [示例快照](../web/example.json) 跟踪这条路径。`Compiler::prepare` 构建生产中间表示和设置表单。`Compiler::compile` 发起搜索。`Compiler::verify` 固定生产合同和物理决策，检查签名、重放并比较完整设计。改变计划或设置后要重新编译。

## 决策与约束

[FactoryState](../src/compiler/search/state.hpp) 记录一次候选的物理状态。外层搜索改变分组、朝向和相对位置。内部试排利用占格、物流和供电的实际结果判断候选是否可行。某一条线路变短，并不能保证整厂计价降低。候选集合和搜索预算有限，结果没有全局最优保证。

**局部回溯**　[机组映射](../src/compiler/placement/mapping.hpp)按实际流量、可用臂长和接口占位生成成组、拆组、混带、独立带及多侧取放候选。流体口按整台设备匹配，换口时同步更新所属流体箱。[搜索](../src/compiler/search/fit.hpp)可保留其他工序的选择，连续更改多处决策。只有相同分组和接口选择在排布前就确定失败时才跳过重复映射。放置或布线失败仍允许更换位置和朝向。失败报告中的 `mapping_failures` 按工序列出受阻选择，`skipped_mappings` 记录跳过的重复次数。

**内外供料**　[入口分配](../src/compiler/routing/inputs.hpp)按外部净需求分配带宽。厂内补料与外部供料可共线，也可在完整站点或独立取料臂处分开。[带道分配](../src/compiler/routing/lanes.hpp)保留锁定方向，对可反转机列成组交换两侧负载。最多 14 个可变机列时可遍历全部组合，更大的问题限制回溯步数。堆叠出料按可用机械臂的真实距离、抓取量、筛选能力和堆叠层数选择安装位置。[流量复核](../src/compiler/routing/flow.hpp)逐条计算实装带道负载，贯通带保留下游额度，受库存控制的外送口分带后仍使用原有库存保护。

**失败后的再排布**　塔位阻挡物流时，以受影响机器为参照排除一个塔位，重算覆盖。控制器选址和信号可达性失败可以触发控制器与电网联合排布。易腐物料的剩余寿命不足时，沿配方继承关系追溯相关物料，尝试提高带速和机械臂速度，或移动机组缩短运输距离。入口等级、供料上限、研究目标和信号限制继续生效。排除的相对塔位和提速物料写入物理决策，重放时重新核算。

**模拟反馈**　启用搜索反馈且仍有试排额度时，按任务顺序为概率或易腐产线选择一个已通过静态复核的候选进行事件模拟。未截断的模拟若发现断料、堵塞或过期，可触发一次相关带路的调整。该次试排计入原额度，仍需满足原分支的样本、面积和静态复核要求。交付时最多比较三个符合选择条件的候选，优先纳入反馈产生的候选。若各项风险有升有降，保留原来的经济推荐。

**搜索预算**　[合同分析](../src/model/contract.cpp)记录机器、占地和端口，另列设备与分组选择、回流和共享输入等约束。[分轮分配](../src/compiler/search/budget.hpp)扣除首轮与已用额度，再分配给不同起点。每轮按固定顺序汇总已完成的候选，沿用交付时的形状、入口等偏好和面积、采集工时评价。比较改进量时，上一轮的优胜方案也按本轮基准重算。物流计价和线程返回顺序均不决定搜索资源分配。

**流体与供热**　[游戏采集](../mods/factorycc/scripts/fluid_ports.lua)分别保存设备角色、接口方向、流体箱序号、连接类别和温度约束。不同温度的同种流体分别建网，实体过滤器和信号仍使用流体原型。[设备排布](../src/compiler/placement/fluid_rows.hpp)可以并列串接具有贯通流体箱的设备，在端部或机列间接管。[连通复核](../src/compiler/routing/fluids.hpp)合并双向连通域，单向口保留方向。每个独立网络都要能按方向把实际供应分配给对应负载。[供热](../src/compiler/routing/heat.hpp)从厂界接入，核对换热和防冻所需热功率、连接与覆盖。预热时间和停供后的恢复需要实测。

**设备与交付**　[合同](../src/model/contract.cpp)区分净产出、净消耗和厂内回流，保留实际设备品质和末端产物的品质分布。[进出料预检](../src/compiler/search/capacity.hpp)分别估算进料和出料占用的位置。自动出料只能省去出料位置。普通取放、共用带道、并联取放和中转箱可在同一预算内分支试排。遇到多种选择时，物理决策按机器编号记录实际采用的方式，重放逐项核对。[回收机](../src/compiler/placement/discharge.hpp)在出料格接箱分拣，或占住出料格并从机器直接取货。[并联中转](../src/compiler/placement/staging.hpp)把皮带取放和箱间搬运分别核算。复核将同一中转箱的两条带合计到一台机械臂，并检查两侧过滤条件。火箭组件只在井内装配，卫星发射与着陆平台按每次交付量配平。

**保质期**　[新鲜度估算](../src/compiler/routing/freshness.hpp)按易腐原料数量加权，考虑工时、刷新和固定腐烂比例。设目标满鲜当量为 R、入口新鲜度为 f、寿命为 L、运输时间为 t、平均额外排队件数为 B。外供农业科技包的实际输入量为 `(R + B/L) / (f - t/L)`，分母必须为正。按修正后的实际件数复核物流与限额。设计中的生产合同仍保留原规划。[过滤清理](../src/compiler/routing/cleanup.hpp)为机器和物流末端设置独立出口，逐段核对取放点、供电和占格。

**回流与启动**　[物料图](../include/fcc/model/circulation.hpp)从单批毛投入、毛产出识别强连通分量。[计划导入](../src/compiler/planner/planner.cpp)从持续原料出发推导可开机工序，再从可用的消耗端与出口反向检查伴生成品是否能排走。对可独立加工、固定数量的双概率产物，若回流确定净增并能由库存信号控制上游，按二项分布求达到指定成功概率的最小试验次数。按每次最大伴生产量折算缓冲，结合实测每箱格数、堆叠、在制量和同时入箱的机械臂数量，校验实际停料门限。外部投料只保留开机所需的项。启动清单与稳态流量分开。中间加工不会自动解除下游堵塞。

**随机产出与持续生产**　[产物分布](../include/fcc/model/probability.hpp)按单次完工抽一个共享值，每个产物单独做独立概率、数量范围和额外件数抽取。生产力完工重新抽取并扣除豁免量。[波动计算](../src/compiler/assessment/variability.cpp)利用区间交集计算协方差，分开报告期望、波动和缓冲耗尽时间。[模拟](../src/compiler/assessment/events.cpp)只推进到下一个完工、到货、取料或过期事件，按物料汇总在途量和库存。模拟按实际线路将箱侧取料门限和完工计数关联到下游，外送时遵守箱、回流带和储罐的保留量。原料和燃料共用物品时须一次备齐两项用量。易腐专用输出带的停产门限计入生产力加成生效时的整批产量。候选共用种子，重放执行相同评估。模拟在事件上限处显式标记截断，不能代替逐格物流和实际游戏验收。

**库存与布线**　[库存规则](../include/fcc/model/retention.hpp)区分首次取用、回路在制量和外排保留量。[回流控制](../src/compiler/routing/inventory.hpp)按实际物流顺序分配首机、放开取料和控制补料。布线前先预留固定通道，再检查可变出口。可反向的出口被占用时，[搜索](../src/compiler/search/fit.hpp)在当前试排预算中重建候选，重新核对首机与投料点。静态复核不能替代空机启动与堵塞恢复测试。

**插件塔**　[塔位搜索](../src/compiler/placement/beacons.hpp)与[混合覆盖分配](../src/compiler/placement/coverage.hpp)按当前游戏实测曲线核算每台机器的能力。同工序在允许调整负载的机组内重新分配加工量，检查实际取放速率。复核基于输出实体的坐标、尺寸、品质和插件重算覆盖，也检查未配置塔的机器。

**方案选择**　[建造清单](../mods/factorycc/scripts/construction.lua)包括当前游戏的可用配方和标准采集设备。对相同外形及进料约束下的完整方案，[经济核算](../src/model/economy.cpp)展开用料，[排序](../include/fcc/economy.hpp)比较面积、布局采集工时相对各自最小值的增幅，优先缩小较大的一项。只有相同的未估价清单才能相互抵消。功率在报告中另列。

**回归检查**　[启动判定](../tests/startup.cpp)覆盖概率分位数、联产、多步转化、投料与自然积累。[事件测试](../tests/events.cpp)核对断料、堵塞、恢复与启动量。[完整编译](../tests/placement.cpp)从生产 IR 到成品蓝图，重放检查矩形设备、流体分网、新鲜度、投料、保留量、逐机覆盖和签名。[搜索测试](../tests/search.cpp)核对预算和复现性。[经济核算](../tests/economy.cpp)核对资源展开与排序。

**粗布线**　[CPU 路径](../src/compiler/routing/channel.cpp)与 [CUDA 内核](../src/compiler/cuda/guide.cu)都可以计算反向距离场。设置 `off` 会跳过这一步。选择 `cpu` 或 `cuda` 后，详细布线、布局和结果复核仍在 CPU 上运行。

## 构建目标与运行边界

- `fcc_model` 提供生产约束、设备目录和编码。[公共头文件](../include/fcc)定义模块之间使用的类型。
- `fcc_engine` 构建物理搜索引擎 `factorycc.dll`。`fcc_compiler` 负责将快照转换为生产 IR、调用引擎、重放、复核和交付。当前 DLL 边界使用序列化请求。应用在加载引擎前核对随构建生成的 DLL 摘要。
- `fcc_bench` 执行 FCC 自带的静态复核。它能比对物流分配、生产合同、实装插件与插件塔覆盖。静态通过不能证明实际吞吐量。
- `fcc_factorio` 是[独立 FactoryBench 的进程接口](../src/factorio/evaluation.cpp)。游戏实测需要另外配置开发环境和游戏。完整的 FactoryBench 建图、动态仿真与隔离游戏验收尚未迁入本仓库。普通编译和静态复核都不调用它。
- `FactoryCC` 负责入口、[本机服务](../app/service)和 [Windows 生命周期](../app/windows)。[离线网页](../web)走 HTTP，[游戏 Mod](../mods/factorycc)走 Lua UDP，两端使用同一套任务和编译逻辑。程序默认只启动游戏服务。

构建方法见 [README](../README.md#从源码构建)。游戏内使用、验收口径和排障见[操作手册](guide.md)。
