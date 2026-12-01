#include "llama-seed/core/log_capture.hpp"
#include <algorithm>

namespace llamaseed {

// =============================================================================
// CaptureBuf: streambuf custom yang menulis ke ostringstream internal
// =============================================================================
LogCapture::CaptureBuf::CaptureBuf() {
    setp(buf_, buf_ + sizeof(buf_) - 1);
}

int LogCapture::CaptureBuf::overflow(int c) {
    if (c != EOF) {
        // Flush buffer ke ostringstream
        size_t n = pptr() - pbase();
        if (n > 0) {
            buffer_.write(pbase(), static_cast<std::streamsize>(n));
            setp(buf_, buf_ + sizeof(buf_) - 1);
        }
        // Tulis karakter baru
        buffer_.put(static_cast<char>(c));
    }
    return c;
}

int LogCapture::CaptureBuf::sync() {
    size_t n = pptr() - pbase();
    if (n > 0) {
        buffer_.write(pbase(), static_cast<std::streamsize>(n));
        setp(buf_, buf_ + sizeof(buf_) - 1);
    }
    buffer_.flush();
    return 0;
}

// =============================================================================
// LogCapture
// =============================================================================
LogCapture::LogCapture() {
    // Simpan stream buffer asli
    old_cout_buf_ = std::cout.rdbuf();
    old_cerr_buf_ = std::cerr.rdbuf();
    
    // Redirect ke capture buffer
    std::cout.rdbuf(&capture_buf_);
    std::cerr.rdbuf(&capture_buf_);
}

LogCapture::~LogCapture() {
    // Kembalikan stream buffer asli
    if (old_cout_buf_) std::cout.rdbuf(old_cout_buf_);
    if (old_cerr_buf_) std::cerr.rdbuf(old_cerr_buf_);
}

std::string LogCapture::get_captured() const {
    return capture_buf_.str();
}

std::vector<std::string> LogCapture::get_lines() const {
    std::vector<std::string> lines;
    std::string captured = capture_buf_.str();
    
    if (captured.empty()) return lines;
    
    // Split per baris
    std::istringstream iss(captured);
    std::string line;
    while (std::getline(iss, line)) {
        // Trim trailing \r (Windows line ending)
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        // Trim whitespace kiri-kanan
        size_t start = line.find_first_not_of(" \t");
        if (start == std::string::npos) continue;  // skip baris kosong
        size_t end = line.find_last_not_of(" \t");
        line = line.substr(start, end - start + 1);
        
        if (!line.empty()) {
            lines.push_back(line);
        }
    }
    
    return lines;
}

void LogCapture::reset() {
    capture_buf_.reset();
}

} // namespace llamaseed