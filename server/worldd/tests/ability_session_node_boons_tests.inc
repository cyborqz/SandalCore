// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// Node boons: contributed by MrJambix in #19.
// ============================================================================
//  tests/ability_session_node_boons_tests.inc: the boons of a node's running modifications (session/player_node_boons.cpp)
//  (registered with AOC_REGISTER_TEST: test_worldd_ability_session.cpp runs it through aoc_tests::run; it is included from ability_session_registered.inc)
//
//  A citizen's boon that can be applied globally reaches the node's citizen wherever it stands: a running modification of the node's buildings puts it on as an
//  effect of the ability runtime, a second running modification that gives it makes two stacks, and the boon goes when the modifications stop.  The node's
//  running modifications are set by hand (the effect is a service building's own boon, which the real content.db's ability tables hold since the node boons were added).
//
//  The mayor's 24 hour node buffs (the quests lane's milestone): a commission of a node's mayor that ended with all its hand-ins gives its reward's modifications, worked out from the
//  node's saved commissions (world/node_rewards.h).  The tests below run on the real content.db's ability tables and city nodes, with a small book of modifications of their own
//  whose effects are the real "Lesser Boon of Strength" (for everyone in the zone) and "Lesser Boon of Constitution" (for the citizens), and a wall clock that runs with the harness.
//  The login spot is inside Lionhold's zone of influence; Samia's Hope's zone begins about 50 m east of it.
// ============================================================================
#include "protocol/repl/leveling.h"
#include "world/city_nodes.h"
#include "world/elections.h"
#include "world/mayoral_world.h"
#include "world/node_rewards.h"

static constexpr int64_t kBoonNode = 108646610851452ll;   // Verra_RVR_Halcyon
static constexpr int64_t kBoonMod = 7790001, kBoonMod2 = 7790002;
static constexpr int64_t kBoonEffect = 6064634123617239068ll;   // Effect_ServiceBuilding_AdventuringXP_Small, "Lesser Boon of Adventuring XP": infinite, stacks in place up to 10

static void test_node_boons() {
    std::printf("the nodes' boons: a citizen's global boon from the node's running modifications, stacked per modification, gone when they stop\n");
    const auto prepare = [](PlayerWorld& w) {
        world::NodeRewards book;
        world::NodeBoon b;
        b.effect = kBoonEffect;   // (a boon of the real tables)
        b.on_character = true;
        b.citizens = true;
        b.global = true;
        book.add_boon_for_test(kBoonMod, b);
        book.add_boon_for_test(kBoonMod2, b);
        w.set_node_rewards(std::move(book));
        w.set_elections(world::ElectionRules{}, "");
    };
    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    svc::Character citizen = bard25();
    svc::Citizenship cz;
    cz.node_guid = kBoonNode;
    cz.primary_character_id = citizen.id;
    cz.joined_ms = now_ms - 86400000;
    cz.dues_due_ms = now_ms + 10LL * 86400000;
    citizen.citizenship = cz;
    Run a(0, true, &citizen, prepare);
    phase_in(a);
    a.play(1.0, false);
    const AbilityPipeline* p = a.h.s->pipeline();
    world::Elections* el = a.h.fx.world->elections();
    CHECK(p && el && a.h.s->citizenship().node_guid == kBoonNode, "(a citizen of Halcyon, on the real content.db's ability runtime)");
    if (!p || !el) return;
    CHECK(a.h.s->node_boons().empty() && p->stacks_of(kBoonEffect) == 0, "no running modification: no boon");

    std::vector<int64_t> running;
    const auto run_mod = [&](int64_t mod) {
        running.push_back(mod);
        a.h.fx.world->set_building_mods_for_test(kBoonNode, running);
        a.h.s->refresh_node_boons_for_test();
        a.play(0.5, false);
    };
    run_mod(kBoonMod);
    CHECK(a.h.s->node_boons().size() == 1 && a.h.s->node_boons().count(kBoonEffect) && a.h.s->node_boons().at(kBoonEffect) == 1 && p->stacks_of(kBoonEffect) == 1,
          "a running modification of the citizen's node puts its global boon on, wherever the citizen stands: one stack");
    run_mod(kBoonMod2);
    CHECK(a.h.s->node_boons().count(kBoonEffect) && a.h.s->node_boons().at(kBoonEffect) == 2 && p->stacks_of(kBoonEffect) == 2, "a second modification that gives the same boon: two stacks");
    a.h.fx.world->set_building_mods_for_test(kBoonNode, {});
    a.h.s->refresh_node_boons_for_test();
    a.play(0.5, false);
    CHECK(a.h.s->node_boons().empty() && p->stacks_of(kBoonEffect) == 0, "the modifications stop: the boon is taken off");

    // the rules: a citizen's boon asks the node's citizenship and its rank, a zone's boon the zone
    world::NodeBoon citizen_boon;
    citizen_boon.on_character = true;
    citizen_boon.citizens = true;
    citizen_boon.min_rank = 1;
    citizen_boon.global = true;
    citizen_boon.global_min_rank = 1;
    world::NodeBoon zone_boon;
    zone_boon.on_character = true;
    world::NodeBoon caravan = zone_boon;
    caravan.on_character = false;
    CHECK(world::boon_reaches(citizen_boon, true, 1, false) && !world::boon_reaches(citizen_boon, true, 0, true) && !world::boon_reaches(citizen_boon, false, world::kNoReputationRank, true),
          "a citizen's boon (Commoner, global): a Commoner anywhere; not a Peasant, not a stranger in the zone");
    CHECK(world::boon_reaches(zone_boon, false, world::kNoReputationRank, true) && !world::boon_reaches(zone_boon, true, 4, false) && !world::boon_reaches(caravan, true, 4, true),
          "a zone's boon: anyone in the zone, nobody outside it; a caravan's boon reaches no character");
}

AOC_REGISTER_TEST(test_node_boons);

// ============================================================================================================================
//  the mayor's 24 hour node buffs
// ============================================================================================================================

static constexpr int64_t kLionhold = 6064630651307950121ll;     // Verra_RVR_Lionhold: the login spot is inside its zone of influence
static constexpr int64_t kSamiasHope = 6064632496548413449ll;   // Verra_RVR_SamiasHope: its zone begins about 50 m east of the login spot
static constexpr int64_t kStrengthSmall = 6064633691606024325ll;       // Effect_ZOI_MCOM_Combat_Strength_Small, "Lesser Boon of Strength"
static constexpr int64_t kConstitutionSmall = 6064633697585790976ll;   // Effect_ZOI_MCOM_Combat_Constitution_Small, "Lesser Boon of Constitution"
static constexpr int64_t kCaravanSpeedEffect = 6064633697631993871ll; // Effect_ZOI_MCOM_NonCombat_CaravanSpeed_Small: in the data, not in the ability tables
// modifications of the test's own: two for everyone in the zone (Strength), one a building gives (Strength), two for the citizens (Constitution)
static constexpr int64_t kBuffEveryone = 7791101, kBuffEveryone2 = 7791102, kBuffBuilding = 7791103, kBuffCitizens = 7791104, kBuffCitizens2 = 7791105;
// the records of the commissions and the rewards they name: One gives Everyone and Citizens, Two gives Everyone2, Three gives Everyone (as One's), Four gives Citizens2
static constexpr int64_t kBuffRecOne = 8811, kBuffRecTwo = 8812, kBuffRecThree = 8813, kBuffRecFour = 8814;
static constexpr int64_t kBuffRewardOne = 9911, kBuffRewardTwo = 9912, kBuffRewardThree = 9913, kBuffRewardFour = 9914;
static constexpr int64_t kBuffHour = 3600000;

/// The wall clock of a node buffs test (PlayerSession::wall_clock_for_test): the harness's own time on top of a base, so that the session's clock and the wall clock run together as on a
/// server; frozen, it stops where it is (the pipeline's clock then runs ahead of it).  The real city nodes of the content.db are here too.
struct BuffRig {
    Run*    run = nullptr;   // the player whose clock the wall clock follows
    int64_t base_ms = 0;
    bool    frozen = false;
    int64_t frozen_at = 0;
    std::unique_ptr<world::CityNodes> nodes;
    BuffRig() {
        base_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        PlayerSession::wall_clock_for_test = [this] { return now_ms(); };
        std::string why;
        nodes = world::CityNodes::load(ability_rig::real_db_path(), why);
        if (!nodes) std::printf("  [FAIL] the city nodes of the real content.db do not load: %s\n", why.c_str());
    }
    ~BuffRig() { PlayerSession::wall_clock_for_test = nullptr; }
    BuffRig(const BuffRig&) = delete;
    BuffRig& operator=(const BuffRig&) = delete;
    int64_t now_ms() const {
        if (frozen) return frozen_at;
        return base_ms + (run ? std::chrono::duration_cast<std::chrono::milliseconds>(run->h.t - t0).count() : 0);
    }
    void freeze() {
        frozen_at = now_ms();
        frozen = true;
    }
};

/// The world of a node buffs test: the book of modifications, the commissions' records, the real city nodes and the elections.
static void prepare_buffs(PlayerWorld& w, BuffRig& rig) {
    world::NodeRewards book;
    world::NodeBoon everyone;
    everyone.effect = kStrengthSmall;
    everyone.on_character = true;
    world::NodeBoon citizens;
    citizens.effect = kConstitutionSmall;
    citizens.on_character = true;
    citizens.citizens = true;
    citizens.min_rank = 1;
    citizens.global = true;
    citizens.global_min_rank = 1;
    for (const int64_t mod : {kBuffEveryone, kBuffEveryone2, kBuffBuilding}) book.add_boon_for_test(mod, everyone);
    for (const int64_t mod : {kBuffCitizens, kBuffCitizens2}) book.add_boon_for_test(mod, citizens);
    book.add_reward_for_test(kBuffRewardOne, {{kBuffEveryone, 24 * kBuffHour}, {kBuffCitizens, 24 * kBuffHour}});
    book.add_reward_for_test(kBuffRewardTwo, {{kBuffEveryone2, 24 * kBuffHour}});
    book.add_reward_for_test(kBuffRewardThree, {{kBuffEveryone, 24 * kBuffHour}});
    book.add_reward_for_test(kBuffRewardFour, {{kBuffCitizens2, 24 * kBuffHour}});
    w.set_node_rewards(std::move(book));
    world::MayoralData data;
    const auto add = [&](int64_t guid, int64_t reward) {
        world::MayoralRecord r;
        r.guid = guid;
        r.name = "MCOM_RVR_Buffs_" + std::to_string(guid);
        r.region = "RVR";
        r.kind = "PlayerSponsored";
        r.completion_count = 100;
        r.reward_id = reward;
        data.records[guid] = r;
    };
    add(kBuffRecOne, kBuffRewardOne);
    add(kBuffRecTwo, kBuffRewardTwo);
    add(kBuffRecThree, kBuffRewardThree);
    add(kBuffRecFour, kBuffRewardFour);
    w.mayoral().set_data(std::move(data));
    w.set_city_nodes(rig.nodes.get());
    w.set_elections(world::ElectionRules{}, "");
}

/// A commission of `record` the node's mayor bought, that ended at `ended_ms` (with all its hand-ins, unless `completed` says it ran out).
static void add_finished_commission(PlayerWorld& w, int64_t node, uint32_t id, int64_t record, int64_t ended_ms, bool completed = true) {
    w.elections()->change_node(node, [&](world::NodeElection& e) {
        world::MayoralCommission c;
        c.guid = world::MayorGuid{id, 7, 7, 7};
        c.commission = record;
        c.bought_ms = ended_ms - kBuffHour;
        c.expires_ms = ended_ms + 47 * kBuffHour;
        c.ended_ms = ended_ms;
        c.completed = completed;
        e.mayoral.commissions.push_back(c);
        return true;
    });
}

/// A level-25 Bard, a citizen of `citizen_of` (0: of none) with `reputation` there.
static svc::Character buff_character(int64_t citizen_of, double reputation, int64_t now_ms) {
    svc::Character c = bard25();
    if (citizen_of != 0) {
        svc::Citizenship cz;
        cz.node_guid = citizen_of;
        cz.primary_character_id = c.id;
        cz.joined_ms = now_ms - 86400000;
        cz.dues_due_ms = now_ms + 10LL * 86400000;
        c.citizenship = cz;
        if (reputation != 0) c.node_reputation.push_back(svc::NodeReputation{citizen_of, reputation, now_ms});
    }
    return c;
}

/// The CurrentEffects item of `effect` the client has now (null: none).
static const Mirror::EffectSeen* effect_seen(const Run& a, int64_t effect) {
    for (const auto& [id, item] : a.m.effect_items) {
        if (item.guid == effect) return &item;
    }
    return nullptr;
}

/// How many times the client was sent the effect as a new item, and how many times as a change of an item it had.
static size_t effect_adds(const Run& a, int64_t effect) {
    size_t n = 0;
    for (const Mirror::EffectSeen& s : a.m.effect_log) n += s.guid == effect && s.added ? 1 : 0;
    return n;
}
static size_t effect_changes(const Run& a, int64_t effect) {
    size_t n = 0;
    for (const Mirror::EffectSeen& s : a.m.effect_log) n += s.guid == effect && !s.added ? 1 : 0;
    return n;
}

static size_t effect_deletes_of(const Run& a, int64_t effect) {
    return static_cast<size_t>(std::count(a.m.deleted_effects.begin(), a.m.deleted_effects.end(), effect));
}

static int boon_stacks(const Run& a, int64_t effect) {
    const AbilityPipeline* p = a.h.s->pipeline();
    return p ? p->stacks_of(effect) : -1;
}

static void test_node_buffs_who_gets_which_buff() {
    std::printf("the node buffs: a stranger in the zone gets the buffs for everyone; only a citizen of the node at Commoner or above gets the citizens' ones too\n");
    struct Case {
        const char* what;
        int64_t     citizen_of;
        double      reputation;
        bool        strength, constitution;
    };
    const Case cases[] = {
        {"a stranger in the zone", 0, 0, true, false},
        {"a citizen of the node below Commoner", kLionhold, 0, true, false},
        {"a Commoner citizen of the node", kLionhold, 20000, true, true},
        {"a Commoner citizen of another node, standing in this zone", kSamiasHope, 20000, true, false},
    };
    for (const Case& c : cases) {
        BuffRig rig;
        const svc::Character who = buff_character(c.citizen_of, c.reputation, rig.base_ms);
        Run a(0, true, &who, [&](PlayerWorld& w) {
            prepare_buffs(w, rig);
            add_finished_commission(w, kLionhold, 1, kBuffRecOne, rig.base_ms - 2 * kBuffHour);
        });
        rig.run = &a;
        phase_in(a);
        a.play(3.0, false);
        CHECKF(boon_stacks(a, kStrengthSmall) == (c.strength ? 1 : 0) && boon_stacks(a, kConstitutionSmall) == (c.constitution ? 1 : 0) &&
                   a.h.s->node_boons().count(kStrengthSmall) == (c.strength ? 1u : 0u) && a.h.s->node_boons().count(kConstitutionSmall) == (c.constitution ? 1u : 0u),
               "%s: Strength %s, Constitution %s (it has %d and %d stacks)", c.what, c.strength ? "on" : "off", c.constitution ? "on" : "off", boon_stacks(a, kStrengthSmall),
               boon_stacks(a, kConstitutionSmall));
    }
    // a commission that ran out of time without all its hand-ins gives nothing
    BuffRig rig;
    const svc::Character who = buff_character(kLionhold, 20000, rig.base_ms);
    Run a(0, true, &who, [&](PlayerWorld& w) {
        prepare_buffs(w, rig);
        add_finished_commission(w, kLionhold, 1, kBuffRecOne, rig.base_ms - 2 * kBuffHour, /*completed=*/false);
    });
    rig.run = &a;
    phase_in(a);
    a.play(3.0, false);
    CHECK(boon_stacks(a, kStrengthSmall) == 0 && boon_stacks(a, kConstitutionSmall) == 0 && a.h.s->node_boons().empty(), "a commission that ran out of time without all its hand-ins gives no buff");
}

static void test_node_buffs_follow_the_zone() {
    std::printf("the node buffs: leaving the zone takes the buff for everyone off and keeps the citizen's; entering it puts it on again\n");
    BuffRig rig;
    const svc::Character who = buff_character(kLionhold, 20000, rig.base_ms);
    Run a(0, true, &who, [&](PlayerWorld& w) {
        prepare_buffs(w, rig);
        add_finished_commission(w, kLionhold, 1, kBuffRecOne, rig.base_ms - 2 * kBuffHour);
    });
    rig.run = &a;
    phase_in(a);
    a.play(3.0, false);
    CHECK(boon_stacks(a, kStrengthSmall) == 1 && boon_stacks(a, kConstitutionSmall) == 1, "in the zone: both buffs");
    for (int i = 0; i < 150; ++i) a.tick_at(400.0);   // 60 m east, at 400 cm/s: out of Lionhold's zone, into Samia's Hope's
    a.play(3.0, false);
    CHECK(boon_stacks(a, kStrengthSmall) == 0 && boon_stacks(a, kConstitutionSmall) == 1, "out of the zone: the buff for everyone is gone, the citizen's stays (it applies anywhere)");
    for (int i = 0; i < 150; ++i) a.tick_at(-400.0);   // and back
    a.play(3.0, false);
    CHECK(boon_stacks(a, kStrengthSmall) == 1 && boon_stacks(a, kConstitutionSmall) == 1 && effect_adds(a, kStrengthSmall) == 2 && effect_adds(a, kConstitutionSmall) == 1,
          "back in the zone: the buff for everyone is put on again (a second item), and the citizen's was never touched (one item)");
}

static void test_node_buffs_the_icon_carries_the_time_left_the_stacks_and_the_node() {
    std::printf("the node buffs: the CurrentEffects item has the effect, the real time left, the stacks and the node; a finish that adds time or a stack changes it in place\n");
    BuffRig rig;
    const svc::Character who = buff_character(kLionhold, 20000, rig.base_ms);
    Run a(0, true, &who, [&](PlayerWorld& w) {
        prepare_buffs(w, rig);
        add_finished_commission(w, kLionhold, 1, kBuffRecTwo, rig.base_ms - 10 * kBuffHour);   // (14 hours left)
    });
    rig.run = &a;
    phase_in(a);
    a.play(2.0, false);
    const Mirror::EffectSeen* first = effect_seen(a, kStrengthSmall);
    CHECKF(first && first->stacks == 1 && first->source_node == kLionhold && first->duration <= 14.0f * 3600.0f && first->duration > 14.0f * 3600.0f - 120.0f,
           "the Lesser Boon of Strength: one stack, the node Lionhold, about 14 hours left (%.0f s)", first ? first->duration : -1.0f);
    CHECK(first && !a.m.effect_log.empty() && a.m.effect_log.front().added && effect_adds(a, kStrengthSmall) == 1, "(it came as one new item)");
    if (!first) return;
    const int32_t first_id = first->id;

    // a commission finishes now: its Strength is a second modification (two stacks), and its Constitution a new buff
    const int64_t finished_at = rig.now_ms();
    add_finished_commission(*a.h.fx.world, kLionhold, 2, kBuffRecOne, finished_at);
    a.h.s->refresh_node_boons_for_test();
    a.play(0.3, false);
    const Mirror::EffectSeen* constitution = effect_seen(a, kConstitutionSmall);
    const int64_t constitution_end = a.h.s->node_boon_end_ms(kConstitutionSmall);
    CHECKF(constitution && constitution->stacks == 1 && constitution->source_node == kLionhold && constitution_end == finished_at + 24 * kBuffHour &&
               std::fabs(static_cast<double>(constitution->duration) - static_cast<double>(constitution_end - rig.now_ms()) / 1000.0) < 1.0,
           "the Lesser Boon of Constitution comes as a new item: its end is the finish plus 24 hours, and the item's time left is that, within a second (%.1f s)",
           constitution ? constitution->duration : -1.0f);
    const Mirror::EffectSeen* strength = effect_seen(a, kStrengthSmall);
    CHECKF(strength && strength->id == first_id && strength->stacks == 2 && strength->source_node == kLionhold && effect_adds(a, kStrengthSmall) == 1 && effect_deletes_of(a, kStrengthSmall) == 0 &&
               std::fabs(static_cast<double>(strength->duration) - 24.0 * 3600.0) < 1.5,
           "Strength: the same item changed in place (two stacks, the later end, about 24 hours), never taken off and put on again (%.0f s)", strength ? strength->duration : -1.0f);

    // the same modification again: a third commission of the record whose reward gives Strength's first modification, finished now, adds 24 hours to the end it has
    add_finished_commission(*a.h.fx.world, kLionhold, 3, kBuffRecThree, rig.now_ms());
    a.h.s->refresh_node_boons_for_test();
    a.play(0.3, false);
    const Mirror::EffectSeen* longer = effect_seen(a, kStrengthSmall);
    CHECKF(longer && longer->id == first_id && longer->stacks == 2 && std::fabs(static_cast<double>(longer->duration) - 48.0 * 3600.0) < 2.0 && effect_adds(a, kStrengthSmall) == 1 &&
               a.h.s->node_boon_end_ms(kStrengthSmall) == finished_at + 48 * kBuffHour,
           "a commission of the same modification finishes while it runs: the player who has the buff gets the longer time at once (about 48 hours), the same two stacks, the same item (%.0f s)",
           longer ? longer->duration : -1.0f);
}

static void test_node_buffs_a_buff_ends_at_its_end_and_is_never_put_on_again() {
    std::printf("the node buffs: the buff leaves at its end by the wall clock, and by the pipeline's own clock when the wall clock is behind: never put on again for a last second\n");
    {
        BuffRig rig;
        const svc::Character who = buff_character(0, 0, rig.base_ms);
        Run a(0, true, &who, [&](PlayerWorld& w) {
            prepare_buffs(w, rig);
            add_finished_commission(w, kLionhold, 1, kBuffRecTwo, rig.base_ms - 24 * kBuffHour + 90000);   // (90 seconds left)
        });
        rig.run = &a;
        phase_in(a);
        a.play(2.0, false);
        CHECK(boon_stacks(a, kStrengthSmall) == 1 && effect_adds(a, kStrengthSmall) == 1, "(the buff is on)");
        a.play(100.0, false);
        CHECKF(boon_stacks(a, kStrengthSmall) == 0 && a.h.s->node_boons().empty() && effect_adds(a, kStrengthSmall) == 1 && effect_deletes_of(a, kStrengthSmall) == 1 &&
                   !effect_seen(a, kStrengthSmall),
               "at its end the item is deleted and the session holds nothing: one item added, one deleted, nothing put on again (%zu adds, %zu deletes)", effect_adds(a, kStrengthSmall),
               effect_deletes_of(a, kStrengthSmall));
        a.play(10.0, false);
        CHECK(boon_stacks(a, kStrengthSmall) == 0 && effect_adds(a, kStrengthSmall) == 1, "(and nothing comes back later)");
    }
    {
        // the wall clock stops: the pipeline ends the buff by its own clock while the modifications still run by the wall clock; the session does not put it on again
        BuffRig rig;
        const svc::Character who = buff_character(0, 0, rig.base_ms);
        Run a(0, true, &who, [&](PlayerWorld& w) {
            prepare_buffs(w, rig);
            add_finished_commission(w, kLionhold, 1, kBuffRecTwo, rig.base_ms - 24 * kBuffHour + 90000);
        });
        rig.run = &a;
        phase_in(a);
        a.play(2.0, false);
        rig.freeze();
        CHECK(boon_stacks(a, kStrengthSmall) == 1, "(the buff is on, and the wall clock stops)");
        a.play(100.0, false);
        CHECKF(boon_stacks(a, kStrengthSmall) == 0 && effect_adds(a, kStrengthSmall) == 1 && effect_deletes_of(a, kStrengthSmall) == 1,
               "the pipeline took the buff off at its own end and the session did not put it on again for the wall clock's last seconds (%zu adds, %zu deletes)", effect_adds(a, kStrengthSmall),
               effect_deletes_of(a, kStrengthSmall));
        // a later finish of the same modification IS a new buff
        add_finished_commission(*a.h.fx.world, kLionhold, 2, kBuffRecTwo, rig.now_ms());
        a.h.s->refresh_node_boons_for_test();
        a.play(0.5, false);
        CHECK(boon_stacks(a, kStrengthSmall) == 1 && effect_adds(a, kStrengthSmall) == 2, "a commission that finishes now gives it again (a longer end than the one that ran out)");
    }
}

static void test_node_buffs_one_that_ends_drops_a_stack_and_the_time_stays_the_latest() {
    std::printf("the node buffs: two modifications give one effect: when the first ends the stacks drop and the timer stays; a building that gives it too leaves it with no end\n");
    {
        BuffRig rig;
        const svc::Character who = buff_character(0, 0, rig.base_ms);
        Run a(0, true, &who, [&](PlayerWorld& w) {
            prepare_buffs(w, rig);
            add_finished_commission(w, kLionhold, 1, kBuffRecTwo, rig.base_ms - 24 * kBuffHour + 90000);     // (90 seconds left)
            add_finished_commission(w, kLionhold, 2, kBuffRecThree, rig.base_ms - 24 * kBuffHour + 240000);  // (240 seconds left)
        });
        rig.run = &a;
        phase_in(a);
        a.play(2.0, false);
        const int64_t late_end = rig.base_ms - 24 * kBuffHour + 240000 + 24 * kBuffHour;
        CHECK(boon_stacks(a, kStrengthSmall) == 2 && a.h.s->node_boon_end_ms(kStrengthSmall) == late_end, "two modifications: two stacks, the end of the later one");
        a.play(120.0, false);
        CHECKF(boon_stacks(a, kStrengthSmall) == 1 && a.h.s->node_boon_end_ms(kStrengthSmall) == late_end && effect_adds(a, kStrengthSmall) == 1 && effect_deletes_of(a, kStrengthSmall) == 0,
               "the first ends: one stack left, the same end, the same item (changed in place, not taken off) (%zu adds, %zu changes)", effect_adds(a, kStrengthSmall),
               effect_changes(a, kStrengthSmall));
    }
    {
        BuffRig rig;
        const svc::Character who = buff_character(0, 0, rig.base_ms);
        Run a(0, true, &who, [&](PlayerWorld& w) {
            prepare_buffs(w, rig);
            add_finished_commission(w, kLionhold, 1, kBuffRecThree, rig.base_ms - 2 * kBuffHour);
            w.set_building_mods_for_test(kLionhold, {kBuffBuilding});
        });
        rig.run = &a;
        phase_in(a);
        a.play(2.0, false);
        CHECK(boon_stacks(a, kStrengthSmall) == 2 && a.h.s->node_boon_end_ms(kStrengthSmall) == 0, "a building's modification and a commission's give the same effect: two stacks, and no end (the building has none)");
        a.h.fx.world->set_building_mods_for_test(kLionhold, {});
        a.h.s->refresh_node_boons_for_test();
        a.play(0.5, false);
        CHECK(boon_stacks(a, kStrengthSmall) == 1 && a.h.s->node_boon_end_ms(kStrengthSmall) == rig.base_ms - 2 * kBuffHour + 24 * kBuffHour && effect_adds(a, kStrengthSmall) == 1,
              "the building goes: one stack, and the end of the commission's modification is the timer now");
    }
}

static void test_node_buffs_a_stack_more_or_a_later_end_never_costs_health() {
    std::printf("the node buffs: a character at full Health keeps it through a change of stacks of a Constitution boon, and the client sees no hit and no heal\n");
    BuffRig rig;
    const svc::Character who = buff_character(kLionhold, 20000, rig.base_ms);
    Run a(0, true, &who, [&](PlayerWorld& w) {
        prepare_buffs(w, rig);
        add_finished_commission(w, kLionhold, 1, kBuffRecOne, rig.base_ms - 2 * kBuffHour);
    });
    rig.run = &a;
    phase_in(a);
    a.play(3.0, false);
    // (the first stack raised the maximum and left Health where it was: the character is brought to its full Health, the case a change must not cost)
    CHECK(boon_stacks(a, kConstitutionSmall) == 1 && a.h.s->set_current_value(content::kGuidHealth, a.m.stats[content::kGuidMaxHealth]), "(one stack of Constitution is on, and the character is brought to its full Health)");
    a.play(0.3, false);
    const float health0 = a.m.stats[content::kGuidHealth], max0 = a.m.stats[content::kGuidMaxHealth];
    CHECKF(health0 > 0 && health0 == max0, "(the character is at its full Health: %.0f of %.0f)", health0, max0);
    const size_t log_mark = a.m.health_log.size(), hits_mark = a.m.hits.size();
    add_finished_commission(*a.h.fx.world, kLionhold, 2, kBuffRecFour, rig.now_ms());   // (a second modification that gives the Constitution buff)
    a.h.s->refresh_node_boons_for_test();
    a.play(1.0, false);
    const float health1 = a.m.stats[content::kGuidHealth], max1 = a.m.stats[content::kGuidMaxHealth];
    bool never_lower = true;
    for (size_t i = log_mark; i < a.m.health_log.size(); ++i) never_lower = never_lower && a.m.health_log[i] >= health0;
    CHECKF(boon_stacks(a, kConstitutionSmall) == 2 && max1 > max0, "(the second stack raises the maximum: %.0f to %.0f)", max0, max1);
    CHECKF(health1 >= health0 && never_lower && a.m.hits.size() == hits_mark,
           "Health never fell below what it was (%.0f, now %.0f; regeneration may add): no lower value was ever sent to the client, and no hit came with the change (%zu Health items)", health0, health1,
           a.m.health_log.size() - log_mark);
    CHECK(a.h.s->node_boons().count(kConstitutionSmall) == 1 && a.h.s->node_boons().at(kConstitutionSmall) == 2, "(the session holds the two stacks)");
}

static void test_node_buffs_a_relog_a_death_a_new_mayor_and_a_lost_level_end_nothing() {
    std::printf("the node buffs: a relog puts the buff on with the time left then; a death, a new mayor and a lower node level leave it running\n");
    BuffRig rig;
    const svc::Character who = buff_character(kLionhold, 20000, rig.base_ms);
    const int64_t finished_at = rig.base_ms - 10 * kBuffHour;
    {
        Run a(0, true, &who, [&](PlayerWorld& w) {
            prepare_buffs(w, rig);
            add_finished_commission(w, kLionhold, 1, kBuffRecOne, finished_at);
        });
        rig.run = &a;
        phase_in(a);
        a.play(3.0, false);
        const AbilityPipeline* p = a.h.s->pipeline();
        CHECK(p && boon_stacks(a, kStrengthSmall) == 1 && boon_stacks(a, kConstitutionSmall) == 1, "(both buffs are on)");
        // a death
        a.h.s->take_damage(a.h.conn, 1.0e9, a.h.t);
        a.play(3.0, false);
        CHECK(a.h.s->dead() && boon_stacks(a, kStrengthSmall) == 1 && boon_stacks(a, kConstitutionSmall) == 1 && a.h.s->node_boons().size() == 2, "dead: the buffs are still on");
        // a new mayor, and a lower level for the node
        world::Elections* el = a.h.fx.world->elections();
        world::ElectionPerson mayor;
        mayor.account = 4242;
        mayor.character_id = std::string(32, 'a');
        mayor.name = "The New Mayor";
        el->set_citizen(kLionhold, mayor);
        el->set_mayor(kLionhold, mayor, rig.now_ms());
        a.h.s->refresh_node_boons_for_test();
        a.play(0.5, false);
        CHECK(el->mayor_node(4242) == kLionhold && boon_stacks(a, kStrengthSmall) == 1 && boon_stacks(a, kConstitutionSmall) == 1, "a new mayor: the buffs run on");
        rig.nodes->apply_change(world::LiveNode{kLionhold, 1, 0, 0});
        a.h.s->refresh_node_boons_for_test();
        a.play(0.5, false);
        CHECK(rig.nodes->level_of(kLionhold) == 1 && boon_stacks(a, kStrengthSmall) == 1 && boon_stacks(a, kConstitutionSmall) == 1, "a lower node level: the buffs run on");
        el->set_mayor(kLionhold, world::ElectionPerson{}, rig.now_ms());
        el->remove_citizen(4242);
        a.h.s->refresh_node_boons_for_test();
        a.play(0.5, false);
        CHECK(el->mayor_node(4242) == 0 && boon_stacks(a, kStrengthSmall) == 1 && boon_stacks(a, kConstitutionSmall) == 1, "no mayor: the buffs run on");
        rig.run = nullptr;
        rig.base_ms += 3 * kBuffHour;   // (three hours pass while the player is away)
    }
    // the relog: a new session in a new world whose node saved the same commission
    Run b(0, true, &who, [&](PlayerWorld& w) {
        prepare_buffs(w, rig);
        add_finished_commission(w, kLionhold, 1, kBuffRecOne, finished_at);
    });
    rig.run = &b;
    phase_in(b);
    b.play(3.0, false);
    const Mirror::EffectSeen* item = effect_seen(b, kStrengthSmall);
    CHECKF(item && boon_stacks(b, kStrengthSmall) == 1 && std::fabs(static_cast<double>(item->duration) - 11.0 * 3600.0) < 30.0 && item->source_node == kLionhold,
           "a login three hours later puts the buff on after the entry with the time left then: about 11 of the 14 hours (%.0f s)", item ? item->duration : -1.0f);
}

static void test_node_buffs_a_finish_reaches_the_players_in_the_zone_within_seconds() {
    std::printf("the node buffs: when a commission gets its last hand-in the sweep ends it, and another player in the zone has the buff within 5 seconds; the log says what it starts\n");
    BuffRig rig;
    const svc::Character who_a = buff_character(kLionhold, 20000, rig.base_ms);
    svc::Character who_b = buff_character(0, 0, rig.base_ms);   // (a stranger in the zone, another character)
    who_b.id = "bbec5c86eb101fe5f38c87f0fa22e7d1";
    who_b.name = "AshesRival";
    Run a(0, true, &who_a, [&](PlayerWorld& w) { prepare_buffs(w, rig); });
    Run b(0, true, &who_b, std::function<void(PlayerWorld&)>{}, a.h.fx.world.get());
    rig.run = &a;
    phase_in(a);
    phase_in(b);
    for (int i = 0; i < 30; ++i) {
        a.play(0.1, false);
        b.play(0.1, false);
    }
    rig.freeze();   // (the wall clock stands still: the regular sweep is not due, so only the request for a sweep can end the commission)
    for (int i = 0; i < 5; ++i) {
        a.play(0.1, false);
        b.play(0.1, false);
    }
    a.h.fx.world->elections()->change_node(kLionhold, [&](world::NodeElection& e) {
        world::MayoralCommission c;
        c.guid = world::MayorGuid{9, 7, 7, 7};
        c.commission = kBuffRecOne;
        c.bought_ms = rig.now_ms() - 2 * kBuffHour;
        c.expires_ms = rig.now_ms() + 46 * kBuffHour;
        for (int i = 0; i < 100; ++i) {
            char id[40];
            std::snprintf(id, sizeof id, "%032x", i + 1);
            c.done.insert(id);
        }
        e.mayoral.commissions.push_back(c);   // (running, with all its 100 hand-ins)
        return true;
    });
    for (int i = 0; i < 20; ++i) {
        a.play(0.1, false);
        b.play(0.1, false);
    }
    const world::NodeElection* node = a.h.fx.world->elections()->node(kLionhold);
    CHECK(node && node->mayoral.commissions.size() == 1 && node->mayoral.commissions[0].ended_ms == 0 && boon_stacks(b, kStrengthSmall) == 0 && boon_stacks(a, kStrengthSmall) == 0,
          "before the request: the commission is still running, so nobody has its buff");
    g_log.str("");
    a.h.fx.world->mayoral().sweep_soon();   // what the 100th hand-in asks for
    int ticks = 0;
    for (; ticks < 50 && (boon_stacks(b, kStrengthSmall) == 0 || boon_stacks(a, kConstitutionSmall) == 0); ++ticks) {
        a.play(0.1, false);
        b.play(0.1, false);
    }
    node = a.h.fx.world->elections()->node(kLionhold);
    CHECKF(node && node->mayoral.commissions.size() == 1 && node->mayoral.commissions[0].ended_ms == rig.now_ms() && node->mayoral.commissions[0].completed,
           "the sweep ended the commission with all its hand-ins, at the wall clock's time");
    CHECKF(boon_stacks(b, kStrengthSmall) == 1 && boon_stacks(a, kStrengthSmall) == 1 && boon_stacks(a, kConstitutionSmall) == 1 && boon_stacks(b, kConstitutionSmall) == 0 && ticks <= 30,
           "the player in the zone has the buff for everyone %.1f s after the request (within 5 s), the citizen has both, the stranger not the citizens' one", ticks * 0.1);
    const std::string log = g_log.str();
    CHECK(log.find("ended complete") != std::string::npos && log.find("its node buffs") != std::string::npos && log.find("Lesser Boon of Strength") != std::string::npos &&
              log.find("Lesser Boon of Constitution") != std::string::npos,
          "one log line says which commission ended complete, for which node, and each buff it starts with its end");
}

static void test_node_buffs_cost_nothing_for_each_player_each_look() {
    std::printf("the node buffs: a node's commissions' modifications are worked out once for the world, not for each look of each player\n");
    BuffRig rig;
    const svc::Character who_a = buff_character(kLionhold, 20000, rig.base_ms), who_b = buff_character(kLionhold, 20000, rig.base_ms);
    Run a(0, true, &who_a, [&](PlayerWorld& w) {
        prepare_buffs(w, rig);
        add_finished_commission(w, kLionhold, 1, kBuffRecOne, rig.base_ms - 2 * kBuffHour);
    });
    rig.run = &a;
    phase_in(a);
    a.play(3.0, false);
    PlayerWorld& pw = *a.h.fx.world;
    const size_t made = pw.commission_mods_made();
    CHECK(made >= 1, "(the node's list was worked out for the first look)");
    for (int i = 0; i < 300; ++i) a.play(0.1, false);   // 30 seconds: about 15 looks
    CHECKF(pw.commission_mods_made() <= made + 2, "30 seconds of looks work nothing out again (%zu then, %zu now)", made, pw.commission_mods_made());
    // a change of the node's commissions works the list out again, once
    const size_t before_change = pw.commission_mods_made();
    add_finished_commission(pw, kLionhold, 2, kBuffRecThree, rig.now_ms());
    for (int i = 0; i < 40; ++i) a.play(0.1, false);
    CHECKF(pw.commission_mods_made() > before_change && pw.commission_mods_made() <= before_change + 3 && boon_stacks(a, kStrengthSmall) == 1,
           "a new finished commission: the list is worked out again (%zu times), and the buff follows", pw.commission_mods_made() - before_change);
}

static void test_node_buffs_every_effect_of_the_real_tables_can_be_put_on() {
    std::printf("the node buffs: every effect of the 269 enabled player commissions that is not 0 and is in the ability tables can be put on by the pipeline; the two gaps give nothing\n");
    const std::string path = ability_rig::real_db_path();
    std::string why;
    const auto book = world::NodeRewards::load(path, why);
    const auto data = world::MayoralData::load(path, why);
    CHECK(book.has_value() && data.has_value(), "the node rewards and the mayoral commissions of the real content.db load");
    if (!book || !data) return;
    std::set<int64_t> effects;
    for (const auto& [guid, rec] : data->records) {
        if (rec.kind != "PlayerSponsored" || rec.disabled) continue;
        const std::vector<world::RewardMod>* mods = book->mods_of(rec.reward_id);
        for (const world::RewardMod& m : mods ? *mods : std::vector<world::RewardMod>{}) {
            for (const world::NodeBoon& b : book->boons_of(m.mod)) effects.insert(b.effect);
        }
    }
    Run a(0, true);
    AbilityPipeline* p = a.h.s->ability_pipeline();
    CHECK(p != nullptr && effects.size() == 36 && effects.count(0) == 0, "(36 effects, none of them 0, and the session's ability pipeline)");
    if (!p) return;
    size_t put = 0;
    std::vector<int64_t> refused;
    for (const int64_t e : effects) {
        if (p->set_effect(e, 1, 100.0, kLionhold, p->now()) && p->stacks_of(e) == 1) {
            ++put;
            p->remove_effect(e, p->now());
        } else {
            refused.push_back(e);
        }
    }
    CHECK(put == 35 && refused == std::vector<int64_t>{kCaravanSpeedEffect}, "35 of them are put on and taken off; the Caravan Speed boon is not in the ability tables (and reaches no character)");
    CHECK(!p->set_effect(0, 1, 100.0, kLionhold, p->now()) && !p->set_effect(kCaravanSpeedEffect, 1, 100.0, kLionhold, p->now()) && p->stacks_of(0) == 0, "effect 0 and the Caravan Speed effect give nothing");
}

// ============================================================================================================================
//  the Adventuring XP and Luck buffs count (the milestone's second slice)
// ============================================================================================================================

static constexpr int64_t kXpBoonEffect = 6064633854970626113ll;    // Effect_ZOI_MCOM_NonCombat_AdventuringXP_Small, "Lesser Boon of Adventuring XP": AdventuringXPAddMult +0.03 a stack
static constexpr int64_t kLuckBoonEffect = 6064633736781496369ll;  // Effect_ZOI_MCOM_NonCombat_LuckRating_Medium, "Boon of Luck": LuckRating +200
static constexpr int64_t kXpBuffMod = 7792201, kLuckBuffMod = 7792202, kXpBuffRec = 8821, kXpBuffReward = 9921;

/// The world of the XP and Luck test: one commission record whose reward gives both buffs to everyone in the zone, the real city nodes and the elections.
static void prepare_xp_luck_buffs(PlayerWorld& w, BuffRig& rig) {
    world::NodeRewards book;
    world::NodeBoon xp, luck;
    xp.effect = kXpBoonEffect;
    xp.on_character = true;
    luck.effect = kLuckBoonEffect;
    luck.on_character = true;
    book.add_boon_for_test(kXpBuffMod, xp);
    book.add_boon_for_test(kLuckBuffMod, luck);
    book.add_reward_for_test(kXpBuffReward, {{kXpBuffMod, 24 * kBuffHour}, {kLuckBuffMod, 24 * kBuffHour}});
    w.set_node_rewards(std::move(book));
    world::MayoralData data;
    world::MayoralRecord r;
    r.guid = kXpBuffRec;
    r.name = "MCOM_RVR_XpAndLuck";
    r.region = "RVR";
    r.kind = "PlayerSponsored";
    r.completion_count = 100;
    r.reward_id = kXpBuffReward;
    data.records[kXpBuffRec] = r;
    w.mayoral().set_data(std::move(data));
    w.set_city_nodes(rig.nodes.get());
    w.set_elections(world::ElectionRules{}, "");
}

/// The Adventuring total the client's XPTracker holds, read from every chain the server sent (nullopt: none says it).
static std::optional<int64_t> client_adventuring_xp(const Run& a) {
    repl::LevelingState state;
    const bs::SessionGuids& g = a.h.s->bootstrap().setup().guids;
    for (const fake::Delivered& d : a.h.got) {
        if (d.channel != a.h.pc_ch || d.open || d.close) continue;
        const auto blocks = repl::read_content_blocks(d.content.data(), d.content.bit_pos(), 0);
        if (!blocks) continue;
        for (const repl::BlockView& b : *blocks) {
            if (b.header.is_actor || !(b.header.object == g.xp_tracker)) continue;
            size_t pos = b.payload_pos;
            const size_t end = b.payload_pos + b.payload_bits;
            const auto& cls = state.schema();
            if (b.header.has_rep_layout && !repl::read_rep_block(cls, d.content.data(), end, pos)) continue;
            if (pos >= end) continue;
            const auto fields = repl::read_fast_array_fields(cls, d.content.data(), end, pos);
            if (!fields) continue;
            for (const repl::FastArrayField& f : *fields) state.apply(f);
        }
    }
    return state.experience(repl::DesignDataId::named(content::kGuidAdventuring, content::kTypeLevelingTypeDef, "Adventuring"));
}

static void test_node_buffs_adventuring_xp_and_luck_count() {
    std::printf("the node buffs: a commission's Boon of Adventuring XP and Boon of Luck raise the two stats through the stat engine; a kill's XP is multiplied in the save and on the client's bar, a game master's grant is not\n");
    BuffRig rig;
    const svc::Character who = buff_character(0, 0, rig.base_ms);   // a stranger in the zone: the buffs for everyone
    Run a(0, true, &who, [&](PlayerWorld& w) {
        prepare_xp_luck_buffs(w, rig);
        add_finished_commission(w, kLionhold, 1, kXpBuffRec, rig.base_ms - 2 * kBuffHour);
    });
    rig.run = &a;
    phase_in(a);
    a.play(3.0, false);
    CHECK(boon_stacks(a, kXpBoonEffect) == 1 && boon_stacks(a, kLuckBoonEffect) == 1, "both buffs of the finished commission are on the player");
    CHECKF(std::fabs(a.h.s->luck() - 0.0445213944) < 1e-6, "the Boon of Luck (+200 rating) gives the player Luck 0.0445: the data's curve of the rating, worked out by the stat engine (%.7f)", a.h.s->luck());
    CHECK(a.h.s->earned_xp(1000).amount() == 1030, "the Lesser Boon of Adventuring XP (+3 %) makes the 1,000 XP of a kill earn 1,030");

    const int64_t xp_before = a.h.s->progress().xp;
    combat::KillReward k;
    k.name = "A wolf";
    k.blueprint = "Wolf";
    k.level = 25;
    k.adventuring_xp = 1000;
    a.h.s->kill_for_tests(a.h.conn, k, a.h.t);
    a.play(0.5, false);
    const std::optional<int64_t> bar = client_adventuring_xp(a);
    CHECKF(a.h.s->progress().xp == xp_before + 1030 && bar && *bar == xp_before + 1030, "a kill worth 1,000 XP gives 1,030: the session has %lld more, the client's XPTracker says %lld",
           static_cast<long long>(a.h.s->progress().xp - xp_before), static_cast<long long>(bar ? *bar - xp_before : -1));

    const auto gm = a.h.s->gm_give_experience(a.h.conn, 1000, a.h.t, "the test");
    a.play(0.5, false);
    CHECK(gm.ok && a.h.s->progress().xp == xp_before + 1030 + 1000, "a game master's grant of 1,000 XP is 1,000, with the buff on");
}

AOC_REGISTER_TEST(test_node_buffs_who_gets_which_buff);
AOC_REGISTER_TEST(test_node_buffs_adventuring_xp_and_luck_count);
AOC_REGISTER_TEST(test_node_buffs_follow_the_zone);
AOC_REGISTER_TEST(test_node_buffs_the_icon_carries_the_time_left_the_stacks_and_the_node);
AOC_REGISTER_TEST(test_node_buffs_a_buff_ends_at_its_end_and_is_never_put_on_again);
AOC_REGISTER_TEST(test_node_buffs_one_that_ends_drops_a_stack_and_the_time_stays_the_latest);
AOC_REGISTER_TEST(test_node_buffs_a_stack_more_or_a_later_end_never_costs_health);
AOC_REGISTER_TEST(test_node_buffs_a_relog_a_death_a_new_mayor_and_a_lost_level_end_nothing);
AOC_REGISTER_TEST(test_node_buffs_a_finish_reaches_the_players_in_the_zone_within_seconds);
AOC_REGISTER_TEST(test_node_buffs_cost_nothing_for_each_player_each_look);
AOC_REGISTER_TEST(test_node_buffs_every_effect_of_the_real_tables_can_be_put_on);
