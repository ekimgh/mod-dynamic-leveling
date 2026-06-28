/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license: https://github.com/azerothcore/azerothcore-wotlk/blob/master/LICENSE-AGPL3
 */

#include "DynamicLeveling.h"
#include "Player.h"
#include "QuestDef.h"
#include "ScriptMgr.h"

class DynamicLevelingQuest : public PlayerScript
{
public:
    DynamicLevelingQuest() : PlayerScript("DynamicLevelingQuest", {
        PLAYERHOOK_ON_QUEST_COMPUTE_EXP,
        PLAYERHOOK_ON_QUEST_LEVEL_FOR_DISPLAY
    }) { }

    // Fires after Player::CalculateQuestRewardXP computes the normal,
    // level-gap-discounted XP - at every call site that computes it (the actual
    // reward-on-completion path in PlayerQuest.cpp, *and* both quest-preview paths
    // in GossipDef.cpp), so the quest-detail UI and the actual reward always agree.
    // Safe to adjust xpValue here regardless of which call site fired it: on the
    // preview paths it only ever gets displayed, never given.
    void OnPlayerQuestComputeXP(Player* player, Quest const* quest, uint32& xpValue) override
    {
        xpValue = DynamicLeveling::ScaleQuestXP(player, quest, xpValue);
    }

    // Fires at every place a quest's level gets written into a client-facing packet
    // (gossip menu, quest list, quest query response) - the quest-log color and the
    // "(Low Level)" gossip label are both computed client-side purely from this raw
    // number vs. the player's own level, with no separate server-side flag involved.
    void OnPlayerGetQuestLevelForDisplay(Player const* player, Quest const* quest, int32& level) override
    {
        level = DynamicLeveling::GetVirtualQuestLevel(player, quest);
    }
};

void AddDynamicLevelingQuestScripts()
{
    new DynamicLevelingQuest();
}
