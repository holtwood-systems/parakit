# 并行框架调研记录

调研日期：2026-11-14。

## 结论

- C++ 侧首选 oneTBB 作为默认 CPU 后端，因为它成熟、work stealing、流水线/任务 arena 能力完整、发行版打包好。
- Taskflow 表达力强，但对本项目要解决的“有界有序流水线”偏重；本地项目已有移除经验。
- Dispenso 是值得关注的轻量替代，尤其是显式线程池和 sanitizer 友好性，但社区规模小于 oneTBB。
- BS::thread_pool 适合简单循环，不足以承载背压、保序和取消。
- libfork 适合极细粒度 fork-join，不适合作为通用流水线核心。
- OpenMP 适合规则循环，不适合复杂流式流水线。
- HPX、Kokkos 对轻量脚手架过重。
- C++26 `std::execution` 是方向，但当前不作为首版依赖。

## C/C++ 方案对比

| 方案 | 优势 | 局限 | 首版决策 |
|---|---|---|---|
| oneTBB | 工业级、work stealing、`parallel_pipeline`、`task_arena`、生态成熟 | 非 header-only；API 面大 | 默认后端 |
| Taskflow | header-only、DAG/subflow、profiler | 对简单流水线偏重；本地移除成本 | 不引入 |
| Dispenso | 轻量工作窃取池、futures、graph、pipeline、sanitizer 友好 | 社区规模小 | 观察，不引入第二后端 |
| BS::thread_pool | 单头文件、零依赖 | 无依赖/流水线/背压 | 不采用 |
| libfork | C++20 协程、continuation stealing、细粒度低开销 | 专用 fork-join | 不采用 |
| OpenMP | 规则循环简单、HPC 普及 | 不适合流水线/取消/背压 | 可选规则循环路径 |
| HPX | 完整异步运行时 | 重 | 不采用 |
| Kokkos | GPU/HPC 性能可移植 | 重，偏 GPU | 不采用 |
| C++26 `std::execution` | 标准 sender/receiver | 实现/编译器支持仍早 | 关注，不依赖 |

## Rust 判断

Rust 在系统工具、CLI、服务和基础设施方向越来越流行，Rayon 也是优秀的数据并行库。但在 HPC/数值/GPU/MPI 方向，生态仍明显弱于 C++/Fortran：

- NERSC 文档指出 Rust 不支持 OpenMP，Rayon 是最接近的替代；
- MPI 主要通过 `rsmpi` 绑定 C 实现；
- Rust 写 GPU kernel 仍偏实验性；
- portable SIMD 仍在 nightly；
- 公开 HPC 基准显示 Rust + Rayon 仍可能落后于 C++/Fortran + OpenMP。

因此：

- 首版核心用 C++20；
- Rust 可作为后续可选绑定、独立工具层或实验后端；
- 不因语言流行度重写现有 C++ 项目。

## 参考

- oneTBB: https://github.com/uxlfoundation/oneTBB
- Intel oneTBB: https://www.intel.com/content/www/us/en/developer/tools/oneapi/onetbb.html
- Taskflow: https://github.com/taskflow/taskflow
- Dispenso: https://github.com/facebookincubator/dispenso
- BS::thread_pool: https://github.com/bshoshany/thread-pool
- libfork: https://github.com/ConorWilliams/libfork
- NERSC Rust: https://docs.nersc.gov/development/languages/rust
- C++26 `std::execution`: https://cppreference.com/cpp/execution
- Scientific Computing in Rust 2025: https://mattbolitho.github.io/posts/scientific-computing-in-rust-2025
