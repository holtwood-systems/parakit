# parakit

**轻量、够用的 C++ 并行加速脚手架。**

`parakit` 不试图成为通用任务调度器、分布式运行时或 GPU 框架。它只沉淀高性能流水线项目反复需要的几件事：

- 有界背压；
- 保序提交；
- 协作取消；
- 错误传播；
- 在途内存上限；
- 独立的 worker 拓扑；
- 可观测性。

生产路径的 CPU 数据并行交给 [oneTBB](https://github.com/uxlfoundation/oneTBB)，`parakit` 只负责 oneTBB 没有直接替应用解决的问题。`ExecutorConfig` 默认选择 Sequential，避免隐式依赖；需要并行时显式选择 `Backend::one_tbb`。

## 状态

当前为 v0.4 脚手架，API 尚无稳定性承诺。当前包含：

- `BoundedQueue<T>`：mutex + condition variable 的有界 MPMC 队列；
- `CreditWindow`：支持 item 计数和字节加权的在途配额；
- `Pipeline<Input, Output>`：单阶段 Source → Transform × N → ordered Sink；
- `StagePipeline<T>`：同类型、线性多阶段 Source → Stage × N → … → ordered Sink；
- `parallel_for` / `parallel_reduce`：Sequential 与 oneTBB 两个后端；
- 契约测试、示例和微基准。

## 快速开始

依赖：

- CMake 3.24+
- Ninja
- 支持 C++20 的编译器
- oneTBB（可选；没有时只保留 Sequential 后端）

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
./build/examples/parakit_pipeline_example
./build/examples/parakit_stage_pipeline_example
./build/examples/parakit_parallel_reduce_example
```

微基准：

```bash
cmake -S . -B build-bench -G Ninja -DCMAKE_BUILD_TYPE=Release -DPARAKIT_BUILD_BENCHMARKS=ON
cmake --build build-bench
./build-bench/benchmarks/parakit_read_batch_benchmark
./build-bench/benchmarks/parakit_stage_pipeline_benchmark
```

如果系统没有安装 oneTBB，构建会给出 warning，并只编译 Sequential 后端。生产路径建议安装 oneTBB。

## 安装与下游使用

```bash
cmake --install build --prefix /opt/parakit
```

下游 CMake：

```cmake
find_package(parakit CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE parakit::parakit)
```

安装包会导出 `parakitConfig.cmake`、版本文件和 `parakitTargets.cmake`；如果构建时启用了 oneTBB，配置阶段会自动 `find_dependency(TBB)`，因此下游环境也必须能通过 CMake 找到 TBB。

## 规则数据并行

`parallel_for` 处理规则区间；`parallel_reduce` 用“identity + associative combine”做分块归约：

```cpp
#include <parakit/executor.h>

const auto sum = parakit::parallel_reduce<std::uint64_t>(
    10'000'000, 0,
    [](std::size_t begin, std::size_t end, std::uint64_t& accumulator) {
        for (std::size_t index = begin; index < end; ++index) {
            accumulator += index;
        }
    },
    [](std::uint64_t left, std::uint64_t right) { return left + right; },
    {.backend = parakit::Backend::one_tbb, .grain_size = 4096});
```

`init` 必须是 `combine` 的 identity，`combine` 必须满足结合律；oneTBB 的合并顺序不保证与 Sequential 相同，`Value` 需要可复制、可赋值。`body` 和 `combine` 可能并发执行，捕获的可变状态必须线程安全。若没有 oneTBB，使用 Sequential 后端仍可获得确定性结果。

## 最小流水线示例

```cpp
#include <parakit/pipeline.h>

#include <optional>
#include <stop_token>

parakit::Pipeline<int, int> pipeline(
    {.workers = 4, .queue_capacity = 16, .max_in_flight = 64},
    [next = 0](std::stop_token) mutable -> std::optional<int> {
        if (next == 1000) {
            return std::nullopt;
        }
        return next++;
    },
    [](int value, std::stop_token) { return value * value; },
    [](int value) { /* 有序提交 */ });

auto result = pipeline.run();
if (!result.status) {
    // result.status.message()
}
```

`Pipeline` 的 `Input` 和 `Output` 可以是 move-only 类型。请把 **batch** 作为 item 类型，不要把单条记录作为 item；类型擦除发生在每个 item 的边界，批量化可以摊薄这部分成本。

需要限制在途字节时，传入第 5 个参数：

```cpp
parakit::Pipeline<Batch, Result> pipeline(
    {.workers = 4,
     .queue_capacity = 8,
     .max_in_flight = 64,
     .max_in_flight_bytes = 64 * 1024 * 1024},
    source,
    transform,
    sink,
    [](const Batch& batch) {
        // 必须是 batch 在流水线中的峰值内存上界，不只是输入大小。
        return batch.peak_bytes();
    });
```

`max_in_flight_bytes` 为 0 时关闭字节预算。单个 item 超过预算会返回明确错误，而不是无限等待。source-local item 不计入预算，且该数字不是进程 RSS 上限。

### 线性多阶段流水线

当整条链路处理同一种 payload 类型时，用 `StagePipeline<T>`：

```cpp
#include <parakit/stage_pipeline.h>

parakit::StagePipeline<Batch> pipeline(
    {.queue_capacity = 8,
     .max_in_flight = 64,
     .max_in_flight_bytes = 64 * 1024 * 1024},
    source,  // std::optional<Batch> source(std::stop_token)
    {
        {.workers = 4, .transform = decode},
        {.workers = 8, .transform = filter},
        {.workers = 2, .transform = encode},
    },
    sink,    // void sink(Batch)
    [](const Batch& batch) {
        // 必须覆盖所有 stage 的峰值内存，不只是当前输入大小。
        return batch.peak_bytes();
    });

auto result = pipeline.run();
```

- 每个 stage 有独立 worker 数；
- stage 之间各有一条有界队列；
- 所有 stage 共享同一份 item credit 和 byte credit；
- 只有最终 sink 需要按 source sequence 保序提交；
- `StagePipeline` 只支持同类型线性链路，不支持异构 stage、DAG 或动态改图；
- `StagePipelineConfig` 不包含全局 worker 数；每个 `Stage::workers` 独立控制该阶段的并发度。

多阶段下，`ByteCost` 必须估算 item 在任意时刻的峰值内存上界，包括输入、中间结果、输出和 reorder 窗口。字符级/记录级 item 会让队列和类型擦除成本主导吞吐，仍然应使用 batch。

## 设计边界

首版明确不做：

- 通用 DAG 调度器；
- 分布式 / MPI；
- GPU / CUDA / SYCL；
- 异步 I/O / `io_uring`；
- lock-free MPMC；
- 协程调度器；
- 插件系统；
- 稳定 ABI；
- 多后端矩阵。

首版只维护两个后端：

- `Sequential`：确定性基线、无 TBB 环境回退；
- `oneTBB`：生产路径。

## 核心契约

1. **有界内存**：每条队列有容量；`max_in_flight` 限制 item 数，`max_in_flight_bytes` 限制在途字节数；单阶段和线性多阶段都覆盖全部队列、worker 和 reorder 等待区。
2. **保序提交**：source 分配单调 sequence，sink 默认按序提交。
3. **协作取消**：`std::stop_token` 贯穿 source、worker 和 sink；阻塞 push/pop 会被唤醒。
4. **错误传播**：第一个异常停止 source 并传播到 `run()`；已提交结果保持前缀一致。
5. **拓扑独立**：`Pipeline::workers` 是单阶段 transform 并发度；`StagePipeline` 的每个 stage 独立配置 `workers`，都不与 source/queue 容量绑定。
6. **线性多阶段**：`StagePipeline<T>` 的 stage 共享 payload 类型和 in-flight 预算；前一 stage 完成多少不影响最终提交顺序。
7. **不 detach 线程**：`run()` 返回前 join 所有 stage worker 和 sink。

## 文档

- [设计说明](docs/design.md)
- [调研记录](docs/research.md)
- [ADR-0001：范围](docs/adr/0001-scope.md)
- [ADR-0002：后端](docs/adr/0002-backend.md)
- [ADR-0003：流水线契约](docs/adr/0003-pipeline-contract.md)
- [ADR-0004：字节级在途预算](docs/adr/0004-byte-budget.md)
- [ADR-0005：线性多阶段流水线](docs/adr/0005-linear-stages.md)
- [ADR-0006：parallel_reduce 契约](docs/adr/0006-parallel-reduce.md)
- [Roadmap](docs/roadmap.md)
- [开发约定](AGENTS.md)
- [验证记录](docs/verification.md)

## 验证状态

当前已验证：Clang Debug + oneTBB 39/39、Clang Release + oneTBB 39/39、GCC Release + oneTBB 39/39、GCC Release 无 TBB 回退 37/37、ASan/UBSan 39/39、Sequential/Pipeline/StagePipeline 与 `parallel_reduce` 的 TSan 37/37。

oneTBB 后端的 TSan 目前未能确认干净：系统 oneTBB 2021.11 会在 `tbb::detail::d1::auto_partitioner` 内部报告数据竞争。详细边界见 [验证记录](docs/verification.md)。

## 许可

未决定。添加许可证前不要将该仓库作为公开发布依赖。
