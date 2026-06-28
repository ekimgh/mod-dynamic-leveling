/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license: https://github.com/azerothcore/azerothcore-wotlk/blob/master/LICENSE-AGPL3
 */

#ifndef MOD_DYNAMIC_LEVELING_H
#define MOD_DYNAMIC_LEVELING_H

#include "Define.h"

class Creature;
class Player;
class Quest;

namespace DynamicLeveling
{
    bool IsEnabled();

    // A creature is only ever a candidate for upscaling, never downscaling.
    // Player-controlled creatures (pets, totems, guardians, ...) are always excluded:
    // they track their owner's real level already and are never "outleveled content"
    // in the sense this system cares about.
    bool IsEligibleForScaling(Creature const* creature);

    // The creature's combat-table level as seen by the given player: its own real
    // level, unless that's more than DynamicLeveling.Threshold levels below the
    // player, in which case it's raised to exactly (playerLevel - threshold).
    // Equivalent to max(nativeLevel, playerLevel - threshold) - never lowered, and a
    // monster already at or above the player's level is untouched either way.
    uint8 GetVirtualLevel(Creature const* creature, Player const* player);

    // How much bigger the creature's effective health/damage should be made to look,
    // for this player, to match what it would be at its virtual level. Always >= 1.0
    // (1.0 = not scaled). Based on health alone, via the same per-level stat table the
    // engine already uses to roll a creature's stats at spawn time.
    float GetDamageRatio(Creature const* creature, Player const* player);

    // The creature's real current/max health multiplied by GetDamageRatio, for
    // display purposes only (nameplate, portrait, health bar) - keeps the displayed
    // numbers consistent with the same ratio actually driving damage taken/dealt.
    uint32 GetVirtualHealth(Creature const* creature, Player const* player);
    uint32 GetVirtualMaxHealth(Creature const* creature, Player const* player);

    bool IsQuestScalingEnabled();

    // The quest's level as it should be displayed/used for scaling math: its own
    // stored Level, unless that's more than DynamicLeveling.Threshold levels below
    // the player, in which case it's raised to exactly (playerLevel - threshold) -
    // same shape as GetVirtualLevel for monsters. Returns the raw Level unchanged
    // for Level == -1 (the client already special-cases this; not a gap to begin
    // with) and whenever quest scaling is disabled.
    int32 GetVirtualQuestLevel(Player const* player, Quest const* quest);

    // Re-scales an already-computed quest XP reward so a quest more than
    // DynamicLeveling.Threshold levels below the player pays out as if the quest
    // itself were a virtual level of max(questLevel, playerLevel - threshold) -
    // the same shape as GetVirtualLevel for monsters, anchored toward the player's
    // level, not the quest's own. Rescales `xp` by the ratio between the DBC base-XP
    // table's row at that virtual level and Quest::XPValue's own (heavily
    // discounted) real-level result, rather than reimplementing XPValue's discount
    // math - preserves every other multiplier (daily/weekly rate, XP buff auras, ...)
    // already baked into `xp`.
    // No-op for quests with Level == -1 (already tracks the player's level with no
    // gap at all) and for quests at or within the threshold of the player already.
    uint32 ScaleQuestXP(Player const* player, Quest const* quest, uint32 xp);
}

#endif
