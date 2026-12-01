// Replaces global operator new/delete so tests can prove that process() does not allocate.

#include "TestUtil.h"

#include <atomic>
#include <cstdlib>
#include <new>

namespace {
std::atomic<long> g_allocs { 0 };
std::atomic<int> g_armed { 0 };

void* allocate (std::size_t size)
{
    if (g_armed.load (std::memory_order_relaxed) > 0)
        g_allocs.fetch_add (1, std::memory_order_relaxed);
    if (void* p = std::malloc (size ? size : 1))
        return p;
    throw std::bad_alloc();
}

void* allocateAligned (std::size_t size, std::size_t align)
{
    if (g_armed.load (std::memory_order_relaxed) > 0)
        g_allocs.fetch_add (1, std::memory_order_relaxed);
    void* p = nullptr;
    if (align < sizeof (void*)) align = sizeof (void*);
    if (posix_memalign (&p, align, size ? size : 1) != 0)
        throw std::bad_alloc();
    return p;
}
} // namespace

void* operator new (std::size_t size) { return allocate (size); }
void* operator new[] (std::size_t size) { return allocate (size); }
void* operator new (std::size_t size, std::align_val_t al) { return allocateAligned (size, static_cast<std::size_t> (al)); }
void* operator new[] (std::size_t size, std::align_val_t al) { return allocateAligned (size, static_cast<std::size_t> (al)); }
void operator delete (void* p) noexcept { std::free (p); }
void operator delete[] (void* p) noexcept { std::free (p); }
void operator delete (void* p, std::size_t) noexcept { std::free (p); }
void operator delete[] (void* p, std::size_t) noexcept { std::free (p); }
void operator delete (void* p, std::align_val_t) noexcept { std::free (p); }
void operator delete[] (void* p, std::align_val_t) noexcept { std::free (p); }
void operator delete (void* p, std::size_t, std::align_val_t) noexcept { std::free (p); }
void operator delete[] (void* p, std::size_t, std::align_val_t) noexcept { std::free (p); }

namespace testutil {
AllocGuard::AllocGuard() : start_ (g_allocs.load()) { g_armed.fetch_add (1); }
AllocGuard::~AllocGuard() { g_armed.fetch_sub (1); }
long AllocGuard::count() const { return g_allocs.load() - start_; }
} // namespace testutil
