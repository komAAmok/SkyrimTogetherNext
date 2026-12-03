#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

// Where a frame's time goes, without a profiler.
//
// The client ticks at most every 8 ms and fans out to a dozen services. When a
// player reports that the game stutters, "which phase" is the only question
// worth asking first - and it cannot be answered from the source: nothing in
// this tree says how long an engine call takes on that player's machine, with
// that mod list, in that cell.
//
// Each scope adds its own elapsed microseconds to a counter, and World::Update
// prints the counters every ten seconds. Code that is not instrumented is not
// counted, so the sum is a lower bound; that is what makes it usable as
// evidence, because a phase that shows up here really did cost that much.
namespace TickBudget
{
    enum class Phase : uint32_t
    {
        kPreUpdate = 0,
        kRunner,
        kServices,
        kCharacter,
        kTransport,
        kDiscovery,
        kCount
    };

    inline constexpr auto kPhaseCount = static_cast<uint32_t>(Phase::kCount);

    struct Counters
    {
        std::atomic<uint64_t> Microseconds[kPhaseCount]{};
        std::atomic<uint64_t> Calls[kPhaseCount]{};
    };

    inline Counters& Get() noexcept
    {
        static Counters s_counters;
        return s_counters;
    }

    // Two reads of a steady clock, which is a few tens of nanoseconds on Windows;
    // at six scopes and 125 ticks a second that is well under a tenth of a
    // millisecond per second, so the instrument does not show up in its own report.
    class Scope
    {
    public:
        explicit Scope(Phase aPhase) noexcept
            : m_phase(aPhase)
            , m_start(std::chrono::steady_clock::now())
        {
        }

        ~Scope() noexcept
        {
            const auto cElapsed = std::chrono::duration_cast<std::chrono::microseconds>(
                                      std::chrono::steady_clock::now() - m_start)
                                      .count();
            const auto cIndex = static_cast<uint32_t>(m_phase);
            auto& counter = Get();
            counter.Microseconds[cIndex].fetch_add(static_cast<uint64_t>(cElapsed), std::memory_order_relaxed);
            counter.Calls[cIndex].fetch_add(1, std::memory_order_relaxed);
        }

        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;

    private:
        Phase m_phase;
        std::chrono::steady_clock::time_point m_start;
    };
}
