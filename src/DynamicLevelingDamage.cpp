/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license: https://github.com/azerothcore/azerothcore-wotlk/blob/master/LICENSE-AGPL3
 */

#include "DynamicLeveling.h"
#include "Creature.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "Unit.h"
#include "World.h"
#include <algorithm>
#include <cmath>

namespace
{
    // Shared by all three hooks below so melee, spell, and periodic damage all apply
    // the exact same ratio the same way, regardless of which pipeline a hit came
    // through.
    double ApplyDamageRatio(Unit* target, Unit* attacker, double damage)
    {
        if (!attacker || !target)
            return damage;

        if (Creature const* creature = target->ToCreature())
        {
            if (Player const* player = attacker->ToPlayer())
            {
                float ratio = DynamicLeveling::GetDamageRatio(creature, player);
                if (ratio > 1.0f)
                    return std::max(1.0, std::ceil(damage / ratio));
            }
        }
        else if (Creature const* creature = attacker->ToCreature())
        {
            if (Player const* player = target->ToPlayer())
            {
                float ratio = DynamicLeveling::GetDamageRatio(creature, player);
                if (ratio > 1.0f)
                    return std::ceil(damage * ratio);
            }
        }

        return damage;
    }

    // Rage from dealing melee damage (Unit::RewardRage, Unit.cpp) is computed from the
    // same damage number we just divided down above, so it would otherwise come out
    // suppressed by roughly the same ratio - even though the attacker swung at normal
    // speed and accuracy. Top up the difference directly. This approximates only the
    // damage-proportional term of the real formula (skips the smaller weapon-speed
    // blending and crit-double/cap nuance) - good enough for resource feel, not meant
    // to be bit-perfect. Only the "player divides damage into a scaled creature"
    // direction needs this: the "creature multiplies damage into a player" direction
    // already feeds the (purely linear) rage-from-damage-taken formula correctly,
    // since that reads the same already-corrected damage number.
    void CompensateMeleeRage(Unit* attacker, double originalDamage, double scaledDamage)
    {
        if (originalDamage <= scaledDamage || !attacker->HasActivePowerType(POWER_RAGE))
            return;

        float level = float(attacker->GetLevel());
        float rageConversion = (0.0091107836f * level * level) + 3.225598133f * level + 4.2652911f;
        if (level > 70.0f)
            rageConversion += 13.27f * (level - 70.0f);

        float shortfall = float(originalDamage - scaledDamage) / rageConversion * 7.5f;
        shortfall *= sWorld->getRate(RATE_POWER_RAGE_INCOME);

        attacker->ModifyPower(POWER_RAGE, static_cast<int32>(shortfall * 10.0f));
    }
}

class DynamicLevelingDamage : public UnitScript
{
public:
    // These three hooks fire early - before armor mitigation, before the
    // combat-log/spell-damage-log packet is built, and before the value is stored
    // anywhere else - so the scaled number is what ends up in the combat log, the
    // floating damage text, *and* the actual health subtracted, consistently. They
    // also (unlike DealDamage) require explicit opt-in via enabledHooks below; the
    // original version of this file used DealDamage, which fires only once HP is
    // about to be subtracted - too late for the log/portrait, even though the HP
    // change itself came out correct. Not snapshotted per cast - recomputed fresh
    // each call, so a DoT whose ratio would change mid-flight (e.g. the player levels
    // up between ticks) can drift; that's a known, rare, deferred edge case. Creature
    // death does NOT affect the ratio (see IsEligibleForScaling).
    DynamicLevelingDamage() : UnitScript("DynamicLevelingDamage", true, {
        UNITHOOK_MODIFY_MELEE_DAMAGE,
        UNITHOOK_MODIFY_SPELL_DAMAGE_TAKEN,
        UNITHOOK_MODIFY_PERIODIC_DAMAGE_AURAS_TICK
    }) { }

    void ModifyMeleeDamage(Unit* target, Unit* attacker, uint32& damage) override
    {
        double scaled = ApplyDamageRatio(target, attacker, damage);

        if (target && attacker && target->ToCreature() && attacker->ToPlayer())
            CompensateMeleeRage(attacker, damage, scaled);

        damage = static_cast<uint32>(scaled);
    }

    void ModifySpellDamageTaken(Unit* target, Unit* attacker, int32& damage, SpellInfo const* /*spellInfo*/) override
    {
        damage = static_cast<int32>(ApplyDamageRatio(target, attacker, damage));
    }

    void ModifyPeriodicDamageAurasTick(Unit* target, Unit* attacker, uint32& damage,
        SpellInfo const* /*spellInfo*/) override
    {
        damage = static_cast<uint32>(ApplyDamageRatio(target, attacker, damage));
    }
};

void AddDynamicLevelingDamageScripts()
{
    new DynamicLevelingDamage();
}
