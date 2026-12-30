# Roadmap

这不是承诺列表，只是当前工程判断。

## v0.1

已完成：

- 有界 MPMC 队列；
- 单阶段有序 Pipeline；
- 协作取消与错误传播；
- Sequential + oneTBB `parallel_for`；
- 契约测试、示例、CI；
- 设计、调研和 ADR。

## v0.2

已完成：

- 加权 `CreditWindow`；
- `max_in_flight_bytes` 字节预算；
- `ByteCost` 峰值内存估算；
- 字节预算测试；
- read-batch 合成测序负载基准；
- 嵌套并行和多阶段边界文档化。

## v0.3

已完成：

- 同类型线性多阶段 `StagePipeline<T>`（实验后于 v0.5 移除）；
- 每个 stage 独立 worker 数；
- 所有 stage 共享 item/byte credit；
- 共享 ordered sink 协议，避免单阶段/多阶段重复实现；
- stage/sink 错误传播、外部取消、move-only payload 和内存上界测试；
- 多阶段设计、ADR 和接入示例。

仍明确不做：

- 通用 DAG / 异构 stage；
- 按 stage 独立分配字节池；
- 动态改图；
- 在 stage 内嵌套 oneTBB 数据并行。

## v0.4

已完成：

- `parallel_reduce` identity + associative combine；
- CMake 安装、导出和 `find_package(parakit CONFIG REQUIRED)`；
- 独立 package consumer 验证；
- StagePipeline smoke benchmark（后随 API 移除）；
- CI 多编译器矩阵和 package-consumer job。

明确不做：

- 真实 FASTQ 工具接入示例；
- per-element future / 异步 reduce；
- 非结合归约的顺序保证。

## v0.5

已完成：

- 移除专用 `StagePipeline<T>` / `StagePipelineConfig`；
- 只保留一个通用 `Pipeline<Input, Output>`；
- 多阶段改为调用方组合 `Pipeline` 或在单 transform 内完成；
- 删除多阶段专用测试、示例、基准和 ADR；
- 保留 `parallel_for` / `parallel_reduce`、可选字节预算和安装/导出。

## v0.6 候选

2026-12-30 的实施顺序如下。沿用 v0.5 的单阶段流水线和导出目标，
先用现有契约确定取消与资源的边界，再建立归约基准和真实接入样例。

### 1. 复跑现有回归

从仓库根目录运行。使用本机 GTest 或 CMake 中的固定版本依赖。
示例只安装到临时前缀，独立消费端通过 `find_package` 使用安装产物。

```bash
set -e
out="$(mktemp -d)"
cmake -S . -B "$out" -G Ninja -DCMAKE_BUILD_TYPE=Debug -DPARAKIT_ENABLE_TBB=OFF
cmake --build "$out" -j 4
ctest --test-dir "$out" --output-on-failure --no-tests=error --timeout 30
ctest --test-dir "$out" --output-on-failure --no-tests=error --timeout 30 \
  -R 'CancellationStopsOrderedDrain|StopWakesBlockedAcquire|SequentialRangesEndAtSizeMax|ExternalCancellationReturns' \
  --repeat until-fail:20
cmake --install "$out" --prefix "$out/prefix"
cmake -S tests/package_consumer -B "$out/consumer" -G Ninja -DCMAKE_PREFIX_PATH="$out/prefix"
cmake --build "$out/consumer"
"$out/consumer/parakit_package_consumer"
```

再用新构建目录验证 Release + oneTBB。要求配置日志出现
`oneTBB backend enabled`，并检查 `TbbReduceMatchesSequentialSum` 实际执行。
仅传 `PARAKIT_ENABLE_TBB=ON` 仍可能回退至 Sequential。

本轮 Linux 工作树的 Sequential Debug 通过 29 项，oneTBB 2021.11 Release
通过 31 项。两种构建下上述 4 项各重复 20 次通过，两个安装包消费端均输出
`sum=499500 committed=4`。Clang 18 的无 oneTBB TSan 通过 29 项。
带插桩 oneTBB 的历史结果与运行方法见[验证记录](verification.md)。

### 2. 加强取消与区间测试

- [ ] `tests/test_pipeline.cpp` 以现有完成顺序 `1,2,0` 为起点，对短序列枚举
  完成顺序与取消位置。用屏障或预置完成队列控制时序。覆盖 source、transform、
  sink 分别抛错，以及在 sink 成功提交第 k 项后请求停止。已提交编号必须是
  无重复的连续前缀，取消后不继续清空重排表，`run()` 返回时所有线程均已 join。
- [ ] `tests/test_credit_window.cpp` 在 item 上限 1、2、8 和不同字节上限下，
  分别触发零权重、刚好装满、超限与阻塞时取消。直接持有窗口的夹具要在
  清理后验证两个 `in_flight()` 都归零。完整流水线核对两种 high-water，
  `ByteCost` 按单项峰值计算。源端尚未进入流水线的对象另记。
- [ ] `tests/test_executor.cpp` 以固定 seed 生成 count/grain 边界，包含
  0、1、grain 前后和接近 `SIZE_MAX` 的尾段。大区间只检查端点和长度，
  禁止按 count 分配数组或逐个遍历。小区间验证每个下标恰好覆盖一次。
- [ ] 首轮长测每配置 100 个种子，保留 seed、最小输入、编译器和首次失败。
  错误传播丢失、超时、资源泄漏或 TSan 报告均暂停性能评估。系统 oneTBB
  的 suppression 与独立插桩构建分开报告。

### 3. 建立归约基准，再验证接入

1. 在 `benchmarks/CMakeLists.txt` 下增加 `reduce_benchmark.cpp` 目标，沿用
   `PARAKIT_BUILD_BENCHMARKS`。固定输入比较直接串行循环、Sequential、
   oneTBB。首轮用 2 的 10、16、22 次方个元素，grain 为 1、64、4096。
   分别运行无符号求和与可复制的分桶计数。identity、结合律和结果先验收，
   不依赖合并顺序。body 与 combine 不共享可变状态。
2. 每配置预热后至少 7 次，原始表记录输入、线程数、实际后端、硬件、编译选项、
   数据校验值和每次耗时。报告中位数、波动与相对直接循环的差值。校验失败、
   机器负载不受控或差异落在波动内时不改默认 grain。
3. 先在仓库外的临时消费端跑批读取、变换与保序写出，对照直接循环逐批校验，
   再经授权到实际调用方验证。保留直连实现作为回滚路径。macOS、MSVC 各自
   建目录重新验证安装、编译和执行，未跑的平台保持待验证。接入以公开安装 API
   为限，继续排除通用 DAG、多阶段专用 API 和默认嵌套并行。

## v1.0 前提

- API 稳定；
- oneTBB 后端在受控环境通过 TSan，或明确记录 suppression 策略（已完成：插桩 oneTBB 2022.3.0 无 suppression 29/29；系统包 CI 保留 suppression 边界）；
- 在固定频率、低负载的 Linux 主机上有可复现性能基线；
- 许可证明确（Apache-2.0）；
- 至少一个真实项目接入并验证。
