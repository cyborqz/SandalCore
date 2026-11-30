// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/ability_session_gm_tests.inc: the game master's tools in a real fight (session/player_gm_tools.cpp)
//
//  A level-24 Wolf that kills the level-25 Bard in about two seconds, through the session, the combat world and the aftermath:
//    unkillable    the Wolf keeps biting and the Bard never dies: its Health stays at 1 (the engine's and the client's), the fight goes on; off, the next bites kill
//    invulnerable  the Wolf's bites change nothing (the Health stays full, no death), the Bard's own hit on the Wolf counts, and the kill the Bard gets has its loot rights
//    npc commands  every creature command takes a character: its list shows the creature the character targets first and then the creatures nearest to it; with no creature id the command
//                  acts on the character's target; a character that targets none, no character and no id, and both an id and a character, are answered as the contract says
//  (registered with AOC_REGISTER_TEST: test_worldd_ability_session.cpp runs it through aoc_tests::run; it is included from ability_session_registered.inc)
// ============================================================================

namespace {

/// Wolves at the given distances (m) in front of the player, spawned in that order, all of level `level` with an aggro radius of `aggro_cm` (1: they never notice the player).
struct GmWolves {
    std::vector<uint64_t> ids;
    uint64_t              next_actor_id = 5000000;
    bool                  ground = false;
    void prepare(PlayerWorld& w, std::initializer_list<double> metres, int level = 8, double aggro_cm = 1.0) {
        std::string err;
        if (!w.load_blueprints(NPC_MOTION_PATH, err)) {
            std::printf("  [FAIL] the Blueprint table: %s\n", err.c_str());
            return;
        }
        auto nav = nav::AreaNav::from_file(navfix::build_file(), &err);
        ground = nav && w.adopt_ground(std::move(nav), err);
        if (!ground) {
            std::printf("  [FAIL] the ground: %s\n", err.c_str());
            return;
        }
        auto captured = spawns::CapturedData::load(err);
        if (!captured) {
            std::printf("  [FAIL] the captured data: %s\n", err.c_str());
            return;
        }
        std::string path;
        for (const auto& [p, row] : w.blueprints().rows()) {
            if (p.find("/Beast/Canine/Wolf.Default__Wolf_C") != std::string::npos) path = p;
        }
        for (const double m : metres) {
            const uint64_t id = combat_rig::spawn_npc(w.registry(), w.npcs(), *captured, next_actor_id, path, kX + m * 100.0, kY, kZ, level, aggro_cm);
            if (id != 0) ids.push_back(id);
        }
    }
};

GmTravel gm_travel_of(Run& r) {
    return GmTravel(*r.h.fx.world, [&r] { return std::vector<PlayerHandle>{PlayerHandle{r.h.s.get(), &r.h.conn}}; }, [&r] { return r.h.t; });
}

/// The client targets `object` in slot 1 (ServerSetActiveTarget on the pawn); 0 clears it.
void gm_target(Run& r, uint64_t object) {
    const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
    repl::RpcParams p;
    repl::set_rpc_param(*pawn.rpc("ServerSetActiveTarget"), p, "Slot", repl::Value::u64(1));
    if (object != 0) {
        emit::FIntrepidNetworkGUID g;
        g.ObjectId = object;
        repl::set_rpc_param(*pawn.rpc("ServerSetActiveTarget"), p, "InActiveTarget", repl::Value(g));
    }
    send_on_pawn(r, actor_bunch(pawn, "ServerSetActiveTarget", p));
    world_play(r, 0.3);
}

}  // namespace

static void test_gm_unkillable_in_a_fight() {
    std::printf("unkillable in a fight: a Wolf that kills the Bard in two seconds bites on for eight and the Bard stays at 1 Health, with no death\n");
    const svc::Character rec = bard25();
    for (const bool unkillable : {false, true}) {
        std::vector<uint64_t> wolves;
        uint64_t far_wolf = 0, next_actor_id = 5000000;
        bool ground = false;
        auto prepare = [&](PlayerWorld& w) { spawn_wolves(w, wolves, far_wolf, 1, 24, 800, ground, next_actor_id, /*first_level=*/24); };
        Run r(0, true, &rec, prepare);
        CHECK(ground && wolves.size() == 1 && r.h.fx.world->combat() != nullptr, "a world with ground and a level-24 Wolf at the player's side");
        if (!ground || wolves.empty() || !r.h.fx.world->combat()) return;
        combat::CombatWorld& cw = *r.h.fx.world->combat();
        r.play(0.5, false);
        phase_in(r);
        if (unkillable) {
            const PlayerSession::GmToolResult on = r.h.s->gm_set_switch(r.h.conn, PlayerSession::GmSwitch::Unkillable, true, r.h.t, "the test");
            CHECK(on.ok, "unkillable is turned on");
        }
        float lowest = 1.0e9f;   // the regeneration adds a little between two bites: the lowest Health of the eight seconds is what shows the floor
        for (int i = 0; i < 80; ++i) {
            world_play(r, 0.1);
            lowest = std::min(lowest, r.h.s->character_stats()->find(content::kGuidHealth)->value);
        }
        if (!unkillable) {
            CHECK(r.h.s->dead() && r.h.s->deaths() == 1, "(control: without the rule the Wolf kills the Bard within eight seconds)");
            continue;
        }
        CHECK(!r.h.s->dead() && r.h.s->deaths() == 0, "eight seconds with the Wolf on it: the Bard is alive");
        CHECK(lowest >= 0.99f && lowest < 5.0f, "its Health fell to 1 and no lower (the engine's lowest value of the eight seconds)");
        CHECK(r.m.stats[content::kGuidHealth] >= 0.99f && r.m.stats[content::kGuidHealth] < 200.0f, "... and the client's Health is that low too, never 0");
        const auto fighting = cw.ai_state(wolves[0]);
        CHECK(fighting.has_value() && *fighting != npc::ai::State::Idle && r.h.s->character_stats()->in_combat(), "the fight goes on (the Wolf still fights, the Bard is in combat): its own fight is as normal");
        r.h.s->gm_set_switch(r.h.conn, PlayerSession::GmSwitch::Unkillable, false, r.h.t, "the test");
        world_play(r, 4.0);
        CHECK(r.h.s->dead() && r.h.s->deaths() == 1, "off, the Wolf's next bites kill the Bard");
    }
}
AOC_REGISTER_TEST(test_gm_unkillable_in_a_fight);

static void test_gm_invulnerable_in_a_fight() {
    std::printf("invulnerable in a fight: the Wolf's bites change nothing, the Bard's own hit counts, and its kill keeps the loot rights\n");
    const svc::Character rec = bard25();
    WolfWorld ww;
    ww.level = 24;   // a level-24 Wolf kills the level-25 Bard in about two seconds
    Run r(0, true, &rec, [&](PlayerWorld& w) { ww.prepare(w); });
    CHECK(ww.ground && ww.wolf != 0 && r.h.fx.world->combat() && r.h.fx.world->aftermath(), "a world with ground, a level-24 Wolf at the player's side and the aftermath");
    if (!ww.ground || ww.wolf == 0 || !r.h.fx.world->aftermath()) return;
    combat::CombatWorld& cw = *r.h.fx.world->combat();
    combat::Aftermath& after = *r.h.fx.world->aftermath();
    r.play(0.5, false);
    phase_in(r);
    const float full = r.m.stats[content::kGuidMaxHealth];
    const PlayerSession::GmToolResult on = r.h.s->gm_set_switch(r.h.conn, PlayerSession::GmSwitch::Invulnerable, true, r.h.t, "the test");
    CHECK(on.ok && r.h.s->bootstrap().gm_flags().invulnerable, "invulnerable is turned on (CombatInfo.bInvulnerable is set)");
    const bs::PlayerSetup setup = r.h.s->bootstrap().setup();
    const uint64_t pawn = setup.guids.pawn.ObjectId;
    // the Bard's own hit: a swing of the 1H axe combo at the Wolf
    const world::WorldActor* wa = r.h.fx.world->registry().find(ww.wolf);
    const abilities::AbilityDef* axe = r.h.fx.world->ability_catalog()->ability_named("WeaponCombo_Melee_1H_Axe");
    CHECK(wa != nullptr && axe != nullptr && !axe->hits.empty(), "(the Wolf is in the registry and the 1H axe combo is in the tables)");
    if (!wa || !axe || axe->hits.empty()) return;
    const repl::InlineObject cyl = inline_cylinder_of(*wa);
    int64_t targeting = 0;
    for (const content::TargetingRow& t : axe->targetings) {
        if (t.key == axe->hits[0].key) targeting = t.guid;
    }
    r.h.s->teach_ability(axe->row.guid);
    r.h.fx.world->tick_world(r.now());
    const double max_hp = cw.max_health_of(ww.wolf);
    const int32_t id = r.next_id++;
    const BunchWriter trig = trigger_at_value(setup, axe->row.guid, id, repl::Value(cyl));
    r.send_trigger(axe->row.guid, id, &trig);
    r.play(0.6, false);
    repl::HitComponentRef comp;
    comp.inline_object = cyl;
    r.send_reliable(hit_request_with(setup, axe->row.guid, targeting, axe->hits[0].hit_guid, comp));
    world_play(r, 0.4);
    world_play(r, 1.0);
    CHECK(cw.health_of(ww.wolf) < max_hp, "the Bard's own swing hurts the Wolf (an invulnerable character's hits count)");
    world_play(r, 8.0);
    CHECK(!r.h.s->dead() && r.h.s->deaths() == 0, "eight seconds with the Wolf on it: the Bard is alive");
    CHECK(std::fabs(r.m.stats[content::kGuidHealth] - full) < 0.01f && r.h.s->character_stats() && std::fabs(r.h.s->character_stats()->find(content::kGuidHealth)->value - full) < 0.01f,
          "Health is full (the client's and the engine's): the Wolf's bites took nothing");
    const auto fighting = cw.ai_state(ww.wolf);
    CHECK(fighting.has_value() && *fighting != npc::ai::State::Idle, "the Wolf still fights the Bard (creatures still take an invulnerable character as a target)");
    kill_npc(r, ww.wolf, pawn);
    world_play(r, 0.5);
    const combat::Corpse* corpse = after.corpse_of(ww.wolf);
    CHECK(corpse != nullptr && corpse->rights.count(pawn) == 1 && r.h.s->kills_rewarded() == 1, "the Bard's kill leaves a corpse with its loot rights, and its experience is given");
}
AOC_REGISTER_TEST(test_gm_invulnerable_in_a_fight);

static void test_gm_npc_commands_follow_the_character() {
    std::printf("the creature commands take a character: its list shows the target first then the nearest creatures, and with no id the command acts on the target\n");
    const svc::Character rec = bard25();
    GmWolves ww;
    Run r(0, true, &rec, [&](PlayerWorld& w) { ww.prepare(w, {80.0, 5.0, 12.0, 30.0}); });
    CHECK(ww.ground && ww.ids.size() == 4 && r.h.fx.world->combat() && r.h.fx.world->aftermath(), "a world with four Wolves 80, 5, 12 and 30 m in front of the player (spawned in that order)");
    if (!ww.ground || ww.ids.size() != 4 || !r.h.fx.world->aftermath()) return;
    combat::Aftermath& after = *r.h.fx.world->aftermath();
    const uint64_t at80 = ww.ids[0], at5 = ww.ids[1], at12 = ww.ids[2], at30 = ww.ids[3];
    r.play(0.5, false);
    phase_in(r);
    world_play(r, 0.5);
    GmTravel travel = gm_travel_of(r);
    const auto options = [&](const std::map<std::string, std::string>& chosen) { return travel.field_options("npc-kill", "id", chosen, "", 0, 0); };
    const auto run = [&](const char* command, std::map<std::string, std::string> fields) { return travel.run_command(command, std::move(fields), "the test"); };
    const std::map<std::string, std::string> cyb = {{"character", "cyb"}};
    // no character: by name, and every name is the same: by actor id, as before
    const GmOptions plain = options({});
    CHECK(plain.options.size() == 4 && plain.options[0].value == std::to_string(at80) && plain.options[1].value == std::to_string(at5) && plain.options[2].value == std::to_string(at12) &&
              plain.options[3].value == std::to_string(at30),
          "with no character the list is by name as today (the same name: by actor id), whatever the distances");
    // a character that targets nothing: the creatures nearest to it first, with their distances
    const GmOptions nearest = options(cyb);
    CHECK(nearest.options.size() == 4 && nearest.options[0].value == std::to_string(at5) && nearest.options[1].value == std::to_string(at12) && nearest.options[2].value == std::to_string(at30) &&
              nearest.options[3].value == std::to_string(at80),
          "with a character that targets nothing: 5, 12, 30, 80 m, nearest first");
    CHECK(nearest.options[0].label.find("(5 m)") != std::string::npos && nearest.options[1].label.find("(12 m)") != std::string::npos && nearest.options[2].label.find("(30 m)") != std::string::npos &&
              nearest.options[3].label.find("(80 m)") != std::string::npos && nearest.options[0].label.find("your target") == std::string::npos,
          "... each labelled with its distance in metres, and none is called the target");
    CHECK(nearest.note.find("targets no creature") != std::string::npos, "... and the note says the character targets no creature");
    // the creature 30 m away is targeted
    gm_target(r, at30);
    CHECK(r.h.s->active_target(1) == at30, "(the client targets the Wolf 30 m away)");
    const GmOptions with_target = options(cyb);
    CHECK(with_target.options.size() == 4 && with_target.total == 4 && with_target.options[0].value == std::to_string(at30) && with_target.options[1].value == std::to_string(at5) &&
              with_target.options[2].value == std::to_string(at12) && with_target.options[3].value == std::to_string(at80),
          "with its target: the target first, then 5, 12 and 80 m (the target is listed once, not again at its place)");
    CHECK(with_target.options[0].label.rfind("your target: ", 0) == 0 && with_target.options[0].label.find("#" + std::to_string(at30)) != std::string::npos && with_target.options[0].label.find("(30 m)") != std::string::npos,
          "the first option is labelled \"your target: <name> #<id> (30 m)\"");
    CHECK(with_target.options[1].label.rfind("your target", 0) != 0 && with_target.options[1].label.find("(5 m)") != std::string::npos, "the others are not");
    const GmOptions filtered = travel.field_options("npc-kill", "id", cyb, std::to_string(at12), 0, 0);
    CHECK(filtered.total == 1 && filtered.options.size() == 1 && filtered.options[0].value == std::to_string(at12), "the filter still finds a creature by its id");
    const GmOptions paged = travel.field_options("npc-heal", "id", cyb, "", 2, 1);
    CHECK(paged.options.size() == 2 && paged.options[0].value == std::to_string(at5) && paged.more, "a page of 2 from the second: 5 and 12 m, with more after");
    const GmOptions nobody = options({{"character", "nobody"}});
    CHECK(nobody.options.size() == 4 && nobody.options[0].value == std::to_string(at80) && nobody.note.find("not in the world") != std::string::npos, "a character that is not in the world: the list by name and a note that says so");
    // npc-kill with no id: the character's target dies (the same corpse and loot path as with its id)
    const GmRunResult killed = run("npc-kill", {{"character", "cyb"}});
    CHECK(killed.status == GmStatus::Ok && killed.character == "cyb" && killed.message.find("was killed") != std::string::npos, "npc-kill with a character and no creature id kills the creature it targets");
    CHECK(after.corpse_of(at30) != nullptr && after.corpse_of(at5) == nullptr && after.corpse_of(at12) == nullptr && after.corpse_of(at80) == nullptr, "... that Wolf has a corpse, and no other Wolf was touched");
    CHECK(run("npc-kill", {{"character", "cyb"}}).status == GmStatus::FailedPrecondition && run("npc-kill", {{"character", "cyb"}}).message.find("dead already") != std::string::npos,
          "the target is dead now: the same command is refused as a dead creature, as today");
    // an id wins over the target
    gm_target(r, at12);
    const GmRunResult by_id = run("npc-kill", {{"character", "cyb"}, {"id", std::to_string(at5)}});
    CHECK(by_id.status == GmStatus::Ok && after.corpse_of(at5) != nullptr && after.corpse_of(at12) == nullptr, "with both an id and a character, the id wins: the 5 m Wolf died, the target did not");
    // the other creature commands act on the target too
    const GmRunResult healed = run("npc-heal", {{"character", "cyb"}});
    CHECK(healed.status == GmStatus::Ok && healed.message.find("full health") != std::string::npos, "npc-heal with a character and no id acts on the target (the Wolf 12 m away, at full health already)");
    // refusals
    gm_target(r, 0);
    const GmRunResult none = run("npc-kill", {{"character", "cyb"}});
    CHECK(none.status == GmStatus::FailedPrecondition && none.message == "cyb targets no creature", "a character that targets nothing is refused: \"cyb targets no creature\"");
    gm_target(r, r.h.s->bootstrap().setup().guids.pawn.ObjectId);
    CHECK(run("npc-reset", {{"character", "cyb"}}).message == "cyb targets no creature", "a character that targets itself (a player is no creature) is refused the same way");
    const GmRunResult neither = run("npc-kill", {});
    CHECK(neither.status == GmStatus::InvalidArgument && neither.message.find("required") != std::string::npos, "no character: refused like every command that acts on a character (the character is required)");
    CHECK(run("npc-kill", {{"id", std::to_string(at80)}}).status == GmStatus::InvalidArgument && after.corpse_of(at80) == nullptr, "an id with no character is refused too, and nothing dies");
    const GmRunResult absent = run("npc-kill", {{"character", "nobody"}});
    CHECK(absent.status == GmStatus::NotFound && absent.message.find("not in the world") != std::string::npos, "a character that is not in the world is answered \"not in the world\"");
    CHECK(run("npc-move", {{"character", "cyb"}, {"x", "1"}, {"y", "2"}}).message == "cyb targets no creature" && run("npc-move", {{"x", "1"}, {"y", "2"}}).message.find("required") != std::string::npos,
          "npc-move takes the same character and id rules");
    CHECK(run("npc-kill", {{"character", "cyb"}, {"id", std::to_string(at80)}}).status == GmStatus::Ok && after.corpse_of(at80) != nullptr, "a character with an id kills that creature, whatever it targets");
}
AOC_REGISTER_TEST(test_gm_npc_commands_follow_the_character);

static void test_gm_invulnerable_shrugs_off_another_players_harm() {
    using namespace players_tests;
    std::printf("invulnerable: the effects and the dispel of another player's harmful ability (the combat world's player-hit path) change nothing (the same hit on another player lands)\n");
    Players p;
    const bool started = p.start(3);
    CHECK(started, "(three players in one world with ground and fights)");
    if (!started) return;
    combat::CombatWorld& cw = *p.world().combat();
    const bs::PlayerSetup sa = p.setup(0), sb = p.setup(1), sc = p.setup(2);
    Run& b = p[1];
    Run& c = p[2];
    const abilities::EffectDef* bleed = p.world().ability_catalog()->effect_named("Status_Bleeding");
    const abilities::HitDef* purify = p.world().ability_catalog()->hit_named("Cleric_Purify");
    CHECK(bleed != nullptr && purify != nullptr && b.h.s->pipeline() != nullptr && c.h.s->pipeline() != nullptr, "(Status_Bleeding and the Purify hit are in the tables)");
    if (!bleed || !purify || !b.h.s->pipeline() || !c.h.s->pipeline()) return;
    CHECK(b.h.s->gm_set_switch(b.h.conn, PlayerSession::GmSwitch::Invulnerable, true, b.h.t, "the test").ok, "the second player is invulnerable; the third is not");
    effects::Applied put;
    put.def = bleed;
    put.duration = 30.0;
    // harmful effects put on both by the first player
    cw.apply_effects_to_player(sb.guids.pawn.ObjectId, sa.guids.pawn.ObjectId, {put}, p[0].now());
    cw.apply_effects_to_player(sc.guids.pawn.ObjectId, sa.guids.pawn.ObjectId, {put}, p[0].now());
    p.all(0.3);
    CHECK(c.h.s->pipeline()->stacks_of(bleed->row.guid) == 1, "(the third player bleeds: the harmful effect reaches a player)");
    CHECK(b.h.s->pipeline()->stacks_of(bleed->row.guid) == 0 && !b.m.has_effect(bleed->row.guid), "the invulnerable player does not: no bleed on the server, none on its client");
    // a harmful removal (a dispel): the bleed that is on the invulnerable player stays, the third player's goes
    CHECK(b.h.s->gm_set_switch(b.h.conn, PlayerSession::GmSwitch::Invulnerable, false, b.h.t, "the test").ok, "(the second player is vulnerable for a moment)");
    cw.apply_effects_to_player(sb.guids.pawn.ObjectId, sa.guids.pawn.ObjectId, {put}, p[0].now());
    p.all(0.3);
    CHECK(b.h.s->pipeline()->stacks_of(bleed->row.guid) == 1, "(it bleeds now)");
    CHECK(b.h.s->gm_set_switch(b.h.conn, PlayerSession::GmSwitch::Invulnerable, true, b.h.t, "the test").ok, "(and is invulnerable again)");
    cw.remove_effects_from_player(sb.guids.pawn.ObjectId, sa.guids.pawn.ObjectId, *purify, p[0].now());
    cw.remove_effects_from_player(sc.guids.pawn.ObjectId, sa.guids.pawn.ObjectId, *purify, p[0].now());
    p.all(0.3);
    CHECK(c.h.s->pipeline()->stacks_of(bleed->row.guid) == 0, "(the dispel took the third player's bleed off)");
    CHECK(b.h.s->pipeline()->stacks_of(bleed->row.guid) == 1 && b.m.has_effect(bleed->row.guid), "the same dispel changes nothing on the invulnerable player: its bleed stays, on the server and on its client");
    CHECK(!p[0].h.s->abilities_failed() && !b.h.s->abilities_failed() && !c.h.s->abilities_failed(), "(nothing failed)");
}
AOC_REGISTER_TEST(test_gm_invulnerable_shrugs_off_another_players_harm);
