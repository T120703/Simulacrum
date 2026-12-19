#pragma once
#include <cstddef>
#include <cstring>
#include <limits>
#include <type_traits>
#include <utility>
#include <vector>

namespace simulacrum::memoria::mem {
void secure_zero(void* ptr, size_t len) noexcept;
size_t os_page_size() noexcept;
bool alloc_locked_region(size_t bytes, bool want_lock, bool strict_lock, void*& out_ptr, bool& out_locked) noexcept;
void release_locked_region(void* ptr, size_t bytes, bool is_locked) noexcept;

template <typename T>
class LockedBuffer {
    static_assert(std::is_trivially_copyable_v<T>, "LockedBuffer requires trivially copyable elements");
public:
    LockedBuffer() = default;
    ~LockedBuffer() { clear(); }
    LockedBuffer(const LockedBuffer&) = delete;
    LockedBuffer& operator=(const LockedBuffer&) = delete;
    LockedBuffer(LockedBuffer&& other) noexcept { move_from(other); }
    LockedBuffer& operator=(LockedBuffer&& other) noexcept {
        if (this != &other) { clear(); move_from(other); }
        return *this;
    }
    void configure(bool use_mmap, bool want_lock, bool strict_lock) noexcept {
        clear(); use_mmap_ = use_mmap; want_lock_ = want_lock; strict_lock_ = strict_lock;
    }
    bool resize(size_t count) {
        if (!use_mmap_) {
            if (count > std::numeric_limits<size_t>::max() / sizeof(T)) return false;
            if (count < heap_.size()) secure_zero(heap_.data() + count, (heap_.size() - count) * sizeof(T));
            try { heap_.resize(count); return true; } catch (...) { return false; }
        }
        if (count == 0) {
            if (mmap_ptr_ && size_) secure_zero(mmap_ptr_, size_ * sizeof(T));
            size_ = 0; return true;
        }
        if (count > std::numeric_limits<size_t>::max() / sizeof(T)) return false;
        const size_t bytes = count * sizeof(T);
        if (mmap_ptr_ && bytes <= capacity_bytes_) {
            if (count < size_) secure_zero(static_cast<unsigned char*>(mmap_ptr_) + bytes, (size_ - count) * sizeof(T));
            else if (count > size_) std::memset(static_cast<unsigned char*>(mmap_ptr_) + size_ * sizeof(T), 0, (count - size_) * sizeof(T));
            size_ = count; return true;
        }
        const size_t page = os_page_size();
        if (bytes > std::numeric_limits<size_t>::max() - (page - 1)) return false;
        const size_t cap = ((bytes + page - 1) / page) * page;
        void* next = nullptr; bool locked = false;
        if (!alloc_locked_region(cap, want_lock_, strict_lock_, next, locked)) return false;
        if (mmap_ptr_ && size_) std::memcpy(next, mmap_ptr_, size_ * sizeof(T));
        release_mmap(); mmap_ptr_ = next; capacity_bytes_ = cap; size_ = count; locked_ = locked;
        return true;
    }
    bool probe_lock_page() noexcept {
        if (!use_mmap_) return true;
        if (mmap_ptr_) return !want_lock_ || locked_ || !strict_lock_;
        void* ptr = nullptr; bool locked = false;
        if (!alloc_locked_region(os_page_size(), want_lock_, strict_lock_, ptr, locked)) return false;
        mmap_ptr_ = ptr; capacity_bytes_ = os_page_size(); locked_ = locked; return true;
    }
    void clear() noexcept {
        if (!heap_.empty()) secure_zero(heap_.data(), heap_.size() * sizeof(T));
        std::vector<T>().swap(heap_);
        release_mmap();
    }
    T* data() noexcept { return use_mmap_ ? static_cast<T*>(mmap_ptr_) : heap_.data(); }
    const T* data() const noexcept { return use_mmap_ ? static_cast<const T*>(mmap_ptr_) : heap_.data(); }
    T& operator[](size_t i) noexcept { return data()[i]; }
    const T& operator[](size_t i) const noexcept { return data()[i]; }
    size_t size() const noexcept { return use_mmap_ ? size_ : heap_.size(); }
    bool empty() const noexcept { return size() == 0; }
    bool uses_mmap() const noexcept { return use_mmap_; }
    bool is_locked() const noexcept { return use_mmap_ && mmap_ptr_ && locked_; }
    size_t capacity_bytes() const noexcept { return use_mmap_ ? capacity_bytes_ : heap_.capacity() * sizeof(T); }
    size_t locked_bytes() const noexcept { return is_locked() ? capacity_bytes_ : 0; }
private:
    bool use_mmap_ = false, want_lock_ = false, strict_lock_ = true;
    void* mmap_ptr_ = nullptr; size_t capacity_bytes_ = 0, size_ = 0; bool locked_ = false;
    std::vector<T> heap_;
    void release_mmap() noexcept {
        if (!mmap_ptr_) return;
        release_locked_region(mmap_ptr_, capacity_bytes_, locked_);
        mmap_ptr_ = nullptr; capacity_bytes_ = 0; size_ = 0; locked_ = false;
    }
    void move_from(LockedBuffer& other) noexcept {
        use_mmap_ = other.use_mmap_; want_lock_ = other.want_lock_; strict_lock_ = other.strict_lock_;
        mmap_ptr_ = other.mmap_ptr_; capacity_bytes_ = other.capacity_bytes_; size_ = other.size_; locked_ = other.locked_;
        heap_ = std::move(other.heap_);
        other.mmap_ptr_ = nullptr; other.capacity_bytes_ = 0; other.size_ = 0; other.locked_ = false;
    }
};
} // namespace simulacrum::memoria::mem
