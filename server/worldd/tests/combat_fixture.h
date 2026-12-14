// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_fixture.h: shared fixture, check macros, and helpers for test_worldd_combat
// ============================================================================
#pragma once

#include "ability_rig.h"
#include "bootstrap/constants.h"
#include "combat_rig.h"
#include "nav_chunk_fixture.h"
#include "test_registry.h"
#include "combat/combat_data.h"
#include "combat/hit_resolver.h"
#include "combat/npc_ability_data.h"
#include "combat/npc_ability_replicator.h"
#include "combat/npc_stats.h"
#include "net/connection.h"
#include "npc/motion_table.h"
#include "protocol/repl/block_reader.h"
#include "protocol/repl/move_packed.h"
#include "protocol/repl/replicator.h"
#include "protocol/server_guid_allocator.h"
#include "session/actor_view.h"
#include "session/player_world.h"
#include "session/summoner_pets.h"
#include "spawns/area_loader.h"
#include "spawns/captured_spawns.h"
#include "spawns/generic_npc.h"
#include "spawns/npc_looks.h"
#include "spawns/population.h"
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifndef NPC_MOTION_PATH
#define NPC_MOTION_PATH "dist/content/npc_motion.tsv"
#endif

using namespace ability_rig;
using namespace aoc::worldd;

extern int g_pass;
extern int g_fail;

#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { std::printf("  [FAIL] %s\n", msg); g_fail++; } \
} while (0)
#define CHECKF(cond, ...) do { \
    if (cond) { g_pass++; } \
    else { std::printf("  [FAIL] "); std::printf(__VA_ARGS__); std::printf("\n"); g_fail++; } \
} while (0)

namespace combat_tests {

namespace repl = ::aoc::protocol::repl;
namespace fs = std::filesystem;

struct Fixture {
    std::string                          path;
    std::optional<content::ContentDb>    db;
    const bootstrap::StatContext*        ctx = nullptr;
    npc::MotionTable                     motion;
    std::optional<combat::CombatData>    data;
    std::optional<abilities::Catalog>    catalog;
    std::string                          problem;

    Fixture();
    bool ok() const { return problem.empty(); }

    /// The Blueprint with the class name `leaf` ("Wolf_C").
    std::optional<npc::MotionStats> blueprint(const std::string& leaf) const;
};

bool near(double a, double b, double tol);

// Direct core entrypoints (defined in combat_core_tests.cpp)
void test_data(Fixture& f);
void test_npc_stats(Fixture& f);
void test_captured_npcs(Fixture& f);
void test_aspect();
void test_hit_rules(Fixture& f);
void test_fight(Fixture& f);

// Shared combat test structs & helper declarations (defined once in combat_helpers.cpp)
std::string wolf_archetype(Fixture& f);
double wolf_first_hit_health(Fixture& f, double mult);

struct GremCastView {
    int32_t  element = 0;
    int64_t  ability = 0;
    uint64_t montage = 0;
    aoc::protocol::emit::FIntrepidNetworkGUID target;
    aoc::protocol::emit::FIntrepidNetworkGUID instigator;
};

GremCastView grem_cast_view(world::ActorRegistry& registry, uint64_t actor);

struct GremCast {
    double      start = 0, duration = 0;
    int64_t     ability = 0;
    uint64_t    montage_id = 0;
    std::string name;
    int         bites = 0;
    double      surface_before = 0, angle_before = 0;
    double      facing_error = 0;
    double      centre_start = 0, centre_end = 0;
    int         delivered = 0;
    double      stepped_back = 0;
    double      closest = 0;
    bool        settled = true;
    int         mode_at_start = -1, mode_after = -1;
    std::vector<double> notifies;
};

bool load_creature_tables(combat::NpcAbilityData& tables);
double wrap180(double a);

struct MoveWire {
    double t = 0;
    int    rep_movement = -1;
    bool   place = false;
    bool   lunge = false;
    double yaw = 0;
};

void read_move_wire(world::WorldActor& actor, aoc::protocol::repl::ActorShadow& shadow, double now, std::vector<MoveWire>& out);

struct LungeWire {
    double  t = 0;
    int     active = -1;
    int     obstructed = -1;
    double  position = -1;
    bool    has_mv_yaw = false, has_rrm_yaw = false;
    double  mv_yaw = 0, rrm_yaw = 0;
    bool    has_rrm_vz = false, has_rrm_z = false;
    double  rrm_vz = 0, rrm_z = 0;
    bool    has_mv_speed = false;
    double  mv_speed = 0;
    bool    stats_block = false;
    int     cc_flags = -1;
    bool    has_cc_snare = false;
    double  cc_snare = 0;
    size_t  effect_items = 0;
    size_t  cc_fields = 0;
    int     cc_ocam = -1, cc_rooted_by_other = -1, cc_anim_request = -1;
    bool    has_cc_anim_record = false, has_cc_anim_start = false, has_cc_anim_duration = false, has_cc_anim_end = false;
    int64_t cc_anim_record = 0;
    double  cc_anim_start = 0, cc_anim_duration = 0, cc_anim_end = 0;
};

void read_lunge_wire(world::WorldActor& actor, aoc::protocol::repl::ActorShadow& shadow, double now, std::vector<LungeWire>& out);

struct LungeSample {
    double   t = 0, wx = 0, wy = 0, px = 0, py = 0, position = -1;
    int      active = 0, obstructed = 0;
    int64_t  ability = 0;
    uint64_t montage = 0;
    bool     cast_began = false;
    double   yaw = 0;
    double   mv_yaw = 0, rrm_yaw = 0;
    bool     has_mv_yaw = false, has_rrm_yaw = false;
    double   wz = 0;
    bool     has_rrm_vz = false;
    double   rrm_vz = 0;
    aoc::protocol::emit::FIntrepidNetworkGUID item_target, item_instigator, active_target, creature_guid;
    double   wire_speed = -1;
    int      cc_flags = -1;
    bool     has_cc_snare = false;
    double   cc_snare = 0;
    size_t   cc_items = 0, held_effects = 0, cc_fields = 0;
    int      cc_ocam = -1, cc_rooted_by_other = -1, cc_anim_request = -1;
    bool     has_cc_anim_record = false, has_cc_anim_start = false, has_cc_anim_duration = false, has_cc_anim_end = false;
    int64_t  cc_anim_record = 0;
    double   cc_anim_start = 0, cc_anim_duration = 0, cc_anim_end = 0;
};

struct LungeStepContext {
    double now = 0;
    bool   after = false;
    const LungeSample*        sample = nullptr;
    combat::CombatWorld&      world;
    combat_rig::World&        w;
    combat_rig::FakePlayer&   player;
    uint64_t                  creature = 0;
};
using LungeStep = std::function<void(LungeStepContext&)>;

std::string creature_path(Fixture& f, const char* leaf);

using LungeSteer = std::function<bool(double now, const LungeSample* prev, double& px, double& py, const world::WorldActor& creature)>;

bool run_lunge_fight(Fixture& f, const combat::NpcAbilityData& tables, const std::string& path, double seconds, double player_x, double player_y, const LungeSteer& steer,
                     std::vector<LungeSample>& out, std::vector<combat::IncomingHit>* hits = nullptr, bool timid = false, double provoke_at = -1, combat::CombatWorld::Stats* stats = nullptr,
                     double leash_cm = 0, const spawns::OpenTemplate* made = nullptr, double creature_x = 0, double creature_y = 0, const LungeStep& on_step = nullptr);

struct LungeRun {
    size_t first = 0, last = 0;
};

std::vector<LungeRun> lunge_runs(const std::vector<LungeSample>& s, int64_t ability = 0);

const combat::MontageData* montage_of_cast(Fixture& f, const combat::NpcAbilityData& tables, int64_t ability, uint64_t montage);

struct ChaseReport {
    size_t halts = 0, attacks = 0, hits = 0, ticks = 0;
    double first_attack_at = -1, closest_gap = 1e9, worst_turn = 0, run_speed = 0, turn_rate = 0;
    size_t any_due = 0, any_landed = 0, any_missed = 0, any_blocked = 0, any_crit = 0;
    size_t cone_due = 0, cone_landed = 0;
};

std::vector<double> cast_bites(Fixture& f, const combat::NpcAbilityData& tables, int64_t ability, uint64_t montage);
bool run_chase(Fixture& f, const combat::NpcAbilityData& tables, const std::string& path, double run_cm_s, double zig_degrees, double seconds, ChaseReport& out);
std::function<bool(int64_t)> alert_abilities(Fixture& f);
void check_targets_named_in_full(const std::vector<LungeSample>& samples, const char* name, const std::function<bool(int64_t)>& alert = nullptr);

struct BanditOpen {
    std::optional<spawns::CapturedData> captured;
    std::optional<spawns::GenericNpcs>  generic;
    const spawns::OpenTemplate*         open = nullptr;
    spawns::Verdict                     why = spawns::Verdict::Generic;
};

bool make_bandit_open(Fixture& f, const combat::NpcAbilityData& tables, const std::string& path, BanditOpen& out, bool with_tree_abilities = true);

struct ShotCast {
    double      t;
    int64_t     ability;
    uint64_t    montage;
    std::string name;
};

std::vector<ShotCast> shot_casts(Fixture& f, const std::vector<LungeSample>& samples);

struct ShotReport {
    size_t              due = 0, landed = 0, stray = 0, not_projectile = 0;
    std::vector<double> after_cast;
    std::vector<double> flight;
    double              earliest_after_launch = 1e9;
};

ShotReport shot_report(Fixture& f, const combat::NpcAbilityData& tables, const std::vector<ShotCast>& casts, const std::vector<combat::IncomingHit>& hits, double seconds, double flight_limit);

struct GenericFightPlan {
    const char* leaf;
    const char* name;
    double      seconds;
    bool        timid;
    size_t      montages;
    double      travel;
    size_t      casts;
    size_t      due;
};

void check_generic_creature_animates(Fixture& f, const GenericFightPlan& plan, const std::function<void(const std::map<std::string, size_t>&)>& more = nullptr);

struct ChaseNumbers {
    double first_move = -1, first_cast = -1, gap_at_cast = -1, speed = 0, end_gap = -1;
    size_t far_ticks = 0;
};

ChaseNumbers chase_numbers(const std::vector<LungeSample>& s, double dt);
void check_chase(const char* name, const ChaseNumbers& n, double start_gap, double speed, bool stat_speed);
std::string unique_temp_suffix();

}  // namespace combat_tests
