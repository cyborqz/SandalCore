// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_mob_children_helpers.h: PipelinePlayer and hit helpers from combat_mob_child_hits_tests.inc
// ============================================================================
#pragma once

#include "combat_self_effects_helpers.h"

namespace combat_tests {
namespace mob_children {

class PipelinePlayer final : public combat::PlayerPort {
public:
    PipelinePlayer(Rig& rig, uint64_t id, combat::Vec3 pos) : rig_(rig), fighter_(rig, id, pos) {}
    uint64_t actor_id() const override { return fighter_.id(); }
    combat::Fighter& fighter() override { return fighter_; }
    combat_rig::RigFighter& rig_fighter() { return fighter_; }
    void receive_hit(const combat::IncomingHit& hit, double now) override {
        hits.push_back(hit);
        rig_.pipe->receive_hit(hit, now);
        rig_.take();
    }
    void set_in_combat(bool in_combat, double now) override {
        combat_flips.emplace_back(now, in_combat);
        this->in_combat = in_combat;
    }
    std::array<uint32_t, 4> character_guid() const override { return guid; }
    aoc::protocol::emit::FIntrepidNetworkGUID pawn_guid() const override { return combat_rig::rig_pawn_guid(fighter_.id()); }
    aoc::protocol::emit::FIntrepidNetworkGUID cylinder_guid() const override { return combat_rig::rig_cylinder_guid(fighter_.id()); }
    bool holds_effect(int64_t effect_guid) const override { return rig_.pipe && rig_.pipe->stacks_of(effect_guid) > 0; }
    ability_rig::Rig& rig() { return rig_; }
    const ability_rig::Rig& rig() const { return rig_; }
    std::array<uint32_t, 4>              guid = {0x11111111u, 0x22222222u, 0x33333333u, 0x44444444u};
    std::vector<combat::IncomingHit>     hits;
    std::vector<std::pair<double, bool>> combat_flips;
    bool                                 in_combat = false;

private:
    ability_rig::Rig&      rig_;
    combat_rig::RigFighter fighter_;
};

const combat::IncomingHit* clean_hit(const PipelinePlayer& p, int64_t hit, int64_t source_type, int64_t source_guid);
double health_of(const combat::IncomingHit& h);
const bootstrap::HitConfirm* confirmation(const Rig& rig, int64_t record, size_t* count = nullptr);

inline constexpr const char* kBoog = "/GoblinFlameShaman/Goblin_RareSpawn_Boog.Default__Goblin_RareSpawn_Boog_C";

}  // namespace mob_children
}  // namespace combat_tests
