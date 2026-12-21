# 相关工作核查　关键任务排序与多步让行

本轮围绕数字微流控的在线综合、依赖图调度、条件分支、液滴路由顺序，以及 MAPF 中的 PIBT 排序、多依赖与活锁进行检索。重点核对了桌面提供的双层框架、SwarmRouter、PIBT 和 MD-PIBT 原文，并对照下列公开论文和作者页面。未对所有数据库做穷尽检索，不能据此宣称首创。

## 已有工作和本次实验的关系

| 工作 | 可以确认的重合点 | 与本轮问题的区别 |
|---|---|---|
| [Alistar 等，操作时长不确定下的在线综合，图 7](https://www.imm.dtu.dk/~paupo/publications/Alistar2015ac-Synthesis%20of%20Biochemical%20Appli-Integration%2C%20the%20VLSI%20Journal.pdf#page=5) | 根据当前执行状态更新图，按剩余关键路径给操作赋优先级，并安排模块和输运 | 这一位置排的是就绪操作。本实验在下层每个控制步对已在途的液滴排序 |
| [Windh 等，基于路由的综合与拥堵，正文第 7 页](https://www2.compute.dtu.dk/~paupo/publications/Windh2016aa-Performance%20Improvements%20and%20C-IEEE%20Transactions%20on%20Computer-.pdf#page=7) | 动态调整候选移动的选择概率，平衡执行时间和拥堵 | 候选移动的抽样概率与检测结果走哪个分支的概率含义不同 |
| [Loveless、Ott 和 Brisk，CGO 2020](https://programming-microfluidics.seas.harvard.edu/publications/performance-optimizing-compiler-cyber-physical-digital) | 在编译阶段减少操作之间的输运代价，讨论资源与整体延迟的取舍 | 降低整个流程的输运开销已有研究基础。本文页面不能支持其使用了本次的逐拍评分 |
| [Chen Jiang 等，双层框架，第 IV、V 节](https://doi.org/10.1109/TCAD.2026.3721419) | 反馈驱动的动态 DAG、依赖检查、上层放置和下层动态路由 | 沿用这一问题设置。原文的操作就绪与路由代价场不能等同于我们额外加入的下层排序 |
| [SwarmRouter，式 (3) 和检查点机制](https://doi.org/10.1109/TCAD.2026.3684847) | 液滴优先级、避障、检查点与退让均有先例。式 (3) 用目标到芯片中心的距离确定顺序 | 本轮 distance 用当前位置到目标的距离。它不是 SwarmRouter 的复现或对照结果 |
| [PIBT 原文](https://arxiv.org/abs/1901.11282) 和 [Hotta 等对大尺寸智能体的排序](https://pure.nitech.ac.jp/en/publications/applying-pibt-to-la-mapf-and-proposing-priority-assignment-strate-2/) | 动态优先级、继承与回溯已有基础，也有研究按智能体大小改变 PIBT 排序 | 单纯给 PIBT 换排序函数很难证明通用方法上的创新性 |
| [Zixiang Jiang 等，MD-PIBT](https://arxiv.org/abs/2603.23405) | 在智能体之间的动作依赖上搜索，能处理一个候选动作牵涉多个其他智能体的情形 | 动作是否相互妨碍与操作是否等待上游任务属于两类依赖。此处没有实现或对比完整 MD-PIBT |
| [winPIBT](https://arxiv.org/abs/1905.10149) | 已研究用规划窗口减轻 PIBT 活锁 | 仅提出多看几步或减少来回移动也缺乏充分区分度 |

## 判断

本轮查到关键路径安排操作、动态调整移动选择、按几何位置排液滴、改变 PIBT 排序和多步缓解活锁都有先例。尚未在核对的材料中确认有论文完整复用本工程的“估算一滴晚 5 步对在途组最晚结束时间的影响，再在安全间距下逐拍重排继承顺序”这一组合。5 步、先验概率和协议尾部时间都是工程设定。这种组合本身不足以支撑创新性主张。

当前最具体的问题是同一操作的两滴输入相向交换目标时，侧移第一格会改变相对紧急程度，使得原请求无法继续，短暂保护到期后又回到原位。后续若研究此问题，应先量化其在其他布局、其他排序和原策略上的频率，再和保持原顺序、简单短时锁定及窗口方法对照。不能把本次一种排序引入的退化当成所有微流控路由器的共同缺陷。
