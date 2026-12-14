// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/ability_catalog.cpp  (see ability_catalog.h)
// ============================================================================
#include "session/ability_catalog.h"

#include "content/content_db.h"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstdlib>
#include <set>
#include <string>

namespace aoc::worldd::abilities {

namespace {

/// A list of guids in extra (ReactionsIds, ModifyCooldownsIds), in the listed order.
void ids_of(const std::string& extra_json, const char* key, std::vector<int64_t>& out) {
    const nlohmann::json extra = nlohmann::json::parse(extra_json, nullptr, false);
    if (!extra.is_object()) return;
    const auto it = extra.find(key);
    if (it == extra.end() || !it->is_array()) return;
    for (const auto& v : *it) {
        if (v.is_number_integer() && v.get<int64_t>() != 0) out.push_back(v.get<int64_t>());
    }
}

void reaction_ids_of(const std::string& extra_json, std::vector<int64_t>& out) { ids_of(extra_json, "ReactionsIds", out); }

/// What a fragility record of the shape "the holder is hit, and the hit takes Health from it, but for the hit records it names" says (the sleeps' InstantBreak): checked when its holder is hit, it
/// breaks the effect at once when the hit's Health mod is below 0 and the hit's record is none of the ones the text leaves out (`GetHitRecord(HitEvent) != <record>`).  Any other shape (a tick
/// check, an accumulation, another stat) is not this, and gives nothing.
std::optional<BreakOnDamage> break_on_damage_of(const content::FragilityRow& f) {
    if (f.fragility_type.find("FRAGILITY_Proc") == std::string::npos) return std::nullopt;
    const nlohmann::json bound = nlohmann::json::parse(f.bindings, nullptr, false);
    if (!bound.is_object()) return std::nullopt;
    const auto hit_events = bound.find("HitEvents");
    if (hit_events == bound.end() || !hit_events->is_number_integer() || (hit_events->get<int64_t>() & 2) == 0) return std::nullopt;   // (bit 2: the holder is hit)
    const std::string& text = f.break_immediately;
    const std::string health = "GetStatModValue(HitEvent, GetOwner(), $#5365104778484440215:" + std::to_string(content::kGuidHealth) + "$) < 0";
    if (text.find(health) == std::string::npos) return std::nullopt;
    BreakOnDamage out;
    const std::string left_out = "GetHitRecord(HitEvent) != $#";   // (followed by the record type, a colon, the record's guid and a dollar sign)
    for (size_t at = text.find(left_out); at != std::string::npos; at = text.find(left_out, at + left_out.size())) {
        const size_t colon = text.find(':', at + left_out.size()), end = text.find('$', at + left_out.size());
        if (colon == std::string::npos || end == std::string::npos || colon > end) continue;
        const int64_t guid = std::strtoll(text.c_str() + colon + 1, nullptr, 10);
        if (guid != 0) out.except_hits.push_back(guid);
    }
    return out;
}

/// What a fragility record of the shape "the holder is hit, and the Health it takes adds up; at a share of the instigator's maximum Health the effect ends" says (the dance's tenth).  The
/// threshold is the instigator's MaxHealth times a share, and the accumulation is the Health each hit took, counted only when it was a loss.  Any other shape gives nothing.
std::optional<BreakOnDamageTaken> break_on_damage_taken_of(const content::FragilityRow& f) {
    if (f.fragility_type.find("FRAGILITY_Proc") == std::string::npos) return std::nullopt;
    const nlohmann::json bound = nlohmann::json::parse(f.bindings, nullptr, false);
    if (!bound.is_object()) return std::nullopt;
    const auto hit_events = bound.find("HitEvents");
    if (hit_events == bound.end() || !hit_events->is_number_integer() || (hit_events->get<int64_t>() & 2) == 0) return std::nullopt;   // (bit 2: the holder is hit)
    if (f.break_immediately.find("GetStatModValue") != std::string::npos) return std::nullopt;   // (the first-damage shape, not this one)
    const std::string& threshold = f.break_threshold;
    if (threshold.find("GetInstigator()") == std::string::npos || threshold.find(std::to_string(content::kGuidMaxHealth)) == std::string::npos) return std::nullopt;
    const size_t star = threshold.rfind('*');
    if (star == std::string::npos) return std::nullopt;
    const double share = std::strtod(threshold.c_str() + star + 1, nullptr);
    if (!(share > 0.0)) return std::nullopt;
    const std::string health = std::to_string(content::kGuidHealth);
    if (f.accumulation_rate.find("-GetStatModValue(GetHitEvent(), GetOwner(),") == std::string::npos || f.accumulation_rate.find(health) == std::string::npos) return std::nullopt;
    if (f.evaluate_accumulation.find("GetStatModValue(GetHitEvent(), GetOwner(),") == std::string::npos || f.evaluate_accumulation.find(health) == std::string::npos ||
        f.evaluate_accumulation.find("< 0.0") == std::string::npos)
        return std::nullopt;
    BreakOnDamageTaken out;
    out.share = share;
    return out;
}

}  // namespace

std::optional<Catalog> Catalog::load(const std::string& path, const stats::StatBundle& bundle, std::string& error) {
    auto db = content::AbilityContent::open(path, error);
    if (!db) return std::nullopt;
    // the programs of ab_expr index the expression table of the file's own stat program: any other bundle would run the wrong code
    const auto data = db->stat_program_data(error);
    if (!data) return std::nullopt;
    stats::StatBundle own;
    if (!stats::parse_bundle(*data, own, error)) {
        error = "the stat program of " + path + " does not verify: " + error;
        return std::nullopt;
    }
    if (own.crc32 != bundle.crc32 || own.exprs.size() != bundle.exprs.size()) {
        error = "the stat bundle the ability tables compile to (crc32 " + std::to_string(own.crc32) + ") is not the one worldd runs (crc32 " +
                std::to_string(bundle.crc32) + ")";
        return std::nullopt;
    }
    Catalog c;
    c.bundle_ = &bundle;
    if (!db->all_exprs(c.exprs_, error)) return std::nullopt;
    for (const auto& [id, e] : c.exprs_) {
        if (e.program >= 0 && !bundle.is_expr(e.program)) {
            error = "expression " + std::to_string(id) + " names program " + std::to_string(e.program) + ", which is no expression program of the bundle";
            return std::nullopt;
        }
    }
// ~ C Y B :: C-O-A ~

    {
        std::vector<content::ModifyCooldownRow> rows;
        db->modify_cooldowns(rows);
        for (content::ModifyCooldownRow& row : rows) {
            ModifyCooldownDef def;
            def.name = std::move(row.name);
            def.delta_expr = row.delta_expr;
            const nlohmann::json list = nlohmann::json::parse(row.abilities, nullptr, false);
            if (list.is_array()) {
                for (const auto& v : list) {
                    if (v.is_number_integer() && v.get<int64_t>() != 0) def.abilities.push_back(v.get<int64_t>());
                }
            }
            c.modify_cooldowns_.emplace(row.guid, std::move(def));
        }
    }
    {
        std::vector<content::ModifyEffectRow> rows;
        db->modify_effects(rows);
        for (content::ModifyEffectRow& row : rows) {
            ModifyEffectDef def;
            def.name = std::move(row.name);
            def.delta_expr = row.delta_expr;
            const nlohmann::json list = nlohmann::json::parse(row.target_effects, nullptr, false);
            if (list.is_array()) {
                for (const auto& v : list) {
                    if (v.is_number_integer() && v.get<int64_t>() != 0) def.target_effects.push_back(v.get<int64_t>());
                }
            }
            c.modify_effects_.emplace(row.guid, std::move(def));
        }
    }
    std::vector<int64_t> guids;
    if (!db->guids(content::AbilityContent::Table::Effect, guids, error)) return std::nullopt;
    for (const int64_t g : guids) {
        EffectDef d;
        auto row = db->effect(g, error);
        if (!row) return std::nullopt;
        d.row = std::move(*row);
        // the data's Boss effect gate: the requirement asks GetEffectCount(GetTarget(), Boss) == 0 (the Boss tag on the actor stands for the effect)
        if (const content::ExprRow* req = d.row.requirement_expr != 0 ? c.expr(d.row.requirement_expr) : nullptr) {
            d.boss_gated = req->text.find(std::to_string(content::kGuidBossEffect)) != std::string::npos;
        }
        if (!db->mods("effect", g, d.mods, error)) return std::nullopt;
        std::vector<content::EffectHitRow> hits;
        if (!db->effect_hits(g, hits, error)) return std::nullopt;
        for (const content::EffectHitRow& h : hits) d.hits.emplace_back(h.phase, h.hit_guid);
        if (db->has_reactions()) reaction_ids_of(d.row.extra, d.reactions);
        if (d.row.crowd_control_guid != 0) {   // a record the file lacks leaves the effect without one: a creature then refuses the effect, as it refuses every crowd control it has no rule for
            std::string skipped;
            if (auto cc = db->crowd_control(d.row.crowd_control_guid, skipped)) d.cc = std::move(*cc);
            else spdlog::warn("[abilities] the effect {} names a crowd-control record the data does not have, so a creature will not take it: {}", d.row.name, skipped);
        }
        if (db->has_effect_spawns()) {   // the creatures the effect brings into the world: a file that lacks the table brings none
            std::string unread;
            if (!db->effect_spawns(g, d.spawns, unread)) {
                spdlog::warn("[abilities] the creatures the effect {} brings into the world could not be read, so it brings none: {}", d.row.name, unread);
                d.spawns.clear();
            }
        }
        {   // an effect that breaks at the first damage (a sleep): its fragility record, when it is of that shape
            std::vector<int64_t> fragilities;
            std::string unread;
            if (db->effect_fragilities(g, fragilities, unread)) {
                for (const int64_t fragility : fragilities) {
                    if (const auto record = db->fragility(fragility, unread)) {
                        if (auto breaks = break_on_damage_of(*record)) d.breaks_on_damage = std::move(*breaks);
                        else if (auto taken = break_on_damage_taken_of(*record)) d.breaks_on_damage_taken = std::move(*taken);
                    }
                }
            }
        }
        c.effect_names_[d.row.name] = g;
        c.effects_.emplace(g, std::move(d));
    }
    if (!db->guids(content::AbilityContent::Table::Hit, guids, error)) return std::nullopt;
    for (const int64_t g : guids) {
        HitDef d;
        auto row = db->hit(g, error);
        if (!row) return std::nullopt;
        d.row = std::move(*row);
        if (!db->hit_effects(g, d.effects, error) || !db->mods("hit", g, d.mods, error) || !db->hit_projectiles(g, d.fires, error)) return std::nullopt;
        // what the hit takes off its targets: extra's EffectsToRemoveIds (the effects' guids) and MaxNumEffectsToRemove
        const nlohmann::json extra = nlohmann::json::parse(d.row.extra, nullptr, false);
        if (extra.is_object()) {
            const auto rm = extra.find("EffectsToRemoveIds");
            if (rm != extra.end() && rm->is_array()) {
                for (const auto& v : *rm) {
                    if (v.is_number_integer()) d.remove_effects.push_back(v.get<int64_t>());
                }
            }
            const auto mx = extra.find("MaxNumEffectsToRemove");
            if (mx != extra.end() && mx->is_number_integer()) d.max_remove = mx->get<int>();
            const auto rk = extra.find("EffectRemoval");
            if (rk != extra.end() && rk->is_string()) {
                const std::string kind = rk->get<std::string>();
                d.removal = kind == "none" ? HitDef::Removal::None : kind == "debuff" ? HitDef::Removal::Debuff : kind == "buff" ? HitDef::Removal::Buff : HitDef::Removal::Other;
            }
            const auto rd = extra.find("RemoveAsDispel");
            if (rd != extra.end() && rd->is_boolean()) d.remove_as_dispel = rd->get<bool>();
            const auto rt = extra.find("EffectRemovalTag");   // contentc version 42: a filter that asks for one tag names it
            if (rt != extra.end() && rt->is_string()) d.removal_tag = rt->get<std::string>();
            const auto rf = extra.find("EffectRemovalFilterIds");
            if (rf != extra.end() && rf->is_array()) {
                for (const auto& v : *rf) {
                    if (v.is_number_integer() && v.get<int64_t>() != 0) d.removal_filter_effects.push_back(v.get<int64_t>());
                }
            }
            const auto zs = extra.find("LingeringZonesIds");
            if (zs != extra.end() && zs->is_array()) {
                for (const auto& v : *zs) {
                    if (v.is_number_integer() && v.get<int64_t>() != 0) d.zones.push_back(v.get<int64_t>());
                }
            }
            // plan E1, stage 3 (contentc version 9)
            const auto tags = extra.find("EventTags");
            if (tags != extra.end() && tags->is_array()) {
                for (const auto& v : *tags) {
                    if (v.is_string()) d.tags.push_back(v.get<std::string>());
                }
            }
            const auto id_of = [&](const char* key) -> int64_t {
                const auto it = extra.find(key);
                return it != extra.end() && it->is_number_integer() ? it->get<int64_t>() : 0;
            };
            const auto flag = [&](const char* key) {
                const auto it = extra.find(key);
                return it != extra.end() && it->is_boolean() && it->get<bool>();
            };
            d.crit_rate_expr = id_of("CritRateExpr");
            d.block_rate_expr = id_of("BlockRateExpr");
            d.miss_rate_expr = id_of("MissRateExpr");
            d.max_hits_expr = id_of("MaxHitsExpr");
            d.row.max_hits_expr = d.max_hits_expr;
            d.force_cant_crit = flag("bForceCantCrit");
            d.force_cant_block = flag("bForceCantBlock");
            d.force_cant_miss = flag("bForceCantMiss");
            d.force_roll_crit = flag("bForceRollCrit");
            d.force_roll_block = flag("bForceRollBlock");
            d.force_roll_miss = flag("bForceRollMiss");
            d.use_item_tags = flag("bShouldUseItemTags");
        }
        if (db->has_reactions()) {
            reaction_ids_of(d.row.extra, d.reactions);
            ids_of(d.row.extra, "ModifyCooldownsIds", d.modify_cooldowns);
            ids_of(d.row.extra, "ModifyEffectsIds", d.modify_effects);
            if (!db->hit_recursive(g, d.recursive, error)) return std::nullopt;
        }
        if (db->has_knockback()) {   // contentc version 42: the velocity change this hit gives its target, and the teleport it names
            std::string unread;
            d.impulse = db->hit_impulse(g, unread);
            const auto tp = extra.find("TeleportId");
            if (tp != extra.end() && tp->is_number_integer() && tp->get<int64_t>() != 0) {
                if (auto t = db->teleport(tp->get<int64_t>(), unread)) d.teleport = std::move(*t);
            }
        }
        // social, seeing other players (their death): a hit that raises the dead names its ResurrectRecordBase, and the life states it reaches (the dead alone
        // for the Cleric's Resurrection; a file from before the two keys gives 0, and the hit raises nobody)
        if (const auto rs = extra.find("ResurrectId"); rs != extra.end() && rs->is_number_integer()) d.resurrect = rs->get<int64_t>();
        if (const auto ls = extra.find("ApplicableLifeStates"); ls != extra.end() && ls->is_number_integer()) d.life_states = ls->get<int>();
        c.hit_names_[d.row.name] = g;
        c.hits_.emplace(g, std::move(d));
    }
    // the targeting records the hits' RecursiveHit names: their shape, their sphere and their sorting, for the hits a hit fires when it lands
    for (const auto& [g, hit] : c.hits_) {
        for (const content::RecursiveHitRow& r : hit.recursive) {
            if (r.targeting == 0 || c.targeting_defs_.count(r.targeting)) continue;
            std::string unread;
            if (auto def = db->targeting_def(r.targeting, unread)) c.targeting_defs_.emplace(r.targeting, std::move(*def));
        }
    }
    if (!db->guids(content::AbilityContent::Table::Ability, guids, error)) return std::nullopt;
    for (const int64_t g : guids) {
        AbilityDef d;
        auto row = db->ability(g, error);
        if (!row) return std::nullopt;
        d.row = std::move(*row);
        if (!db->costs(g, d.costs, error) || !db->effect_costs(g, d.effect_costs, error) || !db->montages(g, d.montages, error) ||
            !db->ability_hits(g, d.hits, error) || !db->ability_effects(g, d.effects, error) || !db->targetings(g, d.targetings, error))
            return std::nullopt;
        // the zones the ability itself spawns: extra's LingeringEffectsIds, in key order.  A zone a hit of the ability also names is the same zone, and
        // the cast is the one that opens its actor (the game opens the Vine Field's and the Chains of Restraint's with the cast); the hit does not open it again.
        const nlohmann::json extra = nlohmann::json::parse(d.row.extra, nullptr, false);
        if (extra.is_object()) {
            const auto zs = extra.find("LingeringEffectsIds");
            if (zs != extra.end() && zs->is_array()) {
                for (const auto& v : *zs) {
                    if (v.is_number_integer() && v.get<int64_t>() != 0) d.zones.push_back(v.get<int64_t>());
                }
            }
        }
        c.ability_names_[d.row.name] = g;
        c.abilities_.emplace(g, std::move(d));
    }
    if (!db->guids(content::AbilityContent::Table::Zone, guids, error)) return std::nullopt;
    for (const int64_t g : guids) {
        auto row = db->zone(g, error);
        if (!row) return std::nullopt;
        if (row->targeting_guid != 0) {   // the volume the zone reaches (contentc version 45 writes the zones' targeting records too)
            std::string unread;
            if (auto def = db->targeting_def(row->targeting_guid, unread)) row->volume = content::zone_volume_of(*def);
        }
        c.zones_.emplace(g, std::move(*row));
    }
    // the projectile records the abilities fire (a creature's bolt flies by its speed, its path and its life); one the file lacks is left out.  The ones a
    // hit fires with ab_hit_projectile "fire" are loaded too: they are no ability's projectile row (the Silent Pantheon's spawn projectiles, the Return to
    // Verra's RTV_Projectile, the Myth of Creation's), and the runtime needs their speed and their landing hits.
    const auto load_projectile = [&](int64_t guid) {
        if (guid == 0 || c.projectiles_.count(guid)) return;
        std::string skipped;
        if (auto row = db->projectile(guid, skipped)) c.projectiles_.emplace(guid, std::move(*row));
    };
    for (const auto& [g, a] : c.abilities_) {
        for (const content::AbilityHitRow& h : a.hits) {
            if (h.source == "projectile") load_projectile(h.owner_guid);
        }
    }
    for (const auto& [g, hit] : c.hits_) {
        for (const int64_t fired : hit.fires) load_projectile(fired);
    }
    // the reactions (contentc version 35); a file without their tables has none, and the effects and hits then list none
    if (!db->guids(content::AbilityContent::Table::Reaction, guids, error)) return std::nullopt;
    for (const int64_t g : guids) {
        auto row = db->reaction(g, error);
        if (!row) return std::nullopt;
        ReactionDef d;
        d.row = std::move(*row);
        c.reactions_.emplace(g, std::move(d));
    }
    for (const auto& [g, r] : c.reactions_) {
        for (const int64_t h : r.row.hits) {
            if (!c.hits_.count(h)) {
                error = "reaction " + r.row.name + " applies hit " + std::to_string(h) + ", which the tables do not have";
                return std::nullopt;
            }
        }
    }
    // a carrier lists only reactions the tables have
    for (auto& [g, e] : c.effects_) {
        e.reactions.erase(std::remove_if(e.reactions.begin(), e.reactions.end(), [&](int64_t r) { return !c.reactions_.count(r); }), e.reactions.end());
    }
    for (auto& [g, h] : c.hits_) {
        h.reactions.erase(std::remove_if(h.reactions.begin(), h.reactions.end(), [&](int64_t r) { return !c.reactions_.count(r); }), h.reactions.end());
        h.recursive.erase(std::remove_if(h.recursive.begin(), h.recursive.end(), [&](const content::RecursiveHitRow& r) { return !c.hits_.count(r.child_hit); }), h.recursive.end());
    }
    // every row a row names is in the catalog: a hit of an effect, an effect of a hit, a hit of an ability (a dangling guid would be found at a cast)
    for (const auto& [g, e] : c.effects_) {
        for (const auto& [phase, hit] : e.hits) {
            if (!c.hits_.count(hit)) {
                error = "effect " + e.row.name + " names hit " + std::to_string(hit) + " (" + phase + "), which the tables do not have";
                return std::nullopt;
            }
        }
    }
    for (const auto& [g, h] : c.hits_) {
        for (const content::HitEffectRow& x : h.effects) {
            if (!c.effects_.count(x.effect_guid)) {
                error = "hit " + h.row.name + " applies effect " + std::to_string(x.effect_guid) + ", which the tables do not have";
                return std::nullopt;
            }
        }
    }
    for (const auto& [g, a] : c.abilities_) {
        for (const content::AbilityHitRow& h : a.hits) {
            if (!c.hits_.count(h.hit_guid)) {
                error = "ability " + a.row.name + " fires hit " + std::to_string(h.hit_guid) + ", which the tables do not have";
                return std::nullopt;
            }
        }
    }
    return c;
}

const AbilityDef* Catalog::ability(int64_t guid) const {
    const auto it = abilities_.find(guid);
    return it == abilities_.end() ? nullptr : &it->second;
}

const AbilityDef* Catalog::ability_named(std::string_view name) const {
    const auto it = ability_names_.find(name);
    return it == ability_names_.end() ? nullptr : ability(it->second);
}

const EffectDef* Catalog::effect(int64_t guid) const {
    const auto it = effects_.find(guid);
    return it == effects_.end() ? nullptr : &it->second;
}

const EffectDef* Catalog::effect_named(std::string_view name) const {
    const auto it = effect_names_.find(name);
    return it == effect_names_.end() ? nullptr : effect(it->second);
}

const HitDef* Catalog::hit(int64_t guid) const {
    const auto it = hits_.find(guid);
    return it == hits_.end() ? nullptr : &it->second;
}

const ReactionDef* Catalog::reaction(int64_t guid) const {
    const auto it = reactions_.find(guid);
    return it == reactions_.end() ? nullptr : &it->second;
}
// C Y B + CoA

const HitDef* Catalog::hit_named(std::string_view name) const {
    const auto it = hit_names_.find(name);
    return it == hit_names_.end() ? nullptr : hit(it->second);
}

const content::ZoneRow* Catalog::zone(int64_t guid) const {
    const auto it = zones_.find(guid);
    return it == zones_.end() ? nullptr : &it->second;
}

const content::ProjectileRow* Catalog::projectile(int64_t guid) const {
    const auto it = projectiles_.find(guid);
    return it == projectiles_.end() ? nullptr : &it->second;
}

const content::ExprRow* Catalog::expr(int64_t id) const {
    if (id == 0) return nullptr;
    const auto it = exprs_.find(id);
    return it == exprs_.end() ? nullptr : &it->second;
}

}  // namespace aoc::worldd::abilities
