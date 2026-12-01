#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <type_traits>
#include <utility>
#include <vector>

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

namespace simulacrum::rag::detail {

inline void secure_zero(void* ptr, size_t len) noexcept {
    if (!ptr || len == 0) return;
#if defined(_WIN32)
    SecureZeroMemory(ptr, len);
#else
    volatile unsigned char* p = static_cast<volatile unsigned char*>(ptr);
    while (len--) {
        *p++ = 0;
    }
    std::atomic_signal_fence(std::memory_order_seq_cst);
#endif
}

inline size_t os_page_size() noexcept {
#if defined(_WIN32)
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    return si.dwPageSize > 0 ? static_cast<size_t>(si.dwPageSize) : 4096;
#else
    const long ps = ::sysconf(_SC_PAGESIZE);
    return ps > 0 ? static_cast<size_t>(ps) : 4096;
#endif
}

template <typename T>
class LockedBuffer {
    static_assert(std::is_trivially_copyable_v<T>, "LockedBuffer requires trivially copyable type");

public:
    LockedBuffer() = default;
    ~LockedBuffer() { clear(); }

    LockedBuffer(const LockedBuffer&) = delete;
    LockedBuffer& operator=(const LockedBuffer&) = delete;

    LockedBuffer(LockedBuffer&& other) noexcept {
        move_from(other);
    }

    LockedBuffer& operator=(LockedBuffer&& other) noexcept {
        if (this != &other) {
            clear();
            move_from(other);
        }
        return *this;
    }

    void configure(bool use_mmap, bool want_lock, bool strict_lock) {
        clear();
        use_mmap_    = use_mmap;
        want_lock_   = want_lock;
        strict_lock_ = strict_lock;
    }

    bool resize(size_t new_count) {
        if (!use_mmap_) {
            heap_vec_.resize(new_count);
            return true;
        }

        if (new_count == 0) {
            if (mmap_ptr_ && size_ > 0) {
                secure_zero(mmap_ptr_, size_ * sizeof(T));
            }
            size_ = 0;
            return true;
        }

        if (new_count > std::numeric_limits<size_t>::max() / sizeof(T)) {
            return false;
        }
        const size_t needed_bytes = new_count * sizeof(T);

        if (mmap_ptr_ && needed_bytes <= mmap_cap_bytes_) {
            if (new_count < size_) {
                secure_zero(static_cast<char*>(mmap_ptr_) + needed_bytes,
                            (size_ - new_count) * sizeof(T));
            } else if (new_count > size_) {
                std::memset(static_cast<char*>(mmap_ptr_) + (size_ * sizeof(T)),
                            0,
                            (new_count - size_) * sizeof(T));
            }
            size_ = new_count;
            return true;
        }

        const size_t page = os_page_size();
        if (needed_bytes > std::numeric_limits<size_t>::max() - (page - 1)) {
            return false;
        }
        const size_t new_cap_bytes = ((needed_bytes + page - 1) / page) * page;

        void* new_ptr = nullptr;
        bool new_locked = false;
        if (!alloc_region(new_cap_bytes, new_ptr, new_locked)) {
            return false;
        }

        if (mmap_ptr_ && size_ > 0) {
            std::memcpy(new_ptr, mmap_ptr_, size_ * sizeof(T));
        }

        release_mmap_region();

        mmap_ptr_       = new_ptr;
        mmap_cap_bytes_ = new_cap_bytes;
        size_           = new_count;
        is_locked_      = new_locked;
        return true;
    }

    bool probe_lock_page() {
        if (!use_mmap_) return true;
        if (mmap_ptr_) return !want_lock_ || is_locked_ || !strict_lock_;
        const size_t page = os_page_size();
        void* ptr = nullptr;
        bool locked = false;
        if (!alloc_region(page, ptr, locked)) {
            return false;
        }
        mmap_ptr_       = ptr;
        mmap_cap_bytes_ = page;
        size_           = 0;
        is_locked_      = locked;
        return true;
    }

    void clear() noexcept {
        heap_vec_.clear();
        heap_vec_.shrink_to_fit();
        release_mmap_region();
    }

    T*       data() noexcept { return use_mmap_ ? static_cast<T*>(mmap_ptr_) : heap_vec_.data(); }
    const T* data() const noexcept { return use_mmap_ ? static_cast<const T*>(mmap_ptr_) : heap_vec_.data(); }

    T&       operator[](size_t idx) noexcept { return data()[idx]; }
    const T& operator[](size_t idx) const noexcept { return data()[idx]; }

    size_t size() const noexcept { return use_mmap_ ? size_ : heap_vec_.size(); }
    bool   empty() const noexcept { return size() == 0; }
    bool   uses_mmap() const noexcept { return use_mmap_; }
    bool   is_locked() const noexcept { return use_mmap_ && mmap_ptr_ != nullptr && is_locked_; }

    size_t capacity_bytes() const noexcept {
        return use_mmap_ ? mmap_cap_bytes_ : (heap_vec_.capacity() * sizeof(T));
    }

private:
    bool           use_mmap_       = false;
    bool           want_lock_      = false;
    bool           strict_lock_    = true;
    void*          mmap_ptr_       = nullptr;
    size_t         mmap_cap_bytes_ = 0;
    size_t         size_           = 0;
    bool           is_locked_      = false;
    std::vector<T> heap_vec_;

    bool alloc_region(size_t bytes, void*& out_ptr, bool& out_locked) const noexcept {
        out_ptr = nullptr;
        out_locked = false;

#if defined(_WIN32)
        void* p = VirtualAlloc(nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!p) return false;
        if (want_lock_) {
            if (VirtualLock(p, bytes)) {
                out_locked = true;
            } else if (strict_lock_) {
                VirtualFree(p, 0, MEM_RELEASE);
                return false;
            }
        }
        out_ptr = p;
        return true;
#else
        void* p = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) return false;

#if defined(MADV_DONTDUMP)
        (void)::madvise(p, bytes, MADV_DONTDUMP);
#endif
#if defined(MADV_DONTFORK)
        (void)::madvise(p, bytes, MADV_DONTFORK);
#endif

        if (want_lock_) {
            if (::mlock(p, bytes) == 0) {
                out_locked = true;
            } else if (strict_lock_) {
                ::munmap(p, bytes);
                return false;
            }
        }
        out_ptr = p;
        return true;
#endif
    }

    void release_mmap_region() noexcept {
        if (!mmap_ptr_) return;
        secure_zero(mmap_ptr_, mmap_cap_bytes_);
#if defined(_WIN32)
        if (is_locked_) VirtualUnlock(mmap_ptr_, mmap_cap_bytes_);
        VirtualFree(mmap_ptr_, 0, MEM_RELEASE);
#else
        if (is_locked_) (void)::munlock(mmap_ptr_, mmap_cap_bytes_);
        (void)::munmap(mmap_ptr_, mmap_cap_bytes_);
#endif
        mmap_ptr_       = nullptr;
        mmap_cap_bytes_ = 0;
        size_           = 0;
        is_locked_      = false;
    }

    void move_from(LockedBuffer& other) noexcept {
        use_mmap_       = other.use_mmap_;
        want_lock_      = other.want_lock_;
        strict_lock_    = other.strict_lock_;
        mmap_ptr_       = other.mmap_ptr_;
        mmap_cap_bytes_ = other.mmap_cap_bytes_;
        size_           = other.size_;
        is_locked_      = other.is_locked_;
        heap_vec_       = std::move(other.heap_vec_);

        other.mmap_ptr_       = nullptr;
        other.mmap_cap_bytes_ = 0;
        other.size_           = 0;
        other.is_locked_      = false;
    }
};

} // namespace simulacrum::rag::detail
