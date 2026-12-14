// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/movement_fall_damage_tests.inc: full-session fall damage checks
//  Registered with AOC_REGISTER_TEST in movement_registered.inc.
// ============================================================================
#include "protocol/repl/hit_rpc.h"

namespace {

/// Decodes every reliable fall-damage ClientHitConfirmationsReliable entry delivered on `pc_ch` starting at `from`.
struct FallHitConfirmSeen {
    repl::HitInstance hit;
    size_t            export_bunches = 0;
    bool              reliable = false;
};

std::vector<FallHitConfirmSeen> fall_hit_confirms_since(const std::vector<fake::Delivered>& got, uint32_t pc_ch, size_t from) {
    std::vector<FallHitConfirmSeen> out;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    for (size_t i = from; i < got.size(); ++i) {
        const fake::Delivered& d = got[i];
        if (d.channel != pc_ch || d.open || d.close) continue;
        const auto blocks = repl::read_content_blocks(d.content.data(), d.content.bit_pos(), 0);
        if (!blocks) continue;
        for (const repl::BlockView& b : *blocks) {
            if (b.header.has_rep_layout || !b.header.is_actor) continue;
            size_t pos = b.payload_pos;
            const auto calls = repl::read_rpc_fields(pc_cls, d.content.data(), b.payload_pos + b.payload_bits, pos);
            if (!calls) continue;
            for (const repl::RpcCall& c : *calls) {
                if (!c.rpc || std::string_view(c.rpc->name) != "ClientHitConfirmationsReliable") continue;
                if (const auto parsed = repl::parse_hit_confirmations(c)) {
                    for (const repl::HitInstance& hi : parsed->hits) {
                        if (hi.record_guid == FallConfig::kFallHitRecordGuid) {
                            out.push_back({hi, d.exports.size(), d.reliable});
                        }
                    }
                }
            }
        }
    }
    return out;
}

std::vector<FallHitConfirmSeen> fall_hit_confirms_since(const Harness& h, size_t from) {
    return fall_hit_confirms_since(h.got, h.s->channel_of(bs::Role::PlayerController), from);
}

double session_stat(const Harness& h, int64_t guid) {
    const stats::CharacterStats* st = h.s->character_stats();
    const stats::StatValue* v = st ? st->find(guid) : nullptr;
    return v ? static_cast<double>(v->value) : -1.0;
}

/// Sends realistic 20 ms falling frames from the current position down `drop_m` metres at gravity `24.5 * g_scale`,
/// then lands in `land_mode`. Advances `ts` and the session clock in step.
void simulate_session_fall(Harness& h, float& ts, double drop_m, uint8_t land_mode = repl::kMoveWalking, double g_scale = 1.0) {
    const GoodPosition start = h.s->movement().good();
    const double start_z = start.z;
    const double target_z = start_z - drop_m * 100.0;
    const double g_cm = FallConfig::kGravityMps2 * 100.0 * g_scale;
    const double dt = 0.02;
    double z = start_z;
    double vz = 0.0;
    for (int i = 0; i < 400; ++i) {
        ts += static_cast<float>(dt);
        vz = std::max(-FallConfig::kTerminalVelocityCmS, vz - g_cm * dt);
        const double next_z = z + vz * dt;
        const bool landed = next_z <= target_z;
        const double send_z = landed ? target_z : next_z;
        const uint8_t mode = landed ? land_mode : repl::kMoveFalling;
        h.client_sends({h.client.actor(h.pawn_ch, client_move(move_at(ts, start.x, start.y, send_z, kSpawnYaw, mode)), false)});
        h.step(milliseconds(20));
        if (landed) break;
        z = send_z;
    }
    h.settle();
}

/// A real-content Harness (loads AOC_CONTENT_DB or dist/content/content.db) for testing content.db effects like
/// Fall_Damage_Immune and Consumable_Potion_SlowFall.
struct RealContentHarness {
    std::unique_ptr<PlayerWorld> world;
    aoc::protocol::ServerGuidAllocator guids{kServerId, kRandomizer};
    RecordingSink sink;
    Connection conn{ConnectionConfig{conn::OuterHeader{0x500c7696u, 0, 5}, conn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, 0x5d}, 14265, 15870}, t0};
    fake::Client client{conn::OuterHeader{0x500c7696u, 0, 5}, conn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, 0x5d}, 14265, 15870};
    std::unique_ptr<PlayerSession> s;
    Clock::time_point t = t0;
    std::vector<fake::Delivered> got;
    uint32_t pawn_ch = 0, pc_ch = 0;

    RealContentHarness() {
        const char* env = std::getenv("AOC_CONTENT_DB");
        std::string path = env && *env ? std::string(env) : std::string("dist/content/content.db");
        shared_world::Entry& entry = shared_world::get(path);
        if (!entry.db || !entry.data) {
            std::printf("  [FAIL] real content.db does not open (%s): %s\n", path.c_str(), entry.problem.c_str());
            std::exit(2);
        }
        world = std::make_unique<PlayerWorld>(entry.data, entry.problem, bs::GameStateMode::Tier2, kServerId, guids);
        world->set_position_sink(&sink);
        std::string err;
        s = PlayerSession::join(conn, *world, cyb_record(), identity(), world_time_at(t), err);
        if (!s) {
            std::printf("  [FAIL] real-content session does not join: %s\n", err.c_str());
            std::exit(2);
        }
        pawn_ch = s->channel_of(bs::Role::Pawn);
        pc_ch = s->channel_of(bs::Role::PlayerController);
        settle();
    }
    void flush() {
        for (auto& pkt : conn.flush(t)) {
            const auto r = client.receive(pkt);
            for (const auto& d : r.delivered) got.push_back(d);
        }
    }
    void client_sends(std::vector<fake::Bunch> bunches) {
        const auto pkt = client.packet(std::move(bunches));
        const std::vector<InBunch> in = conn.receive(pkt, t);
        s->take_acks(conn);
        for (const InBunch& b : in) s->on_bunch(conn, b, t);
        s->end_of_datagram(conn);
    }
    void step(milliseconds d = milliseconds(20)) {
        t += d;
        s->tick(conn, t);
        flush();
        s->take_acks(conn);
        client_sends({});
    }
    void settle() {
        for (int quiet = 0, i = 0; quiet < 5 && i < 400; ++i) {
            const size_t before = got.size();
            step();
            quiet = (got.size() == before && s->join_pending() == 0 && s->replies_pending() == 0) ? quiet + 1 : 0;
        }
    }
    void fall(float& ts, double drop_m, uint8_t land_mode = repl::kMoveWalking, double g_scale = 1.0) {
        const GoodPosition start = s->movement().good();
        const double target_z = start.z - drop_m * 100.0;
        const double g_cm = FallConfig::kGravityMps2 * 100.0 * g_scale;
        const double dt = 0.02;
        double z = start.z;
        double vz = 0.0;
        for (int i = 0; i < 400; ++i) {
            ts += static_cast<float>(dt);
            vz = std::max(-FallConfig::kTerminalVelocityCmS, vz - g_cm * dt);
            const double next_z = z + vz * dt;
            const bool landed = next_z <= target_z;
            const double send_z = landed ? target_z : next_z;
            const uint8_t mode = landed ? land_mode : repl::kMoveFalling;
            client_sends({client.actor(pawn_ch, client_move(move_at(ts, start.x, start.y, send_z, kSpawnYaw, mode)), false)});
            step(milliseconds(20));
            if (landed) break;
            z = send_z;
        }
        settle();
    }
};

}  // namespace

static void test_fall_hit_confirmation_wire_and_guards() {
    std::printf("fall damage ClientHitConfirmationsReliable wire payload and negative/invalid guards\n");
    Harness h;
    const emit::FIntrepidNetworkGUID pawn = h.s->bootstrap().setup().guids.pawn;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();

    // Guard checks: non-positive, non-finite, or invalid target actor emit 0 ClientHitConfirmationsReliable RPCs
    const size_t before_guards = h.got.size();
    h.s->send_fall_floating_text(h.conn, pawn, {}, 0.0, kX, kY, kZ);
    h.s->send_fall_floating_text(h.conn, pawn, {}, -25.0, kX, kY, kZ);
    h.s->send_fall_floating_text(h.conn, pawn, {}, nan, kX, kY, kZ);
    h.s->send_fall_floating_text(h.conn, pawn, {}, inf, kX, kY, kZ);
    h.s->send_fall_floating_text(h.conn, {}, {}, 100.0, kX, kY, kZ);
    h.s->send_fall_floating_text(h.conn, pawn, {}, 100.0, kX, kY, nan);
    h.settle();
    CHECK(fall_hit_confirms_since(h, before_guards).empty(),
          "send_fall_floating_text emits nothing on damage <= 0, NaN/Inf, invalid target actor, or non-finite location");

    // Valid call emits one reliable ClientHitConfirmationsReliable with negative Health stat-mod value
    const size_t before_valid = h.got.size();
    const double land_z = kZ - 2500.0;
    h.s->send_fall_floating_text(h.conn, pawn, {}, 450.0, kX, kY, land_z);
    h.settle();
    const auto fhs = fall_hit_confirms_since(h, before_valid);
    CHECK(fhs.size() == 1 && fhs[0].reliable, "valid send_fall_floating_text emits one reliable ClientHitConfirmationsReliable");
    if (fhs.size() == 1) {
        const repl::HitInstance& hi = fhs[0].hit;
        CHECK(hi.instigator == pawn && hi.record_guid == FallConfig::kFallHitRecordGuid &&
                  hi.source_record_type == 0 && hi.source_record_guid == 0 &&
                  !hi.predicted_on_autonomous && !hi.predicted_on_simulated,
              "fall hit confirmation carries pawn instigator, fall hit record GUID, zero source, and non-predicted flags");
        CHECK(hi.targets.size() == 1 && hi.targets[0].hit_comp == pawn &&
                  std::fabs(hi.targets[0].impact_location.z - land_z) < 1.0,
              "fall hit target names pawn HitComp and landing ImpactLocation");
        CHECK(hi.targets.size() == 1 && hi.targets[0].stat_mods.size() == 1 &&
                  hi.targets[0].stat_mods[0].guid == FallConfig::kFallDamageModGuid &&
                  hi.targets[0].stat_mods[0].value == -450.0f && hi.targets[0].stat_mods[0].effective_value == -450.0f,
              "fall hit stat mod carries Health damage mod GUID with negative value and effective_value (-450)");
    }
}
AOC_REGISTER_TEST(test_fall_hit_confirmation_wire_and_guards);

static void test_session_fall_damage_and_death() {
    std::printf("session fall damage: safe 10 m, 25 m hit confirmation + Health sync, 40 m lethal death\n");
    Harness h;
    float ts = 1.0f;
    const emit::FIntrepidNetworkGUID pawn = h.s->bootstrap().setup().guids.pawn;
    const double max_hp = session_stat(h, content::kGuidMaxHealth);
    CHECK(max_hp > 0.0, "(session starts with positive MaxHealth)");

    // Anchor at starting position
    h.client_sends({h.client.actor(h.pawn_ch, client_move(move_at(ts, kX, kY, kZ)), false)});
    h.step(milliseconds(20));

    // 9.9 m fall: 0 damage, 0 fall hit confirmations
    const size_t before_safe = h.got.size();
    simulate_session_fall(h, ts, 9.9);
    CHECK(h.s->fall_damage_events() == 0 && std::fabs(session_stat(h, content::kGuidHealth) - max_hp) < 1e-3 &&
              fall_hit_confirms_since(h, before_safe).empty(),
          "9.9 m fall deals 0 damage and emits 0 fall ClientHitConfirmationsReliable RPCs");

    // 10.0 m fall: 0 damage, 0 fall hit confirmations
    const size_t before_10 = h.got.size();
    simulate_session_fall(h, ts, 10.0);
    CHECK(h.s->fall_damage_events() == 0 && std::fabs(session_stat(h, content::kGuidHealth) - max_hp) < 1e-3 &&
              fall_hit_confirms_since(h, before_10).empty(),
          "10.0 m fall deals 0 damage and emits 0 fall ClientHitConfirmationsReliable RPCs");

    // 25.0 m fall: ~50% MaxHealth + reliable ClientHitConfirmationsReliable with negative Health stat-mod
    const size_t before_25 = h.got.size();
    const double expect_land_z = h.s->movement().good().z - 2500.0;
    simulate_session_fall(h, ts, 25.0);
    const double hp_after_25 = session_stat(h, content::kGuidHealth);
    const double dmg_25 = max_hp - hp_after_25;
    const float expect_neg_25 = -static_cast<float>(std::max<int64_t>(1, static_cast<int64_t>(std::llround(dmg_25))));
    const auto fhs_25 = fall_hit_confirms_since(h, before_25);
    CHECK(h.s->fall_damage_events() == 1 && !h.s->dead(), "25 m fall records 1 fall-damage event and leaves player alive");
    CHECK(std::fabs(dmg_25 - 0.5 * max_hp) < 0.05 * max_hp, "25 m fall takes ~50% MaxHealth");
    CHECK(fhs_25.size() == 1 && fhs_25[0].reliable && fhs_25[0].hit.instigator == pawn &&
              fhs_25[0].hit.record_guid == FallConfig::kFallHitRecordGuid && fhs_25[0].hit.targets.size() == 1 &&
              fhs_25[0].hit.targets[0].hit_comp == pawn &&
              std::fabs(fhs_25[0].hit.targets[0].impact_location.z - expect_land_z) < 1.0 &&
              fhs_25[0].hit.targets[0].stat_mods.size() == 1 &&
              fhs_25[0].hit.targets[0].stat_mods[0].guid == FallConfig::kFallDamageModGuid &&
              fhs_25[0].hit.targets[0].stat_mods[0].value < 0.0f &&
              fhs_25[0].hit.targets[0].stat_mods[0].effective_value < 0.0f &&
              fhs_25[0].hit.targets[0].stat_mods[0].value == expect_neg_25 &&
              fhs_25[0].hit.targets[0].stat_mods[0].effective_value == expect_neg_25,
          "25 m fall emits reliable ClientHitConfirmationsReliable with pawn instigator/target, landing ImpactLocation, and negative Health damage mod");

    // Heal back to full, then 40.0 m lethal fall -> dead_ == true + reliable ClientHitConfirmationsReliable
    h.s->gm_fill(h.conn, PlayerSession::GmResource::Health, h.t, "test");
    h.settle();
    const size_t before_40 = h.got.size();
    simulate_session_fall(h, ts, 40.0);
    const float expect_neg_40 = -static_cast<float>(std::max<int64_t>(1, static_cast<int64_t>(std::llround(max_hp))));
    const auto fhs_40 = fall_hit_confirms_since(h, before_40);
    CHECK(h.s->dead() && h.s->deaths() == 1 && session_stat(h, content::kGuidHealth) <= 0.0,
          "40 m fall kills player on landing (dead_ == true, Health 0)");
    CHECK(fhs_40.size() == 1 && fhs_40[0].reliable && fhs_40[0].hit.instigator == pawn &&
              fhs_40[0].hit.record_guid == FallConfig::kFallHitRecordGuid && fhs_40[0].hit.targets.size() == 1 &&
              fhs_40[0].hit.targets[0].hit_comp == pawn && fhs_40[0].hit.targets[0].stat_mods.size() == 1 &&
              fhs_40[0].hit.targets[0].stat_mods[0].guid == FallConfig::kFallDamageModGuid &&
              fhs_40[0].hit.targets[0].stat_mods[0].value == expect_neg_40 &&
              fhs_40[0].hit.targets[0].stat_mods[0].effective_value == expect_neg_40,
          "40 m lethal fall emits reliable ClientHitConfirmationsReliable with negative lethal Health damage mod");
}
AOC_REGISTER_TEST(test_session_fall_damage_and_death);

static void test_session_fall_multi_move_refused_and_modes() {
    std::printf("session fall damage: multi-move old/pending/new_move, refused/stale ignored, water/flying safe\n");
    Harness h;
    float ts = 1.0f;
    const double max_hp = session_stat(h, content::kGuidMaxHealth);
    h.client_sends({h.client.actor(h.pawn_ch, client_move(move_at(ts, kX, kY, kZ)), false)});
    h.step(milliseconds(20));

    // Fall 22 m in normal frames, then pack the final 3 m descent (old), landing (pending), and walking step (new_move) in one MovePacked
    const double start_z = h.s->movement().good().z;
    const double land_z = start_z - 2500.0;
    double z = start_z;
    double vz = 0.0;
    const double g_cm = FallConfig::kGravityMps2 * 100.0;
    const double dt = 0.02;
    while (z - 250.0 > land_z) {
        ts += static_cast<float>(dt);
        vz = std::max(-FallConfig::kTerminalVelocityCmS, vz - g_cm * dt);
        z += vz * dt;
        h.client_sends({h.client.actor(h.pawn_ch, client_move(move_at(ts, kX, kY, z, kSpawnYaw, repl::kMoveFalling)), false)});
        h.step(milliseconds(20));
    }
    // Now pack old (falling closer), pending (landing in kMoveWalking), and new_move (walking forward) into ONE MovePacked!
    repl::MovePacked packed;
    ts += static_cast<float>(dt);
    packed.old = move_at(ts, kX, kY, land_z + 60.0, kSpawnYaw, repl::kMoveFalling);
    ts += static_cast<float>(dt);
    packed.pending = move_at(ts, kX, kY, land_z, kSpawnYaw, repl::kMoveWalking);
    ts += static_cast<float>(dt);
    packed.new_move = move_at(ts, kX + 10.0, kY, land_z, kSpawnYaw, repl::kMoveWalking);
    h.client_sends({h.client.actor(h.pawn_ch, client_move(packed), false)});
    h.step(milliseconds(60));
    h.settle();
    const double hp_after = session_stat(h, content::kGuidHealth);
    CHECK(h.s->fall_damage_events() == 1 && hp_after < max_hp * 0.7 && hp_after > max_hp * 0.3,
          "landing inside MovePacked::pending fires fall damage cleanly (~50% MaxHealth)");

    // Refused move and stale move never trigger fall damage
    h.s->gm_fill(h.conn, PlayerSession::GmResource::Health, h.t, "test");
    h.settle();
    const size_t ev_before = h.s->fall_damage_events();
    const GoodPosition g = h.s->movement().good();
    // Stale move (ts not rising) + refused huge drop (> 6000 cm/s)
    h.client_sends({h.client.actor(h.pawn_ch, client_move(move_at(ts, g.x, g.y, g.z - 2500.0, kSpawnYaw, repl::kMoveWalking)), false)});
    h.step(milliseconds(20));
    ts += 0.02f;
    h.client_sends({h.client.actor(h.pawn_ch, client_move(move_at(ts, g.x, g.y, g.z - 3000.0, kSpawnYaw, repl::kMoveFalling)), false)});
    h.step(milliseconds(20));
    CHECK(h.s->moves_stale() >= 1 && h.s->moves_refused() >= 1 && h.s->fall_damage_events() == ev_before &&
              std::fabs(session_stat(h, content::kGuidHealth) - max_hp) < 1e-3,
          "stale and refused moves never advance fall state or apply fall damage");

    // Landing into water (kMoveSwimming) deals 0 damage and resets tracker
    const size_t before_water = h.got.size();
    simulate_session_fall(h, ts, 35.0, repl::kMoveSwimming);
    ts += 0.02f;
    const GoodPosition in_water = h.s->movement().good();
    h.client_sends({h.client.actor(h.pawn_ch, client_move(move_at(ts, in_water.x + 5.0, in_water.y, in_water.z, kSpawnYaw, repl::kMoveWalking)), false)});
    h.step(milliseconds(20));
    CHECK(h.s->fall_damage_events() == ev_before && std::fabs(session_stat(h, content::kGuidHealth) - max_hp) < 1e-3 &&
              fall_hit_confirms_since(h, before_water).empty(),
          "35 m fall into water (MOVE_Swimming) deals 0 damage, emits 0 hit confirmations, and does not leak into a later walking step");

    // Landing into flight (kMoveFlying) deals 0 damage and resets tracker
    const size_t before_fly = h.got.size();
    simulate_session_fall(h, ts, 35.0, repl::kMoveFlying);
    ts += 0.02f;
    const GoodPosition in_air = h.s->movement().good();
    h.client_sends({h.client.actor(h.pawn_ch, client_move(move_at(ts, in_air.x + 5.0, in_air.y, in_air.z, kSpawnYaw, repl::kMoveWalking)), false)});
    h.step(milliseconds(20));
    CHECK(h.s->fall_damage_events() == ev_before && std::fabs(session_stat(h, content::kGuidHealth) - max_hp) < 1e-3 &&
              fall_hit_confirms_since(h, before_fly).empty(),
          "35 m fall into flight (MOVE_Flying) deals 0 damage, emits 0 hit confirmations, and resets tracker");
}
AOC_REGISTER_TEST(test_session_fall_multi_move_refused_and_modes);

static void test_session_fall_immunity_slowfall_and_gm_rules() {
    std::printf("session fall damage: Fall_Damage_Immune, bSlowFall, GravityScale potion, GM unkillable/invulnerable\n");
    RealContentHarness h;
    float ts = 1.0f;
    const auto stat_of = [&](int64_t guid) -> double {
        const stats::CharacterStats* st = h.s->character_stats();
        const stats::StatValue* v = st ? st->find(guid) : nullptr;
        return v ? static_cast<double>(v->value) : -1.0;
    };
    const double max_hp = stat_of(content::kGuidMaxHealth);
    h.client_sends({h.client.actor(h.pawn_ch, client_move(move_at(ts, kX, kY, kZ)), false)});
    h.step(milliseconds(20));
    CHECK(h.s->ability_pipeline() != nullptr, "(real content session starts AbilityPipeline)");

    // 1. Fall_Damage_Immune (6064634364190851072): 45 m fall deals 0 damage and 0 hit confirmations
    CHECK(h.s->ability_pipeline() && h.s->ability_pipeline()->grant_effect(FallConfig::kEffectFallDamageImmune, 1, h.s->ability_pipeline()->now()),
          "granted Fall_Damage_Immune effect from content.db");
    h.settle();
    const size_t before_imm = h.got.size();
    h.fall(ts, 45.0);
    CHECK(h.s->fall_damage_events() == 0 && !h.s->dead() && std::fabs(stat_of(content::kGuidHealth) - max_hp) < 1e-3 &&
              fall_hit_confirms_since(h.got, h.pc_ch, before_imm).empty(),
          "Fall_Damage_Immune prevents all damage and hit confirmations on a 45 m fall");
    h.s->ability_pipeline()->end_effects_of(FallConfig::kEffectFallDamageImmune, "test cleanup");
    h.settle();

    // 2. Consumable_Potion_SlowFall (6064634762188488706) sets GravityScale = 0.25 -> 25 m fall at 0.25*g deals 0 damage
    CHECK(h.s->ability_pipeline()->grant_effect(FallConfig::kEffectPotionSlowFall, 1, h.s->ability_pipeline()->now()),
          "granted Consumable_Potion_SlowFall effect from content.db");
    h.settle();
    const double grav_scale = stat_of(FallConfig::kStatGravityScale);
    CHECK(std::fabs(grav_scale - 0.25) < 0.05, "Consumable_Potion_SlowFall lowers GravityScale stat to 0.25");
    const size_t before_slow = h.got.size();
    h.fall(ts, 25.0, repl::kMoveWalking, grav_scale > 0.0 ? grav_scale : 0.25);
    CHECK(h.s->fall_damage_events() == 0 && std::fabs(stat_of(content::kGuidHealth) - max_hp) < 1e-3 &&
              fall_hit_confirms_since(h.got, h.pc_ch, before_slow).empty(),
          "25 m fall under Consumable_Potion_SlowFall GravityScale=0.25 deals 0 damage and emits 0 hit confirmations");
    h.s->ability_pipeline()->end_effects_of(FallConfig::kEffectPotionSlowFall, "test cleanup");
    h.settle();

    // 3. bSlowFall effect (Test_SlowFall / Quest_SlowFall_FeatherLightEssence): 45 m fall deals 0 damage
    {
        auto* st = const_cast<stats::CharacterStats*>(h.s->character_stats());
        stats::ActiveEffect sf;
        sf.effect.guid = FallConfig::kEffectTestSlowFall;
        sf.stacks = 1;
        st->set_effects({sf});
        h.fall(ts, 45.0);
        CHECK(h.s->fall_damage_events() == 0 && !h.s->dead() && std::fabs(stat_of(content::kGuidHealth) - max_hp) < 1e-3,
              "Test_SlowFall (bSlowFall) prevents fall damage on a 45 m fall");
        sf.effect.guid = FallConfig::kEffectQuestFeatherLight;
        st->set_effects({sf});
        h.fall(ts, 45.0);
        CHECK(h.s->fall_damage_events() == 0 && !h.s->dead(), "Quest_SlowFall_FeatherLightEssence prevents fall damage on a 45 m fall");
        st->set_effects({});
    }

    // 4. GM unkillable: 45 m lethal fall leaves player alive at 1 HP
    h.s->gm_set_switch(h.conn, PlayerSession::GmSwitch::Unkillable, true, h.t, "test");
    h.settle();
    h.fall(ts, 45.0);
    CHECK(!h.s->dead() && std::fabs(stat_of(content::kGuidHealth) - 1.0) < 1e-3,
          "GM unkillable clamps lethal 45 m fall to 1 Health and prevents death");
    h.s->gm_set_switch(h.conn, PlayerSession::GmSwitch::Unkillable, false, h.t, "test");
    h.s->gm_fill(h.conn, PlayerSession::GmResource::Health, h.t, "test");
    h.settle();

    // 5. GM invulnerable: 45 m lethal fall deals 0 damage
    const size_t ev_before_invuln = h.s->fall_damage_events();
    h.s->gm_set_switch(h.conn, PlayerSession::GmSwitch::Invulnerable, true, h.t, "test");
    h.settle();
    h.fall(ts, 45.0);
    CHECK(!h.s->dead() && h.s->fall_damage_events() == ev_before_invuln && std::fabs(stat_of(content::kGuidHealth) - max_hp) < 1e-3,
          "GM invulnerable skips fall damage completely");
}
AOC_REGISTER_TEST(test_session_fall_immunity_slowfall_and_gm_rules);

static void test_session_fall_teleport_hold_respawn_and_observer() {
    std::printf("session fall damage: teleport, teleport hold, respawn resets, and observer ReplicatedMovementMode\n");
    Harness h;
    // Phase in so the observer pawn is placed in the registry
    {
        BunchWriter ready;
        const auto bytes = capture_blocks::bytes_of(capture_blocks::kClientReadyToPhaseIn.hex);
        ready.write_bit_range(bytes.data(), 0, capture_blocks::kClientReadyToPhaseIn.bits);
        h.client_sends({h.client.actor(h.pawn_ch, ready, true)});
    }
    h.settle();
    const uint64_t pid = static_cast<uint64_t>(h.s->bootstrap().setup().player_id);
    const double max_hp = session_stat(h, content::kGuidMaxHealth);
    float ts = 1.0f;
    h.client_sends({h.client.actor(h.pawn_ch, client_move(move_at(ts, kX, kY, kZ)), false)});
    h.step(milliseconds(40));

    // Begin falling 20 m and verify observer pawn shows ReplicatedMovementMode == kMoveFalling (3)
    double z = kZ;
    double vz = 0.0;
    for (int i = 0; i < 45; ++i) {
        ts += 0.02f;
        vz = std::max(-FallConfig::kTerminalVelocityCmS, vz - FallConfig::kGravityMps2 * 100.0 * 0.02);
        z += vz * 0.02;
        h.client_sends({h.client.actor(h.pawn_ch, client_move(move_at(ts, kX, kY, z, kSpawnYaw, repl::kMoveFalling)), false)});
        h.step(milliseconds(20));
    }
    const world::WorldActor* obs = presence_pawn(h.fx.world->registry(), pid);
    CHECK(obs && presence_motion(*obs).mode == repl::kMoveFalling && h.s->movement().fall_tracker().active(),
          "during fall, observer pawn replicates ReplicatedMovementMode=3 (falling) and tracker is active");

    // GM teleport mid-fall resets tracker and activates teleport floor hold -> falling under floor + landing deals 0 damage!
    const auto tp = h.s->gm_teleport(h.conn, kX + 1000.0, kY, kZ, h.t, "test");
    CHECK(tp.status == PlayerSession::GmMoveResult::Status::Moved && !h.s->movement().fall_tracker().active() &&
              h.s->movement().teleport_hold().active,
          "GM teleport mid-fall resets fall tracker and activates teleport hold");
    h.settle();
    // Simulate client falling through unstreamed floor while hold is active, then landing on ground
    double hz = kZ;
    for (int i = 0; i < 10; ++i) {
        ts += 0.05f;
        hz -= 200.0;
        h.client_sends({h.client.actor(h.pawn_ch, client_move(move_at(ts, kX + 1000.0, kY, hz, kSpawnYaw, repl::kMoveFalling)), false)});
        h.step(milliseconds(50));
    }
    ts += 0.05f;
    h.client_sends({h.client.actor(h.pawn_ch, client_move(move_at(ts, kX + 1000.0, kY, kZ, kSpawnYaw, repl::kMoveWalking)), false)});
    h.step(milliseconds(50));
    CHECK(h.s->fall_damage_events() == 0 && std::fabs(session_stat(h, content::kGuidHealth) - max_hp) < 1e-3 &&
              !h.s->movement().teleport_hold().active,
          "moves during active teleport floor hold deal 0 fall damage and landing cleanly releases the hold");
    obs = presence_pawn(h.fx.world->registry(), pid);
    CHECK(obs && presence_motion(*obs).mode == repl::kMoveWalking,
          "after landing, observer pawn replicates ReplicatedMovementMode=1 (walking)");

    // Lethal fall followed by Respawn RPC resets tracker and restores full Health cleanly
    simulate_session_fall(h, ts, 45.0);
    CHECK(h.s->dead(), "(45 m fall kills player before respawn check)");
    {
        const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
        const schema::RpcSchema* rpc = pawn.rpc("Respawn");
        BunchWriter field, block;
        bool failed = false;
        if (rpc && repl::write_rpc_field(pawn, *rpc, {}, field, {}, &failed) > 0 && !failed) {
            repl::BlockHeader header;
            repl::write_content_block(block, header, field, /*server_form=*/false);
            h.client_sends({h.client.actor(h.pawn_ch, block, true)});
        }
    }
    h.settle();
    CHECK(!h.s->dead() && !h.s->movement().fall_tracker().active() && std::fabs(session_stat(h, content::kGuidHealth) - max_hp) < 1e-3,
          "Respawn after lethal fall revives with full Health and reset fall tracker");
    const size_t ev_after_respawn = h.s->fall_damage_events();
    const GoodPosition rsp = h.s->movement().good();
    // Post-respawn moves inside hold deal 0 damage
    float rts = 0.05f;
    h.client_sends({h.client.actor(h.pawn_ch, client_move(move_at(rts, rsp.x, rsp.y, rsp.z - 150.0, kSpawnYaw, repl::kMoveFalling)), false)});
    h.step(milliseconds(50));
    rts += 0.05f;
    h.client_sends({h.client.actor(h.pawn_ch, client_move(move_at(rts, rsp.x, rsp.y, rsp.z, kSpawnYaw, repl::kMoveWalking)), false)});
    h.step(milliseconds(50));
    CHECK(h.s->fall_damage_events() == ev_after_respawn && std::fabs(session_stat(h, content::kGuidHealth) - max_hp) < 1e-3,
          "post-respawn landing inside teleport hold deals 0 fall damage");
}
AOC_REGISTER_TEST(test_session_fall_teleport_hold_respawn_and_observer);
