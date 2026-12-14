// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/ability_catalog.h  (plan D2)
//
//  Every ability, hit, effect and expression of content.db's ab_* tables, read once at startup and held in memory (the session thread never
//  touches SQLite): what the generic ability runtime (session/ability_pipeline.h) looks things up in. It is a resolved view of
//  content::AbilityContent's rows, nothing more: the expression columns are ab_expr ids whose `program` is an index into the stat bundle's
//  expression table (stats::ExprEvaluator runs them).
//
//  Not thread safe to build, safe to read from any number of sessions once built (every accessor is const).
// ============================================================================
#pragma once

#include "content/ability_content.h"
#include "stats/stat_program.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aoc::worldd::abilities {

/// An effect that ends at the first damage its holder takes, as the data's fragility of that kind says it (a sleep): any hit that takes Health from the holder, except the hit records the
/// fragility names (a lullaby's, a poison's tick).
struct BreakOnDamage {
    std::vector<int64_t> except_hits;   // the hit records whose damage leaves the effect on
    bool leaves(int64_t hit_guid) const { return hit_guid != 0 && std::find(except_hits.begin(), except_hits.end(), hit_guid) != except_hits.end(); }
};

/// An effect that ends once the damage its holder takes adds up to a share of the instigator's maximum Health (the dance's: a tenth): every hit that takes Health from the holder adds
/// what it took, and the effect ends at the hit that takes the total past the share.
struct BreakOnDamageTaken {
    double share = 0;   // the share of the instigator's MaxHealth the damage taken must exceed
};

struct EffectDef {
    content::EffectRow                          row;
    std::vector<content::ModRow>                mods;   // the effect's stat mods
    std::vector<std::pair<std::string, int64_t>> hits;   // (phase, hit guid): PreApply, Apply, Tick, Consume, Remove, Expire, End
    /// The reactions the effect carries while it is on its holder (extra's ReactionsIds, in the listed order; contentc version 35).
    std::vector<int64_t>                        reactions;
    /// What the effect does to the movement and abilities of its holder (the crowd-control record the effect names: a snare's strength, a root, a stun ...); empty for an effect that names none.
    std::optional<content::CrowdControlRow>     cc;
    /// Set for an effect that breaks at the first damage (the fragility "InstantBreak" of the sleeps); empty for the rest.
    std::optional<BreakOnDamage>                breaks_on_damage;
    /// Set for an effect that breaks once the damage its holder takes adds up to a share of the instigator's maximum Health (the dance's tenth); empty for the rest.
    std::optional<BreakOnDamageTaken>           breaks_on_damage_taken;
    /// The data gates this effect on the game's Boss effect (GetEffectCount(GetTarget(), Boss) == 0): a boss is immune to it.
    bool                                        boss_gated = false;
    /// The creatures the effect brings into the world when it goes on (its SpawnNPCsIds, in the order it lists them); empty for an effect that brings none.
    std::vector<content::EffectSpawnRow>        spawns;
};
// [C Y B x CoA]

struct HitDef {
    content::HitRow                    row;
    std::vector<content::HitEffectRow> effects;   // what it applies to its targets ("apply") and to its caster ("self")
    std::vector<content::ModRow>       mods;      // the hit's own stat mods (a heal: Health +amount)
    std::vector<int64_t>               remove_effects;   // plan D2, stage 2: the effects it takes off its targets (EffectsToRemoveIds)
    int                                max_remove = 0;   // MaxNumEffectsToRemove (0: no limit)
    /// What EffectRemovalFilter lets the hit take off when it names no effect. Unknown: a content.db from before contentc read the filter; Other: a filter that is not served.
    enum class Removal : uint8_t { Unknown, None, Debuff, Buff, Other };
    Removal                            removal = Removal::Unknown;
    bool                               remove_as_dispel = false;   // bRemoveAsDispel: it takes only what can be dispelled [modelled: the flag's name; no recording shows one refused]
    /// contentc version 42: the tag a filter that asks only EffectHasTag(GetEffect(), "<tag>") names (Air Strike's "Debuff.Snared"); a hit with one takes off the effects that carry the tag (or a tag below it).
    /// Empty for a hit with another kind of filter.
    std::string                        removal_tag;
    /// EffectRemovalFilterIds: explicit effect GUIDs matched by a pure GetEffect() == $#...:GUID$ (or ||-disjunction) filter (e.g., Rogue_Throw_Explosive_DispelTarget).
    std::vector<int64_t>               removal_filter_effects;
    /// Whether the effect carries the tag or a tag below it ("Debuff.Snared" matches "Debuff.Snared" and "Debuff.Snared.Hard").
    static bool carries_tag(const EffectDef& e, const std::string& want) {
        const auto has = [&](const std::vector<std::string>& tags) {
            return std::any_of(tags.begin(), tags.end(), [&](const std::string& t) { return t == want || (t.size() > want.size() && t.compare(0, want.size(), want) == 0 && t[want.size()] == '.'); });
        };
        return has(e.row.tags) || has(e.row.effect_tags);
    }
    /// Whether the hit may take this effect off its holder.
    bool removes(const EffectDef& e) const {
        if (!remove_effects.empty()) return std::find(remove_effects.begin(), remove_effects.end(), e.row.guid) != remove_effects.end();
        if (remove_as_dispel && !e.row.dispellable) return false;
        const bool debuff = e.row.category.find("Debuff") != std::string::npos;
        switch (removal) {
            case Removal::Unknown:
            case Removal::Debuff: return debuff;
            case Removal::Buff: return e.row.category.find("EFFECT_Buff") != std::string::npos;
            case Removal::Other:
                if (!removal_filter_effects.empty()) {
                    return std::find(removal_filter_effects.begin(), removal_filter_effects.end(), e.row.guid) != removal_filter_effects.end();
                }
                return !removal_tag.empty() && carries_tag(e, removal_tag);
            default: return false;
        }
    }
    /// contentc version 42: the velocity change this hit gives its target when it lands (Get Off The Stage), the teleport record it names (the Grapple's pull); empty for a hit that has none.
    std::optional<content::HitImpulseRow> impulse;
    std::optional<content::TeleportRow>   teleport;
    /// Social, seeing other players (their death): the ResurrectRecordBase the hit names (extra's ResurrectId; 0 for a hit that raises nobody) and the life states of
    /// its targets (extra's ApplicableLifeStates: 1 alive, 2 dead, 3 both).  The Cleric's Resurrection names the dead alone.
    int64_t                            resurrect = 0;
    int                                life_states = 0;
    std::vector<int64_t>               zones;            // the lingering zones the hit spawns (LingeringZonesIds)
    std::vector<int64_t>               fires;            // E1 stage 3 fix 2: the projectiles the hit fires when it lands (ab_hit_projectile "fire": the book's Split hits)
    // plan E1, stage 3: what the damage rules read of the hit (extra's EventTags ...)
    std::vector<std::string>           tags;             // EventTags: the element (Element.Physical.Slash), ability.Melee, ComboStep.End ...
    int64_t                            crit_rate_expr = 0, block_rate_expr = 0, miss_rate_expr = 0;   // ab_expr ids that override the stats' chances (0: the default)
    int64_t                            max_hits_expr = 0;   // extra's MaxHitsExpr: how many hits of this record the whole cast may land (0: the data names none)
    bool                               force_cant_crit = false, force_cant_block = false, force_cant_miss = false;
    bool                               force_roll_crit = false, force_roll_block = false, force_roll_miss = false;
    /// bShouldUseItemTags: the hit of a player also carries the tags of the weapon it holds (a bow made for casters says ability.MagicalScalingOverride).
    bool                               use_item_tags = false;
    /// contentc version 35: the reactions this hit carries on its own (extra's ReactionsIds) and the hits it fires when it lands (RecursiveHit).
    std::vector<int64_t>               reactions;
    std::vector<content::RecursiveHitRow> recursive;
    std::vector<int64_t>               modify_cooldowns;   // extra's ModifyCooldownsIds
    std::vector<int64_t>               modify_effects;     // extra's ModifyEffectsIds
};

/// A reaction (contentc version 35): when an event of the kinds it is bound to happens to its holder and its trigger is true, it applies its hits.
struct ReactionDef {
    content::ReactionRow row;
};

struct AbilityDef {
    content::AbilityRow                     row;
    std::vector<content::CostRow>           costs;
    std::vector<content::EffectCostRow>     effect_costs;
    std::vector<content::MontageRow>        montages;
    std::vector<content::AbilityHitRow>     hits;
    std::vector<content::TargetingRow>      targetings;   // plan D2, stage 2
    std::vector<std::pair<int64_t, int64_t>> effects;   // (key, effect guid): the effects the ability lists
    /// The lingering zones the ability itself spawns when it is cast (LingeringEffectsIds, in key order), without the ones one of its hits spawns (those
    /// come with the hit): a Bard's dance opens its zone's actor with the cast. A zone may have no hit of its own (Mesmerizing's).
    std::vector<int64_t> zones;
};

class Catalog {
public:
    /// Reads every row of the ability tables of the content.db at `path`; `bundle` is the stat program of that same file (the programs in
    /// ab_expr index its expression table: a bundle of another build is refused). nullopt, with `error`, when a table cannot be read or a
    /// row names an expression the bundle does not have.
    static std::optional<Catalog> load(const std::string& path, const stats::StatBundle& bundle, std::string& error);

    Catalog(const Catalog&) = delete;
    Catalog& operator=(const Catalog&) = delete;
    Catalog(Catalog&&) noexcept = default;
    Catalog& operator=(Catalog&&) noexcept = default;

    const AbilityDef* ability(int64_t guid) const;
    const AbilityDef* ability_named(std::string_view name) const;
    const EffectDef*  effect(int64_t guid) const;
    const EffectDef*  effect_named(std::string_view name) const;
    const HitDef*     hit(int64_t guid) const;
    /// A reaction by its guid; null for one the tables do not have (and for any guid in a file without the reaction tables).
    const ReactionDef* reaction(int64_t guid) const;
    /// ab_modify_cooldown's record, with its abilities read.
    struct ModifyCooldownDef {
        std::string          name;
        int64_t              delta_expr = 0;
        std::vector<int64_t> abilities;
    };
    const ModifyCooldownDef* modify_cooldown(int64_t guid) const {
        const auto it = modify_cooldowns_.find(guid);
        return it == modify_cooldowns_.end() ? nullptr : &it->second;
    }
    /// ab_modify_effect's record, with its target effect GUIDs read.
    struct ModifyEffectDef {
        std::string          name;
        int64_t              delta_expr = 0;
        std::vector<int64_t> target_effects;
    };
    const ModifyEffectDef* modify_effect(int64_t guid) const {
        const auto it = modify_effects_.find(guid);
        return it == modify_effects_.end() ? nullptr : &it->second;
    }
    /// A hit by its record name (the tooltip's `hit:Name` tokens name hits so; plan E1, stage 3 fix, Part C).
    const HitDef*     hit_named(std::string_view name) const;
    /// A lingering zone (ab_zone: its lifetime and tick rate; the hits are the ones the abilities list).
    const content::ZoneRow* zone(int64_t guid) const;
    /// A projectile record an ability fires (its speed, path, life and range); null for one the abilities do not fire.
    const content::ProjectileRow* projectile(int64_t guid) const;
    /// The expression with the ab_expr id; null for 0 (none) and for an id the tables do not have.
    const content::ExprRow* expr(int64_t id) const;
    /// The bundle program of an expression id: -1 when there is none (id 0, or one that does not compile: expr()->error says why).
    int program(int64_t id) const { const content::ExprRow* e = expr(id); return e ? e->program : -1; }
    const stats::StatBundle& bundle() const { return *bundle_; }

    size_t abilities() const { return abilities_.size(); }
    /// Every ability record by guid (a test or a support rule reads the data's own set, not a list written by hand).
    const std::map<int64_t, AbilityDef>& all_abilities() const { return abilities_; }
    size_t effects() const { return effects_.size(); }
    /// Every effect record by guid (a test reads the data's own set, not a list written in the test).
    const std::map<int64_t, EffectDef>& all_effects() const { return effects_; }
    size_t hits() const { return hits_.size(); }
    size_t reactions() const { return reactions_.size(); }
    size_t exprs() const { return exprs_.size(); }
    /// Every reaction record by guid (a test reads the data's own set, not a list written by hand).
    const std::map<int64_t, ReactionDef>& all_reactions() const { return reactions_; }
    /// The targeting record a hit's RecursiveHit names (ab_targeting_def, its sorting read): null for one the tables do not have.
    const content::TargetingDefRow* targeting_def(int64_t guid) const {
        const auto it = targeting_defs_.find(guid);
        return it == targeting_defs_.end() ? nullptr : &it->second;
    }

private:
    Catalog() = default;
    const stats::StatBundle*              bundle_ = nullptr;
    std::map<int64_t, AbilityDef>         abilities_;
    std::map<std::string, int64_t, std::less<>> ability_names_, effect_names_, hit_names_;
    std::map<int64_t, EffectDef>          effects_;
    std::map<int64_t, HitDef>             hits_;
    std::map<int64_t, ReactionDef>        reactions_;
    std::map<int64_t, ModifyCooldownDef>  modify_cooldowns_;
    std::map<int64_t, ModifyEffectDef>    modify_effects_;
    std::map<int64_t, content::ZoneRow>   zones_;
    std::map<int64_t, content::ProjectileRow> projectiles_;
    std::map<int64_t, content::TargetingDefRow> targeting_defs_;   // every targeting record a RecursiveHit names
    std::map<int64_t, content::ExprRow>   exprs_;
};

}  // namespace aoc::worldd::abilities
