# 双滴活锁：BFS、A* 与分拍 A* 的同现场对照

**结果：** 在两个已知超时案例中，普通 A* 和分拍 A* 均自动找到 7 步路线。普通 A* 在第 253 步完成；分拍版另等 5 或 6 步，分别在第 258、259 步完成。两者搜索步的超预算比例分别为 100% 和 0.1923%。不能由这两个案例推断一般成功率或硬实时保证。

### 实验条件

25 组、60×60、70% Output、随机种子 1600，无故障 129 步。分别在第 8 步令 46 号移动失败一次、在第 9 步令 3 号移动失败一次。每个故障分别采用下一拍优先重试和重新规划，两种策略均在第 133 步识别到 3、4 号重复绕圈。每一组合轮换三种算法顺序，Release 各重复 60 次，合计 720 次。重复用来观察运行时间波动，独立故障位置只有两个。沿用 v1.38 代价场 Router、上次实验的本模块双滴许可和安全检查。未注入人工路线，未启用 PIBT。

| 故障 | 搜索方式 | 展开 / 保存状态 | 等待计算 | 路线 | 混合启动 | 全部结束 |
|---|---|---:|---:|---:|---:|---:|
| 两个案例 | 原 BFS | 每次 4,096 / 4,096，共 4 次 | — | 未找到 | — | 2,000 步未完成 |
| 46 号 | A* | 321 / 1,441 | 0 | 7 | 139 | 253 |
| 46 号 | 分拍 A* | 321 / 1,441 | 5 | 7 | 144 | 258 |
| 3 号 | A* | 410 / 1,843 | 0 | 7 | 139 | 253 |
| 3 号 | 分拍 A* | 410 / 1,843 | 6 | 7 | 145 | 259 |

所有方法的每次搜索最多记录 4,096 个不同状态，状态含两滴当前与上一拍的坐标。BFS 按步数逐层搜索；A* 优先估计总步数较小的状态，估计值相同时优先离目标近的状态，再按入队编号决定。剩余步数下界取两滴到各自目标的曼哈顿距离中较大的一个。A* 使用哈希表，原 BFS 使用有序集合，因此耗时差还包括数据结构差异。分拍 A* 每次最多展开 64 个非目标状态，尚未找到路线就保留进度，两滴原地等一拍。两种 A* 共用同一份搜索实现。

### 时间与安全

| 方式 | 完成 | 搜索步均值 / P95 / 最大值（μs） | 搜索步超预算 | 每次仿真搜索步累计均值（μs） | 全部路由步均值（μs） | 全部路由步超预算 |
|---|---:|---:|---:|---:|---:|---:|
| BFS | 0/240 | 3,634.91 / 5,040.7 / 9,212.3 | 960/960 | 14,539.64 | 11.15 | 0.3335% |
| A* | 240/240 | 453.86 / 661.4 / 1,548.8 | 240/240 | 453.86 | 21.05 | 1.5369% |
| 分拍 A* | 240/240 | 72.70 / 125.5 / 312.3 | 3/1,560 | 472.52 | 20.66 | 1.0755% |

按 `planStep` 的实际耗时统计，含等待代价场，不含上层、反馈、独立检查和输出。纳秒数严格大于 250,000 算超预算。搜索步指调用联合搜索的整次路由决策；P95 表示至少 95% 的样本不超过该数。BFS 超时前有大量廉价的循环动作，拉低了全程平均值。分拍减少了单次计算量，但累计搜索时间略增，且全程还有 641 次非搜索决策超预算。

逐步核对全部指令和观测，包括静止液滴、同拍及对方当前和历史位置，间距违规 0。完成时校验 125 个操作、100 个运输任务、25 个终点分支及阵列清空。独立 Python 搜索复核第 133 步决策前的 3 种不同现场，最短路线均为 7 步；分拍去掉计算等待后，实际路线与同现场普通 A* 一致。上次实验的 249 步来自第 129 步开始的指定路线回放，本次由重复检测自动触发，晚 4 步。

### 用 Visual Studio 复跑

在本目录打开 VS 的 x64 开发人员命令提示符，运行：

```bat
cmake -S . -B out/search -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TRY_COMPILE_CONFIGURATION=Release
cmake --build out/search --target protocol_delay
out\search\protocol_delay.exe --compare-search out/repeat 60
python -B benchmarks/protocol_delay_pilot/check_search.py out/repeat
```

将 60 改为 1 可快速核对 12 组结果。输出保存在 `out/repeat`。本次记录：[汇总](results/summary.csv) · [每次完整仿真](results/runs.csv) · [恢复阶段坐标和搜索耗时](results/ticks.csv)。`finish=-1` 代表超时；`attempts` 为独立搜索次数，`search_calls` 包括续搜，`expanded/stored` 是累计展开/保存量；`waits` 仅指计算引入的等待。BFS 仅记录搜索拍，A* 还记录找到路线后到就位之间的移动。

实现入口：[触发和回放](benchmarks/protocol_delay_pilot/search_dispatch.inc) · [联合 A*](benchmarks/protocol_delay_pilot/joint_search.hpp) · [配对实验](benchmarks/protocol_delay_pilot/search_trials.inc) · [独立复核](benchmarks/protocol_delay_pilot/check_search.py)。

## 附：上次的预留模块许可实验（历史结果）

本目录是独立的 C++17 仿真实验，附带所需的 v1.38 源码和输入。仅用于路由诊断，不是正式新版本。原工程历史实验的数据集不在这个副本内。

**结论：** 允许本模块的两滴尝试联合恢复后，两个超时案例仍未完成。主实验 16 次搜索均达到 4,096 个状态上限，且所在决策均超过 250 μs。

[完整报告和复跑命令](benchmarks/protocol_delay_pilot/README.md) · [结果汇总](benchmarks/protocol_delay_pilot/owners_summary.csv) · [7 步独立验证](benchmarks/protocol_delay_pilot/case46/README.md)

在 Visual Studio 用“打开文件夹”打开本目录，选 x64-Release，生成 `protocol_delay`。也可以在本目录用 VS 的 x64 开发人员命令提示符运行：

```bat
cmake -S . -B out/owners -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TRY_COMPILE_CONFIGURATION=Release
cmake --build out/owners --target protocol_delay
out\owners\protocol_delay.exe --owners-focus out\owners\focus.csv
out\owners\protocol_delay.exe --owners out\owners\all.csv
```

这组命令把新数据写到构建目录。要重新生成报告中的统计文件，请按完整报告的路径构建和执行。计时会随本机负载波动。
