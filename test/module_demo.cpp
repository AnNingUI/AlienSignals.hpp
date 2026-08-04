// ============================================================================
// main.cpp — consumer test for `import alien_signals;`
// ============================================================================
import alien_signals;
#include <cstdio>

// unqualified access via using-directive
using namespace alien_signals;

static int g_scope_hits = 0;

int main() {
    // qualified access
    Signal<int> s(1);
    Computed<int> c([&](const int&) { return s() * 2; });
    auto d = make_effect([&]() { g_scope_hits += c(); std::printf("%d \n", g_scope_hits); });

    if (s() != 1 || c() != 2) { std::printf("fail: init\n"); return 1; }

    s.set(5);
    if (c() != 10) { std::printf("fail: computed\n"); return 2; }
    if (g_scope_hits < 2) { std::printf("fail: effect runs\n"); return 3; }

    // unqualified access (proves the exported using-directive re-exports)
    Signal<int> u(7);
    Computed<int> cu([&](const int&) { return u() + 1; });
    if (cu() != 8) { std::printf("fail: unqualified\n"); return 4; }

    begin_batch();
    s.set(10);
    s.set(20);
    end_batch();
    if (c() != 40) { std::printf("fail: batch\n"); return 5; }

    d();
    reset_reactive();
    std::printf("alien_signals module OK\n");
    return 0;
}
