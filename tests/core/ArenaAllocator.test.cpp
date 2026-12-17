#include "core/ArenaAllocator.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <type_traits>

TEST(ArenaAllocatorTest, SimpleAllocation) {
    Hummingbird::Core::ArenaAllocator allocator(1024);
    void* ptr = allocator.allocate(100);
    ASSERT_NE(ptr, nullptr);
}

TEST(ArenaAllocatorTest, AllocatesAcrossBlocks) {
    Hummingbird::Core::ArenaAllocator allocator(100);
    allocator.allocate(50);
    void* ptr = allocator.allocate(60);
    ASSERT_NE(ptr, nullptr);
}

TEST(ArenaAllocatorTest, HonorsMaxBlocks) {
    Hummingbird::Core::ArenaAllocator allocator(64, 2);
    allocator.allocate(64);
    allocator.allocate(64);
    void* ptr = allocator.allocate(64);
    EXPECT_EQ(ptr, nullptr);
    EXPECT_TRUE(allocator.failed());
}

TEST(ArenaAllocatorTest, Reset) {
    Hummingbird::Core::ArenaAllocator allocator(100);
    void* ptr1 = allocator.allocate(50);
    ASSERT_NE(ptr1, nullptr);

    allocator.reset();

    void* ptr2 = allocator.allocate(70);
    ASSERT_NE(ptr2, nullptr);
    // After reset, we should be able to allocate more than the remaining space before reset
}

TEST(ArenaAllocatorTest, ZeroAllocation) {
    Hummingbird::Core::ArenaAllocator allocator(1024);
    void* ptr = allocator.allocate(0);
    ASSERT_NE(ptr, nullptr);  // Allocating 0 bytes should still return a valid pointer
}

TEST(ArenaAllocatorTest, RespectsAlignment) {
    Hummingbird::Core::ArenaAllocator allocator(1024);
    void* ptr = allocator.allocate(8, 16);
    ASSERT_NE(ptr, nullptr);
    EXPECT_EQ(reinterpret_cast<size_t>(ptr) % 16u, 0u);
}

// Every arena object is pointed at from outside the arena, so a copy is a
// second set of blocks nothing points into. The declared destructor also
// suppressed the implicit move, so `std::move(arena)` compiled to that copy.
static_assert(!std::is_copy_constructible_v<Hummingbird::Core::ArenaAllocator>);
static_assert(!std::is_copy_assignable_v<Hummingbird::Core::ArenaAllocator>);
static_assert(!std::is_move_constructible_v<Hummingbird::Core::ArenaAllocator>);

// A size near SIZE_MAX wrapped `offset + padding + size` and the new block's
// `size + alignment`, so the request "fit" a default-sized block and the arena
// handed out a pointer with SIZE_MAX bytes promised behind it.
TEST(ArenaAllocatorTest, ImpossibleRequestFailsInsteadOfWrapping) {
    Hummingbird::Core::ArenaAllocator allocator(1024);
    EXPECT_EQ(allocator.allocate(std::numeric_limits<size_t>::max()), nullptr);
    EXPECT_TRUE(allocator.failed());
    EXPECT_EQ(allocator.bytes_in_use(), 0u);
}

TEST(ArenaAllocatorTest, ZeroByteRequestIntoAFullBlockStaysInBounds) {
    Hummingbird::Core::ArenaAllocator allocator(16, 1);
    char* first = static_cast<char*>(allocator.allocate(16, 1));
    ASSERT_NE(first, nullptr);
    void* empty = allocator.allocate(0, 1);
    EXPECT_EQ(empty, first + 16);
    EXPECT_FALSE(allocator.failed());
}
