// bench.cpp — benchmark harness for alien_signals.hxx (baseline + optimized)
// Usage: clang++ -O2 -std=c++20 -I. bench.cpp -o bench && ./bench
#include "alien_signals.hxx"
#include <chrono>
#include <cstdio>
#include <vector>
#include <numeric>

using namespace alien_signals;

static volatile int g_sink = 0;   // prevent optimizer from eliding reads

template <typename F>
double time_us(F&& f, int reps) {
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < reps; ++i) f();
    auto t1 = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::micro>(t1 - t0).count() / reps;
}

// 1. signal read storm: effect reads N signals, then set one & flush
double bench_effect_reads(int n_sig, int reps) {
    std::vector<Signal<int>> sigs;
    sigs.reserve(n_sig);
    for (int i = 0; i < n_sig; ++i) sigs.emplace_back(i);
    int acc = 0;
    auto disp = make_effect([&]() {
        for (auto& s : sigs) acc += s();
    });
    double t = time_us([&]() { sigs[0].set(sigs[0]() + 1); }, reps);
    disp();
    g_sink = acc;
    return t;
}

// 2. computed chain: 50-level chain, effect at top, set leaf
double bench_computed_chain(int depth, int reps) {
    Signal<int> leaf(1);
    std::vector<Fn<int(const int&)>> keep;
    std::vector<Computed<int>*> cps;
    cps.reserve(depth);
    Computed<int>* prev = nullptr;
    for (int i = 0; i < depth; ++i) {
        auto* cp = new Computed<int>([prev, &leaf](const int& old) {
            return prev ? (*prev)() + 1 : leaf() + 1;
        });
        cps.push_back(cp);
        prev = cp;
    }
    int acc = 0;
    auto disp = make_effect([&]() { acc += (*cps.back())(); });
    double t = time_us([&]() { leaf.set(leaf() + 1); }, reps);
    disp();
    g_sink = acc;
    return t;
}

// 3. fan-out: 1 signal -> N effects
double bench_fanout(int n_eff, int reps) {
    Signal<int> s(0);
    std::vector<Fn<void()>> disps;
    std::vector<int> accs(n_eff);
    disps.reserve(n_eff);
    for (int i = 0; i < n_eff; ++i) {
        disps.push_back(make_effect([&s, &a = accs[i]]() { a += s(); }));
    }
    double t = time_us([&]() { s.set(s() + 1); }, reps);
    for (auto& d : disps) d();
    g_sink = std::accumulate(accs.begin(), accs.end(), 0);
    return t;
}

// 4. same-value set (no-op fast path)
double bench_set_same(int reps) {
    Signal<int> s(42);
    auto disp = make_effect([&]() { g_sink = s(); });
    double t = time_us([&]() { s.set(42); }, reps);
    disp();
    return t;
}

// 5. link churn: effect depends on K signals, all re-read each run
double bench_link_churn(int k, int reps) {
    std::vector<Signal<int>> sigs(k);
    int acc = 0;
    auto disp = make_effect([&]() {
        for (auto& s : sigs) acc += s();
    });
    double t = time_us([&]() {
        for (auto& s : sigs) s.set(s() + 1);
    }, reps);
    disp();
    g_sink = acc;
    return t;
}

// 6. effect create/dispose churn
double bench_effect_churn(int n, int reps) {
    Signal<int> s(0);
    double t = time_us([&]() {
        for (int i = 0; i < n; ++i) {
            auto d = make_effect([&]() { g_sink = s(); });
            d();
        }
    }, reps);
    return t;
}

// 7. wide computed: 1 computed reading K signals, effect at top
double bench_wide_computed(int k, int reps) {
    std::vector<Signal<int>> sigs(k);
    Computed<int> cp([&](const int&) {
        int sum = 0;
        for (auto& s : sigs) sum += s();
        return sum;
    });
    int acc = 0;
    auto disp = make_effect([&]() { acc += cp(); });
    double t = time_us([&]() { sigs[0].set(sigs[0]() + 1); }, reps);
    disp();
    g_sink = acc;
    return t;
}

int main() {
    std::printf("=== alien_signals.hxx benchmark (baseline) ===\n");
    std::printf("effect reads  (100 sigs): %8.2f us/set\n", bench_effect_reads(100, 5000));
    std::printf("computed chain (50 deep): %8.2f us/set\n", bench_computed_chain(50, 2000));
    std::printf("fanout        (1000 eff): %8.2f us/set\n", bench_fanout(1000, 500));
    std::printf("set-same-value          : %8.2f us/set\n", bench_set_same(200000));
    std::printf("link churn     (100 sig): %8.2f us/set\n", bench_link_churn(100, 2000));
    std::printf("effect churn  (100/iter): %8.2f us/iter\n", bench_effect_churn(100, 500));
    std::printf("wide computed  (200 sig): %8.2f us/set\n", bench_wide_computed(200, 1000));
    return 0;
}
