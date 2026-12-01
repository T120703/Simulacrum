#pragma once
#include <string>
#include <vector>
#include <sstream>
#include <streambuf>
#include <iostream>

namespace llamaseed {

// RAII guard untuk capture std::cout dan std::cerr selama scope tertentu.
// Mengganti stream buffer sementara, mengembalikannya saat destructor dipanggil.
// 
// Catatan: Hanya menangkap output via std::cout/std::cerr (C++ streams).
// Output via printf() atau write() langsung ke fd tidak tertangkap.
// Ini cukup untuk kode runtime LlamaSeed yang pakai std::cout/cerr.
class LogCapture {
public:
    LogCapture();
    ~LogCapture();
    
    LogCapture(const LogCapture&) = delete;
    LogCapture& operator=(const LogCapture&) = delete;
    
    // Ambil semua output yang tertangkap sebagai satu string
    std::string get_captured() const;
    
    // Ambil output yang tertangkap, split per baris (trim baris kosong)
    std::vector<std::string> get_lines() const;
    
    // Reset buffer (kosongkan tangkapan)
    void reset();
    
private:
    class CaptureBuf : public std::streambuf {
    public:
        CaptureBuf();
        std::string str() const { return buffer_.str(); }
        void reset() { buffer_.str(""); buffer_.clear(); }
    protected:
        int overflow(int c) override;
        int sync() override;
    private:
        std::ostringstream buffer_;
        char buf_[1024];
    };
    
    CaptureBuf              capture_buf_;
    std::streambuf*         old_cout_buf_ = nullptr;
    std::streambuf*         old_cerr_buf_ = nullptr;
};

} // namespace llamaseed