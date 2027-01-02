#pragma once
// Zeroed memory that takes the system's memory only where it is written.
// The pages come from the system, zero, and are backed by memory as they are
// first touched: a decode window no voice ever uses costs address space and
// nothing else. A vector zeroed on assign writes, and so holds, every page.

#include <cstddef>


namespace mp {

class ZeroPages {
 public:
  ZeroPages() = default;
  ZeroPages(const ZeroPages&) = delete;
  ZeroPages& operator=(const ZeroPages&) = delete;
  ~ZeroPages() { clear(); }

  // `bytes` of zeroes; false, and empty, when the system gives none.
  bool assign(size_t bytes);
  void clear();
  unsigned char* data() const { return data_; }
  size_t size() const { return size_; }

 private:
  unsigned char* data_ = nullptr;
  size_t size_ = 0;
};

}  // namespace mp
