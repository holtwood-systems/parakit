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

本次推进：

- 加权 `CreditWindow`；
- `max_in_flight_bytes` 字节预算；
- `ByteCost` 峰值内存估算；
- 字节预算测试；
- read-batch 合成测序负载基准；
- 嵌套并行和多阶段边界文档化。

## v0.3 候选

- 多阶段同类型 `StagePipeline<T>`；
- 按 stage 拆分字节预算；
- `parallel_reduce`；
- CI sanitizer 矩阵和多编译器矩阵；
- 安装/导出规则；
- 真实 FASTQ 工具的接入示例。

## v1.0 前提

- API 稳定；
- oneTBB 后端在受控环境通过 TSan，或明确记录 suppression 策略；
- 在固定频率、低负载的 Linux 主机上有可复现性能基线；
- 许可证明确；
- 至少一个真实项目接入并验证。
