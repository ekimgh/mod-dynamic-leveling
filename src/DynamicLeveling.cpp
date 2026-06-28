/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license: https://github.com/azerothcore/azerothcore-wotlk/blob/master/LICENSE-AGPL3
 */

#include "DynamicLeveling.h"
#include "ConfigValueCache.h"
#include "Creature.h"
#include "DBCStores.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "QuestDef.h"
#include "ScriptMgr.h"

namespace
{
    enum class DynamicLevelingConfig
    {
        ENABLED,
        THRESHOLD,
        QUEST_SCALING_ENABLED,

        NUM_CONFIGS,
    };

    class DynamicLevelingConfigData : public ConfigValueCache<DynamicLevelingConfig>
    {
    public:
        DynamicLevelingConfigData() : ConfigValueCache(DynamicLevelingConfig::NUM_CONFIGS) { }

        void BuildConfigCache() override
        {
            SetConfigValue<bool>(DynamicLevelingConfig::ENABLED, "DynamicLeveling.Enable", true);
            SetConfigValue<uint32>(DynamicLevelingConfig::THRESHOLD, "DynamicLeveling.Threshold", 4);
            SetConfigValue<bool>(DynamicLevelingConfig::QUEST_SCALING_ENABLED,
                "DynamicLeveling.QuestScaling.Enable", true);
        }
    };

    DynamicLevelingConfigData configData;
}

bool DynamicLeveling::IsEnabled()
{
    return configData.GetConfigValue<bool>(DynamicLevelingConfig::ENABLED);
}

bool DynamicLeveling::IsQuestScalingEnabled()
{
    return IsEnabled() && configData.GetConfigValue<bool>(DynamicLevelingConfig::QUEST_SCALING_ENABLED);
}

bool DynamicLeveling::IsEligibleForScaling(Creature const* creature)
{
    // Deliberately not gated on IsAlive(): a DoT applied while this creature was alive
    // and scaled must keep ticking at the same scaled damage after it dies, since the
    // creature dying mid-DoT is the normal case, not an edge case.
    return creature && !creature->IsControlledByPlayer();
}

uint8 DynamicLeveling::GetVirtualLevel(Creature const* creature, Player const* player)
{
    uint8 native = creature->GetLevel();

    if (!IsEnabled() || !IsEligibleForScaling(creature))
        return native;

    uint32 threshold = configData.GetConfigValue<uint32>(DynamicLevelingConfig::THRESHOLD);
    int32 target = int32(player->GetLevel()) - int32(threshold);

    // Upscale-only and never below level 1: a monster already at or above
    // (playerLevel - threshold) - including one that's a higher level than the
    // player entirely - is left at its native level untouched.
    return std::max<uint8>(native, uint8(std::max<int32>(target, 1)));
}

float DynamicLeveling::GetDamageRatio(Creature const* creature, Player const* player)
{
    uint8 nativeLevel = creature->GetLevel();
    uint8 virtualLevel = GetVirtualLevel(creature, player);
    if (virtualLevel == nativeLevel)
        return 1.0f;

    // Compare two plain table lookups (native level vs. virtual level), neither
    // including the rank-based elite/rare/boss health bonus (that's applied
    // separately, only at spawn time, in Creature::SelectLevel - not accessible
    // here). That keeps the ratio itself a clean "how does health scale with
    // level" factor. Comparing the creature's real current health (which DOES
    // include the rank bonus) against a hypothetical target health that doesn't
    // would make the bonus cancel itself out of the result - the elite's real
    // bonus needs to apply on top of this ratio, not be baked into it.
    CreatureTemplate const* templ = creature->GetCreatureTemplate();
    CreatureBaseStats const* nativeStats = sObjectMgr->GetCreatureBaseStats(nativeLevel, templ->unit_class);
    uint32 nativeBaseHealth = nativeStats->GenerateHealth(templ);
    if (!nativeBaseHealth)
        return 1.0f;

    CreatureBaseStats const* targetStats = sObjectMgr->GetCreatureBaseStats(virtualLevel, templ->unit_class);
    uint32 targetBaseHealth = targetStats->GenerateHealth(templ);

    return std::max(1.0f, float(targetBaseHealth) / float(nativeBaseHealth));
}

uint32 DynamicLeveling::GetVirtualHealth(Creature const* creature, Player const* player)
{
    return uint32(creature->GetHealth() * GetDamageRatio(creature, player));
}

uint32 DynamicLeveling::GetVirtualMaxHealth(Creature const* creature, Player const* player)
{
    return uint32(creature->GetMaxHealth() * GetDamageRatio(creature, player));
}

int32 DynamicLeveling::GetVirtualQuestLevel(Player const* player, Quest const* quest)
{
    int32 questLevel = quest->GetQuestLevel();
    if (!IsQuestScalingEnabled() || questLevel == -1)
        return questLevel; // scaling off, or already tracks the player's level 1:1

    uint32 threshold = configData.GetConfigValue<uint32>(DynamicLevelingConfig::THRESHOLD);

    // Same shape as GetVirtualLevel for monsters: anchor toward the player's level,
    // never the quest's own. A quest already within Threshold levels of the player
    // is untouched either way (result == questLevel).
    return std::max<int32>(questLevel, int32(player->GetLevel()) - int32(threshold));
}

uint32 DynamicLeveling::ScaleQuestXP(Player const* player, Quest const* quest, uint32 xp)
{
    if (!IsQuestScalingEnabled() || !xp)
        return xp;

    int32 questLevel = quest->GetQuestLevel();
    int32 virtualLevel = GetVirtualQuestLevel(player, quest);
    if (virtualLevel == questLevel)
        return xp; // not actually outleveled (or Level == -1) - already within the normal "green" band

    // Quest::XPValue's base-XP table lookup always reads the quest's own stored
    // Level - the level argument only ever scales the *discount* applied to that one
    // fixed row, so there's no way to ask it "what would a level-X quest give" by
    // varying the argument. Look the virtual level's row up directly instead (same
    // "two raw table lookups, no reimplemented discount math" shape as
    // GetDamageRatio above).
    QuestXPEntry const* virtualEntry = sQuestXPStore.LookupEntry(uint32(virtualLevel));
    if (!virtualEntry)
        return xp;

    uint32 realBase = quest->XPValue(player->GetLevel());
    if (!realBase)
        return xp;

    // virtualLevel is exactly (realLevel - threshold) whenever this line is reached,
    // so the gap between them is exactly Threshold - which Quest::XPValue's own
    // diffFactor formula already treats as a full, undiscounted (10/10) reward. The
    // raw table entry IS the full reward at that virtual level; no separate discount
    // factor needed.
    // (Skips XPValue's final rounding-to-nearest-5/25/50 step for this side - a
    // cosmetic difference of at most a few XP, not worth reimplementing here.)
    uint32 virtualBase = virtualEntry->Exp[quest->GetXPId()];

    return uint32(xp * (float(virtualBase) / float(realBase)));
}

class DynamicLevelingWorldScript : public WorldScript
{
public:
    DynamicLevelingWorldScript() : WorldScript("DynamicLevelingWorldScript", {
        WORLDHOOK_ON_BEFORE_CONFIG_LOAD
    }) { }

    void OnBeforeConfigLoad(bool reload) override
    {
        configData.Initialize(reload);
    }
};

void AddDynamicLevelingConfigScripts()
{
    new DynamicLevelingWorldScript();
}
