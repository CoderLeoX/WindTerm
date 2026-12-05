#pragma once

#include <memory>
#include <utility>

// A small publication slot for shared state read from both the QObject worker
// thread and the UI thread. Every access to the stored shared_ptr must use
// these atomic free functions; callers keep a local snapshot while operating.
template<typename T>
class AtomicSharedState final
{
public:
    std::shared_ptr<T> load() const noexcept
    {
        return std::atomic_load(&m_value);
    }

    void store(std::shared_ptr<T> value) noexcept
    {
        std::atomic_store(&m_value, std::move(value));
    }

private:
    mutable std::shared_ptr<T> m_value;
};
