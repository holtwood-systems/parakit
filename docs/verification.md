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

结果：33/33 通过。覆盖：

- 有界队列 FIFO、close 排空、stop 唤醒阻塞 push/pop；
- CreditWindow item/字节权重、高水位、阻塞 acquire、stop 唤醒、超预算拒绝；
- Sequential 索引覆盖；
- oneTBB 求和一致、body 异常传播；
- 单阶段流水线乱序完成但保序提交；
- 多阶段 `StagePipeline` 两个以上 stage 乱序完成后仍按 source sequence 提交；
- 每个 stage 独立 worker 配置的限制；
- 单阶段 source/transform/sink 异常传播；
- 多阶段 source、中间 stage、最终 sink 异常传播；
- 非法配置拒绝（空 stage、空 transform、空 source/sink、字节预算缺少 cost 回调）；
- 外部取消；
- move-only payload；
- item/字节 in-flight 与 reorder 上界；
- 字节预算缺少 cost 回调时拒绝；
- 单个 item 超过字节预算时返回明确错误；
- `StagePipelineTest` 全套用例重复运行 20 次无失败。

## 2. GCC Release，无 TBB 回退

```bash
cmake -S . -B build-gcc -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_COMPILER=g++
cmake --build build-gcc
ctest --test-dir build-gcc --output-on-failure
```

结果：32/32 通过。该环境没有找到 TBB，因此只编译 Sequential 后端；oneTBB 条件测试未运行，并验证了选择 oneTBB 后端时会抛出明确错误。StagePipeline 的新增用例全部通过。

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

结果：33/33 通过，未发现 ASan/UBSan 报告。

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

结果：32/32 通过。覆盖 BoundedQueue、CreditWindow、Pipeline 与 StagePipeline 的取消/错误/保序路径，以及无 TBB 时的回退错误。

## 5. TSan：oneTBB 后端未验证干净

同一 TSan 构建若启用系统 oneTBB 2021.11，`ExecutorTest.TbbMatchesSequentialSum` 和 `ExecutorTest.TbbPropagatesBodyException` 会报告 `tbb::detail::d1::auto_partitioner` 内部数据竞争，栈落在 `oneapi/tbb/partitioner.h`。流水线测试仍然通过。

当前结论：

- 不能声称 oneTBB 后端已通过 TSan；
- 该报告来自系统 TBB 内部实现，不能直接归因于 `parakit`；
- 需要在带 TSan 插桩的 oneTBB 构建或受控环境中复核，之后再决定是否加 suppression；
- 在此之前，TSan 门禁只覆盖 Sequential 后端和流水线核心。

## 6. 微基准观察（不可作为扩展性结论）

在 WSL2 + Ryzen 7 5800H 上运行 `benchmarks/parakit_read_batch_benchmark`，使用 100 万条 150bp 合成 read、4096 reads/batch、64 MiB 字节预算。本次单次运行结果：

| workers | bases/s | in_flight_bytes_high_water |
|---:|---:|---:|
| 1 | 1.11e9 | 11.88 MiB |
| 2 | 1.65e9 | 3.56 MiB |
| 4 | 1.59e9 | 3.56 MiB |
| 8 | 1.61e9 | 3.56 MiB |

这组数字说明字节预算确实把在途字节限制在 64 MiB 以内，并且基准能跑通；**不能说明 8 workers 最优或扩展性如何**。同一配置多次运行波动明显，机器负载和 WSL2 调度都会影响结果，不能把单次数字外推为生产吞吐。

`parakit_pipeline_benchmark` 本次也能跑通；其结果同样只作为 smoke test。正式性能结论需要在固定频率、低负载的 Linux 主机上重复测量，并记录 batch size、queue capacity、max_in_flight、max_in_flight_bytes、worker 数和 CPU 拓扑。当前没有单独的 `StagePipeline` 性能基准，StagePipeline 的多阶段扩展性尚未验证。

## 7. 示例与基准

```bash
./build/examples/parakit_pipeline_example
./build/examples/parakit_stage_pipeline_example
./build/examples/parakit_parallel_for_example
./build-bench/benchmarks/parakit_pipeline_benchmark
./build-bench/benchmarks/parakit_read_batch_benchmark
```

以上命令均正常运行；`parakit_stage_pipeline_example` 输出 20 条结果，`transformed=40`（两个 stage 各执行 20 次）。示例输出和单次基准数字不作为性能结论。

## 8. CI 配置

GitHub Actions 当前包含三个 job：

- `build-and-test`：Ubuntu 24.04 Release 构建 + oneTBB（若可用）+ 全部测试（本机对应 33/33 或 32/32）；
- `asan-ubsan`：Clang Debug + ASan/UBSan（本机 33/33）；
- `tsan-pipeline`：Clang Debug + TSan，关闭 oneTBB，只验证 Pipeline/StagePipeline 核心和 Sequential 后端（本机 32/32）。

oneTBB 后端的 TSan 仍按第 5 节处理，不在 CI 中伪装为通过。
