// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/ability_session_pets_polish_tests.inc: Summoner pet targeting, Dismiss timing, leash teleport, and Skill Tree respec checks:
//    1. Target-requiring enemy-only pet abilities refused when no target & no active hostile target (0 Essence, 0 CD, ClientEndAbility), while self/AoE/friendly work targetless
//    2. Retail 68 ms Summoner_PetCommand_Dismiss bar timing (completes at 68 ms, cleanly cancelable before 68 ms, ServerSendPetCommand(kDismiss) still immediate)
//    3. 40 m leash recall replicates Summoner_Pet_STTeleport + CM_M_ABLT_PetLeashTeleport and clears active combat/chase/target holds
//    4. Skill Tree respec dismisses active pet immediately when its summon leaves KnownAbilities while preserving pet across unrelated talent swaps
//  (included from ability_session_registered.inc)
// ============================================================================

namespace pet_polish {

static BunchWriter set_active_target_bunch(const emit::FIntrepidNetworkGUID& guid) {
    const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
    const schema::RpcSchema* rpc = pawn.rpc("ServerSetActiveTarget");
    repl::RpcParams p;
    bool ok = rpc && repl::set_rpc_param(*rpc, p, "Slot", repl::Value::u64(1));
    if (ok && guid.is_valid()) ok = repl::set_rpc_param(*rpc, p, "InActiveTarget", repl::Value(guid));
    return ok ? actor_bunch(pawn, "ServerSetActiveTarget", p) : BunchWriter();
}

static BunchWriter skill_build_bunch(std::initializer_list<std::pair<int64_t, bool>> ops) {
    constexpr int64_t kSummonerTree = 6064630327539796772ll;
    constexpr int64_t kAdventuring  = 108651085518458ll;
    repl::SkillBuild b;
    for (const auto& [rank_guid, buy] : ops) {
        repl::SkillRankChange c;
        c.rank = {rank_guid, content::kTypeSkillRank, repl::NameValue::plain("None")};
        c.tree = {kSummonerTree, content::kTypeSkillTree, repl::NameValue::plain("None")};
        c.leveling_type = {kAdventuring, content::kTypeLevelingTypeDef, repl::NameValue::plain("None")};
        c.purchase = buy;
        b.changes.push_back(std::move(c));
    }
    const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
    const schema::RpcSchema* rpc = pawn.rpc("ServerPurchaseSkillBuild");
    const auto params = rpc ? repl::purchase_skill_build_params(*rpc, b) : std::nullopt;
    return params ? actor_bunch(pawn, "ServerPurchaseSkillBuild", *params) : BunchWriter();
}

static void phase_in(Run& r) {
    const auto bytes = capture_blocks::bytes_of(capture_blocks::kClientReadyToPhaseIn.hex);
    BunchWriter phase;
    phase.write_bit_range(bytes.data(), 0, capture_blocks::kClientReadyToPhaseIn.bits);
    r.send_reliable(phase);
    r.play(1.0, false);
}

static bool pet_loads_ability(const world::ActorRegistry& reg, uint64_t pet_id, int64_t ability) {
    const world::WorldActor* a = reg.find(pet_id);
    if (!a) return false;
    for (const repl::Subobject& s : a->actor.subobjects) {
        if (!s.obj.schema || std::string(s.obj.schema->name) != "UAoCAbilityComponent") continue;
        const repl::Value* v = s.obj.state.get(*s.obj.schema, "ReplicatedRecordsToLoad");
        const auto* list = v ? v->get_if<repl::ArrayValue>() : nullptr;
        if (!list) return false;
        for (const repl::ElementState& e : list->elements) {
            const auto it = e.values.find(1);
            if (it != e.values.end()) {
                if (const auto* g = it->second.get_if<int64_t>(); g && *g == ability) return true;
            }
        }
    }
    return false;
}

struct PetActiveCast {
    bool     present = false;
    int64_t  ability = 0;
    uint64_t montage = 0;
};

static PetActiveCast pet_active_cast(const world::ActorRegistry& reg, uint64_t pet_id) {
    PetActiveCast out;
    const world::WorldActor* a = reg.find(pet_id);
    if (!a) return out;
    for (const repl::Subobject& s : a->actor.subobjects) {
        if (!s.obj.schema || std::string(s.obj.schema->name) != "UAoCAbilityComponent") continue;
        const repl::FastArrayState* arr = const_cast<repl::FastArrays&>(s.obj.arrays).get(*s.obj.schema, "ReplicatedActiveAbilities");
        if (!arr || arr->items().empty()) return out;
        const repl::FastArrayItem& last = arr->items().back();
        out.present = true;
        if (const auto it = last.values.values.find(1); it != last.values.values.end()) {
            if (const auto* v = it->second.get_if<int64_t>()) out.ability = *v;
        }
        if (const auto it = last.values.values.find(11); it != last.values.values.end()) {
            if (const auto* g = it->second.get_if<emit::FIntrepidNetworkGUID>()) out.montage = g->ObjectId;
        }
        return out;
    }
    return out;
}

}  // namespace pet_polish

void test_summoner_pet_targetless_enemy_refused() {
    std::printf("Summoner pets: enemy-only pet abilities refuse with no target (0 Essence, 0 CD, ClientEndAbility); AoE/self stay allowed; active hostile target works\n");
    const svc::Character rec = class25(6, "Summoner", 17753);
    PetTargetWorld pw;
    Run r(0, true, &rec, [&](PlayerWorld& world) { pw.prepare(world); });
    CHECK(pw.ok() && r.h.fx.world->combat() != nullptr, "(world with Wolves and friendly NPC)");
    if (!pw.ok() || !r.h.fx.world->combat()) return;
    combat::CombatWorld& cw = *r.h.fx.world->combat();
    pet_polish::phase_in(r);

    const pets::Definition& guardian = pets::kDefinitions[0];
    r.h.s->teach_ability(guardian.ability);
    r.h.s->set_current_value(kManaStat, r.m.stats[kMaxManaStat]);
    r.trigger(guardian.ability);
    r.play(8.8, false);
    const uint64_t pet = r.h.s->summoned_pet();
    CHECK(pet != 0, "the Guardian comes");
    if (!pet) return;

    const int64_t taunt = pets::kGuardianTaunt;
    const int64_t stomp = 6064633577427633586ll;
    const int64_t brace = 6064634403600334848ll;
    r.h.s->set_current_value(pets::kEssence, 100.0f);
    r.play(0.2, false);
    const float full = r.m.stats[pets::kEssence];

    // 1. Targetless Taunt with NO active target: refused cleanly (0 Essence, 0 cooldown, ClientEndAbility, no cast)
    const int32_t refused_id = r.trigger(taunt);
    r.play(0.3, false);
    const std::vector<int32_t> ends = r.m.end_ids();
    CHECK(std::abs(r.m.stats[pets::kEssence] - full) < 1.0f, "targetless Taunt spends 0 Essence");
    CHECK(cooldown_items_of(r, taunt) == 0 && !cw.pet_casting(pet), "targetless Taunt starts 0 cooldown and no pet cast");
    CHECK(std::count(ends.begin(), ends.end(), refused_id) == 1, "targetless Taunt sends ClientEndAbility");

    // 2. Targetless friendly/self/AoE pet abilities (Brace, Stomp) still work cleanly with target == 0
    // (Both Brace and Stomp have a 0.1 s cooldown in content.db, so verify active pet cast & Stomp's 30 Essence payment.)
    r.trigger(brace);
    r.tick(false, milliseconds(50));
    CHECK(cw.pet_casting(pet), "targetless Brace (self) still runs cleanly");
    for (int i = 0; i < 40 && cw.pet_casting(pet); ++i) play_with_world(r, 0.1);
    r.h.s->set_current_value(pets::kEssence, 100.0f);
    r.play(0.2, false);
    const float before_stomp = r.m.stats[pets::kEssence];
    r.trigger(stomp);
    r.tick(false, milliseconds(50));
    CHECK(cw.pet_casting(pet) && std::abs(r.m.stats[pets::kEssence] - (before_stomp - 30.0f)) < 1.5f, "targetless Stomp (ground AoE) still runs and pays 30 Essence");
    for (int i = 0; i < 40 && cw.pet_casting(pet); ++i) play_with_world(r, 0.1);

    // 3. Setting an active hostile target lets targetless Taunt fall back to the owner's active target and succeed
    const world::WorldActor* wolf = r.h.fx.world->registry().find(pw.wolf);
    CHECK(wolf != nullptr, "(Wolf actor exists)");
    if (!wolf) return;
    r.send_reliable(pet_polish::set_active_target_bunch(wolf->actor.guid));
    r.play(0.2, false);
    r.h.s->set_current_value(pets::kEssence, 100.0f);
    r.play(0.2, false);
    const float before_aimed = r.m.stats[pets::kEssence];
    r.trigger(taunt);
    r.play(0.3, false);
    CHECK(std::abs(r.m.stats[pets::kEssence] - (before_aimed - 15.0f)) < 1.5f && cooldown_items_of(r, taunt) == 1, "Taunt with owner active hostile target succeeds and pays 15 Essence");
    CHECK(!r.h.s->abilities_failed() && r.m.unreadable == 0, "all owner replication updates read cleanly");
}
AOC_REGISTER_TEST(test_summoner_pet_targetless_enemy_refused);

void test_summoner_pet_dismiss_68ms_and_cancel() {
    std::printf("Summoner pets: bar Dismiss honors 68 ms timing and pre-68 ms cancel; ServerSendPetCommand(kDismiss) stays immediate\n");
    const svc::Character rec = class25(6, "Summoner", 17753);
    Run r(0, true, &rec, [](PlayerWorld& world) {
        std::string error;
        CHECK(world.load_blueprints(NPC_MOTION_PATH, error), "pet Blueprints load");
        spawns::AreaConfig area;
        area.radius_cm = 1;
        CHECK(world.load_area(area, error), "world templates load");
    });
    pet_polish::phase_in(r);

    const pets::Definition& guardian = pets::kDefinitions[0];
    r.h.s->teach_ability(guardian.ability);
    r.h.s->set_current_value(kManaStat, r.m.stats[kMaxManaStat]);
    r.trigger(guardian.ability);
    r.play(8.8, false);
    CHECK(r.h.s->summoned_pet() != 0 && r.m.has_effect(guardian.effect), "Guardian summoned");
    if (!r.h.s->summoned_pet()) return;

    // 1. Trigger bar Dismiss and cancel before 68 ms (at 30 ms): pet survives, 0 cooldown, ClientEndAbility sent
    const int32_t cancel_id = r.trigger(pets::kDismissAbility);
    r.tick(false, milliseconds(30));
    CHECK(r.h.s->summoned_pet() != 0 && r.m.has_effect(guardian.effect), "at 30 ms (< 68 ms), Guardian is still summoned");
    r.cancel(cancel_id);
    r.play(0.3, false);
    const std::vector<int32_t> ends_after_cancel = r.m.end_ids();
    CHECK(r.h.s->summoned_pet() != 0 && r.m.has_effect(guardian.effect), "canceling Dismiss before 68 ms keeps Guardian alive");
    CHECK(cooldown_items_of(r, pets::kDismissAbility) == 0, "... and starts no Dismiss cooldown");
    CHECK(std::count(ends_after_cancel.begin(), ends_after_cancel.end(), cancel_id) == 1, "... and sends ClientEndAbility for the cancelled cast");

    // 2. Trigger bar Dismiss and let 68 ms elapse: still present at 30 ms, dismissed at >= 68 ms
    r.trigger(pets::kDismissAbility);
    r.tick(false, milliseconds(30));
    CHECK(r.h.s->summoned_pet() != 0 && r.m.has_effect(guardian.effect), "second bar Dismiss: still alive at 30 ms");
    r.tick(false, milliseconds(60));   // total 90 ms >= 68 ms
    r.tick(false, milliseconds(20));   // run_pets observes effect removal
    const repl::ArrayValue* arr = summoned_pet_array(*r.h.s);
    CHECK(r.h.s->summoned_pet() == 0 && !r.m.has_effect(guardian.effect), "after 68 ms, bar Dismiss removes summon effect and despawns pet");
    CHECK(arr && arr->elements.empty(), "... and clears InteractInfo.PetArray");
    CHECK(cooldown_items_of(r, pets::kDismissAbility) == 1, "... and starts Dismiss cooldown once");

    // 3. Re-summon and verify ServerSendPetCommand(kDismiss) remains immediately responsive
    r.play(0.8, false);
    r.h.s->set_current_value(kManaStat, r.m.stats[kMaxManaStat]);
    r.trigger(guardian.ability);
    r.play(8.8, false);
    CHECK(r.h.s->summoned_pet() != 0, "Guardian re-summoned");
    r.send_reliable(pet_command_bunch(pets::kDismiss, nullptr));
    r.tick(false, milliseconds(20));
    const repl::ArrayValue* arr2 = summoned_pet_array(*r.h.s);
    CHECK(r.h.s->summoned_pet() == 0 && !r.m.has_effect(guardian.effect) && arr2 && arr2->elements.empty(), "ServerSendPetCommand(kDismiss) still dismisses immediately");
    CHECK(!r.h.s->abilities_failed() && r.m.unreadable == 0, "all owner replication updates read cleanly");
}
AOC_REGISTER_TEST(test_summoner_pet_dismiss_68ms_and_cancel);

void test_summoner_pet_leash_recall_replicates_and_clears_combat() {
    std::printf("Summoner pets: 40 m leash recall replicates Summoner_Pet_STTeleport + montage and clears stale combat/chase state\n");
    const svc::Character rec = class25(6, "Summoner", 17753);
    uint64_t wolf_id = 0;
    uint64_t next_actor_id = 5100000;
    bool ground = false;
    Run r(0, true, &rec, [&](PlayerWorld& world) {
        std::string error;
        CHECK(world.load_blueprints(NPC_MOTION_PATH, error), "pet Blueprints load");
        auto nav = ground_under_the_player();
        ground = nav && world.adopt_ground(std::move(nav), error);
        CHECK(ground, "flat ground under player adopted");
        spawns::AreaConfig area;
        area.radius_cm = 1;
        CHECK(world.load_area(area, error), "world templates load");
        auto captured = spawns::CapturedData::load(error);
        if (captured) {
            std::string wolf_path;
            for (const auto& [p, row] : world.blueprints().rows()) {
                if (p.find("/Beast/Canine/Wolf.Default__Wolf_C") != std::string::npos) {
                    wolf_path = p;
                    break;
                }
            }
            if (!wolf_path.empty()) {
                wolf_id = combat_rig::spawn_npc(world.registry(), world.npcs(), *captured, next_actor_id, wolf_path, kX - 300.0, kY, kZ, 8, 0);
                if (world::WorldActor* wa = world.registry().find(wolf_id)) wa->npc.aggro_off = true;
            }
        }
    });
    CHECK(ground && wolf_id != 0 && r.h.fx.world->combat() != nullptr && r.h.fx.world->npcs() != nullptr, "(grounded world with combat and a Wolf)");
    if (!ground || !wolf_id || !r.h.fx.world->combat() || !r.h.fx.world->npcs()) return;
    combat::CombatWorld& cw = *r.h.fx.world->combat();
    const auto play = [&](double seconds) {
        for (int i = 0, n = static_cast<int>(std::llround(seconds * 10)); i < n; ++i) {
            r.tick(false);
            r.h.fx.world->tick_world(r.now());
        }
    };
    pet_polish::phase_in(r);

    const pets::Definition& guardian = pets::kDefinitions[0];
    r.h.s->teach_ability(guardian.ability);
    r.h.s->set_current_value(kManaStat, r.m.stats[kMaxManaStat]);
    r.trigger(guardian.ability);
    play(8.8);
    const uint64_t pet = r.h.s->summoned_pet();
    CHECK(pet != 0, "Guardian summoned");
    if (!pet) return;
    CHECK(pet_polish::pet_loads_ability(r.h.fx.world->registry(), pet, pets::kLeashTeleportAbility), "spawned pet lists Summoner_Pet_STTeleport in ReplicatedRecordsToLoad");

    // Engage the Wolf so the pet is actively fighting (busy == true) behind the owner
    const world::WorldActor* wolf = r.h.fx.world->registry().find(wolf_id);
    CHECK(wolf != nullptr, "(Wolf actor found)");
    if (!wolf) return;
    r.send_reliable(pet_polish::set_active_target_bunch(wolf->actor.guid));
    play(0.2);
    r.send_reliable(pet_command_bunch(pets::kAttack, nullptr));
    play(0.4);
    CHECK(cw.pet_fighting(pet), "Guardian is actively fighting the Wolf before leash walk");

    // Walk owner +45 m away (past 40 m leash, below 50 m combat kOwnerLeftCm): leash recall must fire even while busy, clear combat, and replicate Summoner_Pet_STTeleport
    bool saw_recall_ability = false;
    bool saw_recall_montage = false;
    bool cleared_combat_on_recall = false;
    for (int i = 0; i < 95; ++i) {
        cw.gm_heal(wolf_id);
        cw.gm_heal(pet);
        r.tick_at(500.0);
        r.h.fx.world->tick_world(r.now());
        const pet_polish::PetActiveCast cast = pet_polish::pet_active_cast(r.h.fx.world->registry(), pet);
        if (cast.present && cast.ability == pets::kLeashTeleportAbility) {
            saw_recall_ability = true;
            if (cast.montage == pets::kLeashTeleportMontageGuid) saw_recall_montage = true;
            if (!cw.pet_fighting(pet) && !cw.pet_casting(pet)) cleared_combat_on_recall = true;
            break;
        }
    }
    const world::WorldActor* pet_now = r.h.fx.world->registry().find(pet);
    const double dist_m = pet_now ? std::hypot(pet_now->x - r.x, pet_now->y - kY) / 100.0 : 999.0;
    CHECK(saw_recall_ability && saw_recall_montage, "40 m leash replicates Summoner_Pet_STTeleport with CM_M_ABLT_PetLeashTeleport");
    CHECK(cleared_combat_on_recall && !cw.pet_fighting(pet) && !cw.pet_casting(pet), "40 m leash clears active combat/cast/chase hold");
    CHECKF(r.h.s->pet_following() && dist_m < 10.0, "40 m leash teleports pet beside owner and resumes Follow (%.1f m away)", dist_m);

    // After 0.5 s (> 0.28 s montage duration), recall montage ends cleanly and Aggressive pet stays with owner instead of yo-yoing back into the fought mob
    play(0.5);
    const pet_polish::PetActiveCast after = pet_polish::pet_active_cast(r.h.fx.world->registry(), pet);
    CHECK(after.montage == 0, "leash recall montage clears after 0.28 s");
    CHECK(!cw.pet_fighting(pet), "recalled Aggressive pet stays with owner instead of re-engaging fought mob");
    CHECK(!r.h.s->abilities_failed() && r.m.unreadable == 0, "all owner replication updates read cleanly");
}
AOC_REGISTER_TEST(test_summoner_pet_leash_recall_replicates_and_clears_combat);

void test_summoner_pet_attack_during_leash_recall_clears_montage() {
    std::printf("Summoner pets: explicit Attack issued during 0.28 s leash recall immediately clears the recall montage\n");
    const svc::Character rec = class25(6, "Summoner", 17753);
    uint64_t wolf_id = 0;
    uint64_t next_actor_id = 5110000;
    bool ground = false;
    Run r(0, true, &rec, [&](PlayerWorld& world) {
        std::string error;
        CHECK(world.load_blueprints(NPC_MOTION_PATH, error), "pet Blueprints load");
        auto nav = ground_under_the_player();
        ground = nav && world.adopt_ground(std::move(nav), error);
        CHECK(ground, "flat ground under player adopted");
        spawns::AreaConfig area;
        area.radius_cm = 1;
        CHECK(world.load_area(area, error), "world templates load");
        auto captured = spawns::CapturedData::load(error);
        if (captured) {
            std::string wolf_path;
            for (const auto& [p, row] : world.blueprints().rows()) {
                if (p.find("/Beast/Canine/Wolf.Default__Wolf_C") != std::string::npos) {
                    wolf_path = p;
                    break;
                }
            }
            if (!wolf_path.empty()) {
                wolf_id = combat_rig::spawn_npc(world.registry(), world.npcs(), *captured, next_actor_id, wolf_path, kX - 300.0, kY, kZ, 8, 0);
                if (world::WorldActor* wa = world.registry().find(wolf_id)) wa->npc.aggro_off = true;
            }
        }
    });
    CHECK(ground && wolf_id != 0 && r.h.fx.world->combat() != nullptr && r.h.fx.world->npcs() != nullptr, "(grounded world with combat and a Wolf)");
    if (!ground || !wolf_id || !r.h.fx.world->combat() || !r.h.fx.world->npcs()) return;
    combat::CombatWorld& cw = *r.h.fx.world->combat();
    const auto play = [&](double seconds) {
        for (int i = 0, n = static_cast<int>(std::llround(seconds * 10)); i < n; ++i) {
            r.tick(false);
            r.h.fx.world->tick_world(r.now());
        }
    };
    pet_polish::phase_in(r);

    const pets::Definition& guardian = pets::kDefinitions[0];
    r.h.s->teach_ability(guardian.ability);
    r.h.s->set_current_value(kManaStat, r.m.stats[kMaxManaStat]);
    r.trigger(guardian.ability);
    play(8.8);
    const uint64_t pet = r.h.s->summoned_pet();
    CHECK(pet != 0, "Guardian summoned");
    if (!pet) return;

    const world::WorldActor* wolf = r.h.fx.world->registry().find(wolf_id);
    CHECK(wolf != nullptr, "(Wolf actor found)");
    if (!wolf) return;
    r.send_reliable(pet_polish::set_active_target_bunch(wolf->actor.guid));
    play(0.2);
    r.send_reliable(pet_command_bunch(pets::kAttack, nullptr));
    play(0.4);
    CHECK(cw.pet_fighting(pet), "Guardian is actively fighting the Wolf before leash walk");

    bool recall_active = false;
    for (int i = 0; i < 95; ++i) {
        cw.gm_heal(wolf_id);
        cw.gm_heal(pet);
        r.tick_at(500.0);
        r.h.fx.world->tick_world(r.now());
        const pet_polish::PetActiveCast cast = pet_polish::pet_active_cast(r.h.fx.world->registry(), pet);
        if (cast.present && cast.ability == pets::kLeashTeleportAbility && cast.montage == pets::kLeashTeleportMontageGuid) {
            recall_active = true;
            break;
        }
    }
    CHECK(recall_active, "40 m leash recall montage is active before explicit Attack");
    if (!recall_active) return;

    // Issue explicit Attack immediately while the 0.28 s recall montage is still playing (20 ms << 280 ms):
    // pet_attack must call stop_cast so CM_M_ABLT_PetLeashTeleport is not orphaned in ReplicatedActiveAbilities.
    r.send_reliable(pet_command_bunch(pets::kAttack, nullptr));
    r.tick(false, milliseconds(20));
    const pet_polish::PetActiveCast after_attack = pet_polish::pet_active_cast(r.h.fx.world->registry(), pet);
    CHECK(cw.pet_fighting(pet), "explicit Attack during recall clears held target and re-engages");
    CHECK(after_attack.montage == 0, "explicit Attack during 0.28 s leash recall immediately clears recall montage via stop_cast");
    CHECK(!r.h.s->abilities_failed() && r.m.unreadable == 0, "all owner replication updates read cleanly");
}
AOC_REGISTER_TEST(test_summoner_pet_attack_during_leash_recall_clears_montage);

void test_summoner_skill_tree_respec_dismisses_unlearned_pet() {
    std::printf("Summoner pets: Skill Tree respec dismisses active pet when its summon is unlearned, and keeps it when unrelated talents change\n");
    constexpr int64_t kRankVesselGuardian = 6064634054299839689ll;
    constexpr int64_t kRankVesselHunter   = 6064634079551815683ll;
    constexpr int64_t kRankMortalBlast    = 6064633391732163292ll;
    constexpr int64_t kRankHex            = 6064633504439675404ll;

    const svc::Character rec = class25(6, "Summoner", 17753);
    Run r(0, true, &rec, [](PlayerWorld& world) {
        std::string error;
        CHECK(world.load_blueprints(NPC_MOTION_PATH, error), "pet Blueprints load");
        spawns::AreaConfig area;
        area.radius_cm = 1;
        CHECK(world.load_area(area, error), "world templates load");
    });
    pet_polish::phase_in(r);

    // 1. Purchase Summoner_Vessel_Guardian + Summoner_MortalBlast via Skill Tree RPC
    r.send_reliable(pet_polish::skill_build_bunch({{kRankVesselGuardian, true}, {kRankMortalBlast, true}}));
    r.play(0.3, false);
    const pets::Definition& guardian = pets::kDefinitions[0];
    CHECK(r.h.s->pipeline() && r.h.s->pipeline()->known(guardian.ability), "buying Summoner_Vessel_Guardian teaches Summon Guardian");

    // 2. Summon Guardian
    r.h.s->set_current_value(kManaStat, r.m.stats[kMaxManaStat]);
    r.trigger(guardian.ability);
    r.play(8.8, false);
    const uint64_t guardian_actor = r.h.s->summoned_pet();
    const repl::ArrayValue* arr1 = summoned_pet_array(*r.h.s);
    CHECK(guardian_actor != 0 && r.m.has_effect(guardian.effect) && arr1 && arr1->elements.size() == 1, "Guardian is summoned and in PetArray");
    if (!guardian_actor) return;

    // 3. Swap unrelated talents (refund MortalBlast, buy Hex): Guardian stays alive without blinking
    r.send_reliable(pet_polish::skill_build_bunch({{kRankMortalBlast, false}, {kRankHex, true}}));
    r.play(0.3, false);
    const repl::ArrayValue* arr2 = summoned_pet_array(*r.h.s);
    CHECK(r.h.s->summoned_pet() == guardian_actor && r.m.has_effect(guardian.effect) && arr2 && arr2->elements.size() == 1,
          "swapping unrelated talents keeps the active Guardian alive without blinking");

    // 4. Respec Summoner_Vessel_Guardian (swap Choice1 to Hunter): Guardian dismissed immediately in the same tick
    r.send_reliable(pet_polish::skill_build_bunch({{kRankVesselGuardian, false}, {kRankVesselHunter, true}}));
    r.tick(false, milliseconds(20));
    const repl::ArrayValue* arr3 = summoned_pet_array(*r.h.s);
    CHECK(r.h.s->summoned_pet() == 0 && r.h.fx.world->registry().find(guardian_actor) == nullptr, "respeccing out of Guardian despawns the active Guardian in the same tick");
    CHECK(!r.m.has_effect(guardian.effect), "... removes the Guardian summon effect from the owner immediately");
    CHECK(arr3 && arr3->elements.empty(), "... and clears InteractInfo.PetArray in the same tick");

    // 5. Summon Hunter, then refund Summoner_Vessel_Hunter: Hunter + stance reference effect both cleared in the same tick
    r.play(0.3, false);
    const pets::Definition& hunter = pets::kDefinitions[1];
    r.h.s->set_current_value(kManaStat, r.m.stats[kMaxManaStat]);
    r.trigger(hunter.ability);
    r.play(8.8, false);
    const uint64_t hunter_actor = r.h.s->summoned_pet();
    CHECK(hunter_actor != 0 && r.m.has_effect(hunter.effect) && r.m.has_effect(pets::kHunterRefMelee), "Hunter summoned with melee stance reference effect");
    if (hunter_actor) {
        r.send_reliable(pet_polish::skill_build_bunch({{kRankVesselHunter, false}}));
        r.tick(false, milliseconds(20));
        const repl::ArrayValue* arr4 = summoned_pet_array(*r.h.s);
        CHECK(r.h.s->summoned_pet() == 0 && !r.m.has_effect(hunter.effect) && !r.m.has_effect(pets::kHunterRefMelee) && arr4 && arr4->elements.empty(),
              "refunding Hunter dismisses pet, clears Hunter summon & stance reference effects, and clears PetArray in the same tick");
    }
    // (Note: Mirror in test_worldd_ability_session only decodes FastArray/RPC blocks on AbilityComponent, not RepLayout KnownAbilities arrays sent by ServerPurchaseSkillBuild.)
    CHECK(!r.h.s->abilities_failed() && r.h.s->pipeline() && !r.h.s->pipeline()->known(guardian.ability) && !r.h.s->pipeline()->known(hunter.ability),
          "owner ability pipeline stayed healthy and unlearned both refunded summons");
}
AOC_REGISTER_TEST(test_summoner_skill_tree_respec_dismisses_unlearned_pet);
