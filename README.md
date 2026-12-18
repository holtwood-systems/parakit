# parakit

parakit 是一个小型 C++20 并行脚手架。它不做通用任务调度器，也不碰 GPU 或分布式运行时，只解决高性能流水线里反复出现的几件基础问题：有界队列、背压、保序提交、协作取消、错误传播和在途内存上限。

当前是 **v0.5 脚手架**，API 还没有稳定性承诺。

## 包含什么

- `BoundedQueue<T>`：基于 mutex 和 condition variable 的有界 MPMC 队列
- `CreditWindow`：按 item 数和字节数限制在途工作
- `Pipeline<Input, Output>`：Source → 多个 Transform worker → 有序 Sink
- `parallel_for` / `parallel_reduce`：Sequential 与 oneTBB 两个后端
- 契约测试、示例、微基准和 CMake package export

默认后端是 Sequential。使用 oneTBB 时需要显式选择 `Backend::one_tbb`，这样无 TBB 环境下仍能构建和测试。

## 构建和测试

依赖：CMake 3.24+、Ninja、支持 C++20 的编译器；oneTBB 可选。

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

运行示例：

```bash
./build/examples/parakit_pipeline_example
./build/examples/parakit_parallel_reduce_example
```

构建并运行微基准：

```bash
cmake -S . -B build-bench -G Ninja -DCMAKE_BUILD_TYPE=Release -DPARAKIT_BUILD_BENCHMARKS=ON
cmake --build build-bench
./build-bench/benchmarks/parakit_pipeline_benchmark
./build-bench/benchmarks/parakit_read_batch_benchmark
```

## 下游使用

```bash
cmake --install build --prefix /opt/parakit
```

```cmake
find_package(parakit CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE parakit::parakit)
```

如果构建时启用了 oneTBB，下游环境也需要能通过 CMake 找到 TBB。

## 设计约定

`Pipeline` 的几条核心约定：

1. 队列、worker 和 reorder 等待区都有上界，不允许无限堆积。
2. source 分配单调序号，sink 默认按序提交。
3. `std::stop_token` 贯穿 source、worker 和 sink。
4. 第一个异常会停止 source，并传播到 `run()`。
5. `run()` 返回前 join 所有线程，不 detach。
6. item 应该是 batch，而不是单条记录；否则队列和类型擦除开销会主导。

字节预算通过 `max_in_flight_bytes` 和调用方提供的 `ByteCost` 计算。`ByteCost` 必须返回 item 在流水线中的峰值内存上界；低估会破坏内存保证。

完整示例见 `examples/`，设计决策见 `docs/adr/`。

## 明确不做

- 通用 DAG 调度器
- 分布式 / MPI
- GPU / CUDA / SYCL
- 异步 I/O / `io_uring`
- lock-free MPMC
- 协程调度器
- 稳定 ABI 和多后端矩阵

这些限制是为了让首版保持可验证、可维护。

## 验证

常规 Debug/Release、GCC/Clang、有无 oneTBB、ASan/UBSan/TSan 和 package consumer 都有验证记录。细节不放在入口页，见 [`docs/verification.md`](docs/verification.md)。

## License

[Apache License 2.0](LICENSE)。第三方依赖仍适用其自身许可证。
