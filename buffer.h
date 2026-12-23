// buffer.h - Chunked 64-bit file window.
//
// Keeps only a sliding window (default 4 MB) of the underlying file resident
// in memory, so multi-gigabyte files can be inspected without loading them.
// All offsets and sizes are uint64_t. Partial reads near EOF are handled
// safely: window_valid_ reports how many bytes are actually present.
#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

class FileWindow {
public:
    static constexpr uint64_t kDefaultWindowBytes = 4ull * 1024 * 1024; // 4 MB
    static constexpr uint64_t kSyntheticBytes     = 1ull * 1024 * 1024; // 1 MB

    FileWindow();
    ~FileWindow();
    FileWindow(const FileWindow&) = delete;
    FileWindow& operator=(const FileWindow&) = delete;

    // Open a file on disk for reading. Returns false and fills error() on failure.
    bool open_file(const std::wstring& path, uint64_t window_bytes = kDefaultWindowBytes);

    // Close any open file and restore the synthetic test buffer.
    void close_to_synthetic();

    bool is_synthetic() const { return synthetic_mode_; }
    const std::wstring& path() const { return path_; }
    uint64_t file_size() const { return file_size_; }
    std::wstring error() const { return error_; }

    // Make sure the window covering `cursor` is loaded into memory.
    // Returns the base offset of the loaded window.
    uint64_t ensure_window(uint64_t cursor);

    uint64_t window_base() const { return window_base_; }
    uint64_t window_valid() const { return window_valid_; }          // bytes present in buf_
    uint64_t window_end() const { return window_base_ + window_valid_; }
    const uint8_t* window_data() const { return buf_.data(); }

    // Reads up to n bytes at absolute file offset `off` into dst.
    // Returns the number of bytes actually read (may be < n near EOF).
    size_t read_bytes(uint64_t off, void* dst, size_t n) const;

    // Forward byte-pattern search starting at absolute offset `start`.
    // File mode scans in chunks with overlap so matches spanning chunk
    // boundaries are found. Returns true and sets found_offset on success.
    bool search_forward(uint64_t start, const std::string& pattern, uint64_t& found_offset) const;

    // Deterministic synthetic test buffer (memory-backed "file").
    void make_synthetic(uint64_t size = kSyntheticBytes);

private:
    bool load_window_at(uint64_t base);
    void set_error(const std::wstring& err);

    std::wstring path_;
    std::wstring error_;
    HANDLE file_ = INVALID_HANDLE_VALUE;
    bool synthetic_mode_ = true;
    uint64_t file_size_ = 0;
    uint64_t window_bytes_ = kDefaultWindowBytes;
    std::vector<uint8_t> buf_;
    uint64_t window_base_ = 0;
    uint64_t window_valid_ = 0;
};