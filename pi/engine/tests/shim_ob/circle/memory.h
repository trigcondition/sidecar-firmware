#pragma once
#include <cstddef>
#define HEAP_ANY 2
struct CMemorySystem {
  static CMemorySystem* Get() { static CMemorySystem m; return &m; }
  size_t GetHeapFreeSpace(int) { return 1 << 20; }
};
