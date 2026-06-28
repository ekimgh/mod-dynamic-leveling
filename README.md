# mod-dynamic-leveling

Upscales outleveled ("grey", no-XP) monsters so old content stays meaningful
when revisited at a higher level. **Upscaling only — never downscaling.**
High-level content (raid bosses, etc.) always remains exactly as hard as it
was designed, regardless of who walks in.

## ⚠️ Requires a core patch — this module will not work on stock AzerothCore

This module depends on two new core hooks - `AllCreatureScript::OnCreatureGetLevelForTarget`
and `PlayerScript::OnPlayerGetQuestLevelForDisplay` - plus a handful of
existing formulas (armor mitigation, spell resist chance, XP-on-kill) being
changed to read the first one consistently, and three `GossipDef.cpp` packet
builders changed to call the second. None of that exists in upstream
AzerothCore or in `mod-playerbots/azerothcore-wotlk`.

**You must build against this fork/branch instead:**

- Repo: https://github.com/ekimgh/azerothcore-wotlk
- Branch: `Playerbot`
- Patch commit (creature level hook): [`ff10a0e9e`](https://github.com/ekimgh/azerothcore-wotlk/commit/ff10a0e9e) — *"feat(Scripting): add AllCreatureScript::OnCreatureGetLevelForTarget hook"*
- Patch commit (quest level display hook): not yet committed/pushed.

If you ever rebuild from a fresh upstream checkout, reapply both core
patches before adding this module — it won't compile/function correctly
without them.

## What it does

- Combat resolution (hit/miss/crit/dodge/glancing/crushing) for melee,
  ranged, special abilities, and magic spells.
- Damage scaling in both directions (you → creature, creature → you),
  including periodic ticks (DoTs).
- Armor mitigation and spell resist chance, corrected to use the creature's
  virtual level instead of its real one.
- Rage generation, corrected for the same reason (so dealing reduced damage
  to a scaled creature doesn't also starve your resource generation).
- XP-on-kill, including the group "is this gray to me" check per member.
- Display: nameplate/portrait level and health bar are patched per-observer
  to show the scaled values, not the creature's real native ones — and
  refreshed immediately on level change (natural level-up or GM command),
  not just whenever something else happens to touch the creature.
- Quest XP: a quest more than `Threshold` levels below you pays out as if the
  quest itself were a virtual level of `max(questLevel, playerLevel -
  Threshold)` — anchored toward your level, the same shape as monster
  upscaling. Independently toggleable. Under active re-evaluation: this can
  produce noticeably large rewards on heavily outleveled quests, since
  reward tables scale up steeply with level — real numbers turned out
  bigger than expected on first in-game testing.
- Quest display: the quest's level as sent to the client (gossip menu, quest
  list, quest detail/log) is also scaled the same way, so the quest-log
  color and the gossip "(Low Level)" label reflect the same virtual level
  XP is computed from, instead of the real one. Refreshed proactively on
  level-up for quests already in your log.
- A gold bonus for upscaled quests was tried and reverted — it amplified
  the same "bigger than expected" XP numbers through a 6-copper-per-XP
  conversion, which was far more noticeable than XP ever was. See the design
  doc for what was built and why it came back out.

See [LEVEL_SCALING_DESIGN.md](LEVEL_SCALING_DESIGN.md) for the full design
history, formulas, the pitfalls hit along the way, and what's still deferred
(per-character opt-in/opt-out, a couple of rare edge cases).

## Configuration

See `conf/mod_dynamic_leveling.conf.dist`:

- `DynamicLeveling.Enable` (default `1`) — enable/disable the whole module.
- `DynamicLeveling.Threshold` (default `4`) — how many levels below a player
  a monster's native level must be before it gets scaled up. A monster's
  effective level is `max(nativeLevel, playerLevel - Threshold)`. Also used
  as the quest XP threshold.
- `DynamicLeveling.QuestScaling.Enable` (default `1`) — toggle quest XP
  scaling independently of monster upscaling.
