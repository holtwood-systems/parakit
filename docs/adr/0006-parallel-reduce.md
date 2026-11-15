# ADR-0006: parallel_reduce 采用 identity + associative combine

- 状态：已采纳
- 日期：2026-11-15
- 关联：ADR-0002、`docs/design.md`

## 背景

`parallel_for` 已经能覆盖“每个分块独立输出”的规则数据并行，但统计、计数、校验和等场景仍然需要归约。如果只提供 `parallel_for`，调用方会反复手写原子累加、线程局部缓冲或第二套合并逻辑，既容易写出竞争，也会把归约策略散落在业务代码里。

另一种选择是直接暴露 oneTBB 的 `parallel_reduce`。这样 API 简单，但会让调用方依赖 TBB 类型和调度细节，也丢失 Sequential 契约基线。

## 决策

提供轻量的 `parakit::parallel_reduce<Value>`：

```cpp
template <typename Value>
auto parallel_reduce(std::size_t count, Value init,
                     const ReduceBody<Value>& body,
                     const ReduceOp<Value>& combine,
                     const ExecutorConfig& config = {}) -> Value;
```

- `body(begin, end, accumulator)` 处理连续子区间，并修改从 `init` 复制的局部累加器；
- `combine(left, right)` 合并两个部分结果；
- `init` 必须是 `combine` 的 identity；
- `combine` 必须满足结合律；
- `Value` 必须可复制、可赋值；
- Sequential 后端按块顺序左折叠，oneTBB 后端使用其 `parallel_reduce`；
- 无 oneTBB 时选择 `Backend::one_tbb` 抛出明确错误。

不引入 per-element future、异步归约、非结合操作的顺序保证，也不把 reduce 做成通用任务图。

## 理由

- 与现有 `ExecutorConfig` 和双后端契约一致；
- 调用方不需要了解 TBB 的 identity/reduction 类型；
- 局部累加器避免每个元素都做原子操作；
- Sequential 路径可以作为确定性测试基线；
- API 面足够小，便于后续绑定或替换后端。

## 后果

- 调用方必须提供真正的 identity；错误 identity 会在多块归约时产生错误结果。
- 非结合或非交换操作不能安全使用 oneTBB 后端。
- oneTBB 的合并顺序不保证与 Sequential 相同，因此浮点归约结果可能有细微差异。
- 当前不提供 reduce 专用 benchmark；性能结论仍需要独立、可复现的测量。
