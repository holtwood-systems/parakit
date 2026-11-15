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
  ├── parakit::parallel_for / parallel_reduce  # 规则数据并行/归约
  │       └── oneTBB / Sequential
  │
  ├── parakit::Pipeline            # 单阶段流式有界流水线
  │       ├── BoundedQueue
  │       ├── CreditWindow
  │       └── ordered sink
  │
  └── parakit::StagePipeline<T>    # 同类型线性多阶段流水线
          ├── BoundedQueue × (stages + 1)
          ├── CreditWindow（所有 stage 共享）
          └── ordered sink
```

### 3.1 `parallel_for` / `parallel_reduce`

`parallel_for` 接收半开区间 `[begin, end)`，由调用方决定工作粒度。默认生产后端是 oneTBB；Sequential 后端用于确定性测试和无 TBB 环境回退。

`parallel_reduce` 用 identity + associative combine 做分块归约：

```cpp
template <typename Value>
auto parallel_reduce(std::size_t count, Value init,
                     const ReduceBody<Value>& body,
                     const ReduceOp<Value>& combine,
                     const ExecutorConfig& config = {}) -> Value;
```

- `body(begin, end, accumulator)` 接收连续子区间和一份从 `init` 复制的累加器；
- `init` 必须是 `combine` 的 identity；
- `combine` 必须满足结合律，oneTBB 可能以不同于 Sequential 的顺序合并部分结果；
- `Value` 必须可复制、可赋值；
- `body` 和 `combine` 可能并发执行，捕获的可变状态必须线程安全；
- Sequential 路径按块顺序执行并左折叠，便于测试和对照；
- 若没有 oneTBB，选择 `Backend::one_tbb` 会抛出明确错误。

不提供 per-element future、异步组合子或非结合归约的特殊调度；这些会把轻量脚手架推向通用任务运行时。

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
- 每个 item 在进入输入队列前取得一个 item credit；启用字节预算时同时取得 byte credit。
- Source-local item 不计入预算：source 必须先产生 item 才能计算代价，因此最多有一个 item 暂时位于预算之外。
- Transform 在 N 个 worker 中乱序执行。
- Output 进入输出队列时携带 source 分配的单调 sequence。
- Sink 是单线程，按 sequence 提交；乱序结果进入 reorder map。
- Sink 成功提交后归还 credit。
- 如果 source/transform/sink 抛异常，记录第一个异常并请求停止；`run()` 返回 `Status::error`。
- 外部 `std::stop_token` 取消时，`run()` 返回 `Status::cancelled`。

### 3.3 `StagePipeline<T>`

当数据流的每个阶段都接收并返回同一种 payload 类型时，使用线性多阶段流水线：

```text
Source
  │
  ▼
BoundedQueue<WorkItem<T>>[0]
  │
  ├── Stage 0 × N0
  ▼
BoundedQueue<WorkItem<T>>[1]
  │
  ├── Stage 1 × N1
  ▼
  ...
  ▼
BoundedQueue<WorkItem<T>>[stages]
  │
  ▼
Ordered Sink
```

- `StagePipelineConfig` 只包含 `queue_capacity`、`max_in_flight` 和 `max_in_flight_bytes`；
- 每个 `Stage` 自带 `workers` 和 `transform`，默认 1 个 worker；
- 所有 stage 共享 item credit 和 byte credit；
- 每个 stage 的输出队列都带背压；没有“全局无界排队”；
- intermediate queue 的顺序不重要，source 分配的 sequence 才是唯一提交依据；
- 只有最终 sink 需要 reorder；
- 任意 stage/sink 出错都会请求内部 stop，并按 stage 顺序 join 所有 worker。

明确不做异构 stage：如果前后阶段需要不同类型，优先拆成两个 `Pipeline`，而不是把 `StagePipeline` 扩成 DAG。

### 3.4 安装与导出

项目提供标准 CMake 安装包：

- 目标：`parakit::parakit`；
- 配置文件：`parakitConfig.cmake` / `parakitConfigVersion.cmake`；
- 导出目标：`parakitTargets.cmake`；
- 公共头文件全部安装；
- 构建时启用 oneTBB 时，配置文件会 `find_dependency(TBB)`，同时始终 `find_dependency(Threads)`。

下游只需要：

```cmake
find_package(parakit CONFIG REQUIRED)
target_link_libraries(app PRIVATE parakit::parakit)
```

## 4. 内存模型

有两层在途预算：

- `max_in_flight`：item 数量上限；
- `max_in_flight_bytes`：字节数上限，0 表示关闭。

两者都覆盖：

- 所有队列中的 item；
- 正在任意 stage transform 的 item；
- 最终 sink 的 reorder map 中等待缺口的 item。

对 `StagePipeline<T>` 来说，item credit 从 source 产生 item 开始，经过所有 intermediate queue 和 stage，直到最终 sink 提交或丢弃才释放。因此它约束的是整条链路的在途量，而不是某一条队列。

启用字节预算时，`Pipeline` 需要第 5 个参数 `ByteCost`；`StagePipeline` 的 `ByteCost` 也覆盖全部 stage：

```cpp
using ByteCost = std::function<std::size_t(const Input&)>;
```

该回调必须返回 item 在流水线中的**峰值内存上界**，而不只是输入对象的当前大小。若 transform 会扩张数据，回调必须把输出峰值也计入。多阶段时，必须按所有 stage 中最坏时刻的峰值估算。若单个 item 的 cost 大于 `max_in_flight_bytes`，`CreditWindow` 会抛出明确错误，不会无限等待。

Source-local item 不计入预算：source 在取得 byte credit 前必须先生成 item，因此最多有一个 item 暂时位于预算之外。这是明确边界，不是隐式泄漏。

该预算是 **item 峰值内存预算**，不是进程 RSS 上限。allocator 开销、队列元数据、线程栈、日志/监控缓冲和 source-local item 都不在这个数字内。

因此 reorder 窗口不会在队列深度之外隐式无限增长。`max_in_flight` 通常应大于 `2 * queue_capacity`，但库不做强制。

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

`PipelineConfig::workers` 只控制单阶段 `Pipeline` 的 transform 并发度；`StagePipeline` 不使用全局 worker 数，每个 `Stage::workers` 独立控制该阶段并发度。source 是单线程，sink 是单线程。这样避免了“parser 扇出 = encoder 并发度”的机械绑定。

`transform` 会被多个 worker 并发调用，因此必须线程安全；长时间计算应主动检查 `std::stop_token`。`source` 和 `sink` 各自只在单线程执行。

item 粒度非常重要：应使用 batch，而不是单条记录。每 item 一次 `std::function` 调用、一次队列同步和一次 reorder map 操作；单条记录粒度会让这些固定成本主导吞吐。

### 嵌套并行策略

默认只使用一层并行：

- `Pipeline` 使用固定 `std::thread` worker；
- `parallel_for` 使用 oneTBB。

不要在 Pipeline 的 transform 内再调用 oneTBB `parallel_for`。两套机制叠加会造成线程 oversubscription，而且当前没有共享 `task_arena` 来约束并发预算。如果确实需要嵌套，优先把 stage workers 设置为 1，把数据并行放在 stage 外层，或等待后续的共享执行器设计。

### 多阶段边界

`Pipeline<Input, Output>` 仍是单阶段；同类型线性多阶段使用 `StagePipeline<T>`。`StagePipeline` 不支持异构 stage、动态图或 DAG。若需要不同 stage 的 payload 类型，优先组合两个 `Pipeline`，并把类型转换点放在它们之间。

多阶段仍只使用一层并行：每个 stage 的 worker 是固定 `std::thread`，不应在 stage transform 内再启动 oneTBB 数据并行。

## 7. 可观测性

`PipelineMetrics` 当前提供：

- source/transform/committed 计数；`StagePipeline::transformed_items` 是所有 stage 成功执行次数之和；
- item 在途高水位；
- 字节在途高水位（启用字节预算时）；
- reorder 高水位；
- 输入/输出队列的 push/pop 次数、阻塞次数和高水位。`StagePipeline` 只暴露首尾队列，intermediate queue 不单独列出。

这些指标用于发现背压、线程拓扑和 reorder 窗口问题，不用于精确性能归因。性能结论必须来自可复现 benchmark。

## 8. 测试策略

- `BoundedQueueTest`：FIFO、close 排空、stop 唤醒阻塞 push/pop。
- `CreditWindowTest`：item/字节权重、高水位、阻塞 acquire、stop 唤醒、超预算拒绝。
- `PipelineTest`：乱序完成但保序提交、source/transform/sink 错误传播、外部取消、move-only payload、item/字节/reorder 上界。
- `StagePipelineTest`：多 stage 乱序保序、每 stage worker 限制、source/中间 stage/sink 错误传播、外部取消、move-only payload、item/字节/reorder 上界、非法配置。
- `ExecutorTest`：Sequential 覆盖所有索引、oneTBB 结果一致、`parallel_for`/`parallel_reduce` 异常传播、reduce identity/自定义累加器/空区间、无 TBB 回退。
- `package_consumer`：安装后从独立工程通过 `find_package(parakit CONFIG REQUIRED)` 构建并运行。
- ASan/UBSan/TSan、read-batch 和 StagePipeline benchmark 已建立；后续补 fuzz、更多真实项目接入验证和 reduce 性能基准。

## 9. 非目标

- 不做通用 DAG；
- 不做 work-stealing 线程池；
- 不做 lock-free 队列；
- 不做异步 I/O；
- 不做 GPU；
- 不做多后端矩阵；
- 不做 ABI 稳定承诺。
