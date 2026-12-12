// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/ability_session_pvp_guild_war_tests.inc: Guild Wars Tier 7 PvP,
//  0-Corruption kills, CC on war enemies, and outsider/party healer flagging
// ============================================================================
#include "protocol/repl/guild_war_rpc.h"

namespace {

static bool join_with_guild(Run& r, const char* action_guild) {
    const auto res = r.h.s->gm_guild(r.h.conn, "join", action_guild, "leader", r.h.t, "war-test");
    return res.ok;
}

static void leave_guild_clean(Run& r) {
    if (!r.h.s->guild_name().empty()) r.h.s->gm_guild(r.h.conn, "leave", "", "", r.h.t, "war-test");
}

}  // namespace

static void test_pvp_guild_war_combat_and_outsider_healing() {
    using namespace pvp_tests;
    namespace pvp = combat::pvp;
    std::printf("PvP: Guild Wars Phase 0->1, CC, 0-Corruption kill, party & ungrouped outsider healing\n");
    Duo d;
    if (!d.start()) {
        CHECK(false, "Duo starts with ground");
        return;
    }
    Run& a = *d.a;
    Run& b = *d.b;
    PlayerWorld& world = *a.h.fx.world;
    int64_t wall_sec = 1'771'500'000ll;
    world.set_wall_clock_for_test([&] { return wall_sec * 1000ll; });
    PlayerSession::wall_clock_for_test = [&] { return wall_sec * 1000ll; };
    struct WallCleanup {
        PlayerWorld* w;
        ~WallCleanup() {
            w->set_wall_clock_for_test({});
            PlayerSession::wall_clock_for_test = nullptr;
        }
    } wall_guard{&world};

    const std::string g_alpha = "War Alpha Makers";
    const std::string g_beta = "War Beta Makers";
    CHECK(join_with_guild(a, g_alpha.c_str()) && join_with_guild(b, g_beta.c_str()), "a and b join Alpha and Beta guilds");
    d.both(0.1);

    const std::array<uint32_t, 4> kEmptyGuid{};
    const std::array<uint32_t, 4> ga_id = a.h.s->guild_id();
    const std::array<uint32_t, 4> gb_id = b.h.s->guild_id();
    const world::SupportedWarRule* rule = world.guild_wars().supported_war(world::kGuildWarDeathmatchV2Guid);
    CHECK(rule != nullptr && ga_id != kEmptyGuid && gb_id != kEmptyGuid,
          "both guilds exist and Deathmatch V2 rule loaded");
    if (!rule) return;

    const world::GuildWar w = world.guild_wars().declare_war(*rule, ga_id, g_alpha, gb_id, g_beta, wall_sec);
    (void)w;
    d.both(0.2);

    // 1. Phase 0 spinup (flagged == false): swing without Force Flag does NO damage
    const float b_hp0 = b.m.stats[content::kGuidHealth];
    d.swing(a, d.sa, d.sb, false);
    CHECK(b.m.stats[content::kGuidHealth] >= b_hp0 - 0.5f, "Phase 0 spinup does not allow harm without Force Flag");

    // 2. Advance +300s -> Phase 1 active (flagged == true)
    wall_sec += 300;
    d.both(0.2);
    CHECK(!world.guild_wars().flagged_wars_for_guild(ga_id).empty(), "Phase 1 activated flagged guild war state");
    CHECK(holds(alignments_of(a.h.s->bootstrap().pawn(), d.sa.guids.alignment), pvp::kGuildWarInstigator) &&
              holds(alignments_of(b.h.s->bootstrap().pawn(), d.sb.guids.alignment), pvp::kGuildWarRecipient),
          "Phase 1 attaches GuildWarInstigator and GuildWarRecipient alignments");

    // 3. Phase 1 harm without Force Flag lands damage with 0 Combatant flagging
    d.swing(a, d.sa, d.sb, false);
    CHECK(b.m.stats[content::kGuidHealth] < b_hp0 - 1.0f && a.h.s->pvp_flag_state() == pvp::Flag::NonCombatant &&
              b.h.s->pvp_flag_state() == pvp::Flag::NonCombatant,
          "Phase 1 war enemy hit lands without Force Flag and keeps both NonCombatant");

    // 4. CC allowed on NonCombatant war enemy
    const abilities::EffectDef* rooted = world.ability_catalog()->effect_named("Status_Rooted");
    CHECK(rooted != nullptr && rooted->row.crowd_control_guid != 0 && b.h.s->pipeline() != nullptr,
          "(Status_Rooted CC loaded from content catalog)");
    if (rooted && b.h.s->pipeline()) {
        const size_t imm_before = world.combat()->pvp_cc_immunities();
        effects::Applied root;
        root.def = rooted;
        root.duration = 2.0;
        world.combat()->apply_effects_to_player(d.sb.guids.pawn.ObjectId, d.sa.guids.pawn.ObjectId, {root}, a.now(), /*helpful=*/false);
        d.both(0.1);
        CHECK(world.combat()->pvp_cc_immunities() == imm_before && b.h.s->pipeline()->stacks_of(rooted->row.guid) == 1,
              "NonCombatant war enemy is NOT immune to crowd control");
    }

    // 5. War kill produces 0 Corruption and 0 Blight
    combat::Resolved blow;
    blow.mods.push_back({1, content::kGuidHealth, -1.0e9});
    world.combat()->apply_hit_to_player(d.sb.guids.pawn.ObjectId, d.sa.guids.pawn.ObjectId, blow, a.now(), nullptr);
    d.both(0.3);
    CHECK(b.h.s->dead() && about(a.h.s->corruption(), 0.0) && about(a.h.s->blight(), 0.0),
          "lethal kill of NonCombatant war enemy adds 0 Corruption and 0 Blight");

    // 6. Party outsider healing a vs ungrouped outsider healing/buffing a
    svc::Character rc = bard25_bagged();
    rc.id = "cc000000000000000000000000000001";
    rc.name = "PartyHealer";
    Run c(0, true, &rc, std::function<void(PlayerWorld&)>{}, &world);
    c.play(0.5, false);
    phase_in(c);
    const bs::PlayerSetup sc = c.h.s->bootstrap().setup();

    const auto tick_all = [&](double sec) {
        for (int i = 0; i < static_cast<int>(std::llround(sec * 10)); ++i) {
            a.play(0.1, false);
            b.play(0.1, false);
            c.play(0.1, false);
            world.tick_world(a.now());
        }
    };

    // Hurt `a` slightly so heals take effect, keep `a` NonCombatant
    combat::Resolved hurt;
    hurt.mods.push_back({1, content::kGuidHealth, -200.0});
    world.combat()->apply_hit_to_player(d.sa.guids.pawn.ObjectId, 0, hurt, a.now(), nullptr);
    tick_all(0.2);

    // 6a. Ungrouped outsider healing WITHOUT Force Flag -> blocked, remains NonCombatant
    const float a_hp_before_ungrouped = a.m.stats[content::kGuidHealth];
    combat::Resolved heal;
    heal.mods.push_back({1, content::kGuidHealth, 100.0});
    world.combat()->apply_hit_to_player(d.sa.guids.pawn.ObjectId, sc.guids.pawn.ObjectId, heal, c.now(), nullptr);
    tick_all(0.2);
    CHECK(a.m.stats[content::kGuidHealth] <= a_hp_before_ungrouped + 15.0f && c.h.s->pvp_flag_state() == pvp::Flag::NonCombatant,
          "ungrouped outsider heal without Force Flag is blocked and does not flag");

    // 6b. Ungrouped outsider applying helpful effect WITH Force Flag -> applies AND flags Combatant
    send_on_pc(c, pvp_key(true));
    tick_all(0.1);
    const abilities::EffectDef* buff_cat = world.ability_catalog()->effect_named("Cleric_CommunalRestoration_Effect1");
    abilities::EffectDef fallback_buff;
    fallback_buff.row.guid = 9900003;
    fallback_buff.row.name = "WarSupportBuff";
    effects::Applied buff;
    buff.def = buff_cat ? buff_cat : &fallback_buff;
    buff.stacks = 1;
    buff.duration = 5.0;
    world.combat()->apply_effects_to_player(d.sa.guids.pawn.ObjectId, sc.guids.pawn.ObjectId, {buff}, c.now(), /*helpful=*/true);
    tick_all(0.2);
    send_on_pc(c, pvp_key(false));
    tick_all(0.1);
    CHECK(c.h.s->pvp_flag_state() == pvp::Flag::Combatant,
          "ungrouped outsider applying helpful effect with Force Flag flags Combatant");

    // 6c. Grouped outsider heals war participant WITHOUT Force Flag -> lands AND flags Combatant with NotifyFlaggingReason
    svc::Character rc2 = bard25_bagged();
    rc2.id = "cc000000000000000000000000000002";
    rc2.name = "GroupedHealer";
    Run c2(0, true, &rc2, std::function<void(PlayerWorld&)>{}, &world);
    c2.play(0.5, false);
    phase_in(c2);
    const bs::PlayerSetup sc2 = c2.h.s->bootstrap().setup();

    send_on_pc(a, players_tests::party_invite_bunch(rc2.name));
    a.play(0.5, false);
    c2.play(0.5, false);
    send_on_pc(c2, players_tests::party_accept_bunch(players_tests::invited_group(c2), d.ra.name));
    a.play(0.5, false);
    c2.play(0.5, false);
    CHECK(c2.h.s->pvp_flag_state() == pvp::Flag::NonCombatant && c2.h.s->in_party() && c2.h.s->squad_key() != 0 &&
              c2.h.s->squad_key() == a.h.s->squad_key(),
          "GroupedHealer joined party with NonCombatant war participant a");

    // Hurt `a` again cleanly so heal moves HP noticeably
    world.combat()->apply_hit_to_player(d.sa.guids.pawn.ObjectId, 0, hurt, a.now(), nullptr);
    a.play(0.2, false);
    c2.play(0.2, false);
    const float a_hp_before_party = a.m.stats[content::kGuidHealth];
    const size_t pc_before = c2.m.pc_calls.size();
    world.combat()->apply_hit_to_player(d.sa.guids.pawn.ObjectId, sc2.guids.pawn.ObjectId, heal, c2.now(), nullptr);
    a.play(0.2, false);
    c2.play(0.2, false);
    const bool notify_flag =
        std::find(c2.m.pc_calls.begin() + static_cast<ptrdiff_t>(pc_before), c2.m.pc_calls.end(), "NotifyFlaggingReason") != c2.m.pc_calls.end();
    CHECK(a.m.stats[content::kGuidHealth] > a_hp_before_party + 50.0f && c2.h.s->pvp_flag_state() == pvp::Flag::Combatant && notify_flag,
          "Party outsider heals war participant WITHOUT Force Flag AND immediately flags Combatant with NotifyFlaggingReason");

    // 7. War ally in same guild supports `a` -> NEVER flags
    svc::Character ra2 = bard25_bagged();
    ra2.id = "aa000000000000000000000000000002";
    ra2.name = "WarAlly";
    Run a2(0, true, &ra2, std::function<void(PlayerWorld&)>{}, &world);
    a2.play(0.5, false);
    phase_in(a2);
    CHECK(a2.h.s->gm_guild(a2.h.conn, "join", g_alpha, "member", a2.h.t, "war-test").ok, "a2 joins Guild Alpha");
    a2.play(0.2, false);
    const bs::PlayerSetup sa2 = a2.h.s->bootstrap().setup();
    world.combat()->apply_hit_to_player(d.sa.guids.pawn.ObjectId, sa2.guids.pawn.ObjectId, heal, a2.now(), nullptr);
    a2.play(0.2, false);
    CHECK(a2.h.s->pvp_flag_state() == pvp::Flag::NonCombatant, "same-guild war ally healing war participant does NOT flag Combatant");

    // Cleanup guilds cleanly
    world.guild_wars().end_wars_for_guild(ga_id, wall_sec);
    leave_guild_clean(a2);
    leave_guild_clean(a);
    leave_guild_clean(b);
}
AOC_REGISTER_TEST(test_pvp_guild_war_combat_and_outsider_healing);

static void test_pvp_guild_war_combat_scoring_assists_and_kill_cap() {
    using namespace pvp_tests;
    namespace pvp = combat::pvp;
    std::printf("PvP: Guild Wars Phase 1 scoring, damage/healing/assists, DB stat flush, and 100-kill victory\n");

    struct CombatWarSink final : PositionSink {
        mutable std::mutex mu;
        std::vector<svc::FlushGuildWarStatsRequest> flushes;
        std::vector<svc::FinishGuildWarRequest>     finishes;
        bool keeps_guild_wars() const override { return true; }
        void save(const std::string&, const svc::Position&) override {}
        void save_progress(const std::string&, svc::Progress) override {}
        svc::FlushGuildWarStatsResult flush_guild_war_stats_now(const svc::FlushGuildWarStatsRequest& req) override {
            std::lock_guard<std::mutex> lock(mu);
            flushes.push_back(req);
            svc::FlushGuildWarStatsResult r;
            r.status = svc::CallStatus::Ok;
            r.updated = true;
            return r;
        }
        svc::FinishGuildWarResult finish_guild_war_now(const svc::FinishGuildWarRequest& req) override {
            std::lock_guard<std::mutex> lock(mu);
            finishes.push_back(req);
            svc::FinishGuildWarResult r;
            r.status = svc::CallStatus::Ok;
            r.transitioned = true;
            r.war.war_guid = req.war_guid;
            r.war.end_reason = req.end_reason;
            return r;
        }
        size_t flush_count() const {
            std::lock_guard<std::mutex> lock(mu);
            return flushes.size();
        }
        size_t finish_count() const {
            std::lock_guard<std::mutex> lock(mu);
            return finishes.size();
        }
    } combat_sink;

    Duo d;
    if (!d.start()) {
        CHECK(false, "Duo starts for war scoring test");
        return;
    }
    Run& a = *d.a;
    Run& b = *d.b;
    PlayerWorld& world = *a.h.fx.world;
    int64_t wall_sec = 1'771'900'000ll;
    world.set_wall_clock_for_test([&] { return wall_sec * 1000ll; });
    PlayerSession::wall_clock_for_test = [&] { return wall_sec * 1000ll; };
    world.set_position_sink(&combat_sink);
    struct CleanupGuard {
        PlayerWorld* w;
        ~CleanupGuard() {
            w->set_position_sink(nullptr);
            w->set_wall_clock_for_test({});
            PlayerSession::wall_clock_for_test = nullptr;
        }
    } guard{&world};

    const std::string g_alpha = "Score Alpha";
    const std::string g_beta = "Score Beta";
    CHECK(join_with_guild(a, g_alpha.c_str()) && join_with_guild(b, g_beta.c_str()), "a and b join Alpha and Beta");

    svc::Character ra2 = bard25_bagged();
    ra2.id = "aa110000000000000000000000000002";
    ra2.name = "ScoreAlly";
    Run a2(0, true, &ra2, std::function<void(PlayerWorld&)>{}, &world);
    a2.play(0.5, false);
    phase_in(a2);
    CHECK(join_with_guild(a2, g_alpha.c_str()), "a2 joins Score Alpha");
    const bs::PlayerSetup sa2 = a2.h.s->bootstrap().setup();

    auto step_all = [&](double sec) {
        const int n = std::max(1, static_cast<int>(std::llround(sec * 10)));
        for (int i = 0; i < n; ++i) {
            a.play(0.1, false);
            b.play(0.1, false);
            a2.play(0.1, false);
            world.tick_world(a.now());
        }
    };
    step_all(0.2);

    const auto ga_id = a.h.s->guild_id();
    const auto gb_id = b.h.s->guild_id();
    const world::SupportedWarRule* rule = world.guild_wars().supported_war(world::kGuildWarDeathmatchV2Guid);
    CHECK(rule != nullptr, "Deathmatch V2 rule present");
    if (!rule) return;

    const world::GuildWar war = world.guild_wars().declare_war(*rule, ga_id, g_alpha, gb_id, g_beta, wall_sec);
    wall_sec += 300;  // Enter Phase 1 (kill_value == 1, kill_cap == 100)
    step_all(0.2);

    // 1. Alpha killer `a` + supporter `a2` damage `b`, and `a2` heals `a` before `a` delivers killing blow to `b`
    combat::Resolved chip;
    chip.mods.push_back({1, content::kGuidHealth, -120.0});
    world.combat()->apply_hit_to_player(d.sb.guids.pawn.ObjectId, d.sa.guids.pawn.ObjectId, chip, a.now(), nullptr);
    world.combat()->apply_hit_to_player(d.sb.guids.pawn.ObjectId, sa2.guids.pawn.ObjectId, chip, a2.now(), nullptr);
    world.combat()->apply_hit_to_player(d.sa.guids.pawn.ObjectId, d.sb.guids.pawn.ObjectId, chip, b.now(), nullptr);
    step_all(0.2);

    combat::Resolved heal;
    heal.mods.push_back({1, content::kGuidHealth, 50.0});
    world.combat()->apply_hit_to_player(d.sa.guids.pawn.ObjectId, sa2.guids.pawn.ObjectId, heal, a2.now(), nullptr);
    step_all(0.2);

    combat::Resolved lethal;
    lethal.mods.push_back({1, content::kGuidHealth, -1.0e9});
    world.combat()->apply_hit_to_player(d.sb.guids.pawn.ObjectId, d.sa.guids.pawn.ObjectId, lethal, a.now(), nullptr);
    step_all(0.3);

    auto read_guild_war_score = [](const PlayerSession& s) -> std::optional<uint16_t> {
        for (const repl::Subobject& sub : s.bootstrap().pawn().subobjects) {
            if (!sub.obj.schema || std::string(sub.obj.schema->name) != "UIntrepidGuildComponent") continue;
            const repl::Value* v = sub.obj.state.get(*sub.obj.schema, "GuildWarData");
            const auto* arr = v ? v->get_if<repl::ArrayValue>() : nullptr;
            if (!arr) return std::nullopt;
            const auto parsed = repl::parse_war_display_array(repl::property_elements_of(*sub.obj.schema, "GuildWarData"), *arr);
            if (!parsed || parsed->empty()) return std::nullopt;
            return parsed->front().declaring_org_score;
        }
        return std::nullopt;
    };

    const world::GuildWar* after_k1 = world.guild_wars().find_war(war.war_guid);
    const std::optional<uint16_t> wire_score_a = read_guild_war_score(*a.h.s);
    const std::optional<uint16_t> wire_score_b = read_guild_war_score(*b.h.s);
    CHECK(after_k1 && after_k1->declaring_score == 1 && after_k1->declaring_phase_score == 1 && after_k1->target_score == 0 &&
              wire_score_a == 1 && wire_score_b == 1,
          "war kill 1 advances scores and replicates live GuildWarData score=1 to both guilds");
    if (after_k1) {
        const auto a_it = after_k1->player_stats.find(a.h.s->character_id());
        const auto a2_it = after_k1->player_stats.find(a2.h.s->character_id());
        const auto b_it = after_k1->player_stats.find(b.h.s->character_id());
        CHECK(a_it != after_k1->player_stats.end() && a_it->second.killing_blows == 1 &&
                  a_it->second.victory_points == 1 && a_it->second.damage_done >= 120 && a_it->second.damage_taken >= 120,
              "killer player stats record killing_blows=1, victory_points=1, damage_done, and damage_taken");
        CHECK(a2_it != after_k1->player_stats.end() && a2_it->second.assists == 1 &&
                  a2_it->second.damage_done >= 120 && a2_it->second.healing_done > 0,
              "assisting ally records assists=1, damage_done, and healing_done");
        CHECK(b_it != after_k1->player_stats.end() && b_it->second.deaths == 1 && b_it->second.damage_taken >= 240,
              "victim player stats record deaths=1 and damage_taken");
    }
    CHECK(about(a.h.s->corruption(), 0.0) && about(a.h.s->blight(), 0.0), "war kill grants 0 corruption and 0 blight");

    for (int wait_i = 0; wait_i < 60 && combat_sink.flush_count() == 0; ++wait_i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        step_all(0.1);
    }
    CHECK(combat_sink.flush_count() >= 1, "FlushGuildWarStats queued asynchronously to Postgres sink");

    // 1b. Warring guild members in an active duel do NOT accrue war damage stats (Known Issue 8)
    CHECK(b.h.s->gm_revive(b.h.conn, b.h.t, "war-duel").ok && !b.h.s->dead(), "victim revived for duel exclusion check");
    step_all(0.2);
    const auto* pre_duel_war = world.guild_wars().find_war(war.war_guid);
    const auto a_duel_pre = pre_duel_war ? pre_duel_war->player_stats.find(a.h.s->character_id()) : pre_duel_war->player_stats.end();
    const auto b_duel_pre = pre_duel_war ? pre_duel_war->player_stats.find(b.h.s->character_id()) : pre_duel_war->player_stats.end();
    const int64_t a_dmg_before_duel = (pre_duel_war && a_duel_pre != pre_duel_war->player_stats.end()) ? a_duel_pre->second.damage_done : 0;
    const int64_t b_dmg_before_duel = (pre_duel_war && b_duel_pre != pre_duel_war->player_stats.end()) ? b_duel_pre->second.damage_done : 0;
    send_on_pawn(a, duel_request(d.rb.name));
    step_all(0.5);
    send_on_pawn(b, duel_call("ServerAcceptDuel", d.sa.character_guid));
    step_all(5.2);
    CHECK(a.h.s->duel_book_for_test() && a.h.s->duel_book_for_test()->fighting_key(d.sa.character_guid) != 0,
          "warring guild enemies enter an active duel fight");
    world.combat()->apply_hit_to_player(d.sb.guids.pawn.ObjectId, d.sa.guids.pawn.ObjectId, chip, a.now(), nullptr);
    world.combat()->apply_hit_to_player(d.sa.guids.pawn.ObjectId, d.sb.guids.pawn.ObjectId, chip, b.now(), nullptr);
    step_all(0.2);
    {
        const world::GuildWar* after_duel_hit = world.guild_wars().find_war(war.war_guid);
        const auto a_post = after_duel_hit ? after_duel_hit->player_stats.find(a.h.s->character_id()) : after_duel_hit->player_stats.end();
        const auto b_post = after_duel_hit ? after_duel_hit->player_stats.find(b.h.s->character_id()) : after_duel_hit->player_stats.end();
        const int64_t a_dmg_after_duel = (after_duel_hit && a_post != after_duel_hit->player_stats.end()) ? a_post->second.damage_done : 0;
        const int64_t b_dmg_after_duel = (after_duel_hit && b_post != after_duel_hit->player_stats.end()) ? b_post->second.damage_done : 0;
        CHECK(a_dmg_after_duel == a_dmg_before_duel && b_dmg_after_duel == b_dmg_before_duel,
              "dueling war enemies do not accrue war damage stats");
    }
    send_on_pawn(a, duel_call("ServerForfeitDuel", d.sa.character_guid));
    step_all(0.5);
    CHECK(a.h.s->duel_book_for_test() && a.h.s->duel_book_for_test()->duels() == 0,
          "duel ends cleanly on forfeit before 100-kill loop");

    const size_t a_got_before_cap = a.h.got.size();
    const size_t b_got_before_cap = b.h.got.size();
    // 2. Drive remaining 99 kills in Phase 1 -> 100-kill victory ends war cleanly with FinishGuildWar + ClientNotifyWarEnd(Finished)
    bool all_revives_ok = true;
    int fail_kill = 0;
    std::string fail_why;
    for (int kill_n = 2; kill_n <= 100; ++kill_n) {
        if (b.h.s->dead()) {
            all_revives_ok = false;
            fail_kill = kill_n;
            fail_why = "already dead before lethal blow";
            break;
        }
        world.combat()->apply_hit_to_player(d.sb.guids.pawn.ObjectId, d.sa.guids.pawn.ObjectId, lethal, a.now(), nullptr);
        step_all(0.2);
        b.h.settle();
        a.h.settle();
        a2.h.settle();
        if (!b.h.s->dead()) {
            all_revives_ok = false;
            fail_kill = kill_n;
            fail_why = "lethal blow did not kill victim";
            break;
        }
        if (kill_n < 100) {
            const auto rev = b.h.s->gm_revive(b.h.conn, b.h.t, "war-killcap");
            if (!rev.ok || b.h.s->dead()) {
                all_revives_ok = false;
                fail_kill = kill_n;
                fail_why = rev.ok ? "still dead after gm_revive" : ("gm_revive refused: " + rev.refusal);
                break;
            }
            step_all(0.2);
            b.h.settle();
            a.h.settle();
            a2.h.settle();
        }
    }
    if (!all_revives_ok) {
        std::printf("  (kill=%d: %s, replies=%zu)\n", fail_kill, fail_why.c_str(), b.h.s->replies_pending());
    }
    CHECK(all_revives_ok, "victim revived cleanly across all 99 remaining kill-cap blows");
    for (int wait_i = 0; wait_i < 100 && combat_sink.finish_count() == 0; ++wait_i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        step_all(0.1);
    }
    auto count_notify_war_end_finished = [](const Run& r, size_t from) -> size_t {
        size_t cnt = 0;
        const uint32_t pawn_ch = r.h.s->channel_of(bs::Role::Pawn);
        for (size_t i = from; i < r.h.got.size(); ++i) {
            const fake::Delivered& del = r.h.got[i];
            if (del.channel != pawn_ch || del.open || del.close) continue;
            const auto blocks = repl::read_content_blocks(del.content.data(), del.content.bit_pos(), 0);
            if (!blocks) continue;
            for (const repl::BlockView& blk : *blocks) {
                if (!blk.header.is_actor || blk.header.has_rep_layout) continue;
                size_t pos = blk.payload_pos;
                const auto calls = repl::read_rpc_fields(class_named("PlayerPawn_C"), del.content.data(), blk.payload_pos + blk.payload_bits, pos);
                if (!calls) continue;
                for (const repl::RpcCall& c : *calls) {
                    if (const auto parsed = repl::parse_notify_war_end(c)) {
                        if (parsed->historical.war_end_reason == repl::WarEndReason::Finished &&
                            parsed->historical.declaring_org_score == 100) {
                            ++cnt;
                        }
                    }
                }
            }
        }
        return cnt;
    };
    const world::GuildWar* after_cap = world.guild_wars().find_war(war.war_guid);
    CHECK(after_cap && !after_cap->active && after_cap->declaring_score == 100 &&
              !world.guild_wars().has_active_war_between(ga_id, gb_id) &&
              combat_sink.finish_count() >= 1 &&
              count_notify_war_end_finished(a, a_got_before_cap) == 1 &&
              count_notify_war_end_finished(b, b_got_before_cap) == 1 &&
              !holds(alignments_of(a.h.s->bootstrap().pawn(), d.sa.guids.alignment), pvp::kGuildWarInstigator) &&
              !holds(alignments_of(b.h.s->bootstrap().pawn(), d.sb.guids.alignment), pvp::kGuildWarRecipient),
          "100-kill cap ends war cleanly, strips war alignments, sends ClientNotifyWarEnd(Finished) to both guilds, and queues FinishGuildWar");
    {
        std::lock_guard<std::mutex> lock(combat_sink.mu);
        CHECK(!combat_sink.finishes.empty() && combat_sink.finishes.back().declaring_score == 100 &&
                  combat_sink.finishes.back().end_reason == 3,
              "FinishGuildWar carries final score=100 and EndReason::Finished(3)");
    }

    leave_guild_clean(a2);
    leave_guild_clean(a);
    leave_guild_clean(b);
}
AOC_REGISTER_TEST(test_pvp_guild_war_combat_scoring_assists_and_kill_cap);
