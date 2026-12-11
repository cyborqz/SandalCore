// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/ability_session_pvp_guild_war_tests.inc: Guild Wars Tier 7 PvP,
//  0-Corruption kills, CC on war enemies, and outsider/party healer flagging
// ============================================================================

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
