#pragma once
// Optional callback after the native guest memcpy / memmove / memset (kernel/crt/memory.cpp), with host pointers.
// One observer per process; nullptr turns it off. Used by bo1zm to keep a moved guest table in step with
// whole-struct clears and copies.
#include <cstddef>

namespace rex::kernel::crt {
enum class MemOp { kCopy, kSet };
using MemOpObserver = void (*)(MemOp op, void* dst, const void* src, size_t n);
void SetMemOpObserver(MemOpObserver observer);
}  // namespace rex::kernel::crt
