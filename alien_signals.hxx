// ============================================================================
// alien_signals.hxx — C++20 Signal-Based Reactive Core (header-only)
// Port of Vue 3.5 ReactiveNode + Link Bidirectional Graph (semaphore/signal model)
// Uses ONLY standard C++. No RTTI, No Exceptions, No Multiple Inheritance.
//
// THREADING MODEL: this is a single-graph, single-thread reactive system.
// All state (arena, active subscriber, cycle counter, batch depth, effect
// queue, live-node list) lives in inline globals, so exactly one graph exists
// per process and it must be driven from one thread at a time.
// ============================================================================

#ifndef ALIEN_SIGNALS_HXX
#define ALIEN_SIGNALS_HXX

#include <cstdint>
#include <cstddef>
#include <concepts>
#include <optional>
#include <cstdlib>
#include <cstring>
#include <type_traits>
#include <new>
#include <utility>
#include <string_view>

// ---------------------------------------------------------------------------
// Configuration
// ---------------------------------------------------------------------------
// ALIEN_SIGNALS_NODE_REGISTRY (default 1)
//   Keeps an intrusive list of every live ReactiveNode so reset_reactive() can
//   clear their link handles before the arena blocks are freed (otherwise any
//   surviving node keeps dangling Link pointers).
//   Cost: ~4 ns per node create/destroy. Set to 0 for maximum churn throughput
//   and accept the documented contract: reset_reactive() must then only be
//   called when no ReactiveNode is alive.
#ifndef ALIEN_SIGNALS_NODE_REGISTRY
#define ALIEN_SIGNALS_NODE_REGISTRY 1
#endif

namespace alien_signals {

// Forward declarations — the reactive structs reference each other
struct ReactiveNode;
struct Link;

// ===========================================================================
// §1: Reactive Core
// ===========================================================================

// ---- NodeType (type tag, replaces dynamic_cast) --------------------------
enum class NodeType : uint8_t {
    None     = 0,
    Signal,
    Computed,
    Effect,
    EffectScope,
};

// ---- Flags ---------------------------------------------------------------
enum class Flags : uint8_t {
    None        = 0,
    Mutable     = 1 << 0,
    Watching    = 1 << 1,
    RecursedChk = 1 << 2,
    Recursed    = 1 << 3,
    Dirty       = 1 << 4,
    Pending     = 1 << 5,
};

constexpr inline Flags operator|(Flags a, Flags b) {
    return static_cast<Flags>(static_cast<uint8_t>(a) | static_cast<uint8_t>(b));
}
constexpr inline Flags operator&(Flags a, Flags b) {
    return static_cast<Flags>(static_cast<uint8_t>(a) & static_cast<uint8_t>(b));
}
inline Flags& operator|=(Flags& a, Flags b) { a = a | b; return a; }
inline Flags& operator&=(Flags& a, Flags b) { a = a & b; return a; }

constexpr inline uint8_t flags_not(Flags f) {
    return ~static_cast<uint8_t>(f);
}

// ---- ReactiveNode --------------------------------------------------------
namespace detail {
// Defined with the rest of the graph machinery (§1). Registration exists so
// reset_reactive() can clear the link pointers of nodes that are still alive
// (the arena is freed in bulk, which would otherwise leave dangling Links),
// and so a node can detach itself from every subscriber on destruction.
inline void register_node(ReactiveNode* n);
inline void unregister_node(ReactiveNode* n);
} // namespace detail

struct ReactiveNode {
    Link*     deps      = nullptr;
    Link*     deps_tail = nullptr;
    Link*     subs      = nullptr;
    Link*     subs_tail = nullptr;
    Flags     flags     = Flags::None;
    NodeType  type_     = NodeType::None;

    // Intrusive live-node list (see detail::register_node).
#if ALIEN_SIGNALS_NODE_REGISTRY
    ReactiveNode* reg_prev_ = nullptr;
    ReactiveNode* reg_next_ = nullptr;
#endif

    ReactiveNode() { detail::register_node(this); }
    virtual ~ReactiveNode();   // detaches from subscribers + unregisters (§1)
};

// ---- Link ---------------------------------------------------------------
struct Link {
    ReactiveNode* dep     = nullptr;
    ReactiveNode* sub     = nullptr;
    Link*         prev_dep = nullptr;
    Link*         next_dep = nullptr;
    Link*         prev_sub = nullptr;
    Link*         next_sub = nullptr;
    uint64_t      version  = 0;
};

// ---- Fn (type-erased callable with SBO, replaces std::function) -----------
template<typename Signature>
class Fn;

template<typename R, typename... Args>
class Fn<R(Args...)> {
    using Invoke  = R(*)(void*, Args...);
    using Destroy = void(*)(void*);

    static constexpr size_t SBO_SIZE  = sizeof(void*) * 3;
    static constexpr size_t SBO_ALIGN = alignof(std::max_align_t);

    alignas(SBO_ALIGN) uint8_t buf_[SBO_SIZE]{};
    void*    obj_     = nullptr;   // points into buf_ (local) or heap
    Invoke   invoke_  = nullptr;
    Destroy  destroy_ = nullptr;
    bool     local_   = false;

    template<typename F>
    static R invoke_thunk(void* ctx, Args... args) {
        if constexpr (std::is_void_v<R>) {
            (*reinterpret_cast<F*>(ctx))(std::forward<Args>(args)...);
        } else {
            return (*reinterpret_cast<F*>(ctx))(std::forward<Args>(args)...);
        }
    }
    template<typename F>
    static void destroy_thunk(void* ctx) {
        reinterpret_cast<F*>(ctx)->~F();
    }
    template<typename F>
    static void heap_destroy_thunk(void* ctx) {
        reinterpret_cast<F*>(ctx)->~F();
        ::operator delete(ctx);
    }

public:
    Fn() = default;
    Fn(std::nullptr_t) {}

    template<typename F>
    Fn(F&& f) {
        using D = std::decay_t<F>;
        constexpr bool fits = sizeof(D) <= SBO_SIZE && alignof(D) <= SBO_ALIGN;
        if constexpr (fits) {
            // Trivially copyable callables (function pointers, lambdas) are
            // stored by copying the object representation — faster than a
            // placement-new and immune to gcc 15 -fmodules-ts misparsing
            // `new (ptr)` in module-consumer instantiations (PR101140).
            if constexpr (std::is_trivially_copyable_v<D>) {
                std::memcpy(buf_, &f, sizeof(D));
                obj_ = buf_;
            } else {
                obj_ = new (static_cast<void*>(buf_)) D(std::forward<F>(f));
            }
            local_ = true;
        } else {
            obj_ = ::operator new(sizeof(D));
            new (obj_) D(std::forward<F>(f));
        }
        invoke_  = &invoke_thunk<D>;
        destroy_ = fits ? &destroy_thunk<D> : &heap_destroy_thunk<D>;
    }

    R operator()(Args... args) const {
        return invoke_(obj_, std::forward<Args>(args)...);
    }
    explicit operator bool() const { return obj_ != nullptr; }

    ~Fn() { reset(); }
    Fn(const Fn&) = delete;
    Fn& operator=(const Fn&) = delete;
    Fn(Fn&& o) noexcept : invoke_(o.invoke_), destroy_(o.destroy_), local_(o.local_) {
        if (o.local_) {
            std::memcpy(buf_, o.buf_, SBO_SIZE);
            obj_ = buf_ + (reinterpret_cast<uintptr_t>(o.obj_) - reinterpret_cast<uintptr_t>(o.buf_));
            o.obj_ = nullptr;
        } else {
            obj_ = o.obj_;
            o.obj_ = nullptr;
        }
    }
    Fn& operator=(Fn&& o) noexcept {
        if (this != &o) {
            reset();
            invoke_ = o.invoke_; destroy_ = o.destroy_; local_ = o.local_;
            if (o.local_) {
                std::memcpy(buf_, o.buf_, SBO_SIZE);
                obj_ = buf_ + (reinterpret_cast<uintptr_t>(o.obj_) - reinterpret_cast<uintptr_t>(o.buf_));
                o.obj_ = nullptr;
            } else {
                obj_ = o.obj_;
                o.obj_ = nullptr;
            }
        }
        return *this;
    }
    void reset() {
        if (obj_) {
            destroy_(obj_);
            obj_ = nullptr;
        }
    }
};

// ---- Arena allocator ----------------------------------------------------
// Bump allocator shared by Link nodes and traversal Stack nodes.
// Both are never freed individually — everything is reclaimed on
// reset_reactive() — so a bump allocator is both faster and simpler than
// per-node malloc/free. Blocks are 16 KiB to reduce allocation frequency.
class LinkArena {
    static constexpr size_t BLOCK = 16384;
    struct Block { Block* next; alignas(std::max_align_t) uint8_t data[BLOCK]; };
    Block*   head_  = nullptr;
    uint8_t* cur_   = nullptr;
    uint8_t* end_   = nullptr;

public:
    LinkArena() = default;
    ~LinkArena() { reset(); }
    LinkArena(const LinkArena&) = delete;
    LinkArena& operator=(const LinkArena&) = delete;

    void reset() {
        while (head_) { Block* n = head_->next; std::free(head_); head_ = n; }
        cur_ = end_ = nullptr;
    }

    // Bump-allocate `size` bytes aligned to `align` (power of two).
    [[nodiscard]] void* alloc(size_t size, size_t align) {
        const uintptr_t mask = static_cast<uintptr_t>(align) - 1;
        uintptr_t p = (reinterpret_cast<uintptr_t>(cur_) + mask) & ~mask;
        if (p + size > reinterpret_cast<uintptr_t>(end_)) {
            Block* b = static_cast<Block*>(std::malloc(sizeof(Block)));
            b->next = head_; head_ = b;
            cur_ = b->data; end_ = b->data + BLOCK;
            p = (reinterpret_cast<uintptr_t>(cur_) + mask) & ~mask;
        }
        uint8_t* r = reinterpret_cast<uint8_t*>(p);
        cur_ = r + size;
        return r;
    }

    [[nodiscard]] void* alloc_link() { return alloc(sizeof(Link), alignof(Link)); }
};

// ---- Effect queue -------------------------------------------------------
// Growable ring buffer with power-of-two masking. Grows on demand instead of
// silently dropping effects when the (previously fixed) capacity is exceeded.
class EffectQueue {
    ReactiveNode** buf_ = nullptr;
    size_t cap_ = 0;
    size_t head_ = 0;
    size_t tail_ = 0;

public:
    EffectQueue() = default;
    ~EffectQueue() { std::free(buf_); }
    EffectQueue(const EffectQueue&) = delete;
    EffectQueue& operator=(const EffectQueue&) = delete;

    void push(ReactiveNode* e) {
        if (tail_ - head_ == cap_) grow();
        buf_[tail_ & (cap_ - 1)] = e;
        ++tail_;
    }
    ReactiveNode* pop() {
        return head_ < tail_ ? buf_[head_++ & (cap_ - 1)] : nullptr;
    }
    size_t size() const { return tail_ - head_; }
    void reset() { head_ = 0; tail_ = 0; }

private:
    void grow() {
        const size_t ncap = cap_ ? cap_ * 2 : 256;
        auto* nb = static_cast<ReactiveNode**>(std::malloc(ncap * sizeof(ReactiveNode*)));
        const size_t n = tail_ - head_;
        for (size_t i = 0; i < n; ++i) {
            nb[i] = buf_[(head_ + i) & (cap_ - 1)];
        }
        std::free(buf_);
        buf_ = nb;
        cap_ = ncap;
        head_ = 0;
        tail_ = n;
    }
};

// ---- detail namespace ---------------------------------------------------
namespace detail {

inline LinkArena   g_arena;
inline ReactiveNode* g_active_sub = nullptr;
inline uint64_t    g_cycle = 0;
inline int         g_run_depth = 0;
inline int         g_batch_depth = 0;
inline EffectQueue g_fx_queue;

// ---- Live node registry --------------------------------------------------
// Every ReactiveNode links itself in here on construction. reset_reactive()
// walks it to drop link pointers before the arena blocks are freed, and
// ~ReactiveNode() removes itself.
inline ReactiveNode* g_live_head = nullptr;

inline void register_node(ReactiveNode* n) {
#if ALIEN_SIGNALS_NODE_REGISTRY
    n->reg_prev_ = nullptr;
    n->reg_next_ = g_live_head;
    if (g_live_head) g_live_head->reg_prev_ = n;
    g_live_head = n;
#else
    (void)n;
#endif
}

inline void unregister_node(ReactiveNode* n) {
#if ALIEN_SIGNALS_NODE_REGISTRY
    if (n->reg_prev_) n->reg_prev_->reg_next_ = n->reg_next_;
    else g_live_head = n->reg_next_;
    if (n->reg_next_) n->reg_next_->reg_prev_ = n->reg_prev_;
    n->reg_prev_ = n->reg_next_ = nullptr;
#else
    (void)n;
#endif
}

// ---- Alive flags for dispose handles -------------------------------------
// make_effect()/make_effect_scope() hand out a callback that must tolerate
// being called twice (second call is a no-op). That needs one bit of state
// per handle which outlives the node itself, so the flag cannot live inside
// the Effect. Allocating a bool per handle put a malloc/free on the
// create+destroy path (measurably slower under churn), so flags are carved
// out of 64-slot batches and recycled through a free list. The graph is
// single-threaded by contract, so no synchronisation is needed.
struct AliveFlag {
    AliveFlag* next;
    bool       alive;
};

inline AliveFlag* g_flag_free = nullptr;

inline AliveFlag* acquire_flag() noexcept {
    if (g_flag_free != nullptr) {
        AliveFlag* f = g_flag_free;
        g_flag_free = f->next;
        f->alive = true;
        return f;
    }
    constexpr int kBatch = 64;
    auto* batch = static_cast<AliveFlag*>(std::malloc(sizeof(AliveFlag) * kBatch));
    for (int i = 1; i < kBatch; ++i) {
        batch[i].next = g_flag_free;
        g_flag_free = &batch[i];
    }
    batch[0].next = nullptr;
    batch[0].alive = true;
    return &batch[0];
}

inline void release_flag(AliveFlag* f) noexcept {
    f->alive = false;
    f->next = g_flag_free;
    g_flag_free = f;
}

struct Stack { Link* link; Stack* prev; };

// Traversal stacks are bumped from the arena (never individually freed —
// reclaimed on reset_reactive). Avoids a heap allocation per graph level
// during propagate()/checkDirty().
[[nodiscard]] inline Stack* alloc_stack(Link* link, Stack* prev) {
    return new (g_arena.alloc(sizeof(Stack), alignof(Stack))) Stack{link, prev};
}

// Forward declarations
inline void propagate(Link* link, bool inner_write);
inline void shallowPropagate(Link* link);
inline bool checkDirty(Link* link, ReactiveNode* sub);
inline bool is_valid_link(Link* check, ReactiveNode* sub);
inline void enqueue_notify(ReactiveNode* e);
inline void purgeDeps(ReactiveNode* n);
inline void dispose_all_deps(ReactiveNode* n);
inline bool update_node(ReactiveNode* node);
inline void unwatched(ReactiveNode* node);
inline void detach_subs(ReactiveNode* n);

// ---- link() ---------------------------------------------------------------
inline void link(ReactiveNode* dep, ReactiveNode* sub, uint64_t ver) {
    Link* pd = sub->deps_tail;
    if (pd && pd->dep == dep) return;
    Link* nd = pd ? pd->next_dep : sub->deps;
    if (nd && nd->dep == dep) {
        nd->version = ver; sub->deps_tail = nd; return;
    }
    Link* ps = dep->subs_tail;
    if (ps && ps->version == ver && ps->sub == sub) return;

    Link* nl = new (g_arena.alloc_link()) Link;
    nl->version  = ver; nl->dep = dep; nl->sub = sub;
    nl->prev_dep = pd; nl->next_dep = nd;
    nl->prev_sub = ps; nl->next_sub = nullptr;

    if (nd) nd->prev_dep = nl;
    if (pd) pd->next_dep = nl; else sub->deps = nl;
    sub->deps_tail = nl;

    if (ps) ps->next_sub = nl; else dep->subs = nl;
    dep->subs_tail = nl;
}

// ---- unlink() -------------------------------------------------------------
inline Link* unlink(Link* l, ReactiveNode* sub = nullptr, bool notify = true) {
    ReactiveNode* s = sub ? sub : l->sub;
    ReactiveNode* d = l->dep;

    if (l->next_dep) l->next_dep->prev_dep = l->prev_dep;
    else s->deps_tail = l->prev_dep;
    if (l->prev_dep) l->prev_dep->next_dep = l->next_dep;
    else s->deps = l->next_dep;

    if (l->next_sub) l->next_sub->prev_sub = l->prev_sub;
    else d->subs_tail = l->prev_sub;
    if (l->prev_sub) l->prev_sub->next_sub = l->next_sub;
    else if ((d->subs = l->next_sub) == nullptr) {
        // Upstream arms an unwatched() hook here (system.ts:110-114): the dep
        // just lost its last subscriber. Computeds forget their deps and go
        // dirty, effects are disposed. Skipped while a node tears itself down.
        // Signals have nothing to reclaim, so filter them out before the call.
        if (notify && d->type_ != NodeType::Signal) unwatched(d);
    }

    return l->next_dep;
}

// ---- propagate() ----------------------------------------------------------
inline void propagate(Link* link, bool inner_write) {
    Link* next = link->next_sub;
    Stack* stack = nullptr;

top: do {
        ReactiveNode* sub = link->sub;
        Flags fl = sub->flags;

        if (!bool(fl & (Flags::RecursedChk | Flags::Recursed | Flags::Dirty | Flags::Pending))) {
            sub->flags = fl | Flags::Pending;
            if (inner_write) sub->flags = sub->flags | Flags::Recursed;
        } else if (!bool(fl & (Flags::RecursedChk | Flags::Recursed))) {
            fl = Flags::None;
        } else if (!bool(fl & Flags::RecursedChk)) {
            sub->flags = (fl & static_cast<Flags>(flags_not(Flags::Recursed))) | Flags::Pending;
        } else if (!bool(fl & (Flags::Dirty | Flags::Pending)) && is_valid_link(link, sub)) {
            sub->flags = fl | Flags::Recursed | Flags::Pending;
            fl = fl & Flags::Mutable;
        } else {
            fl = Flags::None;
        }

        // Both gates below must read the local `fl`, not sub->flags: upstream
        // resets `flags` to None for an already-marked node precisely so that
        // it is neither re-queued nor descended into (system.ts:142-156).
        if ((fl & Flags::Watching) != Flags::None) {
            enqueue_notify(sub);
        }

        if ((fl & Flags::Mutable) != Flags::None) {
            Link* ss = sub->subs;
            if (ss != nullptr) {
                // Keep the parent-level remainder on the stack BEFORE moving
                // the cursor into the child list — overwriting `next` here
                // would drop every remaining sibling of this level (C-3).
                Link* nextSub = ss->next_sub;
                if (nextSub != nullptr) {
                    stack = alloc_stack(next, stack);
                    next = nextSub;
                }
                link = ss;
                continue;
            }
        }

        if ((link = next) != nullptr) {
            next = link->next_sub;
            continue;
        }

        while (stack) {
            link = stack->link;
            stack = stack->prev;
            if (link) { next = link->next_sub; goto top; }
        }
        break;
    } while (true);
}

// ---- shallowPropagate() ---------------------------------------------------
inline void shallowPropagate(Link* link) {
    do {
        ReactiveNode* sub = link->sub;
        Flags fl = sub->flags;
        if ((fl & (Flags::Pending | Flags::Dirty)) == Flags::Pending) {
            sub->flags = fl | Flags::Dirty;
            if ((fl & (Flags::Watching | Flags::RecursedChk)) == Flags::Watching) {
                enqueue_notify(sub);
            }
        }
    } while ((link = link->next_sub) != nullptr);
}

// ---- checkDirty() ---------------------------------------------------------
inline bool checkDirty(Link* link, ReactiveNode* sub) {
    Stack* stack = nullptr;
    int depth = 0;
    bool dirty = false;

top: do {
        ReactiveNode* dep = link->dep;
        Flags df = dep->flags;

        if ((sub->flags & Flags::Dirty) != Flags::None) {
            dirty = true;
        } else if ((df & (Flags::Mutable | Flags::Dirty)) == (Flags::Mutable | Flags::Dirty)) {
            Link* ss = dep->subs;
            if (update_node(dep)) {
                shallowPropagate(ss);
                dirty = true;
            }
        } else if ((df & (Flags::Mutable | Flags::Pending)) == (Flags::Mutable | Flags::Pending)) {
            stack = alloc_stack(link, stack);
            link = dep->deps; sub = dep; ++depth;
            continue;
        }

        if (!dirty) {
            Link* nd = link->next_dep;
            if (nd != nullptr) { link = nd; continue; }
        }

        while (depth-- > 0) {
            link = stack->link; stack = stack->prev;
            if (dirty) {
                Link* ss = sub->subs;
                if (update_node(sub)) {
                    shallowPropagate(ss);
                    sub = link->sub; continue;
                }
                dirty = false;
            } else {
                sub->flags = static_cast<Flags>(
                    static_cast<uint8_t>(sub->flags) & flags_not(Flags::Pending));
            }
            sub = link->sub;
            Link* nd = link->next_dep;
            if (nd != nullptr) { link = nd; goto top; }
        }

        return dirty && static_cast<uint8_t>(sub->flags) != 0;
    } while (true);
}

// ---- Helpers --------------------------------------------------------------
inline bool is_valid_link(Link* check, ReactiveNode* sub) {
    Link* l = sub->deps_tail;
    while (l) { if (l == check) return true; l = l->prev_dep; }
    return false;
}

inline void enqueue_notify(ReactiveNode* e) {
    e->flags = static_cast<Flags>(
        static_cast<uint8_t>(e->flags) & flags_not(Flags::Watching));
    g_fx_queue.push(e);
}

inline void purgeDeps(ReactiveNode* n) {
    Link* dt = n->deps_tail;
    Link* dep = dt ? dt->next_dep : n->deps;
    while (dep) dep = unlink(dep, n);
}

inline void dispose_all_deps(ReactiveNode* n) {
    Link* l = n->deps_tail;
    while (l) { Link* p = l->prev_dep; unlink(l, n); l = p; }
}

} // namespace detail

// ===========================================================================
// §1a: Signal<T>
// ===========================================================================
// flush_notify() is used inside Signal<T>::set(), declared below.
inline void flush_notify();

// SignalBase: inherits ReactiveNode. update_fn_ for type-erased update.
// Signal<T>: inherits SignalBase. Type tag = NodeType::Signal.

using SignalUpdateFn = bool(*)(class SignalBase*);

class SignalBase : public ReactiveNode {
public:
    virtual ~SignalBase() = default;
    SignalUpdateFn update_fn_ = nullptr;
};

template<typename T>
class Signal : public SignalBase {
    static_assert(std::equality_comparable<T>,
        "Signal<T>: T must provide == and != (same-value short-circuit in set())");

    static bool update_thunk(SignalBase* base) {
        Signal* self = static_cast<Signal*>(base);
        self->cur_ = std::move(self->pen_);
        self->flags = Flags::Mutable;   // consume DIRTY (see operator())
        return true;
    }

public:
    Signal() : cur_{}, pen_{} {
        flags = Flags::Mutable;
        update_fn_ = &update_thunk;
        type_ = NodeType::Signal;
    }
    explicit Signal(const T& v) : cur_{v}, pen_{v} {
        flags = Flags::Mutable;
        update_fn_ = &update_thunk;
        type_ = NodeType::Signal;
    }
    explicit Signal(T&& v) : cur_{std::move(v)}, pen_{std::move(v)} {
        flags = Flags::Mutable;
        update_fn_ = &update_thunk;
        type_ = NodeType::Signal;
    }

    // Reads return a const reference: writing through `s() = v` would mutate
    // the cached value without marking anything dirty or propagating, which
    // silently desynchronises every subscriber. Use set() to write.
    const T& operator()() {
        // Fast path: inline the dirty update (same as update_thunk) to avoid
        // an indirect call on the read path. Crucially, DIRTY is consumed
        // here — otherwise every subsequent read re-walks all subscribers,
        // turning fan-out updates quadratic (ported bug, matches Vue's
        // updateSignal which clears the flag).
        if ((flags & Flags::Dirty) != Flags::None) [[unlikely]] {
            cur_ = std::move(pen_);
            flags = Flags::Mutable;
            Link* ss = this->subs;
            if (ss) [[unlikely]] detail::shallowPropagate(ss);
        }
        ReactiveNode* sub = detail::g_active_sub;
        if (sub) detail::link(this, sub, ++detail::g_cycle);
        return cur_;
    }

    void set(const T& v) {
        if (pen_ != v) {
            pen_ = v;
            flags = Flags::Mutable | Flags::Dirty;
            Link* ss = this->subs;
            if (ss) {
                detail::propagate(ss, static_cast<bool>(detail::g_run_depth));
                if (detail::g_batch_depth == 0) [[likely]] flush_notify();
            }
        }
    }

    void set(T&& v) {
        if (pen_ != v) {
            pen_ = std::move(v);
            flags = Flags::Mutable | Flags::Dirty;
            Link* ss = this->subs;
            if (ss) {
                detail::propagate(ss, static_cast<bool>(detail::g_run_depth));
                if (detail::g_batch_depth == 0) [[likely]] flush_notify();
            }
        }
    }

    const T& value() { return operator()(); }

private:
    T       cur_;
    T       pen_;

    friend bool detail::update_node(ReactiveNode* node);
};

// ===========================================================================
// §1b: Computed<T>
// ===========================================================================
// ComputedBase: type-erased updater so detail::update_node() can recompute a
// Computed during checkDirty() — without this, effects depending on computed
// chains never re-run when the underlying signals change (porting bug fixed).

using ComputedUpdateFn = bool(*)(class ComputedBase*);

class ComputedBase : public ReactiveNode {
public:
    virtual ~ComputedBase() = default;
    ComputedUpdateFn update_fn_ = nullptr;
};

template<typename T>
class Computed : public ComputedBase {
    static_assert(std::equality_comparable<T>,
        "Computed<T>: T must provide == and != (change detection)");

    static bool update_thunk(ComputedBase* base) {
        return static_cast<Computed*>(base)->recompute();
    }

    // Upstream is `getter(previousValue?: T)` (index.ts:13,153). C++ cannot
    // pass an "absent" T&, so two shapes are accepted:
    //   F(const T&)  receives the previous value; the very first run passes a
    //                default-constructed T (so T must be default-constructible)
    //   F()          receives nothing; works for any T
    using PrevGetter = Fn<T(const T&)>;
    using NullGetter = Fn<T()>;

public:
    template<typename F>
        requires std::is_invocable_v<std::decay_t<F>&, const T&> &&
                 (!std::is_same_v<std::decay_t<F>, PrevGetter>)
    explicit Computed(F&& getter) : getter_(std::forward<F>(getter)) { init(); }

    template<typename F>
        requires (!std::is_invocable_v<std::decay_t<F>&, const T&>) &&
                 std::is_invocable_v<std::decay_t<F>&>
    explicit Computed(F&& getter) : getter0_(std::forward<F>(getter)) { init(); }

    const T& operator()() {
        Flags f = flags;
        bool needs = (f & Flags::Dirty) != Flags::None;

        // Upstream computedOper (index.ts:339-356): a Pending node is resolved
        // through checkDirty, and the Pending bit is cleared when nothing
        // upstream actually changed. Without this a computed that nobody
        // subscribes to stays stale forever.
        if (!needs && (f & Flags::Pending) != Flags::None) {
            if (this->deps != nullptr && detail::checkDirty(this->deps, this)) {
                needs = true;
            } else {
                flags = static_cast<Flags>(
                    static_cast<uint8_t>(this->flags) & flags_not(Flags::Pending));
            }
        }

        if (needs) {
            if (recompute()) {
                Link* ss = this->subs;
                if (ss) [[unlikely]] detail::shallowPropagate(ss);
            }
        } else if (f == Flags::None) [[unlikely]] {   // first read
            this->flags = Flags::Mutable | Flags::RecursedChk;
            ReactiveNode* prev = detail::g_active_sub;
            detail::g_active_sub = this;
            ++detail::g_cycle;
            val_.emplace(invoke_first());
            detail::g_active_sub = prev;
            this->flags = static_cast<Flags>(
                static_cast<uint8_t>(this->flags) & flags_not(Flags::RecursedChk));
        }

        ReactiveNode* sub = detail::g_active_sub;
        if (sub) detail::link(this, sub, detail::g_cycle);
        return *val_;
    }

private:
    PrevGetter        getter_;
    NullGetter        getter0_;
    std::optional<T>  val_;

    void init() {
        flags = Flags::None;
        update_fn_ = &update_thunk;
        type_ = NodeType::Computed;
    }

    T invoke_first() {
        if (getter0_) return getter0_();
        if constexpr (std::is_default_constructible_v<T>) {
            return getter_(T{});
        } else {
            static_assert(std::is_default_constructible_v<T>,
                "Computed<T>: a previousValue-style getter cannot run its first "
                "evaluation when T is not default-constructible; use a zero-arg getter");
            return T{};
        }
    }

    T invoke_next(const T& old) {
        if (getter0_) return getter0_();
        return getter_(old);
    }

    bool recompute() {
        Link* l = this->deps_tail;
        while (l) {
            Link* p = l->prev_dep;
            ReactiveNode* d = l->dep;
            if (d->type_ == NodeType::Signal) { l = p; continue; }
            // Re-established by the getter we are about to run, so this is not
            // a real "last subscriber left" event: notify=false keeps
            // unwatched() from marking the dep dirty mid-recompute.
            detail::unlink(l, this, false);
            l = p;
        }
        this->deps_tail = nullptr;

        // The previous value must reach the getter intact. Moving it out of
        // val_ and then reading val_ would hand the getter a moved-from object
        // (upstream keeps `oldValue` in a local, index.ts:263-264).
        T old = std::move(*val_);
        val_.reset();

        this->flags = Flags::Mutable | Flags::RecursedChk;
        ReactiveNode* prev = detail::g_active_sub;
        detail::g_active_sub = this;
        ++detail::g_cycle;
        val_.emplace(invoke_next(old));
        detail::g_active_sub = prev;
        this->flags = static_cast<Flags>(
            static_cast<uint8_t>(this->flags) & flags_not(Flags::RecursedChk));
        detail::purgeDeps(this);
        return old != *val_;
    }

    Computed(const Computed&) = delete;
    Computed& operator=(const Computed&) = delete;
};

// Deduction guide for the zero-argument form, so this works too:
//   Computed  c([&] { return s() * 2; });        // -> Computed<int>
// T comes from the getter's return type. The is_invocable guard comes first
// so the guide simply drops out for callables that need arguments instead of
// producing a hard error; the previousValue form therefore still needs an
// explicit `Computed<T>` (C++ cannot deduce a callable's parameter type).
template<typename F>
    requires std::is_invocable_v<std::decay_t<F>&> &&
             (!std::is_void_v<std::remove_cvref_t<std::invoke_result_t<std::decay_t<F>&>>>)
Computed(F&&) -> Computed<std::remove_cvref_t<std::invoke_result_t<std::decay_t<F>&>>>;

// ===========================================================================
// §1c: Effect
// ===========================================================================
// EffectBase: inherits ReactiveNode. Dispatch via type-erased function
// pointers (run_fn_ / dispose_fn_) instead of virtual calls — consistent with
// the Signal/Computed update_fn_ pattern and avoids vtable indirection in the
// flush loop (hot path for fan-out workloads).

class EffectBase : public ReactiveNode {
public:
    using RunFn     = void(*)(EffectBase*);
    using DisposeFn = void(*)(EffectBase*);

    virtual ~EffectBase() = default;
    RunFn     run_fn_      = nullptr;
    DisposeFn dispose_fn_  = nullptr;
};

template<typename F>
class Effect : public EffectBase {
    using FnT = std::decay_t<F>;

    static void run_thunk(EffectBase* base) {
        static_cast<Effect*>(base)->run_impl();
    }
    static void dispose_thunk(EffectBase* base) {
        static_cast<Effect*>(base)->dispose_impl();
    }

    // Upstream lets the effect body RETURN a cleanup callback (index.ts:7,182).
    void invoke() {
        if constexpr (std::is_void_v<std::invoke_result_t<FnT&>>) {
            fn_();
        } else {
            cleanup_ = fn_();
        }
    }

    // Cleanup runs with no active subscriber so reads inside it never create
    // dependency links (upstream runCleanup, index.ts:403-413).
    void run_cleanup() {
        if (!cleanup_) return;
        Fn<void()> c = std::move(cleanup_);
        cleanup_ = nullptr;
        ReactiveNode* prev = detail::g_active_sub;
        detail::g_active_sub = nullptr;
        c();
        detail::g_active_sub = prev;
    }

public:
    explicit Effect(F&& fn) : fn_(std::forward<F>(fn)) {
        flags = Flags::Watching | Flags::RecursedChk;
        type_ = NodeType::Effect;
        run_fn_ = &run_thunk;
        dispose_fn_ = &dispose_thunk;
        ReactiveNode* prev = detail::g_active_sub;
        if (prev) {
            detail::link(this, prev, 0);
            prev->flags = static_cast<Flags>(
                static_cast<uint8_t>(prev->flags) | static_cast<uint8_t>(Flags::Mutable));
        }
        detail::g_active_sub = this;
        ++detail::g_run_depth;
        invoke();
        --detail::g_run_depth;
        detail::g_active_sub = prev;
        flags = static_cast<Flags>(
            static_cast<uint8_t>(flags) & flags_not(Flags::RecursedChk));
    }

    ~Effect() { dispose_impl(); }

    void run_impl() {
        Flags f = flags;
        bool needs = (f & Flags::Dirty) != Flags::None ||
            ((f & Flags::Pending) != Flags::None &&
             detail::checkDirty(this->deps, this));

        if (!needs) [[unlikely]] {
            if (this->deps) flags = Flags::Watching | (f & Flags::Mutable);
            return;
        }

        Link* l = this->deps_tail;
        while (l) {
            Link* p = l->prev_dep;
            ReactiveNode* d = l->dep;
            if (d->type_ == NodeType::Signal) { l = p; continue; }
            // Re-established during the run -> not a real unsubscribe.
            detail::unlink(l, this, false);
            l = p;
        }
        if (cleanup_) {
            run_cleanup();
            if (flags == Flags::None) return;   // cleanup disposed us
        }

        this->deps_tail = nullptr;
        flags = Flags::Watching | Flags::RecursedChk;
        ReactiveNode* prev = detail::g_active_sub;
        detail::g_active_sub = this;
        ++detail::g_cycle;
        ++detail::g_run_depth;
        invoke();
        --detail::g_run_depth;
        detail::g_active_sub = prev;
        flags = static_cast<Flags>(
            static_cast<uint8_t>(flags) & flags_not(Flags::RecursedChk));
        detail::purgeDeps(this);
    }

    void dispose_impl() {
        if (disposed_) return;
        disposed_ = true;
        detail::dispose_all_deps(this);
        // Detach from subscribers: unlink() takes the *observer* as its second
        // argument, so passing `this` here would corrupt this node's own dep
        // chain and leave a dangling Link in the parent (M-1).
        detail::detach_subs(this);
        flags = Flags::None;
        run_cleanup();
    }

private:
    FnT fn_;
    Fn<void()> cleanup_;
    bool disposed_ = false;
};

template<typename F>
[[nodiscard]] Fn<void()> make_effect(F&& fn) {
    using Eff = Effect<std::decay_t<F>>;
    auto* eff = new Eff(std::forward<F>(fn));
    // Idempotent handle: calling the returned callback twice must not
    // double-free the effect (M-2). The flag comes from a pooled free list,
    // so steady-state create/dispose performs no allocation of its own.
    auto* flag = detail::acquire_flag();
    return Fn<void()>([eff, flag]() {
        if (!flag->alive) return;
        detail::release_flag(flag);
        eff->dispose_fn_(eff);
        delete eff;
    });
}

// ===========================================================================
// §1d: EffectScope
// ===========================================================================
class EffectScope : public ReactiveNode {
public:
    using Fn = Fn<void()>;

    explicit EffectScope(Fn fn) {
        flags = Flags::Mutable;
        type_ = NodeType::EffectScope;
        ReactiveNode* prev = detail::g_active_sub;
        if (prev) {
            detail::link(this, prev, 0);
            prev->flags = static_cast<Flags>(
                static_cast<uint8_t>(prev->flags) | static_cast<uint8_t>(Flags::Mutable));
        }
        detail::g_active_sub = this;
        fn();
        detail::g_active_sub = prev;
    }

    ~EffectScope() { dispose(); }

    void dispose() {
        if (disposed_) return;
        disposed_ = true;
        flags = Flags::None;
        detail::dispose_all_deps(this);
        detail::detach_subs(this);   // see Effect::dispose_impl (M-1)
    }

private:
    bool disposed_ = false;
};

template<typename F>
[[nodiscard]] Fn<void()> make_effect_scope(F&& fn) {
    auto* scope = new EffectScope(std::forward<F>(fn));
    auto* flag = detail::acquire_flag();
    return Fn<void()>([scope, flag]() {
        if (!flag->alive) return;
        detail::release_flag(flag);
        scope->dispose();
        delete scope;
    });
}

// ===========================================================================
// §1d2: Teardown hooks
// ===========================================================================
// A node that disappears must not leave Links behind in its subscribers' dep
// chains (upstream gets this for free from the GC; in C++ it is explicit).
// `notify = false` keeps unwatched() from re-entering the dying node.
namespace detail {

inline void detach_subs(ReactiveNode* n) {
    while (n->subs != nullptr) detail::unlink(n->subs, nullptr, false);
}

// Upstream `unwatched` (index.ts:73-89): the dep just lost its last subscriber.
inline void unwatched(ReactiveNode* node) {
    switch (node->type_) {
        case NodeType::Computed:
            if (node->deps != nullptr || node->deps_tail != nullptr) {
                node->flags = Flags::Mutable | Flags::Dirty;
                detail::dispose_all_deps(node);
            }
            break;
        case NodeType::Effect:
            static_cast<EffectBase*>(node)->dispose_fn_(static_cast<EffectBase*>(node));
            break;
        case NodeType::EffectScope:
            static_cast<EffectScope*>(node)->dispose();
            break;
        default:
            break;   // Signal: nothing to reclaim
    }
}

} // namespace detail

inline ReactiveNode::~ReactiveNode() {
    if (this->deps != nullptr || this->deps_tail != nullptr) {
        detail::dispose_all_deps(this);   // drop this node's own deps
    }
    if (this->subs != nullptr) {
        detail::detach_subs(this);        // drop ourselves from every subscriber
    }
    detail::unregister_node(this);
}

// ===========================================================================
// §1e: Flush implementation
// ===========================================================================
// Exceptions are optional: with -fno-exceptions the queue is not reset on an
// unexpected throw (there is none — no throwing code is reachable), keeping
// the header buildable under the project's "No Exceptions" constraint.
inline void drain_queue() {
    while (detail::g_fx_queue.size() > 0) {
        ReactiveNode* e = detail::g_fx_queue.pop();
        if (e->type_ == NodeType::Effect) [[likely]] {
            static_cast<EffectBase*>(e)->run_fn_(static_cast<EffectBase*>(e));
        }
    }
}

#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
inline void flush_notify() {
    try {
        drain_queue();
    } catch (...) {
        // Upstream re-arms whatever is still queued (index.ts:328-336) so the
        // next flush can finish it; dropping the queue would lose updates.
        while (ReactiveNode* e = detail::g_fx_queue.pop()) {
            e->flags = e->flags | Flags::Watching | Flags::Recursed;
        }
        throw;
    }
}
#else
inline void flush_notify() { drain_queue(); }
#endif

// ---------------------------------------------------------------------------
// trigger: run `fn` with a synthetic subscriber so the values it reads are
// collected, then propagate each collected dep exactly once. Mirrors
// upstream trigger() (index.ts:212-244), which exists because a plain write
// sequence cannot express "these reads happened, now flush them as one batch".
// ---------------------------------------------------------------------------
inline void trigger(Fn<void()> fn) {
    ReactiveNode sub;
    ReactiveNode* prev = detail::g_active_sub;

    struct Restore {
        ReactiveNode* p;
        ~Restore() { detail::g_active_sub = p; }
    } restore{prev};

    const bool outermost = (detail::g_batch_depth == 0);
    detail::g_active_sub = &sub;
    ++detail::g_batch_depth;

    fn();

    detail::g_active_sub = prev;
    sub.flags = Flags::None;
    Link* l = sub.deps;
    while (l) {
        ReactiveNode* dep = l->dep;
        l = detail::unlink(l, &sub);
        Link* subs = dep->subs;
        if (subs) {
            detail::propagate(subs, detail::g_run_depth != 0);
            detail::shallowPropagate(subs);
        }
    }
    --detail::g_batch_depth;
    if (outermost) flush_notify();
}

// ===========================================================================
// §1h: update_node dispatcher
// ===========================================================================
namespace detail {
inline bool update_node(ReactiveNode* node) {
    if (node->type_ == NodeType::Signal) {
        return static_cast<SignalBase*>(node)->update_fn_(static_cast<SignalBase*>(node));
    }
    if (node->type_ == NodeType::Computed) {
        return static_cast<ComputedBase*>(node)->update_fn_(static_cast<ComputedBase*>(node));
    }
    return false;
}
} // namespace detail

// ===========================================================================
// §1i: Public API
// ===========================================================================
inline void begin_batch() { ++detail::g_batch_depth; }
inline void end_batch() { if (!--detail::g_batch_depth) flush_notify(); }

inline void reset_reactive() {
    // Nodes may still be alive when the arena is freed in bulk. Drop their
    // link handles first, otherwise every one of them points into freed
    // memory (upstream has no such API because the GC owns the Links).
#if ALIEN_SIGNALS_NODE_REGISTRY
    for (ReactiveNode* n = detail::g_live_head; n != nullptr; n = n->reg_next_) {
        n->deps = nullptr;
        n->deps_tail = nullptr;
        n->subs = nullptr;
        n->subs_tail = nullptr;
        n->flags = Flags::None;
    }
#endif
    // Without the registry the caller must ensure no node is alive here;
    // reset_reactive() frees the arena, so any surviving handle would dangle.
    detail::g_arena.reset();
    detail::g_active_sub = nullptr;
    detail::g_cycle = 0;
    detail::g_run_depth = 0;
    detail::g_batch_depth = 0;
    detail::g_fx_queue.reset();
}

// ===========================================================================
// END OF REACTIVE CORE (§1)
// ===========================================================================

} // namespace alien_signals

#endif // ALIEN_SIGNALS_HXX
