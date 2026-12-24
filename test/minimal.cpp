#include "alien_signals.hxx"
#include <iostream>
using namespace alien_signals;

Signal<int> s(1);
// Computed<int> c([&](const int&) { return s() * 2; });
template<typename T>
static inline auto signal(T value) -> Signal<T> {
    return Signal<T>{ value };
}
