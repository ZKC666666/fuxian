# 预留模块与双滴自动恢复对照实验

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
