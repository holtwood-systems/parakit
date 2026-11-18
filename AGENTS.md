# parakit 开发约定

## 构建与验证

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

Release 构建：

```bash
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
ctest --test-dir build-release --output-on-failure
```

TSan（验证流水线、reduce 和 Sequential 后端）：
```bash
cmake -S . -B build-tsan -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_COMPILER=clang++ \
  -DPARAKIT_ENABLE_TBB=OFF \
  -DCMAKE_CXX_FLAGS='-fsanitize=thread -fno-omit-frame-pointer' \
  -DCMAKE_EXE_LINKER_FLAGS='-fsanitize=thread'
cmake --build build-tsan
TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1 \
  ctest --test-dir build-tsan --output-on-failure
```

TSan（oneTBB 后端，抑制非插桩 oneTBB 内部报告）：
```bash
cmake -S . -B build-tsan-tbb -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_COMPILER=clang++ \
  -DPARAKIT_ENABLE_TBB=ON \
  -DCMAKE_CXX_FLAGS='-fsanitize=thread -fno-omit-frame-pointer' \
  -DCMAKE_EXE_LINKER_FLAGS='-fsanitize=thread'
cmake --build build-tsan-tbb
TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1:suppressions=$PWD/tests/tsan.supp \
  ctest --test-dir build-tsan-tbb --output-on-failure
```

oneTBB 后端的 TSan 需要 suppression 归因：系统 oneTBB 2021.11 未用 TSan 插桩，顶层栈落在 `tbb::detail` / `libtbb` 的报告由 `tests/tsan.supp` 抑制；抑制后 29/29 通过，但这不证明 oneTBB 内部无竞争。另用 oneTBB 2022.3.0 + `-DTBB_SANITIZE=thread` 的插桩构建做过无 suppression 复测（29/29，连续 4 轮）；该结果不覆盖所有版本或构建选项。详见 `docs/verification.md`。

微基准：

```bash
cmake -S . -B build-bench -G Ninja -DCMAKE_BUILD_TYPE=Release -DPARAKIT_BUILD_BENCHMARKS=ON
cmake --build build-bench
./build-bench/benchmarks/parakit_pipeline_benchmark
./build-bench/benchmarks/parakit_read_batch_benchmark
```

## 设计约束

- 不做通用 DAG 调度器；流水线并发只围绕有界队列、保序提交和背压。
- 只维护一个通用 `Pipeline<Input, Output>`；多阶段由调用方组合，不重新引入专用多阶段/异构 stage API。
- 不引入 lock-free MPMC；mutex + condition variable 对粗粒度 batch 足够。
- 异步 I/O、GPU、MPI、协程调度器都不属于首版范围。
- 不 detach 线程；`run()` 返回前必须 join。
- 错误必须传播到调用方，不允许 worker 异常触发 `std::terminate`。
- 新后端必须通过同一组契约测试，且不能改变默认语义。
- `parallel_reduce` 的 `init` 必须是 combine 的 identity；combine 必须满足结合律；不要承诺 oneTBB 的合并顺序。
- `parallel_reduce` 的 Value 必须可复制、可赋值；不要假定 move-only 累加器。
- `parallel_reduce` 的 body/combine 可能并发执行；捕获的可变状态必须线程安全。
- 性能改动必须先有可复现 benchmark；不要用单次噪声运行外推收益。
- 流水线 item 应是 batch，不应是单条记录；否则队列和类型擦除开销会主导。
- `max_in_flight_bytes` 的 `ByteCost` 必须返回 item 在流水线中的峰值内存上界；低估会破坏内存保证。
- source-local item 不计入字节预算；不要把它当成零成本。
- 默认只使用一层并行：不要在 Pipeline transform 内再调用 oneTBB `parallel_for`；需要嵌套时先明确并发预算。
- `transform` 可能被多个 worker 并发调用，必须线程安全；长时间计算应检查 stop token。
- 安装/导出改动必须用独立 package consumer 验证 `find_package(parakit CONFIG REQUIRED)`，不能只验证源码内构建。
- 静态检查、单测、sanitizer 和 benchmark 分开报告，不把静态检查等同于运行态正确。
