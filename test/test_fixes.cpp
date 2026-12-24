// test_fixes.cpp — 针对 ISSUES.zh.md 中已修复缺陷的回归测试
// 每一项都对应一条已报告的问题编号，失败即回归。
#include "alien_signals.hxx"
#include <cstdio>
#include <memory>
#include <vector>
using namespace alien_signals;

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::printf("FAIL: %s\n", msg); ++failures; } } while (0)

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    // ---- C-1: 无订阅者时读 computed 必须是新值（Pending 必须被解析）----
    {
        reset_reactive();
        Signal<int> s(1);
        Computed<int> c([&](const int&) { return s() * 2; });
        CHECK(c() == 2, "C-1 first read");
        s.set(5);
        CHECK(c() == 10, "C-1 value after set (no subscriber)");
        s.set(6);
        CHECK(c() == 12, "C-1 value after second set");
    }

    // ---- C-2: getter 必须收到真正的旧值，而不是 moved-from ----
    {
        reset_reactive();
        Signal<int> s(1);
        int calls = 0;
        Computed<int> c([&](const int& prev) { ++calls; return prev * 10 + s(); });
        auto d = make_effect([&] { (void)c(); });
        CHECK(c() == 1, "C-2 initial (prev=0 -> 1)");
        s.set(2);
        CHECK(c() == 12, "C-2 prev must be 1 -> 1*10+2 = 12, not 0*10+2 = 2");
        d();
    }

    // ---- C-3: 同一 signal 既有 computed 订阅又有 effect 订阅，不能漏通知 ----
    {
        reset_reactive();
        Signal<int> s(1);
        Computed<int> a([&](const int&) { return s() * 2; });
        Computed<int> a2([&](const int&) { return a() + 1; });
        (void)a2();
        int seen = -1, runs = 0;
        auto d = make_effect([&] { seen = s(); ++runs; });
        s.set(5);
        CHECK(seen == 5, "C-3 effect on the same signal must still be notified");
        CHECK(runs == 2, "C-3 effect must run exactly twice");
        CHECK(a2() == 11, "C-3 sibling computed value");
        d();
    }

    // ---- M-1: 子 effect dispose 后父节点 deps 必须干净 ----
    {
        reset_reactive();
        Signal<int> s(0);
        Fn<void()> inner;
        auto* scope = new EffectScope(Fn<void()>([&] {
            inner = make_effect([&] { (void)s(); });
        }));
        CHECK(scope->deps != nullptr, "M-1 child link exists before dispose");
        inner();
        CHECK(scope->deps == nullptr, "M-1 parent deps must be empty after child dispose");
        scope->dispose();
        delete scope;
    }

    // ---- M-2: dispose 回调重复调用必须安全 ----
    {
        reset_reactive();
        auto d = make_effect([] {});
        d();
        d();                 // 第二次数调用过去会 double free
        auto sc = make_effect_scope([] {});
        sc();
        sc();
    }

    // ---- M-3: 源节点先死，订阅者 deps 必须被摘干净 ----
    {
        reset_reactive();
        auto* s = new Signal<int>(1);
        int seen = 0;
        auto d = make_effect([&] { seen = (*s)(); });
        delete s;
        d();                 // dispose 时必须不再触碰已删除的 Signal
        CHECK(seen == 1, "M-3 effect ran once before signal deletion");
    }

    // ---- M-4: reset_reactive 后存活节点不得保留 dangling Link ----
    // (requires the live-node registry; see ALIEN_SIGNALS_NODE_REGISTRY)
#if ALIEN_SIGNALS_NODE_REGISTRY
    {
        reset_reactive();
        Signal<int> s(1);
        auto d = make_effect([&] { (void)s(); });
        CHECK(s.subs != nullptr, "M-4 link exists before reset");
        reset_reactive();
        CHECK(s.subs == nullptr, "M-4 reset must clear live nodes' link handles");
        CHECK(s.deps_tail == nullptr, "M-4 reset must clear deps_tail");
        s.set(2);            // 必须安全：图已被清空
        CHECK(s() == 2, "M-4 signal still usable after reset");
    }
#endif

    // ---- M-5: 最后一个订阅者离开后，computed 必须重新变脏 ----
    {
        reset_reactive();
        Signal<int> s(1);
        Computed<int> c([&](const int&) { return s() * 3; });
        auto d = make_effect([&] { (void)c(); });
        CHECK(c() == 3, "M-5 initial");
        d();                 // 唯一订阅者离开 -> unwatched 应把 computed 标脏
        s.set(2);
        CHECK(c() == 6, "M-5 computed must re-evaluate after losing its last subscriber");
    }

    // ---- A-3: effect body 的返回值就是 cleanup，且每次重跑前调用一次 ----
    {
        reset_reactive();
        Signal<int> s(0);
        int cleanups = 0, runs = 0;
        auto d = make_effect([&]() -> Fn<void()> {
            ++runs;
            (void)s();
            return Fn<void()>([&] { ++cleanups; });
        });
        CHECK(runs == 1 && cleanups == 0, "A-3 first run must not clean up");
        s.set(1);
        CHECK(runs == 2, "A-3 effect re-ran");
        CHECK(cleanups == 1, "A-3 cleanup runs exactly once before the re-run");
        d();
        CHECK(cleanups == 2, "A-3 dispose runs the pending cleanup once");
    }

    // ---- A-2: 零参 getter + CTAD（两种写法都不必手写 const T& 参数）----
    {
        reset_reactive();
        Signal<int> s(3);
        Computed<int> c([&] { return s() * 2; });          // 零参
        CHECK(c() == 6, "A-2 zero-argument getter");
        s.set(4);
        CHECK(c() == 8, "A-2 zero-argument getter tracks signals");

        Computed deduced([&] { return s() + 1; });          // CTAD
        CHECK(deduced() == 5, "A-2 CTAD infers T from the getter's return type");

        // previousValue 形式仍需显式类型：C++ 无法从 lambda 反推参数类型
        Computed<int> withPrev([&](const int& prev) { return prev + s(); });
        CHECK(withPrev() == 4, "A-2 previousValue form still supported");
    }

    // ---- A-4: trigger() 收集读取并一次性传播 ----
    {
        reset_reactive();
        Signal<int> s(1);
        int seen = 0;
        auto d = make_effect([&] { seen = s(); });
        trigger([&] { (void)s(); });
        CHECK(seen == 1, "A-4 trigger alone must not change the value");
        s.set(7);
        CHECK(seen == 7, "A-4 effect notified after write");
        d();
    }

    // ---- A-4b: effect 内写自己读的 signal 不会自触发（上游语义：防止无限递归）----
    {
        reset_reactive();
        Signal<int> s(0);
        int runs = 0;
        auto d = make_effect([&] { ++runs; if (s() < 3) s.set(s() + 1); });
        CHECK(runs == 1, "A-4 self-write must not re-trigger the same effect");
        CHECK(s() == 1, "A-4 self-write is applied exactly once per run");
        d();
    }

    // ---- A-4c: trigger 内的写入在退出时统一传播给订阅者 ----
    {
        reset_reactive();
        Signal<int> a(0);
        int seen = -1;
        auto d = make_effect([&] { seen = a(); });
        trigger([&] { a.set(5); });
        CHECK(seen == 5, "A-4 writes inside trigger flush to subscribers");
        d();
    }

    // ---- M-2: 二次 dispose 只执行一次 cleanup（幂等句柄）----
    {
        reset_reactive();
        int cleanups = 0;
        auto d = make_effect([&]() -> Fn<void()> { return Fn<void()>([&] { ++cleanups; }); });
        d();
        d();
        CHECK(cleanups == 1, "M-2 double dispose runs cleanup exactly once");
    }

    // ---- P-1: 分层菱形 DAG 一次 set 的重算次数必须是 O(N)，不是 2^(N-1) ----
    {
        reset_reactive();
        constexpr int N = 6;
        Signal<int> s(1);
        int gets = 0;
        std::vector<std::unique_ptr<Computed<int>>> a, b;
        a.reserve(N); b.reserve(N);
        for (int i = 0; i < N; ++i) {
            a.push_back(std::make_unique<Computed<int>>([&, i](const int&) {
                ++gets; return i == 0 ? s() + 1 : (*a[i - 1])() + (*b[i - 1])();
            }));
            b.push_back(std::make_unique<Computed<int>>([&, i](const int&) {
                ++gets; return i == 0 ? s() + 2 : (*a[i - 1])() + (*b[i - 1])();
            }));
        }
        int last = 0;
        auto d = make_effect([&] { last = (*a[N - 1])() + (*b[N - 1])(); });
        gets = 0;
        s.set(2);
        CHECK(gets <= 2 * N + 2, "P-1 layered diamond must recompute O(N), not O(2^(N-1))");
        CHECK(last == 224, "P-1 layered diamond value remains correct");
        d();
    }

    if (failures == 0) std::printf("ALL FIX REGRESSION TESTS PASSED\n");
    else std::printf("%d FAILURES\n", failures);
    return failures ? 1 : 0;
}