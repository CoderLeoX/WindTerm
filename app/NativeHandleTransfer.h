#pragma once

#include <utility>

// Detach a single-owner native handle before handing it to another thread.
// The old owner slot is cleared before the receiving thread can run.
template <typename Handle>
Handle transferOwnedNativeHandle(Handle &owner) noexcept
{
    return std::exchange(owner, Handle{});
}
