# ADR-0002: 默认 oneTBB，Sequential 作为契约基线

- 状态：已采纳
- 日期：2026-11-14

## 背景

C++ 侧可选方案包括 oneTBB、Taskflow、Dispenso、libfork、BS::thread_pool 和 OpenMP。项目需要的是成熟调度、可移植性和较低维护成本，而不是最大 API 面积。

## 决策

- 生产默认后端：oneTBB。
- 测试/回退后端：Sequential。
- 首版不引入 Taskflow、Dispenso、libfork 或 OpenMP backend。
- 新后端只有在通过同一组契约测试、且 benchmark 证明有明确收益时才允许引入。

## 理由

- oneTBB 提供 work stealing、`parallel_for`、`task_arena` 和成熟的流水线能力。
- 本地 `fastq-tools` 已有 oneTBB 使用经验。
- Taskflow 在本地已被验证为维护成本高于收益。
- Dispenso 有吸引力，但社区和生态规模小于 oneTBB；不值得在首版维护第二套调度器。

## 后果

- 没有 oneTBB 时只能使用 Sequential。
- 后端选择通过 `ExecutorConfig` 显式表达，默认 Sequential 以避免隐式依赖。
