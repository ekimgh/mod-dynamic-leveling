/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license: https://github.com/azerothcore/azerothcore-wotlk/blob/master/LICENSE-AGPL3
 */

#ifndef MOD_DYNAMIC_LEVELING_H
#define MOD_DYNAMIC_LEVELING_H

#include "Define.h"

class Creature;
class Player;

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
}

#endif
