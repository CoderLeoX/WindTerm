#include "../NativeHandleTransfer.h"
#include "../AtomicSharedState.h"
#include "../WriteGenerationGate.h"

#include <atomic>
#include <iostream>
#include <memory>
#include <thread>

namespace {
struct GenerationState {
    explicit GenerationState(unsigned long long id) : generation(id) {}
    unsigned long long generation;
    std::atomic<bool> closeReturned{false};
};
}

int main()
{
    int sentinel = 0;
    void *owner = &sentinel;
    const void *transferred = transferOwnedNativeHandle(owner);
    if (transferred != &sentinel || owner != nullptr) {
        std::cerr << "Native handle handoff did not clear the original owner slot.\n";
        return 1;
    }
    if (transferOwnedNativeHandle(owner) != nullptr || owner != nullptr) {
        std::cerr << "A detached handle was transferred more than once.\n";
        return 1;
    }
    static_assert(noexcept(transferOwnedNativeHandle(owner)),
                  "native handle handoff must not throw");

    AtomicSharedState<GenerationState> active;
    auto oldGeneration = std::make_shared<GenerationState>(1);
    auto newGeneration = std::make_shared<GenerationState>(2);
    active.store(oldGeneration);
    std::atomic<bool> stopReader{false};
    std::atomic<bool> readerReady{false};
    std::atomic<bool> sawNewGeneration{false};
    std::atomic<bool> invalidSnapshot{false};
    std::thread reader([&] {
        while (!stopReader.load(std::memory_order_acquire)) {
            const auto snapshot = active.load();
            if (!snapshot || (snapshot->generation != 1 && snapshot->generation != 2))
                invalidSnapshot.store(true, std::memory_order_release);
            if (snapshot && snapshot->generation == 2)
                sawNewGeneration.store(true, std::memory_order_release);
            readerReady.store(true, std::memory_order_release);
        }
    });
    while (!readerReady.load(std::memory_order_acquire))
        std::this_thread::yield();
    active.store(newGeneration);
    while (!sawNewGeneration.load(std::memory_order_acquire))
        std::this_thread::yield();
    std::thread oldClose([oldGeneration] {
        oldGeneration->closeReturned.store(true, std::memory_order_release);
    });
    oldClose.join();
    stopReader.store(true, std::memory_order_release);
    reader.join();
    const auto current = active.load();
    if (!sawNewGeneration.load(std::memory_order_acquire)
        || invalidSnapshot.load(std::memory_order_acquire)
        || current != newGeneration || current->generation != 2
        || current->closeReturned.load(std::memory_order_acquire)) {
        std::cerr << "An old generation completion changed the newly published backend.\n";
        return 1;
    }
    // Model enqueueWrite() resuming with generation 2 after it captured the
    // generation 1 backend, while the global gate is already open for 2.
    if (writeGenerationAllowed(oldGeneration->generation, 2, true, 2)
        || !writeGenerationAllowed(newGeneration->generation, 2, true, 2)
        || writeGenerationAllowed(newGeneration->generation, 2, false, 2)) {
        std::cerr << "TX generation gate accepted stale or Opening-state data.\n";
        return 1;
    }
    std::cout << "Native handle transfer and generation-isolation vectors passed.\n";
    return 0;
}
