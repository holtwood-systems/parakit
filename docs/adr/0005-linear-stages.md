# ADR-0005: 用同类型线性阶段表达多阶段流水线

- 状态：已采纳
- 日期：2026-11-15
- 关联：ADR-0003、ADR-0004、`docs/design.md`

## 背景

单阶段 `Pipeline<Input, Output>` 已覆盖“读 → 并行处理 → 有序写”。真实的批处理链路经常还需要几个连续的 CPU 密集阶段，例如：

```text
read -> decode -> filter -> transform -> encode -> write
```

如果每个阶段都套一个 `Pipeline`，要么需要额外线程和中间收集器，要么把顺序协议、取消和内存预算重复实现一遍。另一方面，引入通用 DAG、异构边和动态调度会把脚手架变成另一个任务运行时，偏离当前“轻量、够用”的目标。

## 决策

新增 `StagePipeline<T>`，只表达同类型 payload 的线性链路：

```text
Source -> Stage 0 x N0 -> Stage 1 x N1 -> ... -> ordered Sink
```

- `StagePipelineConfig` 只包含队列容量、item 预算和 byte 预算，不包含全局 worker 数；
- 每个 `Stage` 独立配置 `workers` 和 `transform`；
- 相邻 stage 之间使用一条 `BoundedQueue<WorkItem<T>>`；
- source 在调用线程产生 item，最终 sink 在单独线程提交；
- source 分配单调 sequence，只有最终 sink 负责 reorder；
- 所有 stage 共享同一份 item credit 和 byte credit；
- 任意 stage/sink 异常记录第一个异常并请求内部 stop；取消或错误时允许丢弃未提交 item，但必须 join 所有线程并释放剩余 credit；
- 不提供异构 stage、DAG、动态改图或按 stage 独立分配字节池。

## 语义

### 顺序

中间队列不保证按 sequence 出队，stage 也可以乱序完成。最终 sink 只按 source sequence 提交，因此已提交结果保持前缀一致。

### 内存

一个 item 的 item credit 从 source 获得字节/item 预算开始，经过所有 intermediate queue 和 stage，直到最终提交或丢弃才释放。`ByteCost` 必须返回该 item 在所有 stage 中的峰值内存上界，而不是只看输入对象大小。

这仍然是 item 估算预算，不是进程 RSS 上限；allocator、队列元数据、线程栈和 source-local item 不在预算内。

### 错误与取消

- 外部 `std::stop_token` 通过 `stop_callback` 连接到内部 stop source；
- 阻塞的 `push`、`pop`、credit acquire 会被唤醒；
- 任意 stage/sink 抛异常时，source 与其它 stage 停止产生/提交新结果；
- `run()` 在所有线程 join 后返回；未提交 item 的 credit 在清理阶段释放。

### 图拓扑

`StagePipeline` 是固定长度的线性链路。若前后阶段需要不同的 payload 类型，优先组合两个 `Pipeline`，把类型转换点放在两者之间；不要为本项目引入通用 DAG。

## 后果

- 优点：多阶段链路只维护一套 sequence、credit、取消和错误协议；每个 stage 可独立调 worker 数；阶段之间仍有背压。
- 代价：stage 数量固定、类型相同，不能表达分支/汇合；每个 boundary 多一条有界队列和一次类型擦除调用。
- 多阶段仍只使用一层并行：stage worker 是固定 `std::thread`，不应在 stage transform 内再调用 oneTBB 数据并行。
- `PipelineMetrics::transformed_items` 在所有 stage 上的语义是“成功执行的 transform 次数总和”，不是最终输出数量。
