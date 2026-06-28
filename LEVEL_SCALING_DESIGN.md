# Dynamic Level Scaling — Design Notes

Status: implemented (combat resolution, damage scaling, armor/resist, rage,
kill XP, display, level-change refresh, quest XP). Quest XP scaling is
implemented but not yet built/tested in-game (the rest has been). Per-character
opt-in/opt-out is designed but deliberately deferred — see "Deferred work"
at the end.

## Where this came from

This project restarted after seeing
[a Reddit post](https://www.reddit.com/r/wowservers/comments/1qxmwos/showcasing_agent_capabilities/)
describing another server's level-scaling module (HP-ratio damage scaling,
quest level-requirement rescaling, full item budget/percentile stat
rescaling via a hidden `SSBLL` enchant string) and a second writeup
attempting to reverse-engineer how Ascension WoW does something similar via
a "virtual level" combat-table trick.

Both were useful for *getting the project moving again* after an earlier,
abandoned attempt — but neither was used as a spec. The Ascension writeup in
particular turned out to be largely invented: cross-checking its claimed
formulas (a flat "-4 levels always," a single symmetric miss-chance rate in
both attack directions, crit-suppression math) against this codebase's real
combat formulas showed it was generic, plausible-sounding, and wrong in
several specific ways (see the melee miss chance breakdown below for one
concrete example). The original Reddit post's core architecture — spawn
every mob at level 60, downscale everything below that — was considered and
explicitly rejected (see "Why not store every mob at level 60" below). Item
and quest rescaling, the other two pillars of that post, were never adopted
as goals here at all; this project is combat/XP scaling only.

## Goal

Stop low-level content from becoming a trivial, pointless pushover once a
character has outleveled it, by scaling **weak monsters up** toward the
engaging character's level when the gap is large enough to matter.

## Hard rule: upscale only, never downscale

A monster's effective level/stats are only ever increased, never decreased,
no matter who's fighting it.

- A monster at or above the threshold band (see below) is left completely
  untouched — full native difficulty, full native lethality. A level 20
  character who wanders into Icecrown Citadel gets no help from this system
  and should not — that's intended, not a bug. High-level content must
  always remain exactly as hard as it was designed, regardless of who walks
  in.
- A monster far enough below the player gets scaled up — old/low-level
  content stays relevant instead of becoming a one-shot pushover as the
  character outlevels it.
- Below the threshold, nothing happens at all — vanilla AzerothCore
  behavior, no virtual layer engaged for that pairing.

## Activation threshold & virtual level target

**Current model** (`DynamicLeveling::GetVirtualLevel`, in `DynamicLeveling.cpp`):

```
virtualLevel = max(nativeLevel, playerLevel - threshold)
```

`threshold` is `DynamicLeveling.Threshold` (config, default `4`). This single
expression does both jobs at once: a monster more than `threshold` levels
below the player gets raised to exactly `playerLevel - threshold`; a monster
already at or above that gets `max(native, ...) = native`, i.e. left alone.
Upscale-only falls out of using `max()` for free — there's no separate check
needed for "is this monster already higher level than the player."

**History — why this isn't `Acore::XP::GetGrayLevel`-based anymore:** the
first working version tied activation to the engine's real "grey" (no XP)
formula, `Acore::XP::GetGrayLevel(playerLevel)` — the idea being "scale
exactly when a monster would otherwise give zero XP." That's a defensible
goal, but it produces a *non-linear*, non-configurable gap (roughly 6-12
levels depending on bracket) and a target level pinned exactly to the
player's own level. When asked to validate this against a concrete example
(a level 50 character fighting Goldshire boars), the grey-level model's
behavior didn't match the intuitive expectation of "the monster should land
a few levels under me, by a number I can tune" — it scaled to exactly 50,
not ~46. The flat, configurable `max(native, playerLevel - threshold)` model
replaced it entirely; `Acore::XP::GetGrayLevel` is no longer referenced
anywhere in the module's scaling logic (it's still used, correctly, inside
the *core* XP-on-kill patch — see that section below — which is a different
question: "is this kill grey to me" rather than "should this monster be
scaled up").

## Core architecture: three layers, monster's real level untouched

1. **Reference level** — the monster's existing, real, designed level
   (`GetLevel()`). Never changed. Everything *other than combat math* keeps
   using this.
2. **Virtual combat level** — per-observer (per attacking player), used only
   for combat-table resolution (hit/miss/crit/dodge/glancing/crushing/spell
   resist) and the damage ratio below. Computed by `GetVirtualLevel` above.
   Delivered to the engine via `Unit::getLevelForTarget()`.
3. **HP / damage ratio** — per-observer, boosts a weak monster's effective
   HP/damage up toward what it would be at the virtual level. Always ≥ 1.

### Why not store every mob at level 60

The original inspiration post's design pins every monster's *real* level to
60 and downscales from there for low-level players. Rejected: `GetLevel()`
is read by plenty of non-combat systems (aggro/detection, AI conditionals,
certain spell scaling, quest/vendor checks) that have nothing to do with
combat math, so forcing it to an artificial constant risks rippling into all
of that for no benefit. It also only makes sense if you're willing to
downscale, which the hard rule above rules out anyway.

### Why per-observer instead of literally re-leveling the monster

If a monster were only ever fought by one player at a time, you could skip
layers 2 and 3 entirely and just rewrite its real stats to match whoever's
fighting it (`Creature::SelectLevel()` already does this kind of stat
recompute via `CreatureBaseStats::GetBaseStats(level, unitClass)`). This was
proposed and explicitly **rejected**: a monster's HP pool and level are
shared, broadcast state. The moment two players of different levels fight
the *same monster instance* simultaneously — routine on a populated,
bot-heavy server — there's no single "real" level that's correct for both.
This was raised directly and called "extremely unplayable," not just
theoretically imperfect.

### Why one core hook instead of a module-only workaround

Before settling on a core hook, a fully module-side alternative was
designed: patch combat-table math via `UnitScript::OnBeforeRollMeleeOutcomeAgainst`,
plus dynamically-maintained auras (`SPELL_AURA_MOD_ATTACKER_MELEE_HIT_CHANCE`
and friends) to reach special abilities and magic spells, which have no
hook of their own. This technically needs zero core changes, but only by
recomputing/duplicating pieces of several different engine formulas and
refreshing aura values opportunistically (with a real, narrow correctness
gap: two players at different levels attacking the same monster with
special abilities at the same instant could transiently read a stale aura
value). Walked through in detail and rejected as overcomplicated for a
problem that already had a clean built-in extension point.

**What was actually built**: `Unit::getLevelForTarget(WorldObject const* target)`
is not stored state — it's a pure per-call function of `(this, target)`,
already used by *every* combat-table path that matters (melee/ranged
auto-attack, melee/ranged special abilities, and magic spell hit — confirmed
via the actual call sites, see the mechanic breakdown below). It already did
almost exactly what's needed, for world bosses only
(`Creature::getLevelForTarget()`, [Creature.cpp:3146](src/server/game/Entities/Creature/Creature.cpp#L3146)).
Being a pure function with no shared mutable state, it has **no
multi-observer problem at all** — two different-level players fighting the
same monster each get their own correct answer from their own call,
simultaneously, with no conflict.

The only thing it lacked was a script hook letting a module override its
result. Added one, following the exact pattern of the dozens of existing
`OnBefore*`/`On*` hooks already in this codebase — see "The core patch" below.

## The core patch

Everything below lives in the AzerothCore fork, not the module (see
`README.md` for why a module needs a core patch at all, and exactly which
fork/commit). All of it is policy-free plumbing; every actual decision
(threshold, exclusions, ratios) lives in the module.

- **New hook**: `AllCreatureScript::OnCreatureGetLevelForTarget(Creature const*, WorldObject const*, uint8&)` —
  declared in [AllCreatureScript.h](src/server/game/Scripting/ScriptDefines/AllCreatureScript.h),
  dispatched via [AllCreatureScript.cpp](src/server/game/Scripting/ScriptDefines/AllCreatureScript.cpp),
  declared on `ScriptMgr` in [ScriptMgr.h](src/server/game/Scripting/ScriptMgr.h).
  `Creature::getLevelForTarget()` calls it right before returning; world-boss
  behavior is otherwise byte-for-byte unchanged.
- **Armor mitigation**: `CalcArmorReducedDamage` ([Unit.cpp:2293](src/server/game/Entities/Unit/Unit.cpp#L2293)) —
  `attacker->GetLevel()` → `attacker->getLevelForTarget(victim)`.
- **Spell resist chance**: `GetEffectiveResistChance` ([Unit.cpp:2327-2330](src/server/game/Entities/Unit/Unit.cpp#L2327-L2330)) —
  both level reads swapped to `getLevelForTarget`, with a null-`owner` guard
  (this function legitimately gets called with no caster, e.g. environmental
  damage, and `getLevelForTarget` isn't safe to call on a null target).
- **XP on kill**: `Acore::XP::Gain` ([Formulas.cpp:85](src/server/game/Miscellaneous/Formulas.cpp#L85)) —
  `unit->GetLevel()` → `unit->getLevelForTarget(player)`.
- **Group XP gray-check**: `KillRewarder::_InitGroupData` ([KillRewarder.cpp:107](src/server/game/Entities/Player/KillRewarder.cpp#L107)) —
  `_victim->GetLevel()` → `_victim->getLevelForTarget(member)`, so each group
  member's own "is this gray to me" check is judged against their own level.

**Pitfall — this one was nearly missed entirely.** XP-on-kill was the
*original* motivating goal of this whole project, and it was completely
unaddressed for most of the build: combat resolution, damage, armor/resist,
and display were all working and tested before anyone thought to check
whether a kill actually paid out experience. It didn't — `BaseGain` returns
`0` whenever `mob_level <= GetGrayLevel(pl_level)`, which is *exactly* the
condition under which this system chooses to scale a monster up in the first
place. Every successfully-scaled kill was paying zero XP the entire time,
silently, because nothing about combat reveals a reward problem until after
the kill. Lesson: post-kill reward paths (XP, reputation, honor) don't share
any code with the combat pipeline and have to be checked separately —
"combat feels right" is not evidence that rewards are right.

## Combat-table resolution

All of the below flows through `getLevelForTarget` automatically, with no
per-mechanic patching needed, because they all already read skill/level via
that one function.

**How creature "skill" actually works**: `Unit::GetWeaponSkillValue` and
`Unit::GetDefenseSkillValue` ([Unit.cpp:3958-4001](src/server/game/Entities/Unit/Unit.cpp#L3958-L4001),
[Unit.cpp:3797](src/server/game/Entities/Unit/Unit.cpp#L3797)) branch on
`ToPlayer()`: players read a real trained per-weapon skill; any non-player
`Unit` (every creature, including pets/totems) falls through to
`GetUnitMeleeSkill(target) = getLevelForTarget(target) * 5` — a synthetic
value with no backing skill row at all. There's no separate "creature skill"
data to patch.

**Melee miss chance** — [Unit.cpp:15286](src/server/game/Entities/Unit/Unit.cpp#L15286) (`MeleeSpellMissChance`)
```
diff = victim_skill - attacker_skill        // skill = virtual_level * 5
missChance = base(5.0)
if victim is Player:    missChance += diff > 0 ? diff * 0.04 : diff * 0.02
if victim is Creature:  missChance += diff > 10 ? 1 + (diff - 10) * 0.4 : diff * 0.1
clamp [0, 60]
```
Note the asymmetry: creature-as-defender uses a much steeper rate than
player-as-defender. This is the exact formula the Ascension writeup's generic
"5% + diff*0.1%" approximation got wrong in one direction — it happened to
match in the player-attacks-creature case (by coincidence: the gap stayed
under the kink) and was meaningfully off in the other.

**Melee crit chance / crit suppression** — [Unit.cpp:3948](src/server/game/Entities/Unit/Unit.cpp#L3948)
```
crit += (attacker_max_skill_for_level - victim_defense_skill) * 0.04
```

**Glancing Blows** — [Unit.cpp:3103-3120](src/server/game/Entities/Unit/Unit.cpp#L3103-L3120)
```
triggers when: attacker.RealLevel < victim.getLevelForTarget(attacker)
chance = min(40%, (10 + (victim_defense_skill - attacker_skill)) * 1%)
```
Keyed on the attacker's **real** level vs the victim's **virtual** level.
Since the virtual level is capped at the engaging player's real level, this
essentially never triggers for a player fighting a monster this system has
boosted — the cap is exactly what keeps glancing blows from firing
unexpectedly on upscaled trash.

**Crushing Blows** — [Unit.cpp:3123-3146](src/server/game/Entities/Unit/Unit.cpp#L3123-L3146)
```
triggers when: attacker.getLevelForTarget(victim) >= victim.getLevelForTarget(attacker) + 4
              and attacker is not player-controlled
chance = max(15%, (attacker_max_skill_for_level - victim_defense_skill) * 2% - 15%)
         requires skill gap >= 15
```
Mirror image — mobs hitting players harder when virtually 4+ levels above.
Same cap matters here in reverse: virtual level must never reach the
player's real level + 4, or boosted trash could start landing crushing
blows on the player it was only supposed to be made *relevant* against.

**Spell hit/resist chance** — [Unit.cpp:3507-3550](src/server/game/Entities/Unit/Unit.cpp#L3507-L3550) (`MagicSpellHitResult`)
A *separate* system from melee, keyed on raw level difference, not skill:
```
levelDiff = victim.getLevelForTarget(caster) - caster.getLevelForTarget(victim)
hitChance = levelDiff < 3 ? 96 - levelDiff : 94 - (levelDiff - 2) * MISS_CHANCE_MULTIPLIER
```
Already read through `getLevelForTarget` on both sides before this project
touched anything — confirms the override only needed to live on the
Creature side.

**Spell crit chance (defense-skill term)** — [Unit.cpp:9360](src/server/game/Entities/Unit/Unit.cpp#L9360)
```
crit_chance += (caster_max_skill_for_level - victim_defense_skill) * 0.04
```
Same constant as melee crit suppression. Applies only to `DmgClass MELEE/RANGED`
abilities (Sinister Strike, Aimed Shot, etc., via `SpellTakenCritChance`,
[Unit.cpp:9358-9360](src/server/game/Entities/Unit/Unit.cpp#L9358-L9360)) — pure
`DmgClass MAGIC` spells (Fireball, Frostbolt, heals) have no defense-skill
term in their crit formula at all, so there was never anything to fix there.

**Dodge/Parry and the player's own ratings** — confirmed *not* affected and
left alone: for creatures, dodge/parry are flat constants by classification
(world boss vs not), not opponent-relative
([Unit.cpp:3812](src/server/game/Entities/Unit/Unit.cpp#L3812),
[Unit.cpp:3829](src/server/game/Entities/Unit/Unit.cpp#L3829)). A player's
own dodge/parry/hit/crit rating conversions are self-referential to their
own level/skill, never the opponent's, so they're correct regardless of
what virtual level the opponent has.

**Aggro radius / detection range** — also confirmed *already correct*,
not something this project needed to touch. `Creature::GetAggroRange` and
`Creature::GetAttackDistance` ([Creature.cpp:3387](src/server/game/Entities/Creature/Creature.cpp#L3387),
[Creature.cpp:3597](src/server/game/Entities/Creature/Creature.cpp#L3597))
both compute their level difference via `getLevelForTarget()` on both sides
already, predating this project (almost certainly written that way to
support world bosses correctly). Every caller of `getLevelForTarget()`
picks up the virtual level automatically, including these — a scaled
monster's aggro radius is already player-appropriate, not stuck at the tiny
floor a real, far-below-level monster would otherwise have. This was
originally and incorrectly listed as deferred/unaddressed; it never needed
any work.

## Damage scaling

`DynamicLeveling::GetDamageRatio(creature, player)` (in `DynamicLeveling.cpp`):

```
virtualLevel = GetVirtualLevel(creature, player)
nativeStats  = sObjectMgr->GetCreatureBaseStats(creature->GetLevel(), creature->GetCreatureTemplate()->unit_class)
targetStats  = sObjectMgr->GetCreatureBaseStats(virtualLevel, creature->GetCreatureTemplate()->unit_class)
nativeHealth = nativeStats->GenerateHealth(creature->GetCreatureTemplate())   // plain table lookup, both sides
targetHealth = targetStats->GenerateHealth(creature->GetCreatureTemplate())   // plain table lookup, both sides
ratio        = max(1.0, targetHealth / nativeHealth)
```

`CreatureBaseStats::GetBaseStats` (via `ObjectMgr::GetCreatureBaseStats`,
backed by the `creature_classlevelstats` table) is the same per-(level,
class) stat lookup `Creature::SelectLevel()` already uses to roll a
creature's real stats at spawn time — no new formula needed for "what would
this look like at level X."

**Pitfall — elite/rare/boss bonuses were silently canceling out of the
ratio.** The first version computed `nativeHealth` from the creature's
*real* current health (`creature->GetCreateHealth()`) instead of a second
plain table lookup. That real value already includes a flat rank-based
bonus — elites, rares, and world bosses get more HP than a normal creature
at the same level (`Creature::_GetHealthMod()`, applied once in
`Creature::SelectLevel()` at spawn time, not accessible outside that class).
`targetHealth` never had that bonus (it's a plain table lookup). Dividing
"includes the bonus" by "doesn't include the bonus" makes the bonus cancel
itself out of the ratio — concretely, a normal mob and an elite mob with the
*same native level* ended up with the *exact same* scaled HP, because the
elite's 2x (or whatever) edge vanished in the division. The fix: compute
*both* sides from plain table lookups (neither includes the rank bonus), so
the ratio itself is a clean "how does health scale with level" factor.
Multiplying the creature's real current/max health (which *does* still
correctly include the rank bonus) by that clean ratio now preserves the
bonus instead of erasing it. This also fixes the same issue for damage
output, for free: an elite's bonus damage (`Creature::_GetDamageMod()`,
baked into `CreatureTemplate::DamageModifier` at template load time) was
never part of the ratio to begin with, but the *old, contaminated* ratio
(carrying a leftover health-specific rank factor) was being applied to
damage too, suppressing it by an irrelevant amount for every elite/rare/
boss. The clean ratio removes that cross-contamination.

The ratio is applied **in different places depending on direction**, which
was the result of working through a real bug, not an arbitrary choice:

- **Creature deals damage to a player** (multiply): applied early, in
  `UnitScript::ModifyMeleeDamage` / `ModifySpellDamageTaken` /
  `ModifyPeriodicDamageAurasTick` — all three fire *before* their respective
  combat-log/spell-damage-log packets are built. A player's health/max
  health are never faked for any observer, so the number shown and the
  number actually subtracted from real health must be the same value, and
  applying it early guarantees that.
- **Player deals damage to a scaled creature** (divide): applied in
  `UnitScript::DealDamage`, which fires *after* the combat-log packet for
  that hit has already been sent. This is deliberate, not a leftover bug:
  the creature's *displayed* health/max health are faked bigger than its
  real values (see "Display" below), so the combat log needs to show the
  player's real, undivided damage to stay consistent with that inflated
  display — only the amount actually removed from the creature's real
  (small) health pool should be divided.

**Pitfall — got this backwards once, in a non-obvious way.** The first
working version used the early `Modify*Damage` hooks for *both* directions,
on the reasoning that "log and HP-applied value should always agree." That
turned out to be only half right. In-game testing showed: a player's combat
log/floating damage text against a scaled creature read like a tiny native
hit (e.g. "5-7 damage") while the creature's health bar correctly drained at
the *bigger*, scaled-up rate. The mechanic was correct the whole time — the
percentage drained right — but the displayed number didn't reconcile with
the displayed (inflated) max health sitting right next to it. The fix wasn't
to make log and HP agree (they'd already been forced to agree, in the wrong
direction for this case) — it was to recognize that *which* value the log
should show depends on whether the target's health is being faked for that
observer at all. Player health never is, so multiply-direction logging
should show the post-ratio number. Creature health always is when scaling
is active, so divide-direction logging should show the pre-ratio number.

## Rage generation

`CompensateMeleeRage` (in `DynamicLevelingDamage.cpp`), called from the same
`DealDamage` hook that divides player→creature melee damage:

```
if originalDamage <= scaledDamage or attacker has no Rage power: skip
rageConversion = (0.0091107836 * level^2) + 3.225598133 * level + 4.2652911
                 (+ 13.27 * (level - 70) if level > 70)
shortfall = (originalDamage - scaledDamage) / rageConversion * 7.5 * RATE_POWER_RAGE_INCOME
ModifyPower(POWER_RAGE, shortfall * 10)
```

**Pitfall this exists to fix**: `Unit::RewardRage` ([Unit.cpp:16081](src/server/game/Entities/Unit/Unit.cpp#L16081))
computes rage-from-dealing-damage as a function of the same damage number
that flows into `Unit::DealDamage` — which, for the divide direction, is
the post-ratio (suppressed) value. Dividing damage to make a monster's
small real health pool last the right number of hits would otherwise also
suppress rage by the same ratio, even though the attacker swung at completely
normal speed and accuracy. This approximates only the damage-proportional
term of the real formula (skips the smaller weapon-speed blending and
crit-double/cap nuance) — close enough for resource *feel*, not meant to be
bit-perfect. Gated to `damagetype == DIRECT_DAMAGE` (plain melee swings) to
match the real formula's scope, which doesn't grant this kind of rage for
spells or special abilities either.

Checked and confirmed generic, not Warrior-specific: gated on
`HasActivePowerType(POWER_RAGE)`, the same check the engine's own rage code
uses, so it also covers a feral Druid in Bear Form (Cat Form uses Energy +
combo points, which aren't magnitude-dependent and so aren't affected by
damage scaling in the first place).

A real, separately-running module (`mod-individual-progression`) implements
the *exact same three* `Modify*Damage` hooks for its own vanilla/TBC power
adjustment feature. Investigated as a possible source of a damage-display
bug; turned out to be a no-op given this server's configured values
(`VanillaPowerAdjustment`/`TBCPowerAdjustment` both `1`, which its own
formula reduces to an identity). Not a current problem, but worth
remembering: if those values are ever changed away from `1`, whichever
module's `Modify*Damage` hook runs second in script registration order
would multiply on top of the other's result.

## Display (nameplate level, health bar)

`DynamicLevelingDisplay.cpp` implements two `UnitScript` hooks:

- `ShouldTrackValuesUpdatePosByIndex` — flags `UNIT_FIELD_LEVEL`,
  `UNIT_FIELD_HEALTH`, `UNIT_FIELD_MAXHEALTH` for tracking, for eligible
  creatures only.
- `OnPatchValuesUpdate` — overwrites those three tracked field positions,
  per observing player, with `GetVirtualLevel`/`GetVirtualHealth`/
  `GetVirtualMaxHealth` (the latter two just `creature->GetHealth()` /
  `GetMaxHealth()` multiplied by `GetDamageRatio`, so the displayed numbers
  always match the same ratio actually driving damage).

This reuses an existing, generic per-observer field-patching system the
engine already uses today for ordinary things like hiding loot-tapped flags
per player — `Object::BuildValuesUpdate`/`PatchValuesUpdate`
([Unit.cpp:16781-16942](src/server/game/Entities/Unit/Unit.cpp#L16781-L16942)).
No core change was needed for this piece at all.

**Pitfall — both of these hooks silently did nothing for an entire test
pass.** `ShouldTrackValuesUpdatePosByIndex` and `OnPatchValuesUpdate` (along
with `ModifyMeleeDamage`, `ModifySpellDamageTaken`, and
`ModifyPeriodicDamageAurasTick`, used elsewhere in this module) are *not*
called unconditionally for every registered `UnitScript`, unlike `DealDamage`.
They're gated behind `CALL_ENABLED_HOOKS`, which only invokes scripts that
explicitly opted in via a `std::vector<uint16> enabledHooks` argument to the
`UnitScript`/`PlayerScript` constructor. The first version of every one of
these hooks was written without that argument and compiled cleanly — there's
no compiler warning, no runtime error, the hook is just never called. The
bug looked exactly like "the math is wrong" (real level kept showing instead
of virtual) when the actual problem was "this code never runs." Lesson:
when implementing a new hook type for the first time, check its
`ScriptMgr::OnX` dispatch implementation for `CALL_ENABLED_HOOKS` vs. a
plain unconditional loop *before* assuming a no-op result means the logic
is wrong.

**Known limitation, deliberately not chased further**: a previous,
unrelated attempt at this same feature (in a different project) hit a
related symptom — nearby monsters showed a scaled level/nameplate correctly,
but a monster farther away (still visible, just not "nearby") kept showing
its real level until something forced a refresh. That failure mode doesn't
apply here, because this implementation hooks the actual per-player
visibility/update-broadcast path (`BuildValuesUpdate`) rather than some
narrower "nearby creatures" scan — a newly-visible creature gets the correct
patched value from its very first packet to a given player, regardless of
distance. The one case that *does* need an explicit refresh is covered next.

## Level-change refresh

`DynamicLevelingRefresh` (`PlayerScript`, in `DynamicLevelingDisplay.cpp`),
hooked to `OnPlayerLevelChanged` — fires for both natural XP-driven
level-ups and the GM `.character level` command (both go through
`Player::GiveLevel`).

**Pitfall this exists to fix**: a level change doesn't touch any nearby
creature at all, so nothing would otherwise trigger a fresh update packet
for one — a creature's nameplate/health bar would keep showing whatever was
last sent until some unrelated event (it takes damage, the player re-enters
visibility range) eventually refreshed it. Found via GM-testing: leveling up
via `.character level` while standing near a monster left its nameplate
showing the old value.

Fix: force one immediately, for every creature the leveling player can
currently see (`DoForAllVisibleWorldObjects`, walking the player's own
visible-objects map), via the same `SetFieldNotifyFlag` /
`BuildValuesUpdateBlockForPlayer` / `RemoveFieldNotifyFlag` sequence the
engine itself already uses for an analogous case —
`Player::UpdateTriggerVisibility` ([PlayerUpdates.cpp:1747](src/server/game/Entities/Player/PlayerUpdates.cpp#L1747)),
which force-refreshes GM-state-dependent fields today. All public API, no
core change needed.

## Quest XP scaling

Extends the same "never grey, can still be green" philosophy to quest XP,
reusing the same `DynamicLeveling.Threshold` value. No core change needed —
investigated first (this section records that investigation, not just the
result), and a clean existing hook covered it completely.

**The actual quest XP formula** — `Quest::XPValue` ([QuestDef.cpp:199](src/server/game/Quests/QuestDef.cpp#L199)):
```
quest_level = (quest.Level == -1) ? playerLevel : quest.Level
diffFactor  = clamp(2 * (quest_level - playerLevel) + 20, 1, 10)
xp          = baseXpForQuestLevel * diffFactor / 10
```
Two things worth knowing before touching this: a quest with `Level == -1`
already tracks the player's level exactly (no gap, ever - not a target for
this fix at all). And `diffFactor` never actually reaches `0` - the engine's
own floor is 10% of base XP, not zero. So "grey" here doesn't mean "zero,"
it means "small enough to feel pointless," same complaint as the original
motivation for monster scaling. Also notable: full (`diffFactor` capped at
10, i.e. 100% of base) XP is already paid out for any player up to 5 levels
above the quest - the discount only starts past that. With the default
`Threshold` of `4`, capping the effective level at `questLevel + 4` lands
comfortably inside that already-full-XP zone, so this isn't inventing a new
bonus tier - it's just preventing the existing discount from ever engaging
within the same level band the monster-scaling threshold already protects.

**The fix** (`DynamicLeveling::ScaleQuestXP`, `DynamicLevelingQuest.cpp`):
rather than re-deriving the formula above, call the real `Quest::XPValue`
twice - once at the player's real level, once at a capped
`min(realLevel, questLevel + threshold)` - and rescale the *already-computed*
XP value (which has the daily/weekly rate and any XP-buff auras already
applied) by the ratio between the two. Same "derive a ratio, don't
reimplement the formula" approach used for the rage compensation earlier.

Hooked via `PlayerScript::OnPlayerQuestComputeXP` ([PlayerScript.h:456](src/server/game/Scripting/ScriptDefines/PlayerScript.h#L456)),
which (same `enabledHooks` opt-in requirement as everything else in this
module) fires with `xpValue` by reference. Checked all three call sites that
invoke it - the actual reward-on-completion path
([PlayerQuest.cpp:751](src/server/game/Entities/Player/PlayerQuest.cpp#L751))
*and* both quest-detail preview paths in `GossipDef.cpp` (lines
[471](src/server/game/Entities/Creature/GossipDef.cpp#L471) and
[724](src/server/game/Entities/Creature/GossipDef.cpp#L724)) call this same
hook right after computing the base XP - so the quest-log preview and the
actual reward always agree, with one hook implementation covering both.

**Gold rewards — investigated twice (first pass was imprecise). No fix
needed, but for a more specific reason than first stated.** First check:
does quest gold have the same "outleveling discounts it" problem XP does?
Confirmed it doesn't, full stop - queried this server's live `quest_template`
table directly. 9,117 of 9,505 quests (96%) pay a flat `RewardMoney` value
(`Quest::GetRewOrReqMoney`, [QuestDef.cpp:239](src/server/game/Quests/QuestDef.cpp#L239))
that never changes with level, in *either* direction - not discounted when
outleveled, never boosted either. The other 388 (4%) use
`RewardMoneyDifficulty`, which looks up a reward keyed by the player's
*current* level (`ObjectMgr::GetQuestMoneyReward`) rather than the quest's -
**but a follow-up query showed every single one of those 388 quests also
has `Level == -1`** (the "already tracks the player's level" sentinel,
the same one `ScaleQuestXP` already skips for XP). So the two mechanisms
never actually intersect: there is no quest in this data where a *fixed*
level quest's gold changes because you outleveled it. The first summary of
this implied the tiered mechanism was relevant to outleveled quests; it
isn't - it only applies to quests that were never going to have an
outleveling problem in the first place.

**Gold bonus for upscaled quests — built, tested in-game, then fully reverted.**
First real-quest test (a level 10 quest at level 30) produced an ~1g84s
bonus on top of a 3s50c base reward - the XP boost it was sized from
(133 -> 3204) was already much bigger than expected once seen on a real
quest instead of in the abstract, and running that through a 6-copper-per-XP
conversion amplified it into something that read as a clear economy problem,
not a quality-of-life fix. Pulled `IsQuestGoldBonusEnabled`/`GrantQuestGoldBonus`
from `DynamicLeveling.h/.cpp`, the `OnPlayerCompleteQuest` handler from
`DynamicLevelingQuest.cpp`, and the config option entirely - no core change
needed undoing, since this reused the already-existing `OnPlayerCompleteQuest`
hook rather than adding a new one. Left the design reasoning and the two
exploit-shaped pitfalls below in place since they're real, transferable
lessons if a gold mechanic gets revisited with a gentler formula.

Since there's no existing discount to reverse, this was a *new* bonus rather
than a fix - the formula and the gating below were both explicit design
decisions, not something the engine already mandated. Reuses the exact
conversion the engine already uses for its own "give gold instead of XP at
max level" mechanic, `Quest::GetRewMoneyMaxLevel()`
([QuestDef.cpp:258](src/server/game/Quests/QuestDef.cpp#L258)) -
`XP * 6 copper`, a documented real WoW formula:

```
bonus = (scaledXp - originalXp) * 6 copper   // the *boost*, not the full scaled XP
```

Using the delta rather than the full scaled value means the bonus is
mathematically zero whenever `ScaleQuestXP` didn't actually touch the quest
(within the threshold band, or `Level == -1`) - by construction, not a
second condition that could drift out of sync with `ScaleQuestXP`'s own
gating.

**Two exploit-shaped pitfalls found and closed while wiring this up - both
worth knowing about if this is ever touched again:**

1. **Preview vs. completion.** `OnPlayerQuestComputeXP` (used for the XP fix)
   fires from *three* call sites - the real reward, and two pure UI-preview
   paths in `GossipDef.cpp` that only ever display the number. Adjusting a
   `uint32&` there is safe regardless of which one fired it. Calling
   `ModifyMoney` there would not be - it would mean simply opening a quest's
   detail window grants real gold, repeatably, with nothing ever turned in.
   Fixed by granting the bonus from a *different* hook,
   `PlayerScript::OnPlayerCompleteQuest` ([PlayerScript.h:248](src/server/game/Scripting/ScriptDefines/PlayerScript.h#L248)),
   confirmed (by reading its one call site,
   [PlayerQuest.cpp:880](src/server/game/Entities/Player/PlayerQuest.cpp#L880))
   to fire only at the very end of `Player::RewardQuest`, after the real
   reward has already been granted and saved - never from a preview path.
2. **Repeat completions of a repeatable quest.** A repeatable
   (non-daily/weekly/monthly) quest only gives XP on its *first*
   completion - the engine zeroes it on repeats via a check
   (`rewarded = IsQuestRewarded(...) && !IsDFQuest() && !(IsDaily() || ...)`,
   [PlayerQuest.cpp:746](src/server/game/Entities/Player/PlayerQuest.cpp#L746))
   that happens in the caller, before `CalculateQuestRewardXP` is even
   invoked. Since the safe hook above fires *after* that point, recomputing
   XP from scratch there (`OnPlayerCompleteQuest` has no XP value handed to
   it - it has to be recomputed to know the bonus size) has no visibility
   into whether this was the first completion or a repeat, and would
   otherwise compute a nonzero "would-be" boost every time, even on repeats
   that give zero actual XP - i.e. free gold for repeating a cheap quest
   forever. Closed the simple, conservative way rather than trying to
   exactly replicate that check: `GrantQuestGoldBonus` skips entirely for
   any `quest->IsRepeatable()`, full stop, rather than only the narrower
   "already collected once" case. Costs nothing important (dailies/weeklies
   are usually current-level content anyway, not the outleveled case this
   module cares about) and removes the exploit outright.

Defaulted **off** (`DynamicLeveling.QuestScaling.GoldBonus.Enable`, default
`0`) - unlike every other option in this module, this one is a new reward
mechanic with real economy impact, not a bug fix, so it's opt-in.

## Quest difficulty display (color/level shown to the client) - documented, not yet implemented

The XP *number* shown in the quest-detail dialog ("you will receive X
experience") is already correct - confirmed it's computed server-side and
sent as a number (`Player::CalculateQuestRewardXP` → `OnPlayerQuestComputeXP`,
the same hook `ScaleQuestXP` uses), not computed by the client. What's
*not* fixed is the difficulty **color** (green/yellow/orange/red/gray) shown
in the quest log, gossip menu, and map - a heavily-outleveled-but-now-fully-paying
quest will still visually look gray.

**Corrected understanding of why** (an earlier pass at this got it
partially wrong): quest data is not in any client DBC - title, level,
objectives, and rewards are entirely server-authoritative, sent via packets
like `SMSG_QUEST_QUERY_RESPONSE`. The DBC-backed tables mentioned elsewhere
in this doc (`QuestXP.dbc`/`quest_money_reward`) are generic *formula*
tables (e.g. "base XP for a level-N quest"), not per-quest content - a
different thing entirely. So the color isn't a DBC limitation. The actual
situation: the client computes the color itself, by comparing the quest's
level against the player's own (always-known) level - the same way it would
compute a mob's nameplate color from a level number. The reason the
creature fix (`OnPatchValuesUpdate`) doesn't have a quest equivalent isn't
that quests are fundamentally different - it's that creature level/health
go through *one* shared, cached, per-observer-patchable system
(`Object::BuildValuesUpdate`), while a quest's level gets written
independently, raw, at each of several separate packet-build call sites,
with no shared function any of them route through. Same trick (hand the
client a different number, let its own logic do the rest) - just needs
applying at more than one place because there's no single choke point.

**Confirmed dead code, not a 4th place to fix**: `Quest::queryData` /
`Quest::InitializeQueryData()` ([QuestDef.cpp:328](src/server/game/Quests/QuestDef.cpp#L328))
build and cache a `SMSG_QUEST_QUERY_RESPONSE` packet that is never actually
sent anywhere in this codebase - `PlayerMenu::SendQuestQueryResponse`
(below) builds its own packet fresh on every call instead. Worth knowing
about so it isn't mistaken for a relevant caching layer; not worth touching.

**Every place that actually sends a quest's level to a client**, all
writing the raw `Quest::GetQuestLevel()` value directly with no hook around
it today:

1. `PlayerMenu::SendGossipMenu` — [GossipDef.cpp:224](src/server/game/Entities/Creature/GossipDef.cpp#L224).
   Feeds the quest icon/level in an NPC's gossip "available quests" list.
2. `PlayerMenu::SendQuestGiverQuestList` — [GossipDef.cpp:366](src/server/game/Entities/Creature/GossipDef.cpp#L366).
   Feeds the quest-greeting window (the list shown before accepting).
3. `PlayerMenu::SendQuestQueryResponse` — [GossipDef.cpp:536](src/server/game/Entities/Creature/GossipDef.cpp#L536).
   The main one: triggered by `CMSG_QUEST_QUERY` ([QuestHandler.cpp:237](src/server/game/Handlers/QuestHandler.cpp#L237)),
   which the client sends whenever it needs quest details it doesn't
   already have cached - including populating/refreshing quest log entries.
   Confirmed via `Player::AddQuest` ([PlayerQuest.cpp:510](src/server/game/Entities/Player/PlayerQuest.cpp#L510))
   that adding a quest to the log does *not* proactively push this data -
   the client always separately requests it, so this one function is doing
   most of the real work for what the quest log displays.
4. (Low priority, rare) `Player::PrettyPrintRequirementsQuestList` —
   [PlayerStorage.cpp:6747](src/server/game/Entities/Player/PlayerStorage.cpp#L6747).
   A quest chat-link (`|Hquest:id:level|h[title]|h|r`) printed by a specific
   progression-checking command, not core gameplay. WoW chat links do
   encode level for the client's own link-coloring too, so it's technically
   the same category of fix, just far lower traffic.

**Proposed fix** (not yet built): one new hook, in the same shape as the
already-multi-call-site `OnPlayerQuestComputeXP` pattern this module
already relies on - a single hook definition,
e.g. `PlayerScript::OnPlayerGetQuestLevelForDisplay(Player const*, Quest const*, int32& level)`,
invoked from call sites 1-3 above (4 optionally, given how low-traffic it
is), replacing each raw `quest->GetQuestLevel()` read with the hook-adjusted
value. The module's implementation would mirror `GetVirtualLevel`'s logic
(cap at `playerLevel - threshold` when the quest is upscaled, leave
untouched otherwise) but applied to the *quest's* level rather than a
creature's. This needs a real core change - not because the logic differs
per site, but because there's no existing hook at any of them and no single
shared function to add just one hook to. Scope is small (one hook
definition + 3-4 one-line call-site edits), same category of change as the
original `OnCreatureGetLevelForTarget` hook, just with more call sites to
touch instead of one.

## Configuration

`conf/mod_dynamic_leveling.conf.dist`:

- `DynamicLeveling.Enable` (default `1`) — enable/disable the whole module.
- `DynamicLeveling.Threshold` (default `4`) — see "Activation threshold" above;
  also used as the quest XP threshold.
- `DynamicLeveling.QuestScaling.Enable` (default `1`) — independent toggle for
  quest XP scaling specifically; off if the master `Enable` switch is off.

## Deferred work

- **Per-character opt-in/opt-out** (`.dynamic_leveling on/off`). Designed but
  not built: a new `character_dynamic_leveling(guid, enabled)` table in the
  characters DB, opt-out model (no row = enabled, matching the module-wide
  default), an in-memory cache populated at login and updated on command use
  (a live DB query per combat event is not acceptable), and a player-level
  (not GM-only) command. Deliberately paused to focus on getting core
  scaling solid first.
- **DoT ratio isn't snapshotted per-cast.** `GetDamageRatio` is recomputed
  fresh on every tick rather than captured once at application time. If a
  player levels up mid-DoT, later ticks of the same DoT could compute a
  different ratio than the first one did. Rare trigger, low stakes (only
  affects already-trivial scaled content), not fixed.
- **One rare armor-mitigation call site is unfixed.** `CalcArmorReducedDamage`
  is also called from inside `CalcAbsorbResist` for a specific hybrid
  physical/magic spell attribute (`SPELL_ATTR0_CU_SCHOOLMASK_NORMAL_WITH_MAGIC`).
  Left alone — uncommon enough not to chase.
- **Threat tables in mixed-level groups** — not explicitly verified. Threat
  should use the real (already-ratio'd) damage number consistently; never
  independently confirmed this holds for a group with members at different
  levels fighting the same scaled creature.
- **Healing to/from a scaled creature** is unhandled. Self-healing
  shouldn't be rescaled; healing a boosted creature (e.g. a healer-type mob
  healing itself or allies) probably needs the same ratio treatment as its
  damage output, for consistency — never worked out in detail.
