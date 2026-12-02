#pragma once

// Runtime assertions for the engine structures this client walks at offsets that
// were compiled in from one game build.
//
// A static_assert beside a struct can only say that the struct matches the
// constants next to it. On 1.6.x and 1.7.x the open question is whether those
// constants match the running executable, and only the running executable can
// answer. docs/PITFALLS.md section 170 has the reasoning; this header is the part
// that runs.
//
// Every check here is chosen so that a shifted layout fails it, a correct one
// cannot, and failing costs nothing: no pointer is followed unless it was first
// seen non-null and 8-byte aligned, because a wrong offset turns a pointer into
// an arbitrary integer, and a diagnostic that crashes the game is worse than no
// diagnostic at all.

#include <Games/Primitives.h>
#include <Games/TES.h>

#include <cstdint>

namespace GameLayout
{
struct Result
{
    uint32_t checks{0};
    uint32_t failed{0};
    const char* firstFailure{nullptr};

    [[nodiscard]] bool Held() const noexcept { return failed == 0; }
};

// The x64 heap hands out 16-byte aligned blocks, so every pointer the engine
// stores in these structures is at least 8-byte aligned. A field read from the
// wrong offset is whatever integer happens to sit there, and seven times in
// eight it does not look like a pointer.
inline bool IsAligned(const void* apValue) noexcept
{
    return (reinterpret_cast<uintptr_t>(apValue) & 0x7) == 0;
}

inline void Check(const bool aHeld, const char* acpWhat, Result& aResult) noexcept
{
    ++aResult.checks;

    if (!aHeld)
    {
        ++aResult.failed;
        if (aResult.firstFailure == nullptr)
            aResult.firstFailure = acpWhat;
    }
}

// length <= capacity is the invariant GameArray maintains itself. capacity has no
// upper bound in the type, so the bound below exists only to catch a number that
// came from somewhere else: a million is far above any actor list the game
// produces and far below what a misplaced uint32 usually reads as.
template <class T> inline void CheckArray(const GameArray<T>& acArray, const char* acpWhat, Result& aResult) noexcept
{
    Check(acArray.length <= acArray.capacity, acpWhat, aResult);
    Check(acArray.capacity <= 0x100000, acpWhat, aResult);
}

// Reads no memory the engine did not hand this process: the three singletons come
// from address-library ids, and what is checked inside them is their own fields.
inline Result Audit() noexcept
{
    Result result{};

    if (const auto* const cpModManager = ModManager::Get())
    {
        const auto& head = cpModManager->mods.entry;
        Check(head.data == nullptr || IsAligned(head.data), "ModManager::mods head", result);
        Check(head.next == nullptr || IsAligned(head.next), "ModManager::mods head next", result);
    }

    if (const auto* const cpProcessLists = ProcessLists::Get())
    {
        CheckArray(cpProcessLists->highActorHandleArray, "ProcessLists::highActorHandleArray", result);
        CheckArray(cpProcessLists->lowActorHandleArray, "ProcessLists::lowActorHandleArray", result);
        CheckArray(cpProcessLists->middleHighActorHandleArray, "ProcessLists::middleHighActorHandleArray", result);
        CheckArray(cpProcessLists->middleLowActorHandleArray, "ProcessLists::middleLowActorHandleArray", result);
    }

    if (const auto* const cpTes = TES::Get())
        Check(cpTes->cells == nullptr || IsAligned(cpTes->cells), "TES::cells", result);

    return result;
}
} // namespace GameLayout
