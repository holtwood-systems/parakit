# parakit 设计说明

## 1. 定位

`parakit` 是一个薄层 C++ 并行脚手架，面向“流式批处理 + CPU 密集阶段”的项目：

- FASTQ/FASTQ-like 数据流；
- 压缩/解压；
- 过滤、统计、转换；
- 比对前后的批处理；
- 其它需要“读 → 并行处理 → 有序写”的管线。

它不负责：

- 通用任务依赖图；
- 跨节点通信；
- GPU 内核调度；
- 异步 I/O；
- 通用线程池 API 的完整替代。

## 2. 为什么不是另一个调度器

本地项目已经给出足够强的证据：

- `fastq-tools` 使用 oneTBB `parallel_pipeline`，把串行读、并行处理、串行提交做得足够清楚；Taskflow backend 因维护成本和没有达到性能门槛而移除。
- `fq-compressor` 使用有界 MPMC 队列 + 固定 worker + reorder，明确不引入 TBB flow graph、通用线程池、lock-free 队列和异步 I/O。
- `lush-haplotype-caller` 同时存在 Boost.Asio 线程池、手动 `std::thread`、阻塞队列、对象池和 htslib 线程池，说明多套并发机制并存会显著增加理解成本。

因此 `parakit` 的核心不是调度算法，而是**流水线契约**。

## 3. 分层

```text
应用
  │
  ├── parakit::parallel_for        # 规则数据并行
  │       └── oneTBB / Sequential
  │
  └── parakit::Pipeline            # 流式有界流水线
          ├── BoundedQueue
          ├── CreditWindow
          └── ordered sink
```

### 3.1 `parallel_for`

接口接收半开区间 `[begin, end)`，由调用方决定工作粒度。默认生产后端是 oneTBB；Sequential 后端用于确定性测试和无 TBB 环境回退。

首版不提供 `parallel_reduce` 的通用模板封装。需要归约时，调用方可以在 body 内做局部归约，再用自己的原子量或后续的 reduce API 合并。这样可以避免过早引入复杂的组合子接口。

### 3.2 `Pipeline`

单阶段有序流水线：

```text
Source
  │
  ▼
BoundedQueue<WorkItem<Input>>   capacity = queue_capacity
  │
  ├── Transform worker × N
  │
  ▼
BoundedQueue<WorkItem<Output>>  capacity = queue_capacity
  │
  ▼
Ordered Sink
```

- Source 在调用线程执行，负责产生 `std::optional<Input>`；`nullopt` 表示正常结束。
- 每个 item 在进入输入队列前取得一个 in-flight credit。
- Transform 在 N 个 worker 中乱序执行。
- Output 进入输出队列时携带 source 分配的单调 sequence。
- Sink 是单线程，按 sequence 提交；乱序结果进入 reorder map。
- Sink 成功提交后归还 credit。
- 如果 source/transform/sink 抛异常，记录第一个异常并请求停止；`run()` 返回 `Status::error`。
- 外部 `std::stop_token` 取消时，`run()` 返回 `Status::cancelled`。

## 4. 内存模型

`max_in_flight` 是总在途配额，覆盖：

- 输入队列中的 item；
- 正在 transform 的 item；
- 输出队列中的 item；
- reorder map 中等待缺口的 item。

因此 reorder 窗口不会在队列深度之外隐式无限增长。队列容量和 `max_in_flight` 应一起配置；`max_in_flight` 通常应大于 `2 * queue_capacity`，但库不做强制。

## 5. 取消与错误

### 取消

- 外部 `std::stop_token` 通过 `std::stop_callback` 连接到内部 `std::stop_source`。
- `BoundedQueue::push/pop` 使用 `std::condition_variable_any` 的 stop_token 重载；阻塞操作会被唤醒。
- 取消后不保证提交所有已产生 item；只保证不 detach 线程、不死锁、不无限等待。

### 错误

- worker 边界捕获异常，记录第一个异常并请求停止。
- source 停止产生新 item。
- `run()` 在所有线程 join 后返回错误。
- sink 已成功提交的结果保持顺序；未提交的 item 被丢弃。

## 6. 拓扑

`PipelineConfig::workers` 只控制 transform 并发度。source 是单线程，sink 是单线程。这样避免了“parser 扇出 = encoder 并发度”的机械绑定。

`transform` 会被多个 worker 并发调用，因此必须线程安全；长时间计算应主动检查 `std::stop_token`。`source` 和 `sink` 各自只在单线程执行。

item 粒度非常重要：应使用 batch，而不是单条记录。每 item 一次 `std::function` 调用、一次队列同步和一次 reorder map 操作；单条记录粒度会让这些固定成本主导吞吐。

如果未来需要多阶段流水线，优先通过组合两个 `Pipeline` 或在 stage 内完成批处理来实现，而不是马上引入通用 DAG。

## 7. 可观测性

`PipelineMetrics` 当前提供：

- source/transform/committed 计数；
- in-flight 高水位；
- reorder 高水位；
- 输入/输出队列的 push/pop 次数、阻塞次数和高水位。

这些指标用于发现背压、线程拓扑和 reorder 窗口问题，不用于精确性能归因。性能结论必须来自可复现 benchmark。

## 8. 测试策略

- `BoundedQueueTest`：FIFO、close 排空、stop 唤醒阻塞 push/pop。
- `PipelineTest`：乱序完成但保序提交、transform/sink 错误传播、外部取消、move-only payload、in-flight/reorder 上界。
- `ExecutorTest`：Sequential 覆盖所有索引、oneTBB 结果一致、异常传播。
- 后续补充 ASan/UBSan/TSan 和真实 workload benchmark。

## 9. 非目标

- 不做通用 DAG；
- 不做 work-stealing 线程池；
- 不做 lock-free 队列；
- 不做异步 I/O；
- 不做 GPU；
- 不做多后端矩阵；
- 不做 ABI 稳定承诺。
