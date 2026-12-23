// buffer.cpp - Chunked 64-bit file window implementation.
#include "buffer.h"
#include <cstring>

FileWindow::FileWindow() {
    make_synthetic();
}

FileWindow::~FileWindow() {
    if (file_ != INVALID_HANDLE_VALUE) {
        CloseHandle(file_);
        file_ = INVALID_HANDLE_VALUE;
    }
}

void FileWindow::set_error(const std::wstring& err) {
    error_ = err;
}

void FileWindow::make_synthetic(uint64_t size) {
    if (file_ != INVALID_HANDLE_VALUE) {
        CloseHandle(file_);
        file_ = INVALID_HANDLE_VALUE;
    }
    synthetic_mode_ = true;
    path_.clear();
    error_.clear();
    file_size_ = size;
    window_bytes_ = size; // whole synthetic file is the window
    buf_.assign((size_t)size, 0);

    // Deterministic pseudo-random filler so every offset looks distinct.
    for (uint64_t i = 0; i < size; ++i) {
        uint32_t x = (uint32_t)i;
        x ^= x >> 7;
        x *= 0x9E3779B1u;
        x ^= x >> 11;
        buf_[(size_t)i] = (uint8_t)(x & 0xFF);
    }

    // Known landmarks for the self-test / manual verification.
    if (size >= 0x108) { // u64 LE at 0x100
        uint64_t v = 0x0102030405060708ull;
        std::memcpy(&buf_[0x100], &v, 8);
    }
    if (size >= 0x204) { // u32 LE at 0x200
        uint32_t v = 0xDEADBEEFu;
        std::memcpy(&buf_[0x200], &v, 4);
    }
    if (size >= 0x304) { // f32 at 0x300
        float f = 3.1415927f;
        std::memcpy(&buf_[0x300], &f, 4);
    }
    if (size >= 0x408) { // f64 at 0x400
        double d = 2.718281828459045;
        std::memcpy(&buf_[0x400], &d, 8);
    }
    if (size >= 0x800 + 21) { // ASCII marker at 0x800
        const char* marker = "HELLO HEX BINARY WORLD";
        size_t len = std::strlen(marker);
        if (0x800 + len <= (size_t)size) {
            std::memcpy(&buf_[0x800], marker, len);
        }
    }

    window_base_ = 0;
    window_valid_ = size;
}

bool FileWindow::open_file(const std::wstring& path, uint64_t window_bytes) {
    if (window_bytes < (1ull << 20)) window_bytes = 1ull << 20; // clamp min 1 MB

    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        set_error(L"CreateFile failed, GLE=" + std::to_wstring((unsigned long)GetLastError()));
        return false;
    }

    LARGE_INTEGER li;
    if (!GetFileSizeEx(h, &li)) {
        DWORD gle = GetLastError();
        CloseHandle(h);
        set_error(L"GetFileSizeEx failed, GLE=" + std::to_wstring((unsigned long)gle));
        return false;
    }
    uint64_t size = (li.QuadPart < 0) ? 0 : (uint64_t)li.QuadPart;

    if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
    file_ = h;
    synthetic_mode_ = false;
    path_ = path;
    error_.clear();
    file_size_ = size;
    window_bytes_ = window_bytes;
    buf_.assign((size_t)window_bytes, 0);
    window_base_ = 0;
    window_valid_ = 0;

    ensure_window(0); // load the first window eagerly
    return true;
}

void FileWindow::close_to_synthetic() {
    make_synthetic();
}

uint64_t FileWindow::ensure_window(uint64_t cursor) {
    if (synthetic_mode_) {
        window_base_ = 0;
        window_valid_ = file_size_;
        return 0;
    }
    if (file_ == INVALID_HANDLE_VALUE) return window_base_;

    // Slide the window in whole-window-aligned steps so paging stays cheap.
    uint64_t base = (cursor / window_bytes_) * window_bytes_;
    if (base >= file_size_ && file_size_ > 0) {
        uint64_t last = file_size_ - 1;
        base = (last / window_bytes_) * window_bytes_;
    }
    if (base != window_base_ || window_valid_ == 0) {
        load_window_at(base);
    }
    return window_base_;
}

bool FileWindow::load_window_at(uint64_t base) {
    if (file_ == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER pos;
    ZeroMemory(&pos, sizeof(pos));
    pos.QuadPart = (LONGLONG)base;
    if (SetFilePointerEx(file_, pos, nullptr, FILE_BEGIN) == 0) return false;

    uint64_t want = window_bytes_;
    if (base + want > file_size_) want = (base < file_size_) ? (file_size_ - base) : 0;

    uint64_t got = 0;
    while (got < want) {
        uint64_t remaining = want - got;
        DWORD chunk = (remaining > 0x100000) ? 0x100000 : (DWORD)remaining;
        DWORD read = 0;
        BOOL ok = ReadFile(file_, buf_.data() + got, chunk, &read, nullptr);
        if (!ok || read == 0) break; // partial read near EOF / error
        got += read;
    }

    window_base_ = base;
    window_valid_ = got;
    return true;
}

size_t FileWindow::read_bytes(uint64_t off, void* dst, size_t n) const {
    if (n == 0 || off >= file_size_) return 0;
    if (off + n > file_size_) n = (size_t)(file_size_ - off);

    if (synthetic_mode_) {
        if (off + n > buf_.size()) n = buf_.size() - (size_t)off;
        std::memcpy(dst, buf_.data() + (size_t)off, n);
        return n;
    }

    // Fast path: already inside the resident window.
    if (off >= window_base_ && off + n <= window_base_ + window_valid_) {
        std::memcpy(dst, buf_.data() + (size_t)(off - window_base_), n);
        return n;
    }

    // Slow path: read directly from the file handle.
    LARGE_INTEGER pos;
    pos.QuadPart = (LONGLONG)off;
    if (SetFilePointerEx(file_, pos, nullptr, FILE_BEGIN) == 0) return 0;
    DWORD read = 0;
    if (!ReadFile(file_, dst, (DWORD)n, &read, nullptr)) return 0;
    return (size_t)read;
}

bool FileWindow::search_forward(uint64_t start, const std::string& pattern, uint64_t& found_offset) const {
    if (pattern.empty()) return false;

    if (synthetic_mode_) {
        if (start >= buf_.size()) return false;
        std::string s((const char*)buf_.data(), buf_.size());
        size_t p = s.find(pattern, (size_t)start);
        if (p == std::string::npos) return false;
        found_offset = (uint64_t)p;
        return true;
    }

    if (start >= file_size_) return false;

    const size_t pat_len = pattern.size();
    const uint64_t kChunk = 1ull << 20; // 1 MB scan chunks
    std::vector<uint8_t> chunk((size_t)kChunk);
    std::vector<uint8_t> carry;           // overlap tail of previous chunk
    carry.reserve(pat_len + 1);
    uint64_t pos = start;                 // file offset of next unread byte

    while (pos < file_size_) {
        uint64_t want = file_size_ - pos;
        if (want > kChunk) want = kChunk;

        LARGE_INTEGER li;
        li.QuadPart = (LONGLONG)pos;
        if (SetFilePointerEx(file_, li, nullptr, FILE_BEGIN) == 0) return false;

        DWORD read = 0;
        if (!ReadFile(file_, chunk.data(), (DWORD)want, &read, nullptr)) return false;
        if (read == 0) return false; // EOF

        // Search region = carry + freshly read bytes.
        std::vector<uint8_t> region;
        region.reserve(carry.size() + (size_t)read);
        region.insert(region.end(), carry.begin(), carry.end());
        region.insert(region.end(), chunk.begin(), chunk.begin() + read);

        size_t found = std::string((const char*)region.data(), region.size()).find(pattern);
        if (found != std::string::npos) {
            uint64_t region_base = pos - (uint64_t)carry.size();
            found_offset = region_base + (uint64_t)found;
            return true;
        }

        // Keep the last (pat_len - 1) bytes as overlap for the next chunk.
        size_t keep = pat_len - 1;
        if (keep > region.size()) keep = region.size();
        carry.assign(region.end() - (long)keep, region.end());
        pos += read;
    }
    return false;
}