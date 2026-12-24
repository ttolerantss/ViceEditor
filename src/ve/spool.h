// ViceEditor - the end of one clip, kept on disk while the next one starts
// (a crossfade in an export). A second of 1440p at 60 fps is 660 MB: too much
// to hold in memory beside the game. Windows deletes the file when it is
// closed, however the export ends.
#pragma once
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace ve {

class Spool {
public:
  explicit Spool(std::string file) : file_(std::move(file)) {}
  Spool(const Spool &) = delete;
  Spool &operator=(const Spool &) = delete;
  ~Spool() { close(); }

  int left() const { return count_ - read_; } // frames written and not read yet
  bool put(const std::vector<uint8_t> &rgba) {
    if (h_ == INVALID_HANDLE_VALUE) {
      h_ = CreateFileA(file_.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
      if (h_ == INVALID_HANDLE_VALUE) return false;
    }
    if (!left()) { count_ = read_ = 0; } // from the top again: the file grows no longer than one crossfade
    rgb_.resize(rgba.size() / 4 * 3);
    for (size_t i = 0, o = 0; i + 3 < rgba.size(); i += 4, o += 3) {
      rgb_[o] = rgba[i];
      rgb_[o + 1] = rgba[i + 1];
      rgb_[o + 2] = rgba[i + 2];
    }
    DWORD n = 0;
    if (!seek(count_) || !WriteFile(h_, rgb_.data(), DWORD(rgb_.size()), &n, nullptr) || n != rgb_.size()) return false;
    ++count_;
    return true;
  }
  // The next frame laid over rgba, k 1: all of it, 0: none. rgba is made its size when empty.
  bool blend(std::vector<uint8_t> &rgba, float k) {
    if (!left()) return false;
    if (rgba.empty()) rgba.assign(rgb_.size() / 3 * 4, 255);
    if (rgb_.size() != rgba.size() / 4 * 3) return false;
    DWORD n = 0;
    if (!seek(read_) || !ReadFile(h_, rgb_.data(), DWORD(rgb_.size()), &n, nullptr) || n != rgb_.size()) return false;
    ++read_;
    const int a = std::min(256, std::max(0, int(k * 256.f + 0.5f)));
    for (size_t i = 0, o = 0; o + 2 < rgb_.size(); i += 4, o += 3)
      for (int c = 0; c < 3; ++c) rgba[i + c] = uint8_t((rgba[i + c] * (256 - a) + rgb_[o + c] * a + 128) >> 8);
    return true;
  }
  void close() {
    if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
    h_ = INVALID_HANDLE_VALUE;
    count_ = read_ = 0;
  }

private:
  bool seek(int frame) {
    LARGE_INTEGER to;
    to.QuadPart = LONGLONG(frame) * LONGLONG(rgb_.size());
    return SetFilePointerEx(h_, to, nullptr, FILE_BEGIN) != 0;
  }
  std::string file_;
  HANDLE h_ = INVALID_HANDLE_VALUE;
  int count_ = 0, read_ = 0;
  std::vector<uint8_t> rgb_;
};

} // namespace ve
