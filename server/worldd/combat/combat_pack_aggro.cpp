// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat/combat_pack_aggro.cpp (see combat_world.h): pack aggro, the creatures beside one that starts a fight join it.
//
//  When a creature goes from idle to fighting, either because it noticed a player or because a player hurt it, the creatures within its link radius (the senses table's value for its Blueprint, 600 cm
//  for the bandits and goblins) that are of its side take the player on their tables with the small threat a first notice adds, and start their own fights in the same step: their CombatInfo names the
//  player in the same tick as the noticer's, without their having to notice him themselves.
//
//    one hop      a creature that joined does not pull its own neighbours: the link fires once for a fight the creature began itself (`Npc::joined_by_link` marks the fight it was pulled into, and a reset
//                 clears it), never for one begun through a link, and not again while the creature keeps fighting (the AI says it began a fight once for a fight)
//    who joins    a living creature, idle (not fighting, not resetting), hostile to players and one that starts fights by noticing (its data does not switch its aggro off), whose side is Friendly to the
//                 noticer's (not Neutral).  The radius is the noticer's own row; no row, a blank cell or 0 links no one
//    its target   the player the noticer fights.  A creature that already had a larger threat on its table (it is idle but was hurt in the same step) keeps its lead
//    the reach    the full distance between the two creatures' positions; one registry query for each fight begun, no scan on the tick
//
//  [modelled: no recording shows a creature's position, so the distance a pack joins from is the data's radius and nothing else.]
// ============================================================================
#include "combat/combat_world.h"

#include "combat/combat_world_npc.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace aoc::worldd::combat {

bool CombatWorld::hostile_archetype(const std::string& archetype) {
    auto h = hostile_by_archetype_.find(archetype);
    if (h == hostile_by_archetype_.end()) {
        const npc::MotionStats bp = motion_.get(archetype);
        const std::vector<int64_t> al(bp.alignments.begin(), bp.alignments.end());
        h = hostile_by_archetype_.emplace(archetype, data_.relation(al, CombatData::player_alignments()) == Relation::Hostile).first;
    }
    return h->second;
}

void CombatWorld::link_pack(Npc& noticer, uint64_t target, double now) {
    if (noticer.dead || noticer.link_radius_cm <= 0 || target == 0) return;
    const world::WorldActor* here = registry_.find(noticer.actor_id);
    if (!here) return;
    const double radius = noticer.link_radius_cm;
    std::vector<uint64_t> near;
    registry_.query(here->x, here->y, radius, near);   // (the registry's query is horizontal: the full distance is checked below)
    std::sort(near.begin(), near.end());               // (no particular order from the registry: the same creatures join in the same order every time)
    std::vector<Npc*> joining;
    for (const uint64_t id : near) {
        if (id == noticer.actor_id || is_pet(id)) continue;
        const world::WorldActor* a = registry_.find(id);
        if (!a || a->kind != world::ActorKind::Npc) continue;
        const double dx = a->x - here->x, dy = a->y - here->y, dz = a->z - here->z;
        if (dx * dx + dy * dy + dz * dz > radius * radius) continue;
        if (huntable_ && huntable_(a->npc)) continue;   // (a huntable is no fighter)
        Npc* j = nullptr;
        if (const auto known = npcs_.find(id); known != npcs_.end()) j = known->second.get();
        else if (hostile_archetype(a->npc.archetype)) j = combatant(id);   // (a creature of another side is not made a combatant for this)
        if (!j || j->dead || !j->hostile || j->returning || j->ai.state() != npc::ai::State::Idle || !j->ai.params().proximity_aggro) continue;
        if (data_.relation(j->aligns, noticer.aligns) != Relation::Friendly) continue;
        joining.push_back(j);
    }
    std::string names;
    size_t joined = 0;
    for (Npc* j : joining) {
        j->joined_by_link = true;   // (its fight, if one begins, is one it was pulled into: it pulls no one)
        j->ai.notice(target, j->ai.params().proximity_threat, now);
        think(*j, now);             // (in this step: its CombatInfo names the player as the noticer's does)
        if (!j->ai.in_combat()) {
            j->joined_by_link = false;   // (it did not begin the fight: nothing it does next is a fight it was pulled into)
            continue;
        }
        ++joined;
        ++stats_.pack_joins;
        names += (names.empty() ? "" : ", ") + log_name(j->actor_id, j->archetype, j->leaf);
    }
    if (joined > 0) {
        spdlog::info("[combat] {} ({}) began a fight with {} and {} creature(s) within {:.1f} m of it joined: {}", log_name(noticer.actor_id, noticer.archetype, noticer.leaf), noticer.actor_id, target, joined, radius / 100.0,
                     names);
    }
}

}  // namespace aoc::worldd::combat
