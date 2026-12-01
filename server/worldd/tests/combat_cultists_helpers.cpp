// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_cultists_helpers.cpp: compiled cultist open-template and KitFight harness
// ============================================================================
#include "combat_cultists_helpers.h"

namespace combat_tests {
namespace cultists {

std::string targeting_shapes_of(int64_t ability) {
    std::string dir = NPC_MOTION_PATH;
    dir.erase(dir.find_last_of("/\\") + 1);
    std::ifstream in(dir + "npc_targeting.tsv", std::ios::binary);
    const std::string prefix = std::to_string(ability) + "\t";
    std::string line;
    while (std::getline(in, line)) {
        if (line.compare(0, prefix.size(), prefix) != 0) continue;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        return line.substr(line.find_last_of('\t') + 1);
    }
    return "(none)";
}

std::string path_of(Fixture& f, const std::string& leaf) { return creature_path(f, ("/" + leaf + ".Default__" + leaf + "_C").c_str()); }

bool is_one_of(const char* leaf, const char* const* list, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (std::string(list[i]) == leaf) return true;
    }
    return false;
}

std::vector<int64_t> kit_of(const combat::NpcAbilityData& tables, const std::string& path) {
    std::vector<int64_t> kit;
    if (const std::vector<combat::CreatureAbility>* tasks = tables.abilities_of(path)) {
        for (const combat::CreatureAbility& t : *tasks) {
            if (std::find(kit.begin(), kit.end(), t.ability) == kit.end()) kit.push_back(t.ability);
        }
    }
    return kit;
}

KitFight::KitFight(Fixture& fixture, const combat::NpcAbilityData& loaded, const std::string& leaf, const std::string& base_leaf, double px, double py, bool second, double aggro,
                   const std::vector<int64_t>& kit_given)
    : f(fixture), tables(loaded), field(fixture, loaded, px, py, second) {
    const std::string path = path_of(fixture, leaf), base_path = path_of(fixture, base_leaf);
    if (path.empty() || base_path.empty() || !field.ok()) return;
    open = make_open_with_kit(fixture, loaded, base_path, kit_given.empty() ? kit_of(loaded, path) : kit_given, base);
    if (!open) return;
    if (second) field.place_second(-20000, 0);
    caster = field.spawn(path, 0, 0, aggro, open.get());
    field.caster = caster;
    ready = caster != 0;
}

KitFight::~KitFight() = default;

size_t KitFight::hits_of(int64_t hit) const {
    size_t n = 0;
    for (const combat::IncomingHit& h : field.player.hits) n += h.hit_guid == hit ? 1 : 0;
    return n;
}

void tell(const char* fight, const char* ability, const Tally& s) {
    std::printf("    [%s] %s: %zu casts (the first at %.2f s), %zu hits on the player (%zu by a projectile, %zu take Health, %zu put an effect on him)\n", fight, ability, s.casts, s.first, s.hits, s.projectile_hits,
                s.hurt, s.with_effects);
}

}  // namespace cultists
}  // namespace combat_tests
