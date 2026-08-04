// comprehensive correctness test for optimized alien_signals.hxx
#include "alien_signals.hxx"
#include <cstdio>
#include <string>
using namespace alien_signals;

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::printf("FAIL: %s\n", msg); ++failures; } } while (0)

int main() {
    // 1. basic signal/computed/effect
    {
        Signal<int> s(1);
        Computed<int> c([&](const int&) { return s() * 2; });
        int hits = 0;
        auto d = make_effect([&]() { hits += c(); });
        CHECK(hits == 2, "initial effect run");
        s.set(5);
        CHECK(c() == 10, "computed recompute");
        CHECK(hits == 12, "effect re-ran on computed change");
        s.set(5); // no-op
        CHECK(hits == 12, "no-op set does not re-run");
        d();
        CHECK(hits == 12, "disposed effect stops");
        s.set(9);
        CHECK(hits == 12, "disposed effect not re-run");
    }

    // 2. computed chain + effect re-runs on every change
    {
        Signal<int> s(1);
        Computed<int> c1([&](const int&) { return s() + 1; });
        Computed<int> c2([&](const int&) { return c1() * 3; });
        Computed<int> c3([&](const int&) { return c2() + 2; });
        int last = 0, runs = 0;
        auto d = make_effect([&]() { last = c3(); ++runs; });
        CHECK(last == 8 && runs == 1, "chain initial: (1+1)*3+2=8");
        for (int i = 0; i < 3; ++i) s.set(s() + 1);
        CHECK(runs == 4, "chain re-ran 3 times");
        // (2+1)*3+2=11, (3+1)*3+2=14, (4+1)*3+2=17
        CHECK(last == 17, "chain last value 17");
        d();
    }

    // 3. computed switching deps (branch)
    {
        Signal<bool> flag(false);
        Signal<int> a(1), b(100);
        Computed<int> c([&](const int&) { return flag() ? a() : b(); });
        int last = 0;
        auto d = make_effect([&]() { last = c(); });
        CHECK(last == 100, "branch initial (false -> b)");
        flag.set(true);
        CHECK(last == 1, "branch switched to a");
        a.set(7);
        CHECK(last == 7, "a update tracked after switch");
        b.set(999);
        CHECK(last == 7, "b update ignored after switch (dep unlinked)");
        d();
    }

    // 4. batching
    {
        Signal<int> s(1);
        int runs = 0, last = 0;
        auto d = make_effect([&]() { last = s(); ++runs; });
        begin_batch();
        s.set(2);
        s.set(3);
        s.set(4);
        CHECK(runs == 1, "batch defers effect");
        end_batch();
        CHECK(runs == 2 && last == 4, "batch flushes once with final value");
        d();
    }

    // 5. effect scope
    {
        int scope_hits = 0;
        Signal<int> scoped(0);
        Fn<void()> inner;
        auto scope_disp = make_effect_scope([&]() {
            inner = make_effect([&]() { scope_hits += scoped(); });
        });
        scoped.set(3);
        CHECK(scope_hits == 3, "scope child effect runs");
        inner();
        scope_disp();
        scoped.set(5);
        CHECK(scope_hits == 3, "scope disposed, child stops");
    }

    // 6. non-trivial T (std::string)
    {
        Signal<std::string> s("hello");
        std::string seen;
        auto d = make_effect([&]() { seen = s(); });
        CHECK(seen == "hello", "string signal initial");
        s.set("world");
        CHECK(seen == "world", "string signal update");
        d();
    }

    // 7. many signals fan-out then dispose all
    {
        Signal<int> s(0);
        constexpr int N = 300;
        int accs[N] = {0};
        Fn<void()> disps[N];
        for (int i = 0; i < N; ++i)
            disps[i] = make_effect([&s, &a = accs[i]]() { a += s(); });
        for (int k = 0; k < 5; ++k) s.set(s() + 1);
        for (int i = 0; i < N; ++i) CHECK(accs[i] == 15, "fanout accumulates 1+2+3+4+5");
        for (int i = 0; i < N; ++i) disps[i]();
        s.set(100);
        for (int i = 0; i < N; ++i) CHECK(accs[i] == 15, "disposed fanout stops");
    }

    // 8. reset_reactive
    {
        reset_reactive();
        Signal<int> s(7);
        CHECK(s() == 7, "post-reset signal works");
    }

    if (failures == 0) std::printf("ALL CORRECTNESS TESTS PASSED\n");
    else std::printf("%d FAILURES\n", failures);
    return failures ? 1 : 0;
}
