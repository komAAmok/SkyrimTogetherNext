#pragma once

#ifndef TP_INTERNAL_COMPONENTS_GUARD
#error Include Components.h instead
#endif

#include <cstdint>

// Marks a remote actor whose base form came out of the appearance buffer, which
// means the only head it can have is one the engine generates at runtime.
//
// Asking once is not enough. The engine builds the face inside its model update
// pass, and that pass reads the 3D's ready byte before it ever reaches the face
// decision - SkyrimSE.exe+0x650df0 returns on the first instruction when the byte
// is clear. A request made on the tick the body appears can therefore be dropped,
// and nothing asks again: the window that holds the preprocessed-head flag down
// closes on that same tick.
//
// RunRemoteUpdates sends the first request; this component carries the rest, on a
// budget, until the face node has children or the budget is gone.
struct RemoteFaceGenWatch
{
    static constexpr uint32_t kRequestBudget = 4;
    static constexpr uint32_t kFramesBetweenRequests = 20;

    // Requests already sent for this actor, the first one included.
    uint32_t RequestsSent{1};

    // Frames to wait before the next request. Counted down by the per-frame pass.
    uint32_t FramesToWait{0};
};
