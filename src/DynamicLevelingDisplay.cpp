/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license: https://github.com/azerothcore/azerothcore-wotlk/blob/master/LICENSE-AGPL3
 */

#include "DynamicLeveling.h"
#include "Creature.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "QuestDef.h"
#include "ScriptMgr.h"
#include "Unit.h"
#include "UpdateFieldFlags.h"
#include "UpdateFields.h"

namespace
{
    bool IsTrackedField(uint16 index)
    {
        return index == UNIT_FIELD_LEVEL || index == UNIT_FIELD_HEALTH || index == UNIT_FIELD_MAXHEALTH;
    }
}

class DynamicLevelingDisplay : public UnitScript
{
public:
    DynamicLevelingDisplay() : UnitScript("DynamicLevelingDisplay", true, {
        UNITHOOK_SHOULD_TRACK_VALUES_UPDATE_POS_BY_INDEX,
        UNITHOOK_ON_PATCH_VALUES_UPDATE
    }) { }

    // Object update fields (level, health, max health) are normally the same for
    // every observer watching a given creature, and are cached as such for
    // performance. Flagging these three lets the engine remember where they land in
    // that cached buffer so OnPatchValuesUpdate below can overwrite them per-observer,
    // without us needing to rebuild or duplicate the rest of the update packet.
    bool ShouldTrackValuesUpdatePosByIndex(Unit const* unit, uint8 /*updateType*/, uint16 index) override
    {
        if (!IsTrackedField(index))
            return false;

        Creature const* creature = unit->ToCreature();
        return creature && DynamicLeveling::IsEligibleForScaling(creature);
    }

    // Runs once per (creature, observing player) update packet, after the shared
    // cached buffer has already been copied in - patches just the three tracked
    // fields with this specific player's view of the creature, leaving every other
    // observer's copy of the same cached buffer untouched.
    void OnPatchValuesUpdate(Unit const* unit, ByteBuffer& valuesUpdateBuf,
        BuildValuesCachePosPointers& posPointers, Player* target) override
    {
        Creature const* creature = unit->ToCreature();
        if (!creature || !target)
            return;

        uint8 virtualLevel = DynamicLeveling::GetVirtualLevel(creature, target);
        if (virtualLevel == creature->GetLevel())
            return;

        if (auto it = posPointers.other.find(UNIT_FIELD_LEVEL); it != posPointers.other.end())
            valuesUpdateBuf.put(it->second, uint32(virtualLevel));

        if (auto it = posPointers.other.find(UNIT_FIELD_MAXHEALTH); it != posPointers.other.end())
            valuesUpdateBuf.put(it->second, DynamicLeveling::GetVirtualMaxHealth(creature, target));

        if (auto it = posPointers.other.find(UNIT_FIELD_HEALTH); it != posPointers.other.end())
            valuesUpdateBuf.put(it->second, DynamicLeveling::GetVirtualHealth(creature, target));
    }
};

// A level change doesn't touch any nearby creature, so nothing would otherwise
// trigger a fresh update packet for them - their nameplate/health bar would keep
// showing whatever was last sent until something unrelated (the creature takes
// damage, the player re-enters visibility range, ...) eventually refreshes it.
// Force one immediately for every creature this player can currently see.
// Mirrors Player::UpdateTriggerVisibility (PlayerUpdates.cpp), which does the same
// kind of forced per-player refresh today for GM-state-dependent fields.
class DynamicLevelingRefresh : public PlayerScript
{
public:
    DynamicLevelingRefresh() : PlayerScript("DynamicLevelingRefresh", {
        PLAYERHOOK_ON_LEVEL_CHANGED
    }) { }

    void OnPlayerLevelChanged(Player* player, uint8 /*oldLevel*/) override
    {
        RefreshNearbyCreatures(player);
        RefreshQuestLog(player);
    }

private:
    static void RefreshNearbyCreatures(Player* player)
    {
        UpdateData updateData;

        player->DoForAllVisibleWorldObjects([player, &updateData](WorldObject* object)
        {
            Creature* creature = object->ToCreature();
            if (!creature || !DynamicLeveling::IsEligibleForScaling(creature))
                return;

            creature->SetFieldNotifyFlag(UF_FLAG_PUBLIC);
            creature->BuildValuesUpdateBlockForPlayer(&updateData, player);
            creature->RemoveFieldNotifyFlag(UF_FLAG_PUBLIC);
        });

        if (!updateData.HasData())
            return;

        WorldPacket packet;
        updateData.BuildPacket(packet);
        player->SendDirectMessage(&packet);
    }

    // The quest log window doesn't re-query the server just because it's reopened -
    // it shows whatever SMSG_QUEST_QUERY_RESPONSE last told the client, which for a
    // quest already in the log could be from well before this level-up (or from
    // before this module's level-aware display hook even existed). Proactively
    // resending it for every active quest forces the client to refresh its cached
    // copy - level (and therefore color) and the XP preview number both come from
    // the same packet, so this fixes both in one push.
    static void RefreshQuestLog(Player* player)
    {
        for (uint16 slot = 0; slot < MAX_QUEST_LOG_SIZE; ++slot)
        {
            uint32 questId = player->GetQuestSlotQuestId(slot);
            if (!questId)
                continue;

            if (Quest const* quest = sObjectMgr->GetQuestTemplate(questId))
                player->PlayerTalkClass->SendQuestQueryResponse(quest);
        }
    }
};

void AddDynamicLevelingDisplayScripts()
{
    new DynamicLevelingDisplay();
    new DynamicLevelingRefresh();
}
