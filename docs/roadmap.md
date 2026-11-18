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

- `parallel_reduce` 性能基准；
- fuzz / 更长压力测试；
- 安装包多平台验证（MSVC / macOS）；
- 至少一个现有项目的真实接入验证。

## v1.0 前提

- API 稳定；
- oneTBB 后端在受控环境通过 TSan，或明确记录 suppression 策略（已完成：插桩 oneTBB 2022.3.0 无 suppression 29/29；系统包 CI 保留 suppression 边界）；
- 在固定频率、低负载的 Linux 主机上有可复现性能基线；
- 许可证明确（Apache-2.0）；
- 至少一个真实项目接入并验证。
