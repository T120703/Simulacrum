#include "memoria/locked_memory/locked_buffer.hpp"
#include <cstdint>
#include <functional>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>
using namespace simulacrum::memoria::mem;
namespace {
void require(bool ok, const char* msg) { if (!ok) throw std::runtime_error(msg); }
void test_zero_page() {
    const size_t p = os_page_size(); require(p >= 4096 && (p & (p - 1)) == 0, "page size");
    std::vector<uint8_t> bytes(64, 0xAB); secure_zero(bytes.data(), bytes.size());
    for (auto b : bytes) require(b == 0, "secure zero");
}
void test_heap_resize() {
    LockedBuffer<uint32_t> b; b.configure(false, false, false); require(b.resize(16), "heap grow");
    for (size_t i=0; i<16; ++i) b[i] = static_cast<uint32_t>(i+1);
    require(b.resize(4) && b.size() == 4 && b[3] == 4, "heap shrink");
    require(b.resize(32) && b[0] == 1 && b[3] == 4, "heap regrow");
    b.clear(); require(b.empty() && b.locked_bytes() == 0, "heap clear");
}
void test_mmap_resize_move() {
    const size_t page = os_page_size(); LockedBuffer<uint8_t> b; b.configure(true, false, false);
    require(b.resize(64) && b.capacity_bytes() >= page, "mmap alloc");
    for (size_t i=0; i<64; ++i) b[i] = 0x55;
    const size_t big = page*3 + 17; require(b.resize(big), "mmap grow");
    for (size_t i=0; i<64; ++i) require(b[i] == 0x55, "mmap preserves bytes");
    auto* raw = b.data(); require(b.resize(32), "mmap shrink");
    for (size_t i=32; i<64; ++i) require(raw[i] == 0, "shrunk tail zeroed");
    LockedBuffer<uint8_t> moved(std::move(b)); require(b.empty() && b.data() == nullptr, "move source reset");
    require(moved.size() == 32 && moved[0] == 0x55, "move constructor");
    LockedBuffer<uint8_t> assigned; assigned = std::move(moved);
    require(moved.empty() && assigned.size() == 32 && assigned[0] == 0x55, "move assignment");
    require(!assigned.resize(std::numeric_limits<size_t>::max()) && assigned.size() == 32, "overflow rejected safely");
}
void test_lock_modes() {
    LockedBuffer<float> fallback; fallback.configure(true, true, false);
    require(fallback.probe_lock_page() && fallback.resize(256), "non-strict lock fallback");
    LockedBuffer<float> strict; strict.configure(true, true, true);
    if (strict.probe_lock_page()) require(strict.is_locked() && strict.resize(128), "strict locked allocation");
    else require(!strict.is_locked() && strict.data() == nullptr, "strict failure leaves no allocation");
}
}
int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"secure zero and page size", test_zero_page}, {"heap resize and clear", test_heap_resize},
        {"mmap resize, zeroization and move", test_mmap_resize_move}, {"mlock strict/fallback", test_lock_modes}};
    int failed=0; for (const auto& t : tests) { try { t.second(); std::cout << "[PASS] " << t.first << '\n'; }
        catch (const std::exception& e) { ++failed; std::cerr << "[FAIL] " << t.first << ": " << e.what() << '\n'; } }
    std::cout << tests.size()-failed << " PASS, " << failed << " FAIL\n"; return failed ? 1 : 0;
}
