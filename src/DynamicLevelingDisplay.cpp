/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license: https://github.com/azerothcore/azerothcore-wotlk/blob/master/LICENSE-AGPL3
 */

#include "DynamicLeveling.h"
#include "Creature.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "Unit.h"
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

void AddDynamicLevelingDisplayScripts()
{
    new DynamicLevelingDisplay();
}
