# parakit - Project Context

## Identity

- **Canonical repository**: `open-genomics/parakit`
- **Lifecycle**: incubating
- **Category**: library
- **Language**: C++20
- **Maintainer**: @holtwood
- **Supported platforms**: Linux x86_64; GCC and Clang; oneTBB is optional and Sequential is the fallback
- **Release channel**: tag `v0.5.0`; no GitHub Release
- **License**: Apache-2.0
- **Security contact**: organization `SECURITY.md`; private reporting subject to the current GitHub plan
- **Last reviewed**: 2026-11-18

## Current contracts

| Contract | Current source | Notes |
|---|---|---|
| CMake package and public API | `include/parakit/`, `CMakeLists.txt` | Exported as `parakit::parakit` |
| Bounded pipeline semantics | `README.md` | Bounded queue, ordered commit and backpressure |
| Sequential/oneTBB behavior | `src/`, `tests/` | OneTBB merge order is not assumed to match Sequential |

## Validation

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

## Known boundaries

- OneTBB TSan: reports whose top frame is inside the non-instrumented system oneTBB are suppressed via `tests/tsan.supp`; parakit-side tests pass 29/29, but oneTBB internals remain unverified without a TSan-instrumented oneTBB build.
