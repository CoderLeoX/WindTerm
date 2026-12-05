#pragma once

#include <cstdint>

// The backend generation is immutable. Callers evaluate this while holding
// that backend's TX queue lock, so a stale backend snapshot cannot accept a
// write merely because the worker's global gate has advanced.
constexpr bool writeGenerationAllowed(std::uint64_t backendGeneration,
                                      std::uint64_t requestedGeneration,
                                      bool gateOpen,
                                      std::uint64_t gateGeneration) noexcept
{
    return backendGeneration == requestedGeneration
        && gateOpen
        && gateGeneration == requestedGeneration;
}
