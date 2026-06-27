# mod-dynamic-leveling

Upscales outleveled ("grey", no-XP) monsters so old content stays meaningful
when revisited at a higher level. **Upscaling only — never downscaling.**
High-level content (raid bosses, etc.) always remains exactly as hard as it
was designed, regardless of who walks in.

## ⚠️ Requires a core patch — this module will not work on stock AzerothCore

This module depends on a new core hook,
`AllCreatureScript::OnCreatureGetLevelForTarget`, plus a handful of existing
formulas (armor mitigation, spell resist chance, XP-on-kill) being changed to
read it consistently. None of that exists in upstream AzerothCore or in
`mod-playerbots/azerothcore-wotlk`.

**You must build against this fork/branch instead:**

- Repo: https://github.com/ekimgh/azerothcore-wotlk
- Branch: `Playerbot`
- Patch commit: [`ff10a0e9e`](https://github.com/ekimgh/azerothcore-wotlk/commit/ff10a0e9e) — *"feat(Scripting): add AllCreatureScript::OnCreatureGetLevelForTarget hook"*

If you ever rebuild from a fresh upstream checkout, reapply that one commit
(7 files, ~32 lines) before adding this module — it won't compile/function
correctly without it.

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

See [LEVEL_SCALING_DESIGN.md](LEVEL_SCALING_DESIGN.md) for the full design
history, formulas, the pitfalls hit along the way, and what's still deferred
(per-character opt-in/opt-out, a couple of rare edge cases).

## Configuration

See `conf/mod_dynamic_leveling.conf.dist`:

- `DynamicLeveling.Enable` (default `1`) — enable/disable the whole module.
- `DynamicLeveling.Threshold` (default `4`) — how many levels below a player
  a monster's native level must be before it gets scaled up. A monster's
  effective level is `max(nativeLevel, playerLevel - Threshold)`.
