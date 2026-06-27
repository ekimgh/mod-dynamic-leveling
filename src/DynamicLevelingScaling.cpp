/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license: https://github.com/azerothcore/azerothcore-wotlk/blob/master/LICENSE-AGPL3
 */

#include "DynamicLeveling.h"
#include "Creature.h"
#include "Player.h"
#include "ScriptMgr.h"

class DynamicLevelingScaling : public AllCreatureScript
{
public:
    DynamicLevelingScaling() : AllCreatureScript("DynamicLevelingScaling") { }

    void OnCreatureGetLevelForTarget(Creature const* creature, WorldObject const* target, uint8& level) override
    {
        Unit const* targetUnit = target->ToUnit();
        if (!targetUnit)
            return;

        Player const* player = targetUnit->ToPlayer();
        if (!player)
            return;

        level = DynamicLeveling::GetVirtualLevel(creature, player);
    }
};

void AddDynamicLevelingScalingScripts()
{
    new DynamicLevelingScaling();
}
