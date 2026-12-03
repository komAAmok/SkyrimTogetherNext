#include <TiltedOnlinePCH.h>

#include "World.h"

#include <Services/DiscoveryService.h>
#include <Services/InputService.h>
#include <Services/TransportService.h>
#include <Services/RunnerService.h>
#include <Services/ImguiService.h>
#include <Services/PapyrusService.h>
#include <Services/DiscordService.h>
#include <Services/ObjectService.h>
#include <Services/QuestService.h>
#include <Services/ActorValueService.h>
#include <Services/InventoryService.h>
#include <Services/MagicService.h>
#include <Services/CommandService.h>
#include <Services/CalendarService.h>
#include <Services/StringCacheService.h>
#include <Services/PlayerService.h>
#include <Services/CombatService.h>
#include <Services/WeatherService.h>
#include <Services/MapService.h>
#include <Services/PluginMessagingService.h>
#include <Services/TickBudget.h>

#include <Messages/NotifyPluginMessaging.h>

#include <Events/PreUpdateEvent.h>
#include <Events/UpdateEvent.h>

#include <ModCompat/BehaviorVar.h>
#include <WireLimits.h>

World::World()
    : m_runner(m_dispatcher)
    , m_transport(*this, m_dispatcher)
    , m_modSystem(m_dispatcher)
    , m_lastFrameTime{std::chrono::high_resolution_clock::now()}
{
    ctx().emplace<ImguiService>();
    ctx().emplace<DiscoveryService>(*this, m_dispatcher);
    ctx().emplace<OverlayService>(*this, m_transport, m_dispatcher);
    ctx().emplace<InputService>(ctx().at<OverlayService>());
    ctx().emplace<CharacterService>(*this, m_dispatcher, m_transport);
    ctx().emplace<DebugService>(m_dispatcher, *this, m_transport, ctx().at<ImguiService>());
    ctx().emplace<PapyrusService>();
    ctx().emplace<DiscordService>(m_dispatcher);
    ctx().emplace<ObjectService>(*this, m_dispatcher, m_transport);
    ctx().emplace<CalendarService>(*this, m_dispatcher, m_transport);
    ctx().emplace<QuestService>(*this, m_dispatcher);
    ctx().emplace<PartyService>(*this, m_dispatcher, m_transport);
    ctx().emplace<ActorValueService>(*this, m_dispatcher, m_transport);
    ctx().emplace<InventoryService>(*this, m_dispatcher, m_transport);
    ctx().emplace<MagicService>(*this, m_dispatcher, m_transport);
    ctx().emplace<CommandService>(*this, m_transport, m_dispatcher);
    ctx().emplace<PlayerService>(*this, m_dispatcher, m_transport);
    ctx().emplace<StringCacheService>(m_dispatcher);
    ctx().emplace<CombatService>(*this, m_transport, m_dispatcher);
    ctx().emplace<WeatherService>(*this, m_transport, m_dispatcher);
    ctx().emplace<MapService>(*this, m_dispatcher, m_transport);

    // Companion plugin transport. Incoming payloads are delivered to whichever
    // plugin registered the channel; the contract tells plugins to marshal to
    // the game thread before touching game state.
    PluginMessagingService::Get().Initialize(*this);
    m_pluginMessagingConnection = m_dispatcher.sink<NotifyPluginMessaging>().connect<&PluginMessagingService::OnPluginMessage>(&PluginMessagingService::Get());

    // Off the main thread: this opens several files per behavior subdirectory, and
    // under Mod Organizer every one of those calls crosses the USVFS hook right
    // while the game is still booting. Patch() falls back to the unmodified
    // descriptor until InitAsync publishes, so nothing here is on the critical path.
    BehaviorVar::Get()->InitAsync();
}

World::~World()
{
    // The dispatcher is a member of this object and is destroyed with it, so the
    // subscription goes away on its own; the service is a singleton that outlives
    // the world, so its registrations are cleared explicitly. That ordering
    // matters: a plugin callback must never be reachable once the world is gone.
    PluginMessagingService::Get().Shutdown();
}

void World::Update() noexcept
{
    const auto cNow = std::chrono::high_resolution_clock::now();
    const auto cDelta = cNow - m_lastFrameTime;

    // A window timer now drives this in addition to the game's own vm tick, so
    // run at most one update per ~8ms and let the two sources interleave rather
    // than doubling the rate. A skipped call leaves m_lastFrameTime untouched,
    // so the next accepted one measures its delta from the last real update.
    if (m_hasTicked && cDelta < std::chrono::milliseconds(8))
        return;

    m_hasTicked = true;
    m_lastFrameTime = cNow;

    const auto cDeltaSeconds = WireLimits::ClampFrameDelta(
        std::chrono::duration_cast<std::chrono::duration<double>>(cDelta).count());

    {
        TickBudget::Scope preUpdate(TickBudget::Phase::kPreUpdate);
        m_dispatcher.trigger(PreUpdateEvent(cDeltaSeconds));
    }

    {
        // Force run this before so we get the tasks scheduled to run
        TickBudget::Scope runner(TickBudget::Phase::kRunner);
        m_runner.OnUpdate(UpdateEvent(cDeltaSeconds));
    }

    {
        // The fan-out. A service that instruments itself adds a child scope, so
        // the difference between this number and the children's is the services
        // nobody has measured yet.
        TickBudget::Scope services(TickBudget::Phase::kServices);
        m_dispatcher.trigger(UpdateEvent(cDeltaSeconds));
    }

    ReportTickBudget(std::chrono::steady_clock::now());
}

void World::ReportTickBudget(std::chrono::steady_clock::time_point aNow) noexcept
{
    // Ten seconds: long enough that the line itself is not noise, short enough
    // that a player only has to stand in the world for a minute to produce one.
    constexpr auto kReportEvery = std::chrono::seconds(10);

    if (m_budgetWindowStart.time_since_epoch().count() == 0)
    {
        m_budgetWindowStart = aNow;
        return;
    }

    if (aNow - m_budgetWindowStart < kReportEvery)
        return;

    // The report must not be the thing that kills a frame: spdlog allocates, and
    // this runs inside a noexcept update. A failed report costs one line and the
    // counters are reset below either way.
    try
    {
        auto& budget = TickBudget::Get();
        const auto cUpdates = budget.Calls[static_cast<uint32_t>(TickBudget::Phase::kServices)]
                                  .load(std::memory_order_relaxed);

        if (cUpdates != 0)
        {
            // A phase is divided by its own call count, not by the tick count: the
            // services throttle themselves, and dividing a 30 ms pass by every tick
            // would report a cost that never happened.
            const auto mean = [&budget](TickBudget::Phase aPhase) {
                const auto cIndex = static_cast<uint32_t>(aPhase);
                const auto cCalls = budget.Calls[cIndex].load(std::memory_order_relaxed);
                if (cCalls == 0)
                    return 0.0;
                const auto cMicroseconds = budget.Microseconds[cIndex].load(std::memory_order_relaxed);
                return static_cast<double>(cMicroseconds) / static_cast<double>(cCalls) / 1000.0;
            };

            spdlog::info("frame budget: {} ticks in 10s | pre-update {:.2f} ms | runner {:.2f} ms | "
                         "services {:.2f} ms (character {:.2f}, transport {:.2f}, discovery {:.2f})",
                         cUpdates,
                         mean(TickBudget::Phase::kPreUpdate),
                         mean(TickBudget::Phase::kRunner),
                         mean(TickBudget::Phase::kServices),
                         mean(TickBudget::Phase::kCharacter),
                         mean(TickBudget::Phase::kTransport),
                         mean(TickBudget::Phase::kDiscovery));
        }

        for (auto& microseconds : budget.Microseconds)
            microseconds.store(0, std::memory_order_relaxed);
        for (auto& calls : budget.Calls)
            calls.store(0, std::memory_order_relaxed);
    }
    catch (...)
    {
    }

    m_budgetWindowStart = aNow;
}

RunnerService& World::GetRunner() noexcept
{
    return m_runner;
}

TransportService& World::GetTransport() noexcept
{
    return m_transport;
}

ModSystem& World::GetModSystem() noexcept
{
    return m_modSystem;
}

uint64_t World::GetTick() const noexcept
{
    return m_transport.GetClock().GetCurrentTick();
}

void World::Create() noexcept
{
    // World::Create builds every service and the player manager. A failure leaves a
    // partially built world; the client reports it and the game keeps running.
    try
    {
        if (!entt::locator<World>::has_value())
        {
            entt::locator<World>::emplace();
        }
    }
    catch (...)
    {
        Diagnostics::ReportFailure(__FUNCTION__, "ran out of memory in World::Create");
    }
}

World& World::Get() noexcept
{
    return entt::locator<World>::value();
}
