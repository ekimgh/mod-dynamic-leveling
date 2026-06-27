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
    // "Creature deals damage to a player": multiply, applied early (before the
    // combat-log/floating-text packet is built). A player's health/max health are
    // never faked for any observer, so the number shown and the number actually
    // subtracted from their real health must be the same value - this is the only
    // direction where "modify early, stay consistent" is the right answer.
    double ApplyMultiplyDirection(Unit* target, Unit* attacker, double damage)
    {
        if (!attacker || !target)
            return damage;

        Player const* player = target->ToPlayer();
        Creature const* creature = attacker->ToCreature();
        if (!player || !creature)
            return damage;

        float ratio = DynamicLeveling::GetDamageRatio(creature, player);
        if (ratio > 1.0f)
            return std::ceil(damage * ratio);

        return damage;
    }

    // "Player deals damage to a scaled creature": divide, but NOT early. The
    // creature's *displayed* health/max health are faked bigger than its real,
    // stored values (DynamicLevelingDisplay), so the combat log needs to keep
    // showing the player's real, undivided damage to stay consistent with that
    // bigger display - only the amount actually removed from the creature's real
    // (small) health pool should be divided. Applying that here, in DealDamage
    // (which fires after the log packet for this hit has already been sent), gets
    // exactly that: log stays at the real number, only the health subtraction shrinks.
    double ApplyDivideDirection(Unit* target, Unit* attacker, double damage)
    {
        if (!attacker || !target)
            return damage;

        Creature const* creature = target->ToCreature();
        Player const* player = attacker->ToPlayer();
        if (!creature || !player)
            return damage;

        float ratio = DynamicLeveling::GetDamageRatio(creature, player);
        if (ratio > 1.0f)
            return std::max(1.0, std::ceil(damage / ratio));

        return damage;
    }

    // Rage from dealing melee damage (Unit::RewardRage, Unit.cpp) is computed from
    // whatever damage value DealDamage returns, so dividing it down here would
    // otherwise suppress rage by roughly the same ratio - even though the attacker
    // swung at normal speed and accuracy. Top up the difference directly. This
    // approximates only the damage-proportional term of the real formula (skips the
    // smaller weapon-speed blending and crit-double/cap nuance) - good enough for
    // resource feel, not meant to be bit-perfect.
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
    // These three opt-in hooks (unlike DealDamage below) fire early - before the
    // combat-log/spell-damage-log packet is built - so they're the right spot for
    // the "creature multiplies into player" direction. Not snapshotted per cast -
    // recomputed fresh each call, so a DoT whose ratio would change mid-flight (e.g.
    // the player levels up between ticks) can drift; known, rare, deferred edge case.
    DynamicLevelingDamage() : UnitScript("DynamicLevelingDamage", true, {
        UNITHOOK_MODIFY_MELEE_DAMAGE,
        UNITHOOK_MODIFY_SPELL_DAMAGE_TAKEN,
        UNITHOOK_MODIFY_PERIODIC_DAMAGE_AURAS_TICK
    }) { }

    void ModifyMeleeDamage(Unit* target, Unit* attacker, uint32& damage) override
    {
        damage = static_cast<uint32>(ApplyMultiplyDirection(target, attacker, damage));
    }

    void ModifySpellDamageTaken(Unit* target, Unit* attacker, int32& damage, SpellInfo const* /*spellInfo*/) override
    {
        damage = static_cast<int32>(ApplyMultiplyDirection(target, attacker, damage));
    }

    void ModifyPeriodicDamageAurasTick(Unit* target, Unit* attacker, uint32& damage,
        SpellInfo const* /*spellInfo*/) override
    {
        damage = static_cast<uint32>(ApplyMultiplyDirection(target, attacker, damage));
    }

    // Fires right before health is actually subtracted, well after the combat-log
    // packet for this hit was already sent - the right place for the "player deals
    // damage to a scaled creature" direction (see ApplyDivideDirection above).
    // DealDamage doesn't need enabledHooks - it's called unconditionally for every
    // registered UnitScript.
    uint32 DealDamage(Unit* attacker, Unit* victim, uint32 damage, DamageEffectType damagetype) override
    {
        double scaled = ApplyDivideDirection(victim, attacker, damage);

        if (damagetype == DIRECT_DAMAGE && victim && victim->ToCreature() && attacker && attacker->ToPlayer())
            CompensateMeleeRage(attacker, damage, scaled);

        return static_cast<uint32>(scaled);
    }
};

void AddDynamicLevelingDamageScripts()
{
    new DynamicLevelingDamage();
}
