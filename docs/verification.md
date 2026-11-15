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

结果：39/39 通过。另用 Clang Release + oneTBB 的 `build-bench` 配置运行 `ctest`，同样 39/39 通过。覆盖：

- 有界队列 FIFO、close 排空、stop 唤醒阻塞 push/pop；
- CreditWindow item/字节权重、高水位、阻塞 acquire、stop 唤醒、超预算拒绝；
- Sequential 索引覆盖；
- oneTBB 求和一致、body 异常传播；
- Sequential/oneTBB `parallel_reduce` 求和一致、reduce body 异常传播；
- reduce identity、自定义累加器、空区间和空 callable 拒绝；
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

结果：37/37 通过。该环境没有找到 TBB，因此只编译 Sequential 后端；oneTBB 条件测试未运行，并验证了选择 oneTBB 后端时 `parallel_for` 和 `parallel_reduce` 都会抛出明确错误。StagePipeline 和 reduce 的 Sequential 用例全部通过。

另用系统 `g++` + 系统 oneTBB 配置 Release 构建（`build-gcc-tbb`），39/39 通过。该结果用于覆盖 GCC + oneTBB 路径，不代表所有 GCC/TBB 版本组合。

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

结果：39/39 通过，未发现 ASan/UBSan 报告。

## 4. TSan：流水线与 reduce 路径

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

结果：37/37 通过。覆盖 BoundedQueue、CreditWindow、Pipeline、StagePipeline 与 Sequential `parallel_reduce` 的取消/错误/归约路径，以及无 TBB 时的回退错误。

## 5. TSan：oneTBB 后端未验证干净

同一 TSan 构建若启用系统 oneTBB 2021.11，`ExecutorTest.TbbMatchesSequentialSum` 和 `ExecutorTest.TbbPropagatesBodyException` 会报告 `tbb::detail::d1::auto_partitioner` 内部数据竞争，栈落在 `oneapi/tbb/partitioner.h`。流水线测试仍然通过。

当前结论：

- 不能声称 oneTBB 后端已通过 TSan；
- 该报告来自系统 TBB 内部实现，不能直接归因于 `parakit`；
- 需要在带 TSan 插桩的 oneTBB 构建或受控环境中复核，之后再决定是否加 suppression；
- 在此之前，TSan 门禁只覆盖 Sequential 后端、流水线核心和 Sequential reduce；oneTBB reduce 也没有 TSan 通过证据。

## 6. 微基准观察（不可作为扩展性结论）

在 WSL2 + Ryzen 7 5800H 上运行 `benchmarks/parakit_read_batch_benchmark`，使用 100 万条 150bp 合成 read、4096 reads/batch、64 MiB 字节预算。本次单次运行结果：

| workers | bases/s | in_flight_bytes_high_water |
|---:|---:|---:|
| 1 | 1.08e9 | 11.88 MiB |
| 2 | 2.15e9 | 4.92 MiB |
| 4 | 1.69e9 | 3.56 MiB |
| 8 | 1.65e9 | 3.56 MiB |

这组数字说明字节预算确实把在途字节限制在 64 MiB 以内，并且基准能跑通；**不能说明 8 workers 最优或扩展性如何**。同一配置多次运行波动明显，机器负载和 WSL2 调度都会影响结果，不能把单次数字外推为生产吞吐。

`parakit_pipeline_benchmark` 本次也能跑通；其结果同样只作为 smoke test。

`parakit_stage_pipeline_benchmark` 使用 200 万个 item、65536/batch、两个 stage，单次运行结果：

| stage0 workers | stage1 workers | items/s | checksum |
|---:|---:|---:|---:|
| 1 | 1 | 4.69e8 | 1499083206280401561 |
| 2 | 2 | 7.12e8 | 1499083206280401561 |
| 4 | 4 | 4.46e8 | 1499083206280401561 |
| 2 | 4 | 5.00e8 | 1499083206280401561 |

这只能说明 StagePipeline 基准能跑通、不同拓扑下 checksum 一致，以及 in-flight/reorder 指标可观测；**不能证明 2×2 或 2×4 最优，也不能说明扩展性如何；同一机器相邻运行的数字波动明显**。正式性能结论需要在固定频率、低负载的 Linux 主机上重复测量，并记录 batch size、queue capacity、max_in_flight、worker 数和 CPU 拓扑。当前没有 `parallel_reduce` 专用性能基准。

## 7. 示例与基准

```bash
./build/examples/parakit_pipeline_example
./build/examples/parakit_stage_pipeline_example
./build/examples/parakit_parallel_for_example
./build/examples/parakit_parallel_reduce_example
./build-bench/benchmarks/parakit_pipeline_benchmark
./build-bench/benchmarks/parakit_read_batch_benchmark
./build-bench/benchmarks/parakit_stage_pipeline_benchmark
```

以上命令均正常运行；`parakit_stage_pipeline_example` 输出 20 条结果，`transformed=40`（两个 stage 各执行 20 次），`parakit_parallel_reduce_example` 输出与 `parallel_for` 示例相同的和。示例输出和单次基准数字不作为性能结论。

## 8. 安装与下游消费

```bash
cmake -S . -B build-install -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_COMPILER=clang++ \
  -DPARAKIT_BUILD_TESTS=OFF \
  -DPARAKIT_BUILD_EXAMPLES=OFF \
  -DPARAKIT_BUILD_BENCHMARKS=OFF \
  -DCMAKE_INSTALL_PREFIX=/tmp/parakit-install
cmake --build build-install
cmake --install build-install

cmake -S tests/package_consumer -B /tmp/parakit-consumer-build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_COMPILER=/usr/bin/g++ \
  -DCMAKE_PREFIX_PATH=/tmp/parakit-install
cmake --build /tmp/parakit-consumer-build
/tmp/parakit-consumer-build/parakit_package_consumer
```

结果：安装目录包含 9 个公共头文件、`libparakit.a`、`parakitConfig.cmake`、版本文件和导出 target；独立 consumer 成功构建并输出 `sum=499500 committed=4`。同时验证了 `PARAKIT_ENABLE_TBB=OFF` 的安装包：配置中不查找 TBB，consumer 也能成功构建并输出相同结果。这验证了 source build 之外的安装/导出路径，不等同于所有平台或所有 TBB 布局都已验证。

## 9. CI 配置

GitHub Actions 当前包含五个 job：

- `build-and-test (gcc)`：Ubuntu 24.04 Release + GCC + oneTBB + 全部测试；
- `build-and-test (clang)`：Ubuntu 24.04 Release + Clang + oneTBB + 全部测试；
- `package-consumer`：安装后从独立工程验证 `find_package(parakit CONFIG REQUIRED)`；
- `asan-ubsan`：Clang Debug + ASan/UBSan（本机 39/39）；
- `tsan-pipeline`：Clang Debug + TSan，关闭 oneTBB，验证 Pipeline/StagePipeline、Sequential reduce 和 Sequential 后端（本机 37/37）。

oneTBB 后端的 TSan 仍按第 5 节处理，不在 CI 中伪装为通过。
