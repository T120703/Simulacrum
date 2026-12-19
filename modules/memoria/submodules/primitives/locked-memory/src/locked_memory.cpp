#include "memoria/locked_memory/locked_buffer.hpp"
#include <atomic>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#if !defined(MAP_ANONYMOUS) && defined(MAP_ANON)
#define MAP_ANONYMOUS MAP_ANON
#endif
#endif

namespace simulacrum::memoria::mem {
void secure_zero(void* ptr, size_t len) noexcept {
    if (!ptr || !len) return;
#if defined(_WIN32)
    SecureZeroMemory(ptr, len);
#else
    volatile unsigned char* p = static_cast<volatile unsigned char*>(ptr);
    while (len--) *p++ = 0;
    std::atomic_signal_fence(std::memory_order_seq_cst);
#endif
}
size_t os_page_size() noexcept {
#if defined(_WIN32)
    SYSTEM_INFO info{}; GetSystemInfo(&info);
    return info.dwPageSize ? static_cast<size_t>(info.dwPageSize) : 4096;
#else
    const long n = ::sysconf(_SC_PAGESIZE);
    return n > 0 ? static_cast<size_t>(n) : 4096;
#endif
}
bool alloc_locked_region(size_t bytes, bool want_lock, bool strict_lock, void*& out, bool& is_locked) noexcept {
    out = nullptr; is_locked = false; if (!bytes) return false;
#if defined(_WIN32)
    void* p = VirtualAlloc(nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!p) return false;
    if (want_lock && VirtualLock(p, bytes)) is_locked = true;
    else if (want_lock && strict_lock) { VirtualFree(p, 0, MEM_RELEASE); return false; }
#else
    void* p = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return false;
#ifdef MADV_DONTDUMP
    (void)::madvise(p, bytes, MADV_DONTDUMP);
#endif
#ifdef MADV_DONTFORK
    (void)::madvise(p, bytes, MADV_DONTFORK);
#endif
    if (want_lock && ::mlock(p, bytes) == 0) is_locked = true;
    else if (want_lock && strict_lock) { (void)::munmap(p, bytes); return false; }
#endif
    out = p; return true;
}
void release_locked_region(void* ptr, size_t bytes, bool is_locked) noexcept {
    if (!ptr || !bytes) return;
    secure_zero(ptr, bytes);
#if defined(_WIN32)
    if (is_locked) (void)VirtualUnlock(ptr, bytes);
    (void)VirtualFree(ptr, 0, MEM_RELEASE);
#else
    if (is_locked) (void)::munlock(ptr, bytes);
    (void)::munmap(ptr, bytes);
#endif
}
} // namespace simulacrum::memoria::mem
