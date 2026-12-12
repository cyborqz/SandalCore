// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat/alert_move.h
//
//  What kind of move a creature's ability is: one that hurts its enemies (an attack), only a show (an alert: a growl, a yawp, a rally, a rear-up, a retreat), or a state the creature
//  enters (an empty hit of the tree and the effects the ability itself lists on the creature, such as the Skeletons' Block).  An alert plays its montage with no target in the cast, and
//  nothing lands but the effects its harmless hits put on its own side.  A state plays its montage with no target too, and the ability's own effects go on the creature.  Header only.
// ============================================================================
#pragma once

#include "content/ability_content.h"
#include "session/ability_catalog.h"

#include <algorithm>
#include <cstdint>

namespace aoc::worldd::combat {

/// Whether a hit's own stat mods move an enemy's Health: a Health mod whose expression runs.
inline bool hit_moves_enemies_health(const abilities::HitDef& hit, const abilities::Catalog& catalog, int64_t health_stat) {
    for (const content::ModRow& m : hit.mods) {
        if (m.stat_guid == health_stat && m.value_expr != 0 && catalog.program(m.value_expr) >= 0) return true;
    }
    return false;
}

/// Whether a hit, the hits of the zones it opens, or the hits it fires when it lands (its RecursiveHit children) move an enemy's Health.  A hit whose mask names no side (a ground
/// trace where a projectile came down) reaches whoever stands there, so it counts: the Fire Bomb's child is one.  `depth` caps the chain at 4, as the hits a creature's own hit
/// fires do.
inline bool hit_hurts_enemies(const abilities::HitDef& hit, const abilities::Catalog& catalog, int64_t health_stat, int depth) {
    if (depth > 4) return false;
    const bool reaches = hit.row.applicable_targets == 0 || (hit.row.applicable_targets & 2) != 0;
    if (reaches && hit_moves_enemies_health(hit, catalog, health_stat)) return true;
    // a zone the hit opens is its harm when the hit itself reached enemies, or names Self: the world opens the zones of a hit for the creature alone where the creature stands (an arsonist's ring under
    // its feet), but only a sphere (ZoneRow::placeable): a Self hit whose zone is a box opens nothing, so its zone is no harm, and a move whose one hit is that is held, not cast to do nothing.  The zones of an
    // ally hit are not read as an attack here: nothing opens them
    if (reaches || (hit.row.applicable_targets & 1) != 0) {
        for (const int64_t zone_guid : hit.zones) {
            const content::ZoneRow* zone = catalog.zone(zone_guid);
            if (!zone) continue;
            if (!reaches && !zone->placeable()) continue;
            for (const auto& role : zone->hits) {
                for (const int64_t guid : role.second) {
                    const abilities::HitDef* zh = catalog.hit(guid);
                    if (zh && hit_hurts_enemies(*zh, catalog, health_stat, depth + 1)) return true;
                }
            }
        }
    }
    for (const content::RecursiveHitRow& row : hit.recursive) {
        const abilities::HitDef* child = catalog.hit(row.child_hit);
        if (child && hit_hurts_enemies(*child, catalog, health_stat, depth + 1)) return true;
    }
    return false;
}

/// Whether one of an ability's own hits aimed at enemies moves their Health itself: the rule before the hits a hit fires and the zones it opens were read.
inline bool hurts_enemies_directly(const abilities::AbilityDef& d, const abilities::Catalog& catalog, int64_t health_stat) {
    for (const content::AbilityHitRow& h : d.hits) {
        const abilities::HitDef* hit = catalog.hit(h.hit_guid);
        if (hit && (hit->row.applicable_targets & 2) != 0 && hit_moves_enemies_health(*hit, catalog, health_stat)) return true;
    }
    return false;
}

/// Whether an ability does harm to enemies: some hit of it moves their Health, itself, through the zones it opens or through the hits it fires when it lands.
inline bool hurts_enemies(const abilities::AbilityDef& d, const abilities::Catalog& catalog, int64_t health_stat) {
    for (const content::AbilityHitRow& h : d.hits) {
        const abilities::HitDef* hit = catalog.hit(h.hit_guid);
        if (hit && hit_hurts_enemies(*hit, catalog, health_stat, 0)) return true;
    }
    return false;
}

/// Whether a hit of a show does nothing the world cannot show: a plain hit record (not a projectile or a zone) that reaches only the creature itself or its allies and changes no stat,
/// takes nothing off anyone and spawns no zone.  The effects it puts on its own side are the alert effects the world serves.
inline bool quiet_show_hit(const content::AbilityHitRow& r, const abilities::Catalog& catalog) {
    if (r.source != "hit") return false;
    const abilities::HitDef* hit = catalog.hit(r.hit_guid);
    if (!hit || (hit->row.applicable_targets & 2) != 0) return false;
    return hit->mods.empty() && !hit->effects.empty() && hit->remove_effects.empty() && hit->zones.empty();
}

/// Whether an ability is only a show: it hurts nobody, the ability itself opens no zone, and every hit it has is one the tables can say is harmless to model: a plain hit (not a
/// projectile or a zone) that reaches only the creature itself or its allies, changes no stat, takes nothing off anyone and puts effects on them.  An ability with no hit at all is
/// one (a growl), unless it lists effects of its own that the show would leave out (a fortification, a burrow).  A hit that reaches enemies is not (what it does to them, a debuff, is
/// not built), nor is a hit the tables hold nothing of (a zone's, a spray's), a heal or a cleanse.
inline bool is_alert_move(const abilities::AbilityDef& d, const abilities::Catalog& catalog, int64_t health_stat) {
    if (hurts_enemies(d, catalog, health_stat)) return false;
    if (!d.zones.empty()) return false;   // the ability itself opens a zone: the show would leave it out
    // an ability with no hit at all that lists effects of its own is a self-buff or a state, not a show (a fortification, a burrow): its effect would be left out
    if (!d.effects.empty() && d.hits.empty()) return false;
    for (const content::AbilityHitRow& r : d.hits) {
        if (!quiet_show_hit(r, catalog)) return false;
    }
    return true;
}

/// Whether an ability is a heal: it hurts nobody and opens no zone, and every hit it has is a plain hit (not a projectile or a zone) that reaches no enemy and takes nothing off anyone, and one of them
/// carries a Health term whose expression runs and reaches the creatures of the caster's side (the Ally bit, or the Party and Raid bits).  The hits' other stats are left to the data's other moves: a
/// hit that changes a stat but Health is not a heal here.  A hit that carries no stat at all (an empty marker, or the effect a heal puts on its target) goes with it.  What the move does is the world's
/// to play: the hit's Health term on the creature the tree's selector picked, up to what that creature is missing, and the hit's effects with it (CombatWorld::land_alert_hit).
inline bool is_heal_move(const abilities::AbilityDef& d, const abilities::Catalog& catalog, int64_t health_stat) {
    if (hurts_enemies(d, catalog, health_stat) || !d.zones.empty() || d.hits.empty()) return false;
    bool heals = false;
    for (const content::AbilityHitRow& r : d.hits) {
        if (r.source != "hit") return false;
        const abilities::HitDef* hit = catalog.hit(r.hit_guid);
        if (!hit || (hit->row.applicable_targets & 2) != 0 || !hit->zones.empty() || !hit->remove_effects.empty()) return false;
        if (hit->mods.empty()) continue;
        for (const content::ModRow& m : hit->mods) {
            if (m.stat_guid != health_stat || m.value_expr == 0 || catalog.program(m.value_expr) < 0) return false;
        }
        if ((hit->row.applicable_targets & (4 | 8 | 16)) == 0) return false;
        heals = true;
    }
    return heals;
}

/// Whether an ability is a state the creature enters: it hurts nobody, its hits are empty markers (no stat, no effect, no zone; the effect removals a state's own cleanup names are
/// part of it) and the effects the ability itself lists are the state it puts on the creature (the Skeletons' Block: its hit carries nothing and its own effect is the shield state).
/// The world plays it as a show with no target and puts the ability's own effects on the creature.
inline bool is_state_move(const abilities::AbilityDef& d, const abilities::Catalog& catalog, int64_t health_stat) {
    if (hurts_enemies(d, catalog, health_stat)) return false;
    if ((d.row.applicable_targets & 2) != 0 || d.effects.empty() || !d.zones.empty()) return false;
    if (d.hits.empty()) return false;
    for (const content::AbilityHitRow& r : d.hits) {
        if (r.source != "hit") return false;
        const abilities::HitDef* hit = catalog.hit(r.hit_guid);
        if (!hit || (hit->row.applicable_targets & 2) != 0) return false;
        if (!hit->mods.empty() || !hit->effects.empty() || !hit->zones.empty()) return false;
    }
    return true;
}

/// Whether an ability is a swap of the creature's own effects: it hurts nobody, opens no zone, lists no effects of its own, and every hit it has is a plain hit on the creature itself (the Self bit alone)
/// that changes no stat, opens no zone and fires no hit; at least one of them puts an effect on it or takes one off.  The Animated Armor's Go To Normal Mode takes its blast mode off and puts its ambient
/// effect on.  The world plays it only where the creature's tree sets a form with it (CombatWorld::plays_form), as an alert is played: no target, its hit at its montage's notify.
inline bool is_form_move(const abilities::AbilityDef& d, const abilities::Catalog& catalog, int64_t health_stat) {
    if (hurts_enemies(d, catalog, health_stat) || !d.zones.empty() || !d.effects.empty() || d.hits.empty()) return false;
    bool swaps = false;
    for (const content::AbilityHitRow& r : d.hits) {
        if (r.source != "hit") return false;
        const abilities::HitDef* hit = catalog.hit(r.hit_guid);
        if (!hit || hit->row.applicable_targets != 1 || !hit->mods.empty() || !hit->zones.empty() || !hit->recursive.empty()) return false;
        if (!hit->effects.empty() || !hit->remove_effects.empty()) swaps = true;
    }
    return swaps;
}

/// Whether the effect an alert, a state or a heal puts on a creature heals its holder as its tick hits come: it has Tick hits, and each is a plain hit on the holder alone (the Self bit and no other)
/// that the data tags as a heal (Element.Healing), puts nothing on anyone, takes nothing off and opens no zone, and whose only stat is Health by an expression that runs (the Skin Walker's
/// Revitalization: every 0.25 s for 5 s).  The hits of an effect on the allies of its caster (the camp healer's Wound Relief names the Ally bit too), a tick that moves another stat (the Scorpion's
/// Sand Armor, the Grabber's Arcane Shield, a shield's Temp Health) and one that harms (the burns, the poisons) are not this: a creature's own effect runs no tick hit but this kind's.
inline bool effect_heals_holder(const abilities::EffectDef& e, const abilities::Catalog& catalog, int64_t health_stat) {
    bool heals = false;
    for (const auto& [phase, hit_guid] : e.hits) {
        if (phase != "Tick") continue;
        const abilities::HitDef* hit = catalog.hit(hit_guid);
        if (!hit || hit->row.applicable_targets != 1) return false;
        if (!hit->effects.empty() || !hit->remove_effects.empty() || !hit->zones.empty() || !hit->recursive.empty() || hit->mods.empty()) return false;
        if (std::find(hit->tags.begin(), hit->tags.end(), "Element.Healing") == hit->tags.end()) return false;
        for (const content::ModRow& m : hit->mods) {
            if (m.stat_guid != health_stat || m.value_expr == 0 || catalog.program(m.value_expr) < 0) return false;
        }
        heals = true;
    }
    return heals;
}

}  // namespace aoc::worldd::combat
