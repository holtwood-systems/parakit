# ADR-0004: 增加字节级在途预算

- 状态：已采纳
- 日期：2026-11-15
- 关联：ADR-0003、`docs/design.md`

## 背景

v0.1 的 `CreditWindow` 只限制在途 item 数量。对一个由固定大小 batch 组成的流水线，这足够；但对大小可变的 batch，item 数量有界不等于内存有界：

- 一个 batch 可能从几 KB 到几十 MB；
- reorder 窗口中的 item 数量有界，但总字节仍可能膨胀；
- 只按 item 计数的 `max_in_flight` 无法给出可靠的内存上限。

## 决策

- `CreditWindow` 支持加权 credit：`acquire(weight)` / `release(weight)`。
- `PipelineConfig` 增加 `max_in_flight_bytes`，0 表示关闭。
- `Pipeline` 增加可选的 `ByteCost` 回调：
  ```cpp
  using ByteCost = std::function<std::size_t(const Input&)>;
  ```
- Source 在 item 进入输入队列前同时取得 item credit 和 byte credit。
- item、worker、输出队列和 reorder 窗口共享同一份 byte credit。
- `PipelineMetrics` 增加 `in_flight_bytes_high_water`。

## 语义

`ByteCost` 必须返回该 item 在流水线中的**峰值内存上界**，而不只是输入对象的当前大小。若 transform 会扩张数据，回调必须把输出峰值也计入。

Source-local item 不计入预算：source 在取得 byte credit 前必须先生成 item，因此最多有一个 item 暂时位于预算之外。这是明确的边界，不是隐式泄漏。

如果单个 item 的 cost 大于 `max_in_flight_bytes`，`CreditWindow` 会抛出明确错误，而不是无限等待。

## 后果

- 优点：可以对可变大小 batch 设置真实的内存上限；item 预算和字节预算可以同时存在。
- 代价：调用方必须提供保守的峰值估算；估算偏低会削弱保证。
- 该预算只覆盖 item 的估算字节，不是进程 RSS 上限；allocator、队列元数据、线程栈和 source-local item 不在内。
- `StagePipeline` 的所有 stage 共享同一份 byte credit，没有按 stage 单独分配字节池；如果未来需要独立配额，应单独立项并说明其调度语义。
