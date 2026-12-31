# FactoryCC 0.2.9

[下载后端](https://github.com/EZ4Chen/FCC/releases/tag/v0.2.9) · [下载游戏 Mod](https://mods.factorio.com/mod/factorycc)

## 安装与升级

1. 退出旧后端。Windows 解压 ZIP。Linux x64 和 macOS 14+（仅 Apple 芯片）在终端运行 `sh 文件名.sh`。把配套的 `factorycc_0.2.9.zip` 原样放入游戏的 mods 目录。各平台共用一份 Mod。
2. 重启游戏和后端，在 FCC 中重新同步 Factory Planner 规划。如果还在使用旧网页，请刷新。旧版 0.2.8 没有 API 协商，首次升级必须同时更换两端。
3. 在连接诊断里核对完整构建号。如需返回 0.2.8，请成套换回旧后端和 Mod。

## 相比 0.2.8

- 同步 FP 规划时保留后端会话，清除上一份规划的蓝图。交互终端可分别检查后端和 Mod 更新，默认每天检查一次。
- 后端增加蓝图历史、生产图、连接诊断、端口和预算设置。游戏内可选择提前规划未解锁的配方、设备和品质，实际科技加成仍按当前进度计算。
- 机器分组、分支、直插和共享供料联合试排。可选左右带道混料入口。改进回流分区、共享管道和热管、电杆的联合排布。
- 按制造、品质和回收的期望物料平衡估价，同时考虑占地与启动损失。制造估价不含星际运输。
- 在预算内比较候选的供料时序，区分短期波动与连续欠交。未完成的观测不能证明无解，也不能保证持续达产。

## 已知问题

- 共享进料和插件塔的编译耗时、部分分支布局面积高于 0.2.8。
- 回流的冷启动时间可能估计偏短。关闭严格限产时，取整后的机器可能超产。
- macOS 版使用临时签名，未通过 Apple 公证。详见[使用手册](guide.md)和[验收边界](factorybench.md)。

## English

Close the old backend, extract the Windows ZIP or run `sh filename.sh` on Linux x64 or macOS 14+ (Apple silicon only). Copy the matching Mod ZIP unchanged into your mods folder. Restart the game and backend, refresh any old browser tab and sync the plan again. Upgrade or revert both components together.

FactoryCC 0.2.9 adds an interactive terminal, history, diagnostics, configurable ports and budgets, optional planning ahead of research, and two-material belt inputs. Syncing an FP plan keeps the backend session and clears the old blueprint. The terminal checks for backend and mod updates daily by default. The compiler compares supply layouts, estimates manufacturing and startup costs and checks delivery timing. Estimates do not guarantee sustained throughput.

Some shared feeds and beacon layouts take longer to compile, and some branches occupy more space than in 0.2.8. Return loops may take longer to start than estimated. Production may exceed targets when strict regulation is off. The Mac build is not notarized. See the [English guide](guide-en.md).
