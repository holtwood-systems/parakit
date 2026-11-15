# ADR-0003: 流水线使用有界队列、in-flight credit 和保序提交

- 状态：已采纳
- 日期：2026-11-14

## 背景

`fastq-tools` 和 `fq-compressor` 都验证了同一组需求：读写有序、处理可并行、内存有界、取消可唤醒、错误可传播。`fq-compressor` 还证明 reorder 等待区必须纳入在途内存预算，否则队列深度并不能真正限制内存。

## 决策

- 使用 `BoundedQueue<T>`（mutex + condition variable）连接阶段。
- 使用 `CreditWindow` 覆盖队列、worker 和 reorder。
- Source 分配单调 sequence。
- Sink 单线程按 sequence 提交。
- 外部取消通过 `std::stop_token` 传播。
- 第一个异常停止 source，并在 join 后返回调用方。
- 不 detach 线程。

## 后果

- 流水线默认保序。
- 乱序完成的结果会进入有界 reorder map。
- 取消时允许丢弃未提交结果，但必须保证线程 join 和阻塞唤醒。
- 后续如果需要 unordered 模式，应作为显式配置，而不是改变默认语义。
