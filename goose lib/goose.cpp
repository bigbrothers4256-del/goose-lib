#include "goose.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <mutex>
#include <new>
#include <vector>

namespace goose {

namespace {

constexpr size_t DEFAULT_BLOCK_CAP = 4 * 1024 * 1024;

struct alignas(64) Block {
    void* raw_ptr = nullptr;
    Block* next = nullptr;
    size_t capacity = 0;
    size_t offset = 0;
};

static_assert(sizeof(Block) == 64, "Block header must be 64 bytes");

// Malloc-backed allocator so global_blocks never calls ::operator new/delete recursively.
template <typename T>
struct MallocAllocator {
    using value_type = T;

    MallocAllocator() noexcept = default;
    template <typename U>
    MallocAllocator(const MallocAllocator<U>&) noexcept {}

    T* allocate(size_t n) {
        if (n > SIZE_MAX / sizeof(T)) {
            throw std::bad_alloc();
        }
        void* p = std::malloc(n == 0 ? 1 : n * sizeof(T));
        if (!p) {
            throw std::bad_alloc();
        }
        return static_cast<T*>(p);
    }

    void deallocate(T* p, size_t) noexcept {
        std::free(p);
    }

    template <typename U>
    bool operator==(const MallocAllocator<U>&) const noexcept {
        return true;
    }

    template <typename U>
    bool operator!=(const MallocAllocator<U>&) const noexcept {
        return false;
    }
};

std::mutex registry_mtx;
std::vector<Block*, MallocAllocator<Block*>> global_blocks;

bool block_owns(const Block* b, uintptr_t addr) noexcept {
    const uintptr_t payload_start = reinterpret_cast<uintptr_t>(b) + sizeof(Block);
    const uintptr_t payload_end = payload_start + b->capacity;
    return addr >= payload_start && addr < payload_end;
}

Block* alloc_block(size_t min_bytes) {
    const size_t cap = std::max(DEFAULT_BLOCK_CAP, min_bytes);
    if (cap > SIZE_MAX - sizeof(Block) - 64) {
        return nullptr;
    }
    void* raw = std::malloc(sizeof(Block) + cap + 64);
    if (!raw) {
        return nullptr;
    }
    const uintptr_t addr = reinterpret_cast<uintptr_t>(raw);
    const uintptr_t aligned_addr = (addr + 63) & ~uintptr_t(63);
    Block* b = new (reinterpret_cast<void*>(aligned_addr)) Block{raw, nullptr, cap, 0};

    std::lock_guard<std::mutex> lock(registry_mtx);
    global_blocks.push_back(b);
    return b;
}

void free_block(Block* b) {
    if (!b) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(registry_mtx);
        auto it = std::find(global_blocks.begin(), global_blocks.end(), b);
        if (it != global_blocks.end()) {
            *it = global_blocks.back();
            global_blocks.pop_back();
        }
    }
    void* raw = b->raw_ptr;
    b->~Block();
    std::free(raw);
}

void free_chain(Block* b) {
    while (b != nullptr) {
        Block* next = b->next;
        free_block(b);
        b = next;
    }
}

void* raw_aligned_alloc(size_t size, size_t align) {
    const size_t effective_align = std::max(align, sizeof(void*));
    const size_t alloc_size = (size == 0) ? 1 : size;
    if (alloc_size > SIZE_MAX - effective_align - sizeof(void*)) {
        return nullptr;
    }
    void* raw = std::malloc(alloc_size + effective_align + sizeof(void*));
    if (!raw) {
        return nullptr;
    }
    const uintptr_t raw_addr = reinterpret_cast<uintptr_t>(raw);
    const uintptr_t aligned_addr =
        (raw_addr + sizeof(void*) + effective_align - 1) & ~(uintptr_t(effective_align) - 1);
    reinterpret_cast<void**>(aligned_addr)[-1] = raw;
    return reinterpret_cast<void*>(aligned_addr);
}

void raw_aligned_free(void* ptr) noexcept {
    if (!ptr) {
        return;
    }
    void* raw = reinterpret_cast<void**>(ptr)[-1];
    std::free(raw);
}

struct ArenaState {
    Block* head = nullptr;
    Block* current = nullptr;
    bool active = false;
    ~ArenaState();
};

ArenaState::~ArenaState() {
    active = false;
    free_chain(head);
    head = nullptr;
    current = nullptr;
}

thread_local ArenaState state;

bool is_active() noexcept {
    return state.active;
}

size_t padding_for_align(const Block* b, size_t align) noexcept {
    const uintptr_t payload_base = reinterpret_cast<uintptr_t>(b) + sizeof(Block);
    const uintptr_t cur_addr = payload_base + b->offset;
    const uintptr_t aligned_addr = (cur_addr + (align - 1)) & ~(uintptr_t(align) - 1);
    return static_cast<size_t>(aligned_addr - cur_addr);
}

void* arena_alloc(size_t bytes, size_t alignment = 64) {
    const size_t align = std::max(size_t(64), alignment);
    if (bytes > SIZE_MAX - align) {
        return nullptr;
    }
    const size_t aligned_bytes = (bytes == 0) ? align : ((bytes + align - 1) & ~(align - 1));
    const size_t min_block_bytes =
        (align > 64 && aligned_bytes <= SIZE_MAX - align) ? (aligned_bytes + align) : aligned_bytes;

    if (state.head == nullptr) {
        Block* b = alloc_block(min_block_bytes);
        if (!b) {
            return nullptr;
        }
        state.head = b;
        state.current = b;
    }

    size_t pad = padding_for_align(state.current, align);
    while (state.current->capacity - state.current->offset < pad + aligned_bytes) {
        if (state.current->next == nullptr) {
            Block* next_block = alloc_block(min_block_bytes);
            if (!next_block) {
                return nullptr;
            }
            state.current->next = next_block;
        }
        state.current = state.current->next;
        pad = padding_for_align(state.current, align);
    }

    const size_t alloc_offset = state.current->offset + pad;
    state.current->offset = alloc_offset + aligned_bytes;
    return reinterpret_cast<uint8_t*>(state.current) + sizeof(Block) + alloc_offset;
}

bool owns(void* ptr) {
    const uintptr_t addr = reinterpret_cast<uintptr_t>(ptr);
    for (const Block* b = state.head; b != nullptr; b = b->next) {
        if (block_owns(b, addr)) {
            return true;
        }
    }
    std::lock_guard<std::mutex> lock(registry_mtx);
    for (const Block* b : global_blocks) {
        if (block_owns(b, addr)) {
            return true;
        }
    }
    return false;
}

}  // namespace

void enable() {
    state.active = true;
}

void disable() {
    state.active = false;
    if (state.head != nullptr) {
        free_chain(state.head->next);
        state.head->next = nullptr;
        state.head->offset = 0;
        state.current = state.head;
    }
}

void reset() {
    for (Block* b = state.head; b != nullptr; b = b->next) {
#ifdef GOOSE_DEBUG
        std::memset(reinterpret_cast<uint8_t*>(b) + sizeof(Block), 0xDD, b->offset);
#endif
        b->offset = 0;
    }
    state.current = state.head;
}

size_t used() {
    size_t total = 0;
    for (const Block* b = state.head; b != nullptr; b = b->next) {
        total += b->offset;
    }
    return total;
}

void help() {
    std::cout << R"(
================================================================================
                              GOOSE LIB USAGE GUIDE
================================================================================

1. COMMANDS:
  - goose_on;   -> Enables Goose arena allocation for new / new[]
                   (4 MB blocks, 64-byte SIMD aligned).
  - reset();    -> Wipes all active Goose memory back to 0 bytes in nanoseconds
                   without freeing blocks to the OS.
  - goose_off;  -> Disables Goose, frees extra chained blocks back to the OS,
                   and resets Block 1 to 0 bytes.
  - used()      -> Returns current active bytes allocated in the thread's
                   Goose arena.
  - goose_help; -> Prints this usage guide.

2. STEP-BY-STEP HOW TO USE:
  - Step 1: Allocate permanent data (model weights, saved arrays) BEFORE
            goose_on;.
  - Step 2: Turn on goose_on; before your calculation loop.
  - Step 3: Allocate temporary number arrays (new float[...], new int[...]) or
            plain structs inside the loop.
  - Step 4: Put reset(); at the bottom of the loop to wipe temporary memory for
            the next round.
  - Step 5: Put goose_off; before return 0; and delete permanent memory
            allocated in Step 1.

3. WHAT NOT TO USE WITH GOOSE:
  - C++ containers: std::vector, std::string, std::list, std::map, std::set
    (reset() skips destructors and leaks/corrupts them).
  - OS resources: std::fstream (files), std::thread, std::mutex.
  - Complex classes with custom destructors (~Class()).
  - Permanent data that must survive after reset() or goose_off;.

4. WHERE NOT TO USE GOOSE:
  - if / else statements (they do not allocate heap memory).
  - for / while loops that do not call new.
  - Loops where allocated pointers are saved and read AFTER the loop finishes.
  - Functions called thousands of times in a row without a reset(); anywhere
    (will keep chaining 4 MB blocks until RAM runs out).

================================================================================
)";
}

}  // namespace goose

void* operator new(std::size_t size) {
    void* ptr = goose::is_active() ? goose::arena_alloc(size)
                                   : std::malloc(size == 0 ? 1 : size);
    if (!ptr) {
        throw std::bad_alloc();
    }
    return ptr;
}

void* operator new[](std::size_t size) {
    return ::operator new(size);
}

void* operator new(std::size_t size, std::align_val_t al) {
    const size_t align = static_cast<size_t>(al);
    void* ptr = goose::is_active() ? goose::arena_alloc(size, align)
                                   : goose::raw_aligned_alloc(size, align);
    if (!ptr) {
        throw std::bad_alloc();
    }
    return ptr;
}

void* operator new[](std::size_t size, std::align_val_t al) {
    return ::operator new(size, al);
}

void operator delete(void* ptr) noexcept {
    if (!ptr || goose::owns(ptr)) {
        return;
    }
    std::free(ptr);
}

void operator delete[](void* ptr) noexcept {
    ::operator delete(ptr);
}

void operator delete(void* ptr, std::size_t) noexcept {
    ::operator delete(ptr);
}

void operator delete[](void* ptr, std::size_t) noexcept {
    ::operator delete(ptr);
}

void operator delete(void* ptr, std::align_val_t) noexcept {
    if (!ptr || goose::owns(ptr)) {
        return;
    }
    goose::raw_aligned_free(ptr);
}

void operator delete[](void* ptr, std::align_val_t al) noexcept {
    ::operator delete(ptr, al);
}

void operator delete(void* ptr, std::size_t, std::align_val_t al) noexcept {
    ::operator delete(ptr, al);
}

void operator delete[](void* ptr, std::size_t, std::align_val_t al) noexcept {
    ::operator delete(ptr, al);
}
