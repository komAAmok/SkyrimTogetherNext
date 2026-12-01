#include <TiltedOnlinePCH.h>

#include <PlayerCharacter.h>
#include <Forms/BGSHeadPart.h>
#include <Forms/TESNPC.h>
#include <Forms/TESRace.h>

#include <Games/IFormFactory.h>

#include <SaveLoad.h>
#include <Games/Overrides.h>

TESForm* TESForm::GetById(const uint32_t aId)
{
    using TGetFormById = TESForm*(uint32_t);
    POINTER_SKYRIMSE(TGetFormById, getFormById, 14617);

    return getFormById.Get()(aId);
}

void TESNPC::Serialize(String* apSaveBuffer) const noexcept
{
    ScopedSaveLoadOverride saveLoadOverride;

    char buffer[1 << 15];

    BGSSaveFormBuffer saveBuffer;
    saveBuffer.buffer = buffer;
    saveBuffer.capacity = 1 << 15;
    saveBuffer.changeFlags = GetChangeFlags();

    Save(&saveBuffer);

    apSaveBuffer->assign(saveBuffer.buffer, saveBuffer.position);

    saveBuffer.buffer = nullptr;
}

void TESNPC::Deserialize(const String& acBuffer, uint32_t aChangeFlags) noexcept
{
    ScopedSaveLoadOverride saveLoadOverride;

    BGSLoadFormBuffer loadBuffer(aChangeFlags);
    loadBuffer.SetSize(acBuffer.size() & 0xFFFFFFFF);
    loadBuffer.buffer = acBuffer.data();
    loadBuffer.formId = formID;
    loadBuffer.form = this;

    Load(&loadBuffer);

    loadBuffer.buffer = nullptr;

    if (const uint32_t cRemoved = spellList.RemoveNullEntries())
        spdlog::warn("Removed {} unresolved spell list entries from NPC {:X}", cRemoved, formID);
}

void TESNPC::Initialize() noexcept
{
    // The player is null on the main menu and while a save is loading, and its
    // base form is what the defaults below are copied from.
    PlayerCharacter* pPlayer = PlayerCharacter::Get();
    auto pPlayerBaseForm = pPlayer ? Cast<TESNPC>(pPlayer->baseForm) : nullptr;

    // These values are all defaulted, if the other actor did not modify them they won't be loaded, therefore we need to force them before load
    if (pPlayerBaseForm)
    {
        attackDataForm.attackDataMap = pPlayerBaseForm->attackDataForm.attackDataMap;
        npcClass = pPlayerBaseForm->npcClass;
        combatStyle = pPlayerBaseForm->combatStyle;
        raceForm.race = pPlayerBaseForm->raceForm.race;
        defaultOutfit = pPlayerBaseForm->defaultOutfit;
        sleepOutfit = pPlayerBaseForm->sleepOutfit;
    }
    spellList.Initialize();
    // End defaults

    flags |= 0x200000;
}

void TESForm::Save_Reversed(const uint32_t aChangeFlags, Buffer::Writer& aWriter)
{
    if (aChangeFlags & 1)
    {
        aWriter.WriteBytes(reinterpret_cast<uint8_t*>(&flags), 4);
        aWriter.WriteBytes(reinterpret_cast<uint8_t*>(&unk10), 2);
    }
}

void TESForm::SetSkipSaveFlag(bool aSet) noexcept
{
    if (aSet)
    {
        unk10 = 0xFFFF;
    }
    /*const uint32_t flag = 1 << 14;

    if (aSet)
        flags |= flag;
    else
        flags &= ~flag;*/
}

uint32_t TESForm::GetChangeFlags() const noexcept
{
    struct Unk
    {
        uint8_t unk0[0x330];
        void* unk330;
    };

    TP_THIS_FUNCTION(InternalGetChangeFlags, bool, void, uint32_t formId, ChangeFlags& changeFlags);

    POINTER_SKYRIMSE(InternalGetChangeFlags, internalGetChangeFlags, 35503);

    POINTER_SKYRIMSE(Unk*, s_singleton, 403330);

    const auto pUnk = *(s_singleton.Get());

    ChangeFlags changeFlags;
    const auto cResult = TiltedPhoques::ThisCall(internalGetChangeFlags, pUnk->unk330, formID, changeFlags);
    if (!cResult)
        return 0;

    return changeFlags.flags;
}

namespace
{
    // The engine picks between an NPC's own head-part list and its race's on the count
    // alone: SkyrimSE.exe+0x388480 reads numHeadParts (offset 0x240) and only falls back
    // to TESRace::faceRelatedData[sex]->headParts when it is zero. When it is not zero,
    // the copy that follows (+0x38b040) takes the own list as it stands, and the builder
    // downstream (+0x3d2600) drops a slot whose pointer is null without a word. A list
    // that arrived from the wire only half resolved therefore draws the parts that
    // resolved and nothing besides, and the engine never looks at the race again.
    //
    // That is where a custom race parts company with a vanilla one. A vanilla head part
    // is a Skyrim.esm record every client has; a custom race's head parts are records of
    // its own plugin, and a race that declares its head list as an overlay
    // (RACE_DATA::Flag::kOverlayHeadPartList, 1 << 26) keeps the base head on the race
    // and carries only the extra parts in the actor's record. Either way this ends with
    // a count above zero and no face part in it, which is no head at all.
    //
    // Compacting the unresolved entries out answers the first case. If the remainder
    // holds no face part (BGSHeadPart::HeadPartType::kFace, 1) the second one is in play,
    // and the count is cleared so the engine reads the race's list - the list the head is
    // drawn from in single player. The array is left where it is: the form owns it and
    // frees it with itself, so this only ever rearranges pointers it already has.
    void RepairWireHeadParts(TESNPC& aNpc) noexcept
    {
        if (!aNpc.headparts || aNpc.headpartsCount == 0)
            return;

        const uint32_t cReceived = aNpc.headpartsCount;

        uint32_t kept = 0;
        bool hasFacePart = false;

        for (uint32_t i = 0; i < cReceived; ++i)
        {
            BGSHeadPart* pPart = aNpc.headparts[i];
            if (!pPart)
                continue;

            hasFacePart = hasFacePart || pPart->type == 1;
            aNpc.headparts[kept++] = pPart;
        }

        if (kept != cReceived)
        {
            spdlog::warn("NPC {:X}: {} of {} head part(s) from the appearance buffer did not resolve on this client", aNpc.formID, cReceived - kept, cReceived);
            aNpc.headpartsCount = static_cast<uint8_t>(kept);
        }

        if (hasFacePart)
            return;

        // Zero is not "no head parts" to the engine: it is the switch to the race's own
        // list, which is the only list left that can draw a head for this actor.
        spdlog::warn("NPC {:X}: none of the {} head part(s) received for race {:X} is a face part, falling back to the race's head part list",
                     aNpc.formID,
                     kept,
                     aNpc.raceForm.race ? aNpc.raceForm.race->formID : 0);

        aNpc.headpartsCount = 0;
    }
}

TESNPC* TESNPC::Create(const String& acBuffer, const uint32_t aChangeFlags) noexcept
{
    auto pNpc = IFormFactory::Create<TESNPC>();

    pNpc->Initialize();
    pNpc->Deserialize(acBuffer, aChangeFlags);

    // Before anything else looks at this actor's appearance: a head-part list that
    // cannot draw a head has to be handed back to the engine in a shape it understands,
    // see RepairWireHeadParts.
    RepairWireHeadParts(*pNpc);

    // This forces facegen for some reason
    pNpc->originalRace = nullptr;

    return pNpc;
}

BGSHeadPart* TESNPC::GetHeadPart(uint32_t aType)
{
    if (headparts)
    {
        for (auto i = 0; i < headpartsCount; ++i)
        {
            if (headparts[i] && headparts[i]->type == aType)
                return headparts[i];
        }
    }

    return nullptr;
}
