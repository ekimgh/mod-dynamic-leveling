# Dynamic Level Scaling — Design Notes

Status: combat-table scaling (hit/crit/dodge/glancing/crushing, for auto-attacks,
special abilities, and magic spells alike) is implemented via one new core hook —
see "Final architecture" below. HP/damage magnitude scaling (the creature actually
hitting harder / having more HP, not just being harder to hit/avoid) is **not**
implemented yet — that's the next piece of work.

## Goal

Stop low-level content from becoming a trivial, pointless pushover once a
character has outleveled it, by scaling **weak monsters up** toward the
engaging character's level when the gap is large enough to matter.

## Scaling direction & activation threshold — hard rule

**Upscaling only. Never downscaling.** A monster's effective level/stats are
only ever increased, never decreased, no matter who's fighting it.

- If a character's level is **at or below** a monster's native level (i.e. the
  content is at or above the character's own level), absolutely nothing
  changes. Full native difficulty, full native lethality, exactly as designed.
  A level 20 character who wanders into Icecrown Citadel gets no help from
  this system and should not — that's expected, intended behavior, not
  something to fix. High-level content (ICC, etc.) must always remain exactly
  as hard as it was designed, regardless of who walks in.
- If a character's level is **above** a monster's native level by more than
  some threshold gap, the monster gets scaled up toward (but never above) the
  character's level, so old/low-level content stays relevant instead of
  becoming a one-shot pushover as the character outlevels it.
- Below that threshold, also nothing happens — e.g. a level 55 character vs a
  native level 53 monster is normal, expected variance and must **not**
  trigger any scaling. Pure vanilla AzerothCore behavior, no virtual layer
  engaged at all for that pairing.
- **Decided:** the threshold is not a flat level-gap constant. It's tied to the
  engine's own real "grey" (no XP) formula, `Acore::XP::GetGrayLevel(playerLevel)`
  ([Formulas.h:46](src/server/game/Miscellaneous/Formulas.h#L46)) — already used by
  the engine for XP eligibility and nameplate con-color. Scaling activates exactly
  when a creature's native level is at or below that player's grey level (i.e. it
  would otherwise give zero XP / be a free pass), and the virtual level target is
  the player's own real level (capped, never exceeding it). This directly satisfies
  "no monster should ever be grey to the player fighting it" rather than approximating
  it with an arbitrary flat gap — the real gap this produces varies by level bracket
  (roughly 6-12 levels, not a flat number) because that's how the engine's own
  con-color/XP curve actually behaves.

Net effect: this system is inert for the overwhelming majority of normal play
(character level roughly matching the zone they're in). It only activates for
the specific "this content is far below my level now" case.

**A note on the inspiration post (the Reddit/forum write-up referenced when
this project restarted):** that post is not a spec and not a guideline — it's
one person's account of choices they made for their own server, several of
which this design explicitly does **not** adopt (most notably: spawning every
mob at level 60 and downscaling everything below that — see "Core architecture
decision" below for why that's rejected). Anywhere it's referenced in the
rest of this doc, read it as "this is where an idea came from," never as
"this is what we're building."

## Non-goals (explicitly out of scope for now)

- **Downscaling, in any form.** A higher-level monster is never made easier or
  weaker for a lower-level character. Being under-leveled for content you've
  wandered into is supposed to be hard — that's not a bug this system fixes.
- PvP (player vs player combat stays untouched — both sides already use real levels).
- Player's own character sheet (gear, ratings, talents) is never rescaled. Only the
  *opposing creature's* combat-table resolution and damage numbers change.
- Item stat-budget rescaling (the "items get an invisible enchant string and get
  their stats rebudgeted to your level" system one server reportedly built) — this
  is a separate, later project, not part of this design. Known to be hard
  (on-use/proc effects encoded as hidden spells rather than real stats don't get
  picked up by naive rescaling).
- Quest level-requirement/reward rescaling — separate, mostly independent system.

## Core architecture decision

Rejected approach: pin every mob's real level to a fixed value (e.g. 60) and fake
everything from there. Not necessary and has real downsides — `GetLevel()` is read by
plenty of non-combat systems (aggro/detection, AI conditionals, certain spell scaling,
quest/vendor checks, etc.), so forcing it to an artificial constant risks rippling into
all of that for no benefit (see "why not store at 60" below).

**Adopted approach: three independent layers, mob's real level untouched.**

1. **Reference level** — the mob's existing, real, designed level (`GetLevel()`).
   Never changed. This is what everything *other than combat math* keeps using.
2. **Virtual combat level** — per-observer (per attacking player), used only for
   combat-table resolution (hit/miss/crit/dodge/glancing/crushing/spell-resist).
   **Upscale-only and threshold-gated**: equal to the monster's native level
   (i.e. unchanged — vanilla behavior) whenever the character is at or below it, or
   within the threshold band. Only raised — and only ever raised, never lowered —
   toward the engaging player's real level when the player's level exceeds the
   monster's native level by more than the threshold gap. Capped so it never
   exceeds the player's real level (see Glancing/Crushing Blows notes below for why
   that cap matters). Delivered via `Unit::getLevelForTarget()`.
3. **HP / damage ratio** — per-observer, boosts a weak monster's effective HP/damage
   up toward what it would be at the virtual level, only when scaling is active for
   that pairing. Ratio is always ≥ 1 and only ever increases the monster's effective
   power — never used to weaken a monster that's at or above the character's level.

### Why a per-observer layer is needed at all (vs. literally re-leveling the mob)

If a mob were only ever fought by one player at a time, you could skip layers 2 and 3
entirely and just rewrite the mob's real stats to match whoever's fighting it
(`Creature::SelectLevel()` already does exactly this kind of stat recompute via
`CreatureBaseStats::GetBaseStats(level, unitClass)` — see below). **Rejected**: a
mob's HP pool and level are shared, broadcast state. The moment two players of
different levels fight the *same mob instance* simultaneously (common on a
populated/bot-heavy server), there's no single "real" level that's correct for both —
this was tried in discussion and explicitly rejected as unplayable, not just
theoretically imperfect.

### Final architecture: one new core hook, not a module-side workaround

Also considered and **rejected**: patching the combat-table math purely from the
module side (via `UnitScript::OnBeforeRollMeleeOutcomeAgainst`, plus dynamically
maintained auras like `SPELL_AURA_MOD_ATTACKER_MELEE_HIT_CHANCE` to reach special
abilities and magic spells, which have no existing hook). This technically works and
needs zero core changes, but only by recomputing/duplicating pieces of several
different engine formulas and refreshing aura values opportunistically — real
complexity for a problem that already had a clean built-in extension point. Rejected
as overcomplicated.

**What was actually built**: `Unit::getLevelForTarget(WorldObject const* target)` is
not stored state — it's a pure per-call function of (this, target), already used by
*every* combat-table path that matters (melee/ranged auto-attack, melee/ranged special
abilities, and magic spell hit — see the mechanic breakdown below, all confirmed via
the actual call sites). It already does almost exactly what we need for world bosses
(`Creature::getLevelForTarget()`, [Creature.cpp:3146](src/server/game/Entities/Creature/Creature.cpp#L3146)).
Being a pure function with no shared mutable state, it has **no multi-observer
problem at all** — two different-level players fighting the same mob each get their
own correct answer from their own call, simultaneously, with no conflict.

The only thing it lacked was a script hook letting a module override its result. Added
one, following the exact pattern of the dozens of existing `OnBefore*`/`On*` hooks in
this codebase:
- `AllCreatureScript::OnCreatureGetLevelForTarget(Creature const*, WorldObject const*, uint8&)` — new virtual method ([AllCreatureScript.h](src/server/game/Scripting/ScriptDefines/AllCreatureScript.h)), dispatched via `ScriptMgr::OnCreatureGetLevelForTarget` ([AllCreatureScript.cpp](src/server/game/Scripting/ScriptDefines/AllCreatureScript.cpp), declared in [ScriptMgr.h](src/server/game/Scripting/ScriptMgr.h)).
- `Creature::getLevelForTarget()` calls it right before returning, world-boss behavior
  otherwise untouched.
- The module (`mod-dynamic-leveling/src/DynamicLevelingScaling.cpp`) implements
  `AllCreatureScript` and overrides `level` to `DynamicLeveling::GetVirtualLevel(creature, player)`
  whenever the target resolves to a `Player`. All actual policy (threshold, exclusions,
  cap) lives entirely in the module — the core change is purely a one-line extension
  point, no game logic moved into core.

This single change fixes hit/miss/crit/dodge/glancing/crushing for auto-attacks
*and* special abilities *and* magic spell hit, in one place, automatically — no
per-mechanic patching needed (see "already routed through getLevelForTarget" below
for why each one falls out of this for free).

## Mechanic-by-mechanic breakdown

For each mechanic: the real formula (from this codebase, which faithfully reproduces
Blizzard's 3.3.5a tables), whether it already flows through `getLevelForTarget`
(→ free fix once that hook is generalized) or needs separate wiring, and open
questions.

### How creature "skill" actually works (no real skill table for mobs)

`Unit::GetWeaponSkillValue` ([Unit.cpp:3958-4001](src/server/game/Entities/Unit/Unit.cpp#L3958-L4001)) and
`Unit::GetDefenseSkillValue` ([Unit.cpp:3797](src/server/game/Entities/Unit/Unit.cpp#L3797)) both branch on
`ToPlayer()`: players read a real trained per-weapon-type skill (`SKILL_SWORDS` etc., or `SKILL_DEFENSE`).
Any non-player `Unit` (all creatures, including pets/totems) falls through to
`GetUnitMeleeSkill(target)` = `getLevelForTarget(target) * 5` — a synthetic value with
no backing skill row at all. This confirms there's no separate "creature skill" data
to patch: once `Creature::getLevelForTarget()` is generalized, weapon skill, defense
skill, and everything derived from them (miss/crit/glancing/crushing) picks up the
virtual level automatically, for every creature, for free. Reinforces the pet-exclusion
open question above — pets use this exact same fallback, so they'd get virtualized
against their own owner unless explicitly excluded.

### Already routed through `getLevelForTarget` — fixed by generalizing one hook

`Unit::getLevelForTarget()` ([Unit.h:1104](src/server/game/Entities/Unit/Unit.h#L1104),
base impl in [Object.h:569](src/server/game/Entities/Object/Object.h#L569)) is read by
`GetMaxSkillValueForLevel()` / `GetUnitMeleeSkill()` ([Unit.h:1190-1204](src/server/game/Entities/Unit/Unit.h#L1190-L1204)),
which feed all of the below. Currently overridden only for world bosses in
`Creature::getLevelForTarget()` ([Creature.cpp:3146](src/server/game/Entities/Creature/Creature.cpp#L3146)),
returning `target's real level + CONFIG_WORLD_BOSS_LEVEL_DIFF`. Plan: generalize this
override so it returns the monster's own native level unchanged by default, and only
raises it (capped at the engaging player's real level) when that player's level
exceeds the monster's native level by more than the threshold gap — never gated on
`isWorldBoss()` alone, and never lowered under any circumstance.

**Melee miss chance** — [Unit.cpp:15286](src/server/game/Entities/Unit/Unit.cpp#L15286) (`MeleeSpellMissChance`)
```
diff = victim_skill - attacker_skill        // skill = virtual_level * 5
missChance = base(5.0)
if victim is Player:    missChance += diff > 0 ? diff * 0.04 : diff * 0.02
if victim is Creature:  missChance += diff > 10 ? 1 + (diff - 10) * 0.4 : diff * 0.1
clamp [0, 60]
```
Note the asymmetry: creature-as-defender uses a much steeper rate than player-as-defender.
This is exactly the formula a generic "5% + diff*0.1%" approximation (as in the Ascension
write-up someone reverse-engineered) gets wrong in one direction.

**Melee crit chance / crit suppression** — [Unit.cpp:3948](src/server/game/Entities/Unit/Unit.cpp#L3948)
```
crit += (attacker_max_skill_for_level - victim_defense_skill) * 0.04
```

**Glancing Blows** — [Unit.cpp:3103-3120](src/server/game/Entities/Unit/Unit.cpp#L3103-L3120)
```
triggers when: attacker.RealLevel < victim.getLevelForTarget(attacker)
chance = min(40%, (10 + (victim_defense_skill - attacker_skill)) * 1%)
```
Important: keyed on the attacker's **real** level vs the victim's **virtual** level. Since
the virtual level is upscale-only and clamped to never exceed the engaging player's real
level (per the hard rule above), `attacker.RealLevel < victim.getLevelForTarget(attacker)`
should essentially never be true for a player fighting a monster this system has boosted —
the clamp is exactly what keeps glancing blows from firing unexpectedly on upscaled trash.
This is a concrete reason the "never let virtual level exceed the player's real level"
cap isn't optional.

**Crushing Blows** — [Unit.cpp:3123-3146](src/server/game/Entities/Unit/Unit.cpp#L3123-L3146)
```
triggers when: attacker.getLevelForTarget(victim) >= victim.getLevelForTarget(attacker) + 4
              and attacker is not player-controlled
chance = max(15%, (attacker_max_skill_for_level - victim_defense_skill) * 2% - 15%)
         requires skill gap >= 15
```
Mirror image of glancing blows — mobs hitting players harder when virtually 4+ levels
above. Same clamp matters here, the other way round: an upscaled monster's virtual level
must never be allowed to reach (let alone exceed) the player's real level + 4, or
boosted-up trash could start landing crushing blows on the player it was only supposed to
be made *relevant* against, not *dangerous in a way the player never asked for*. Keep
virtual level strictly ≤ player's real level, with a couple levels of margin if possible.

**Spell hit/resist chance** — [Unit.cpp:3507-3550](src/server/game/Entities/Unit/Unit.cpp#L3507-L3550) (`MagicSpellHitResult`)
A *separate system* from melee, keyed on raw level difference (not skill):
```
levelDiff = victim.getLevelForTarget(caster) - caster.getLevelForTarget(victim)
hitChance = levelDiff < 3 ? 96 - levelDiff : 94 - (levelDiff - 2) * MISS_CHANCE_MULTIPLIER
```
Already reads through `getLevelForTarget` on both sides — confirms the override only
needs to live on the Creature side; Player's `getLevelForTarget` can stay default
(real level) since we're not trying to make mobs see players as different levels.

**Spell crit chance (defense-skill term)** — [Unit.cpp:9360](src/server/game/Entities/Unit/Unit.cpp#L9360)
```
crit_chance += (caster_max_skill_for_level - victim_defense_skill) * 0.04
```
Same constant as melee crit suppression.

### NOT routed through `getLevelForTarget` — need separate, explicit wiring

**Armor mitigation** — [Unit.cpp:2235](src/server/game/Entities/Unit/Unit.cpp#L2235) (`CalcArmorReducedDamage`)
```
levelModifier = attacker.RealLevel   // (or explicit attackerLevel param, currently passed as 0 = "use real level" at call sites)
if levelModifier > 59: levelModifier += 4.5 * (levelModifier - 59)
tmpvalue = 0.1 * armor / (8.5 * levelModifier + 40)
tmpvalue = tmpvalue / (1 + tmpvalue), capped at 0.75
finalDamage = damage * (1 - tmpvalue)
```
This uses the attacker's **real** `GetLevel()` directly, completely independent of
`getLevelForTarget`. This is a real gap: if a level 10 player hits a real-level-60 mob's
real (level 60) armor value with `levelModifier = 10`, mitigation will read close to the
75% hard cap regardless of anything done to combat-table resolution. **Needs explicit
fix** — good news: the function signature already has an `attackerLevel` override
parameter for exactly this purpose, currently unused (passed `0`) at call sites. Plan:
pass the virtual level explicitly here.

**Spell partial resist % (binary/non-binary spells)** — [Unit.cpp:2308-2341](src/server/game/Entities/Unit/Unit.cpp#L2308-L2341) (`GetEffectiveResistChance`)
```
victimResistance += max((victim.RealLevel - owner.RealLevel) * 5, 0)
resistanceConstant = level > 60 ? 150 + (level-60)*(level-67.5)
                    : level > 20 ? 50 + (level-20)*2.5
                    : 50
                    // level = victim.RealLevel
resistChance = min(victimResistance / (victimResistance + resistanceConstant), 0.75)
```
Also entirely keyed on raw `GetLevel()` on both sides, no existing override parameter —
would need a new parameter/wrapper to accept virtual levels. **Needs explicit fix.**

### Mostly unaffected — no action needed

**Dodge / Parry chance** — [Unit.cpp:3812](src/server/game/Entities/Unit/Unit.cpp#L3812) / [Unit.cpp:3829](src/server/game/Entities/Unit/Unit.cpp#L3829)
For creatures these are flat constants by classification, not opponent-relative:
dodge = 5.0% (5.85% if world boss), parry = 0% (5% humanoid, 13.4% if world boss).
Not derived from a level/skill differential against the attacker at all — safe to leave
alone. Note bosses already get a separate flat bonus here, independent of
`getLevelForTarget` — see "boss tier" note below.

**Player's own ratings/skills** (dodge/parry/block bonus from defense skill above cap,
hit/crit/expertise rating conversions) — all self-referential to the player's own
level/skill (`StatSystem.cpp:642,687,745,780,819`, all call `GetMaxSkillValueForLevel()`
with no target, i.e. always the player's own real level). Opponent-independent, so
correct regardless of what the opponent's virtual level is. No action needed.

## HP / damage ratio scaling

The actual "you do 75x damage, take 75x less" math. Not yet present anywhere in the
engine — this is new code, but the data it needs already exists.

**Stats-at-a-level lookup already exists**: `CreatureBaseStats::GetBaseStats(level, unitClass)`
([CreatureData.h:297](src/server/game/Entities/Creature/CreatureData.h#L297), backed by the
`creature_classlevelstats` table) returns BaseHealth/BaseMana/BaseArmor/AttackPower/BaseDamage
for any (level, class) pair — this is exactly the same function
`Creature::SelectLevel()` ([Creature.cpp:1495](src/server/game/Entities/Creature/Creature.cpp#L1495))
already uses to set a creature's real stats at spawn time. It is a pure function of
level/class, not tied to the creature's original design level, so it extrapolates
upward (low-level mob queried at a high level) and downward (high-level mob queried at
a low level) equally well — no new formula needed for "what would this look like at
level X."

Proposed ratio (per observer, per creature instance — only computed/applied when
scaling is active for that pairing; otherwise ratio = 1, i.e. the system does nothing):
```
native = mob's real stats at its real, native level   (already stored on the creature, unchanged)
target = CreatureBaseStats::GetBaseStats(virtualLevel, mob.unitClass) * mob's ModHealth/ModMana/etc.
ratio  = target.Health / native.Health   // always >= 1 under this design — boost only, never reduce
```
Open question: derive one ratio from HP alone and apply it uniformly to all
outgoing/incoming damage, or derive separate ratios per stat (health/damage/armor) for
more accuracy? Health-only is simpler — start there.

**Framing choice worth considering next session**: rather than inserting a multiplier
into the damage pipeline (intercepting every hit/spell-damage event and rewriting the
number), it may be simpler to compute the monster's *actual* stat block at the virtual
level (same computation `Creature::SelectLevel()` already does via `CreatureBaseStats`)
and have combat code just read those values directly for that observer — i.e. the
monster's effective max HP/attack power/spell damage fields themselves reflect the
boosted numbers, and ordinary combat math produces correct results with no per-hit
patching. This still needs the per-observer field-faking from Open Question 1 below
(one observer sees boosted stats, another sees native, for the same shared mob), but
contains the problem to "fake a handful of stat fields" rather than "intercept every
damage/heal event in the pipeline." Worth deciding which framing to build before
writing code.

**Healing**: self-healing should not be rescaled (a character healing themselves uses
their own real numbers, no change). Healing applied *to* a boosted monster (e.g. a
healer-type mob healing itself or allies) likely needs the same ratio treatment as its
damage output, for consistency — not yet worked out in detail.

**DoT/HoT**: needs the ratio captured at application time (snapshot), consistent with
how spell power snapshotting already works for DoTs in this engine, rather than
recalculated every tick (recalculating mid-flight would change behavior if the
attacker/defender's effective level changes mid-fight, e.g. attacker levels up).

**Resource costs (mana/rage/energy)**: **not actually a problem** under this design —
resolved in conversation. Because the mob's real stats (including mana pool and spell
costs) stay at its native level throughout, its own resource economy is already
internally consistent (Blizzard already balanced cost-vs-output at that level). Only
the final damage number crossing to/from the player gets filtered. No changes needed
to mana/rage/energy costs anywhere.

## Open engineering questions (research spikes for next session)

1. **Per-observer differing numbers**: whether a given mob is boosted at all is
   per-(observer, mob) — one player might be far enough above its native level to
   trigger scaling, another might not (e.g. a level 60 and a level 10 character both
   fighting the same native-level-5 rat: the level 60 should see it boosted, the level
   10 should see it untouched). But `UNIT_FIELD_HEALTH`/`UNIT_FIELD_MAXHEALTH` are
   object-update fields normally shared across all observers. Confirmed the seam
   already exists: `Object::BuildCreateUpdateBlockForPlayer(UpdateData*, Player* target)`
   ([Object.cpp:178](src/server/game/Entities/Object/Object.cpp#L178)) builds the field-update
   packet per *observing player*, not as one shared broadcast — so sending different
   virtual level/HP values to different players for the same mob is architecturally
   supported. Still need to confirm whether the combat-log-packet route alone is
   sufficient without touching raw HP fields (HP is usually shown as a %-of-max bar,
   which might already be observer-consistent even if the underlying number isn't shown
   raw anywhere), or whether the "framing choice" above (fake the actual stat fields)
   is the better route.

   **Known failure mode from a previous attempt (recalled, not yet re-diagnosed):** mobs
   near the player showed the scaled/dynamic level on portrait and nameplate correctly,
   but a mob farther away — still within normal client visibility/render range, just not
   "nearby" — kept showing its real, unscaled level until something (possibly leveling up)
   forced a refresh. Likely cause: the recompute-and-resend of virtualized fields was
   probably tied to a narrower trigger (an AI tick, entering combat, a small-radius
   "nearby creatures" scan) rather than to the actual per-player visibility/update-broadcast
   path. The engine separates "is this creature actively simulated" radius
   (`Creature::m_SightDistance`, via `GetGridActivationRange()` at
   [Object.cpp:1679](src/server/game/Entities/Object/Object.cpp#L1679)) from the client's
   render/visibility distance (`Map::GetVisibilityRange()`, 100yd on continents,
   [worldserver.conf.dist:1312](env/dist/etc/worldserver.conf.dist#L1312)) — a mob can be
   visible but not "active," and a refresh trigger gated to the active radius would miss it.
   **Action for next time:** hook the virtualization into the actual visibility/update-block
   path (`BuildCreateUpdateBlockForPlayer` / `UpdateObjectVisibility`) so it's driven by
   "is this player able to see this object at all," not by a narrower activity radius —
   and explicitly test the exact repro (stand still, have a mob walk from near to far
   while still on-screen, watch its nameplate) before considering this solved.
2. **Threat tables**: must use the real (un-ratio'd) damage number consistently across
   a mixed-level group, independent of what's displayed — confirm where threat is
   computed relative to where the ratio would be applied, so threat doesn't end up
   computed from a number that's already been scaled for display purposes.
3. **Player-controlled pets/summons** (hunter pets, warlock minions, DK ghouls, totems):
   **Done.** `DynamicLeveling::IsEligibleForScaling()` excludes anything
   `IsControlledByPlayer()` (mirrors the same check used for crushing blows at
   [Unit.cpp:3126](src/server/game/Entities/Unit/Unit.cpp#L3126)), so pets just
   inherit their owner's real-level behavior rather than getting virtualized themselves.
4. **Tier nuance among *upscaled* mobs (minor, optional)**: now that downscaling is
   explicitly rejected, raid bosses and other high-level content are simply never
   touched by this system when a character is at or below their level — full native
   difficulty, always, no open question there. The only remaining nuance is among
   mobs that *do* get upscaled: should an upscaled elite/rare feel tougher than an
   upscaled normal trash mob of the same native level? The engine already has
   precedent for stacking a flat "boss-ness" bonus independent of level
   (`CONFIG_WORLD_BOSS_LEVEL_DIFF`, plus flat dodge/parry/crit bonuses hardcoded for
   `isWorldBoss()`) that could be reused for elite/rare-tier upscaled mobs later.
   Not required for a first version — only matters once basic upscaling works.
5. **Aggro radius / detection range**: level-difference-dependent in vanilla/wrath.
   Decision needed: should this use real level (recommended default — virtual level is
   a combat-table/display construct only, shouldn't change overworld stealth/detection
   mechanics) or virtual level? Default to real level unless a reason emerges to change it.
6. **Multi-target / AoE caps**: probably no special interaction with scaling, but
   worth a deliberate check once damage application is touched.

## Suggested order to tackle next (sequencing only, not a full plan)

1. ~~Decide the exact threshold and generalize `getLevelForTarget`.~~ **Done.**
   `AllCreatureScript::OnCreatureGetLevelForTarget` (new core hook) +
   `mod-dynamic-leveling`'s `DynamicLevelingScaling.cpp` implement it: native level
   unchanged unless it's grey to the engaging player (`Acore::XP::GetGrayLevel`), in
   which case raised to (capped at) the player's real level. Player-controlled pets
   excluded.
2. **Next up — verify in-game**: confirm melee/spell hit/crit/glancing/crushing
   actually behave correctly against a live scaled mob before touching damage numbers
   at all — a level 10 should reliably be able to hit/avoid a creature that's been
   scaled up to look like a level 60 to them. (Needs a build + manual test; not done
   yet in this session.)
3. Wire `CalcArmorReducedDamage` and `GetEffectiveResistChance` to use the virtual
   level explicitly — these do **not** go through `getLevelForTarget` and are
   unaffected by the hook added in step 1 (armor's `attackerLevel` override parameter
   already exists and is unused; resist chance has no override parameter yet and
   would need one, or a new hook of its own).
4. Build the HP/damage ratio using `CreatureBaseStats::GetBaseStats` — this is still
   fully unimplemented. The scaled creature currently fights/avoids damage like its
   virtual level, but still has its native HP pool and native damage output. Apply to
   outgoing/incoming damage only (no client-facing number changes yet) — verify TTK
   feels right using real (unmasked) numbers first.
5. Tackle the "lie to the client" display layer last (Open Question 1 above), once
   the underlying math is verified correct using real numbers in logs.
