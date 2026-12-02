#include <TiltedOnlinePCH.h>

#include <Systems/ModSystem.h>

#include <Structs/Mods.h>
#include <Structs/GameId.h>

#include <Games/TES.h>

#include <algorithm>
#include <cctype>
#include <string>
#include <unordered_set>

// How many names one direction of the self-check prints. The count is always exact;
// the list is there to be actionable, not complete: a player with thirty missing
// mods needs the first few and the number, not thirty lines in a log that gets
// pasted into a bug report.
static constexpr uint32_t kMaxReportedMods = 8;

// File names are compared case-insensitively: the two sides read the same name
// through different paths (the engine's own ModManager here, whatever the server
// was configured with), and Windows does not distinguish the spellings anyway.
static std::string LowerCaseName(const char* acpName)
{
    std::string name(acpName != nullptr ? acpName : "");

    std::transform(name.begin(), name.end(), name.begin(),
                   [](const unsigned char aCharacter)
                   {
                       return static_cast<char>(std::tolower(aCharacter));
                   });

    return name;
}

ModSystem::ModSystem(entt::dispatcher& aDispatcher) noexcept
{
    std::memset(m_standardToServer, 0, sizeof(m_standardToServer));
    // Deal with temporary ids
    m_standardToServer[0xFF] = std::numeric_limits<uint32_t>::max();

    m_modsConnection = aDispatcher.sink<Mods>().connect<&ModSystem::HandleMods>(this);
}

bool ModSystem::GetServerModId(const uint32_t aGameId, uint32_t& aModId, uint32_t& aBaseId) const noexcept
{
    uint32_t hiByte = aGameId >> 24;

    // If it's a lite mod
    if (hiByte == 0xFE)
    {
        const uint16_t liteId = ((aGameId & 0x00FFF000) >> 12) & 0xFFFF;

        const auto itor = m_liteToServer.find(liteId);
        if (itor != std::end(m_liteToServer))
        {
            aModId = itor->second;
            aBaseId = aGameId & 0x00000FFF;
            return true;
        }

        return false;
    }

    // Here we have a standard mod
    aModId = m_standardToServer[hiByte & 0xFF];
    aBaseId = aGameId & 0x00FFFFFFu;

    return true;
}

bool ModSystem::GetServerModId(uint32_t aGameId, GameId& aServerId) const noexcept
{
    return GetServerModId(aGameId, aServerId.ModId, aServerId.BaseId);
}

uint32_t ModSystem::GetGameId(uint32_t aServerId, uint32_t aFormId) const noexcept
{
    auto itor = m_serverToGame.find(aServerId);
    if (itor != std::end(m_serverToGame))
    {
        if (itor->second.isLite)
        {
            aFormId &= 0xFFFu;
            aFormId |= 0xFE000000u;
            aFormId |= uint32_t(itor->second.id) << 12;
        }
        else
        {
            aFormId &= 0x00FFFFFFu;
            aFormId |= uint32_t(itor->second.id) << 24;
        }

        return aFormId;
    }

    return 0;
}

uint32_t ModSystem::GetGameId(const GameId& acGameId) const noexcept
{
    return GetGameId(acGameId.ModId, acGameId.BaseId);
}

void ModSystem::HandleMods(const Mods& acMods) noexcept
{
    // The mod table the client builds from the server list. The maps and the reports
    // allocate; a table that could not be filled is filled again when the server
    // resends the list.
    try
    {
        m_serverToGame.clear();
        m_liteToServer.clear();
        std::memset(m_standardToServer, 0, sizeof(m_standardToServer));
        m_standardToServer[0xFF] = std::numeric_limits<uint32_t>::max();

        // The mod manager is built by the engine during startup, so it can still be
        // missing here. Every entry then falls into the "not found locally" branch
        // below, which is what an unresolvable mod is reported as.
        const auto pModManager = ModManager::Get();

        // Counted and reported for the same reason the reporting loop names what it
        // drops (Code/client/Services/Generic/TransportService.cpp): a lite file
        // passes IsLoaded() - the engine writes 0xFE into standardId for one, see
        // docs/FOLLOW-UP.md section 6.5 - so lite entries are expected on this side
        // and a zero mapping count beside a non-zero server lite count is the
        // defect these two lines exist to make visible.
        uint32_t liteListed = 0;
        uint32_t unmapped = 0;

        // The names the server knows, so the other direction - files installed here
        // that the server never listed - can be answered at all. It could not be
        // before: the old summary counted only what the server sent, which says
        // nothing about the forms this client keeps sending that the far side can
        // never resolve.
        std::unordered_set<std::string> serverNames;
        serverNames.reserve(acMods.ModList.size());

        for (const auto& mod : acMods.ModList)
        {
            if (mod.IsLite)
                ++liteListed;

            serverNames.insert(LowerCaseName(mod.Filename.c_str()));

            if (Mod* pMod = pModManager ? pModManager->GetByName(mod.Filename.c_str()) : nullptr)
            {
                if (mod.IsLite)
                {
                    m_serverToGame.emplace(mod.Id, GameMod{static_cast<uint16_t>(pMod->GetId() & 0xFFFu), true});
                    m_liteToServer.emplace(pMod->GetId(), mod.Id);
                }
                else
                {
                    m_serverToGame.emplace(mod.Id, GameMod{static_cast<uint16_t>(pMod->GetId() & 0xFFu), false});
                    m_standardToServer[pMod->GetId() & 0xFF] = mod.Id;
                }
            }
            else
            {
                ++unmapped;

                // A setup difference, not a fault of this client: the server runs a
                // mod this player does not have, so every form that mod adds arrives
                // here as an id nothing can resolve. Named and counted so the reason
                // "things from that player do not appear" has an answer.
                if (unmapped <= kMaxReportedMods)
                    spdlog::warn("mod check: the server has '{}' (lite={}), which is not installed here; its forms will not resolve",
                                 mod.Filename.c_str(), mod.IsLite);
            }
        }

        // The direction nothing used to report: files this client loaded that the
        // server never learned about, which means every form they add is sent with a
        // mod id the other side cannot map back - or, worse, maps onto whichever mod
        // happens to own that id there.
        uint32_t notOnServer = 0;

        if (pModManager != nullptr)
        {
            for (auto* pMod : pModManager->mods)
            {
                if (pMod == nullptr || !pMod->IsLoaded())
                    continue;

                if (serverNames.find(LowerCaseName(pMod->filename)) != serverNames.end())
                    continue;

                ++notOnServer;

                if (notOnServer <= kMaxReportedMods)
                    spdlog::warn("mod check: '{}' is installed here but the server does not have it; what it changes will not replicate",
                                 pMod->filename);
            }
        }

        spdlog::info("server mod list: {} entries, {} lite; lite mappings established: {}, not found locally: {}, not on the server: {}",
                     acMods.ModList.size(), liteListed, m_liteToServer.size(), unmapped, notOnServer);

        // One line that a support log can be judged by, in either direction. Printed
        // only when there is something to say, because a matching setup is the common
        // case and should stay quiet.
        if (unmapped > 0 || notOnServer > 0)
            spdlog::warn("mod check: the two mod lists differ - {} mod(s) here are missing on the server, {} mod(s) the server "
                         "has are missing here. Forms from either side will not replicate; the first {} of each are named above.",
                         notOnServer, unmapped, kMaxReportedMods);
    }
    catch (...)
    {
        Diagnostics::ReportFailure(__FUNCTION__, "ran out of memory in ModSystem::HandleMods");
    }
}
