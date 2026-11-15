# 验证记录

日期：2026-11-15

本文件区分“编译通过”“契约测试”“sanitizer”和“性能观察”，不把静态检查等同于运行态或性能结论。

## 1. Clang Debug + oneTBB

```bash
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_COMPILER=clang++
cmake --build build
ctest --test-dir build --output-on-failure
```

结果：17/17 通过。覆盖：

- 有界队列 FIFO、close 排空、stop 唤醒阻塞 push/pop；
- CreditWindow 高水位、阻塞 acquire、stop 唤醒；
- Sequential 索引覆盖；
- oneTBB 求和一致、body 异常传播；
- 流水线乱序完成但保序提交；
- source/transform/sink 异常传播；
- 非法配置拒绝；
- 外部取消；
- move-only payload；
- in-flight / reorder 上界。

## 2. GCC Release，无 TBB 回退

```bash
cmake -S . -B build-gcc -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_COMPILER=g++
cmake --build build-gcc
ctest --test-dir build-gcc --output-on-failure
```

结果：16/16 通过。该环境没有找到 TBB，因此只编译 Sequential 后端；oneTBB 条件测试未运行，并验证了选择 oneTBB 后端时会抛出明确错误。

## 3. ASan + UBSan

```bash
cmake -S . -B build-asan -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_COMPILER=clang++ \
  -DCMAKE_CXX_FLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer' \
  -DCMAKE_EXE_LINKER_FLAGS='-fsanitize=address,undefined'
cmake --build build-asan
ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 \
  ctest --test-dir build-asan --output-on-failure
```

结果：17/17 通过，未发现 ASan/UBSan 报告。

## 4. TSan：流水线路径

```bash
cmake -S . -B build-tsan-notbb -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_COMPILER=clang++ \
  -DPARAKIT_ENABLE_TBB=OFF \
  -DCMAKE_CXX_FLAGS='-fsanitize=thread -fno-omit-frame-pointer' \
  -DCMAKE_EXE_LINKER_FLAGS='-fsanitize=thread'
cmake --build build-tsan-notbb
TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1 \
  ctest --test-dir build-tsan-notbb --output-on-failure
```

结果：16/16 通过。覆盖 BoundedQueue、CreditWindow、Pipeline 的取消/错误/保序路径，以及无 TBB 时的回退错误。

## 5. TSan：oneTBB 后端未验证干净

同一 TSan 构建若启用系统 oneTBB 2021.11，`ExecutorTest.TbbMatchesSequentialSum` 和 `ExecutorTest.TbbPropagatesBodyException` 会报告 `tbb::detail::d1::auto_partitioner` 内部数据竞争，栈落在 `oneapi/tbb/partitioner.h`。流水线测试仍然通过。

当前结论：

- 不能声称 oneTBB 后端已通过 TSan；
- 该报告来自系统 TBB 内部实现，不能直接归因于 `parakit`；
- 需要在带 TSan 插桩的 oneTBB 构建或受控环境中复核，之后再决定是否加 suppression；
- 在此之前，TSan 门禁只覆盖 Sequential 后端和流水线核心。

## 6. 微基准观察

在 WSL2 + Ryzen 7 5800H 上运行 `benchmarks/parakit_pipeline_benchmark`，同一配置多次运行吞吐波动明显，`workers=1/2/4/8` 不是单调变化。该机器的 load average 在测试时约为 4，且此前本地项目已记录 WSL2 吞吐波动可达 ±20–85%。

因此当前 benchmark **不用于证明扩展性**，只用于检查流水线是否能跑通和暴露明显的队列/调度异常。正式性能结论需要在固定频率、低负载的 Linux 主机上重复测量，并记录 batch size、queue capacity、max_in_flight、worker 数和 CPU 拓扑。

## 7. 示例

```bash
./build/examples/parakit_pipeline_example
./build/examples/parakit_parallel_for_example
```

两者均正常运行；示例输出不作为性能证据。
