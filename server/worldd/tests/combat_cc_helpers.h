// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_cc_helpers.h: crowd control and BardMobWorld helpers shared across combat test TUs
// ============================================================================
#pragma once

#include "combat_fixture.h"

namespace combat_tests {

struct CcNow {
    int64_t flags = 0;
    double  snare = 0;
    bool    ocam = false, rooted_by_other = false;
    int64_t anim_request = 255, anim_record = 0;
    double  anim_start = 0, anim_duration = 0, anim_end = -1;
};

struct CcEvent {
    double at = 0;
    std::function<void(LungeStepContext&)> act;
    bool done = false;
    std::function<bool(LungeStepContext&)> when = nullptr;
};

struct CcRun {
    std::vector<LungeSample> s;
    std::vector<double>      chill_left;
    std::vector<combat::IncomingHit> hits;
    const abilities::EffectDef* watch = nullptr;
    const abilities::EffectDef* watch2 = nullptr;
    std::vector<double>      watch_left, watch2_left;
    double on_at = -1, on_seconds = 0;
    double second_at = -1, second_seconds = 0;
    bootstrap::EffectItem on_item, second_item;
    CcNow  end_state;
    double end_scale = -1;
    double lit = -1;
    double chill_seconds = 0;
    double snared_at = -1;
    double snare_seconds = 0;
    double reset_at = -1;
    double left_at = -1;
    double died_at = -1;
    bool   walking = false;
    bool   ran = false;
};

struct CcLunge {
    bool   found = false;
    size_t first = 0, last = 0;
    double travelled = 0;
};

struct BardMobWorld {
    Rig                                     rig{2, 25, {}};
    combat_rig::World                       w;
    std::optional<combat::NpcStatBook>      book;
    std::unique_ptr<combat_rig::FakePlayer> player;
    std::unique_ptr<combat::CombatWorld>    world;
    std::unique_ptr<combat::WorldHitPort>   port;
    std::string                             problem;

    BardMobWorld(Fixture& f, const std::string& path, int class_enum = 2) : rig(class_enum, 25, {}) {
        if (!rig.ok()) problem = "the rig: " + rig.problem;
        else if (!w.problem.empty()) problem = w.problem;
        else if (path.empty()) problem = "the Blueprint is not in the table";
        if (!problem.empty()) return;
        book.emplace(*f.ctx->bundle, *f.ctx->gear);
        player = std::make_unique<combat_rig::FakePlayer>(rig, 77, combat::Vec3{0, 0, 1098});
        world = std::make_unique<combat::CombatWorld>(w.registry, w.npcs.get(), &navfix::shared_nav(), *f.data, *f.catalog, *book, f.motion);
        world->add_player(player.get());
        port = std::make_unique<combat::WorldHitPort>(*world, w.registry, player->fighter());
        rig.pipe->set_combat(port.get());
        rig.know({"Bard_Misc_Marionette", "Bard_Song_Lullaby", "Bard_Song_Lullaby_AOE"});
        rig.asks = false;
    }
};

struct BardCast {
    bool              cast = false;
    bool              requested = false;
    int32_t           client_id = 0;
    int64_t           server_instance = 0;
    std::vector<Seen> seen;
};

CcNow cc_now(const world::WorldActor& a);
bool cc_fight(Fixture& f, const combat::NpcAbilityData& tables, const std::string& path, double seconds, double player_x, double player_y, double provoke_at, const LungeSteer& steer,
              std::vector<CcEvent> events, CcRun& out, const spawns::OpenTemplate* made = nullptr);
size_t cc_at(const std::vector<LungeSample>& s, double t);
size_t cc_off(const std::vector<LungeSample>& s, double on_at, double seconds);
size_t cc_casts(const std::vector<LungeSample>& s, double from, double to);
size_t cc_hits(const std::vector<combat::IncomingHit>& h, double from, double to);
LungeSteer cc_player_steer(double gap, const double* on_at, double after);
std::function<void(LungeStepContext&)> cc_put(CcRun& run, const abilities::HitDef* hit, bool second = false);
CcLunge cc_first_lunge(const std::vector<LungeSample>& s);
void bard_run(BardMobWorld& bw, double from, double to, std::vector<Seen>* seen = nullptr);
BardCast bard_cast(BardMobWorld& bw, const char* ability, const std::vector<uint64_t>& targets, const char* first_hit, double t, double until);

}  // namespace combat_tests
