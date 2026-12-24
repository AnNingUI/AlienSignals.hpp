# AlienSignals.hpp

[alien-signals](https://github.com/stackblitz/alien-signals) v3.2.1 的 C++20 单头文件移植 —— Vue 3.5 的 push-pull 响应式内核：`Signal` / `Computed` / `Effect`，只依赖标准库，无 RTTI、无异常。单进程单线程使用。

## 示例

`test/minimal.cpp`：

```cpp
#include "alien_signals.hxx"
#include <cstdio>

int main() {
    using namespace alien_signals;

    Signal<int> count(0);
    Computed<int> doubled([&] { return count() * 2; });

    auto stop = make_effect([&] {
        std::printf("count=%d doubled=%d\n", count(), doubled());
    });

    count.set(1);   // count=1 doubled=2
    count.set(2);   // count=2 doubled=4

    begin_batch();
    count.set(3);
    count.set(4);   // one run: count=4 doubled=8
    end_batch();

    stop();         // unsubscribe and free the effect
}
```

```bash
clang++ -std=c++20 -I. test/minimal.cpp -o minimal && ./minimal
```

## 构建与测试

```bash
cmake -S . -B build && cmake --build build && ctest --test-dir build
# 或
meson setup build && meson test -C build
```

- 头文件：`#include "alien_signals.hxx"`
- 模块：`import alien_signals;`（CMake ≥ 3.28 / Meson ≥ 1.3；clang ≥ 16、MSVC 17.5+、GCC ≥ 14）

MIT License.
