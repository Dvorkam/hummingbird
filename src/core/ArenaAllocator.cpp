#include "core/ArenaAllocator.h"

#include <algorithm>
#include <limits>
#include <ostream>

#include "core/utils/Log.h"

// AddressSanitizer knows about malloc and free. It does NOT know about a bump
// allocator carved out of one `std::vector<char>`, so without these annotations
// every byte of a reset arena stays a perfectly valid read and a use-after-free
// through a stale DOM node is invisible — which was verified: reversing the
// teardown order in `DocumentPipeline::reset` left the whole suite green under
// ASan until this was added. Poisoning is what makes the sanitizer see the
// arena's own lifetime rather than the vector's (T-CI-ASAN-LEG-1).
#if defined(__SANITIZE_ADDRESS__)
#define HB_ARENA_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define HB_ARENA_ASAN 1
#endif
#endif

#ifdef HB_ARENA_ASAN
extern "C" void __asan_poison_memory_region(void const volatile* addr, size_t size);
extern "C" void __asan_unpoison_memory_region(void const volatile* addr, size_t size);
#define HB_ARENA_POISON(addr, size) __asan_poison_memory_region((addr), (size))
#define HB_ARENA_UNPOISON(addr, size) __asan_unpoison_memory_region((addr), (size))
#else
#define HB_ARENA_POISON(addr, size) ((void)(addr), (void)(size))
#define HB_ARENA_UNPOISON(addr, size) ((void)(addr), (void)(size))
#endif

namespace {
size_t align_up(size_t value, size_t alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

size_t padding_for_alignment(const std::vector<char>& buffer, size_t offset, size_t alignment) {
    size_t current = reinterpret_cast<size_t>(buffer.data() + offset);
    size_t aligned = align_up(current, alignment);
    return aligned - current;
}

size_t required_capacity(size_t size, size_t alignment) {
    return size + alignment;
}

// Written as subtractions so that no term can wrap: `offset + padding + size`
// overflows for a large enough `size` and then compares as small.
bool fits(size_t free_bytes, size_t padding, size_t size) {
    return padding <= free_bytes && size <= free_bytes - padding;
}

}  // namespace

namespace Hummingbird::Core {

ArenaAllocator::ArenaAllocator(size_t bytes, size_t max_blocks)
    : m_default_block_size(bytes), m_max_blocks(max_blocks) {
    m_blocks.push_back(Block{std::vector<char>(bytes), 0});
    poison_unused(m_blocks.back());
}

ArenaAllocator::~ArenaAllocator() {
    // The blocks free themselves, but their memory must be handed back to the
    // allocator UNpoisoned — the next owner of those pages has nothing to do
    // with this arena, and a stale poison there is a false report waiting to
    // happen somewhere unrelated.
    for (auto& block : m_blocks) {
        unpoison_all(block);
    }
}

// Marks everything a block has not handed out as unreadable, so a pointer into
// the arena's free space — including one that was live before a `reset` — is a
// sanitizer error rather than a plausible-looking value.
void ArenaAllocator::poison_unused(Block& block) {
    if (block.buffer.empty()) {
        return;
    }
    HB_ARENA_POISON(block.buffer.data() + block.offset, block.buffer.size() - block.offset);
}

void ArenaAllocator::unpoison_all(Block& block) {
    if (block.buffer.empty()) {
        return;
    }
    HB_ARENA_UNPOISON(block.buffer.data(), block.buffer.size());
}

void* ArenaAllocator::allocate(size_t size, size_t alignment) {
    if (m_failed) {
        return nullptr;
    }
    if (m_blocks.empty()) {
        m_blocks.push_back(Block{std::vector<char>(m_default_block_size), 0});
    }

    // A size near SIZE_MAX would wrap both the fit test and the new block's
    // capacity below, "fitting" into a small block and writing past it.
    if (size > std::numeric_limits<size_t>::max() - alignment) {
        HB_LOG_ERROR("[arena] impossible request: size=" << size << " align=" << alignment);
        m_failed = true;
        return nullptr;
    }

    Block* block = &m_blocks.back();
    size_t padding = padding_for_alignment(block->buffer, block->offset, alignment);
    if (!fits(block->buffer.size() - block->offset, padding, size)) {
        if (m_max_blocks > 0 && m_blocks.size() >= m_max_blocks) {
            HB_LOG_ERROR("[arena] budget exceeded: request=" << size << " align=" << alignment << " blocks="
                                                             << m_blocks.size() << " max_blocks=" << m_max_blocks);
            m_failed = true;
            return nullptr;
        }
        const size_t new_size = std::max(m_default_block_size, required_capacity(size, alignment));
        HB_LOG_DEBUG("[arena] growing: request=" << size << " align=" << alignment << " new_block=" << new_size);
        m_blocks.push_back(Block{std::vector<char>(new_size), 0});
        block = &m_blocks.back();
        poison_unused(*block);
        padding = padding_for_alignment(block->buffer, block->offset, alignment);
    }

    block->offset += padding;
    // Pointer arithmetic, not `buffer[offset]`: a zero-byte request into a full
    // block legitimately sits at one past the end, which operator[] may not name.
    void* ptr = block->buffer.data() + block->offset;
    // Hand out exactly what was asked for, including the alignment padding
    // ahead of it: the caller is about to construct an object there.
    HB_ARENA_UNPOISON(block->buffer.data() + block->offset - padding, padding + size);
    block->offset += size;
    return ptr;
}

void ArenaAllocator::reset() {
    m_failed = false;
    if (m_blocks.empty()) {
        return;
    }
    if (m_blocks.size() > 1) {
        // Blocks about to be dropped, and a buffer about to be resized, are
        // handed back to the allocator clean — see the destructor.
        for (auto& block : m_blocks) {
            unpoison_all(block);
        }
        m_blocks.resize(1);
        m_blocks[0].buffer.resize(m_default_block_size);
    }
    m_blocks[0].offset = 0;
    // The whole block is free again. Anything still pointing into it is a
    // dangling pointer, and from here a sanitizer build says so.
    poison_unused(m_blocks[0]);
}

}  // namespace Hummingbird::Core
