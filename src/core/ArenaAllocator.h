#pragma once

#include <cstddef>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

namespace Hummingbird::Core {

class ArenaAllocator {
public:
    explicit ArenaAllocator(size_t bytes, size_t max_blocks = 0);
    ~ArenaAllocator();

    // Neither copyable nor movable. Every object in the arena is pointed at
    // from outside it, so a copy is a second set of blocks nobody points into,
    // and the declared destructor already suppresses the implicit move -- a
    // `std::move(arena)` silently compiled to that deep copy.
    ArenaAllocator(const ArenaAllocator&) = delete;
    ArenaAllocator& operator=(const ArenaAllocator&) = delete;

    // Allocate memory from the arena. Returns nullptr and marks failed on
    // out-of-budget, which includes a request no block could ever hold.
    void* allocate(size_t size, size_t alignment = alignof(std::max_align_t));

    // No deallocation of individual objects, only reset the whole arena
    void reset();
    bool failed() const { return m_failed; }

    // Observability for the document-lifecycle invariant (story 10.9.2). A
    // document's arena is reset when the document is torn down, so a browse
    // session must not grow it without bound — but "must not" was previously
    // unverifiable from outside, which is how a leak of this shape would have
    // been noticed only as memory growth on a long session. Cheap enough to keep
    // in release: two loops over a handful of blocks, called by tests.
    size_t block_count() const { return m_blocks.size(); }
    size_t bytes_in_use() const {
        size_t total = 0;
        for (const auto& block : m_blocks) {
            total += block.offset;
        }
        return total;
    }

private:
    struct Block {
        std::vector<char> buffer;
        size_t offset = 0;
    };

    // AddressSanitizer annotations. No-ops in a normal build; under ASan they
    // are what makes the arena's free space unreadable, so a pointer that
    // outlives a `reset` is reported instead of silently reading plausible
    // data. Without them a bump allocator is a sanitizer blind spot — the one
    // big vector stays live, so every stale pointer into it looks valid.
    static void poison_unused(Block& block);
    static void unpoison_all(Block& block);

    size_t m_default_block_size = 0;
    size_t m_max_blocks = 0;
    std::vector<Block> m_blocks;
    bool m_failed = false;
};

template <typename T>
struct ArenaDeleter {
    void operator()(T* ptr) const noexcept {
        if (ptr) {
            std::destroy_at(ptr);
        }
    }
};

template <typename T>
using ArenaPtr = std::unique_ptr<T, ArenaDeleter<T>>;

template <typename T, typename... Args>
T* arena_new(ArenaAllocator& arena, Args&&... args) {
    // Centralized placement-new for arena-backed objects; keep this the only site that constructs in arena memory.
    void* mem = arena.allocate(sizeof(T), alignof(T));
    if (!mem) {
        return nullptr;
    }
    return new (mem) T(std::forward<Args>(args)...);
}

template <typename T, typename... Args>
ArenaPtr<T> make_arena_ptr(ArenaAllocator& arena, Args&&... args) {
    return ArenaPtr<T>(arena_new<T>(arena, std::forward<Args>(args)...));
}

}  // namespace Hummingbird::Core
