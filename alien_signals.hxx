// ============================================================================
// alien_signals.hxx — C++20 Signal-Based Reactive Core (header-only)
// Port of Vue 3.5 ReactiveNode + Link Bidirectional Graph (semaphore/signal model)
// Uses ONLY standard C++. No RTTI, No Exceptions, No Multiple Inheritance.
// ============================================================================

#ifndef ALIEN_SIGNALS_HXX
#define ALIEN_SIGNALS_HXX

#include <cstdint>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <type_traits>
#include <new>
#include <utility>
#include <string_view>

namespace alien_signals {

// Forward declaration — both structs reference each other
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
struct ReactiveNode {
    Link*     deps      = nullptr;
    Link*     deps_tail = nullptr;
    Link*     subs      = nullptr;
    Link*     subs_tail = nullptr;
    Flags     flags     = Flags::None;
    NodeType  type_     = NodeType::None;

    virtual ~ReactiveNode() = default;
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
inline Link* unlink(Link* l, ReactiveNode* sub) {
    ReactiveNode* s = sub ? sub : l->sub;
    ReactiveNode* d = l->dep;

    if (l->next_dep) l->next_dep->prev_dep = l->prev_dep;
    else s->deps_tail = l->prev_dep;
    if (l->prev_dep) l->prev_dep->next_dep = l->next_dep;
    else s->deps = l->next_dep;

    if (l->next_sub) l->next_sub->prev_sub = l->prev_sub;
    else d->subs_tail = l->prev_sub;
    if (l->prev_sub) l->prev_sub->next_sub = l->next_sub;
    else d->subs = l->next_sub;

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

        if ((sub->flags & Flags::Watching) != Flags::None) {
            enqueue_notify(sub);
        }

        if ((sub->flags & Flags::Mutable) != Flags::None) {
            Link* ss = sub->subs;
            if (ss != nullptr) {
                next = ss->next_sub;
                if (next) stack = alloc_stack(next, stack);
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

        return dirty && (sub->flags & Flags::Dirty) != Flags::None;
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

    T& operator()() {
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

    T& value() { return operator()(); }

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
    static bool update_thunk(ComputedBase* base) {
        return static_cast<Computed*>(base)->recompute();
    }

public:
    explicit Computed(Fn<T(const T&)> getter) : getter_(std::move(getter)) {
        flags = Flags::None;
        update_fn_ = &update_thunk;
        type_ = NodeType::Computed;
    }

    T& operator()() {
        Flags f = flags;
        if ((f & Flags::Dirty) != Flags::None) [[unlikely]] {
            if (recompute()) {
                Link* ss = this->subs;
                if (ss) [[unlikely]] detail::shallowPropagate(ss);
            }
        } else if (f == Flags::None) [[unlikely]] {   // first read
            this->flags = Flags::Mutable | Flags::RecursedChk;
            ReactiveNode* prev = detail::g_active_sub;
            detail::g_active_sub = this;
            ++detail::g_cycle;
            val_ = getter_(val_);
            detail::g_active_sub = prev;
            this->flags = static_cast<Flags>(
                static_cast<uint8_t>(this->flags) & flags_not(Flags::RecursedChk));
        }
        ReactiveNode* sub = detail::g_active_sub;
        if (sub) detail::link(this, sub, detail::g_cycle);
        return val_;
    }

private:
    Fn<T(const T&)> getter_;
    T       val_;

    bool recompute() {
        Link* l = this->deps_tail;
        while (l) {
            Link* p = l->prev_dep;
            ReactiveNode* d = l->dep;
            if (d->type_ == NodeType::Signal) { l = p; continue; }
            detail::unlink(l, this);
            l = p;
        }
        this->deps_tail = nullptr;
        T old = std::move(val_);
        this->flags = Flags::Mutable | Flags::RecursedChk;
        ReactiveNode* prev = detail::g_active_sub;
        detail::g_active_sub = this;
        ++detail::g_cycle;
        val_ = getter_(val_);
        detail::g_active_sub = prev;
        this->flags = static_cast<Flags>(
            static_cast<uint8_t>(this->flags) & flags_not(Flags::RecursedChk));
        detail::purgeDeps(this);
        return old != val_;
    }

    Computed(const Computed&) = delete;
    Computed& operator=(const Computed&) = delete;
};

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
    using FnT = Fn<void()>;

    static void run_thunk(EffectBase* base) {
        static_cast<Effect*>(base)->run_impl();
    }
    static void dispose_thunk(EffectBase* base) {
        static_cast<Effect*>(base)->dispose_impl();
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
        if (cleanup_) cleanup_();
        fn_();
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
            detail::unlink(l, this);
            l = p;
        }
        this->deps_tail = nullptr;

        if (cleanup_) {
            cleanup_();
            if (flags == Flags::None) return;
        }

        flags = Flags::Watching | Flags::RecursedChk;
        ReactiveNode* prev = detail::g_active_sub;
        detail::g_active_sub = this;
        ++detail::g_cycle;
        ++detail::g_run_depth;
        if (cleanup_) cleanup_();
        fn_();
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
        if (this->subs) detail::unlink(this->subs, this);
        flags = Flags::None;
        if (cleanup_) { cleanup_(); cleanup_.reset(); }
    }

private:
    FnT fn_;
    Fn<void()> cleanup_;
    bool disposed_ = false;
};

template<typename F>
[[nodiscard]] Fn<void()> make_effect(F&& fn) {
    auto* eff = new Effect<F>(std::forward<F>(fn));
    return Fn<void()>([eff]() {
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
        flags = Flags::None;
        detail::dispose_all_deps(this);
        if (this->subs) detail::unlink(this->subs, this);
    }
};

template<typename F>
[[nodiscard]] Fn<void()> make_effect_scope(F&& fn) {
    auto* scope = new EffectScope(std::forward<F>(fn));
    return Fn<void()>([scope]() {
        scope->dispose();
        delete scope;
    });
}

// ===========================================================================
// §1e: Flush implementation
// ===========================================================================
// Exceptions are optional: with -fno-exceptions the queue is not reset on an
// unexpected throw (there is none — no throwing code is reachable), keeping
// the header buildable under the project's "No Exceptions" constraint.
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
inline void flush_notify() {
    try {
        while (detail::g_fx_queue.size() > 0) {
            ReactiveNode* e = detail::g_fx_queue.pop();
            if (e->type_ == NodeType::Effect) [[likely]] {
                static_cast<EffectBase*>(e)->run_fn_(static_cast<EffectBase*>(e));
            }
        }
    } catch (...) {
        detail::g_fx_queue.reset();
        throw;
    }
}
#else
inline void flush_notify() {
    while (detail::g_fx_queue.size() > 0) {
        ReactiveNode* e = detail::g_fx_queue.pop();
        if (e->type_ == NodeType::Effect) [[likely]] {
            static_cast<EffectBase*>(e)->run_fn_(static_cast<EffectBase*>(e));
        }
    }
}
#endif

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
